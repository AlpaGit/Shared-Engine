#include "Runtime/Adapters/Audio/Fmod/AudioManagerFmodBackend.h"
#include "Runtime/Adapters/Audio/Fmod/AudioManagerFmodInternal.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwctype>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace single_window::adapters::audio::fmod {

namespace {

std::atomic<AudioManagerFmodBackend*> g_active_audio_backend{nullptr};

using detail::IsLegacyMultiWindowMuteSnapshot;
using detail::IsSyntheticMusicInstance;
using detail::kSyntheticMusicBit;
using detail::PackMusicInstance;
using detail::TrampolineAs;

#if defined(_WIN32) && defined(_M_X64)
template <typename Fn>
bool LoadExport(HMODULE mod, const char* name, Fn& out) noexcept {
    FARPROC proc = GetProcAddress(mod, name);
    if (proc == nullptr) {
        out = nullptr;
        return false;
    }
    std::memcpy(&out, &proc, sizeof(out));
    return true;
}

template <typename Fn>
bool LoadMethodPointer(const void* method_info, Fn& out) noexcept {
    if (method_info == nullptr) {
        out = nullptr;
        return false;
    }
    void* raw = *reinterpret_cast<void* const*>(method_info);
    if (raw == nullptr) {
        out = nullptr;
        return false;
    }
    std::memcpy(&out, &raw, sizeof(out));
    return true;
}
#endif

// Never mark detour entrypoints noexcept: IL2CPP throws native C++ exceptions on managed throws.
void* DetourAudioInitialize(void* settings, void* platform_settings, const void* method_info) {
    auto* inst = g_active_audio_backend.load(std::memory_order_acquire);
    return inst != nullptr ? inst->HandleNativeInitialize(settings, platform_settings, method_info) : nullptr;
}

void DetourAudioRelease(const void* method_info) {
    if (auto* inst = g_active_audio_backend.load(std::memory_order_acquire)) {
        inst->HandleNativeRelease(method_info);
    }
}

bool DetourTryCreateEventInstance(
    void* event_guid, std::uint64_t* out_event_instance, const void* method_info) {
    auto* inst = g_active_audio_backend.load(std::memory_order_acquire);
    if (inst != nullptr) {
        return inst->HandleNativeTryCreateEventInstance(event_guid, out_event_instance, method_info);
    }
    if (out_event_instance != nullptr) *out_event_instance = 0u;
    return false;
}

void DetourReleaseEventInstance(std::uint64_t event_instance, const void* method_info) {
    if (auto* inst = g_active_audio_backend.load(std::memory_order_acquire)) {
        inst->HandleNativeReleaseEventInstance(event_instance, method_info);
    }
}

bool DetourTryCreateMusicPriv(
    std::int32_t track_index,
    void* music_track,
    const ManagedAudioEventReference* event_ref,
    std::uint16_t creation_flags,
    std::uint64_t* out_music_instance,
    const void* method_info) {
    auto* inst = g_active_audio_backend.load(std::memory_order_acquire);
    if (inst != nullptr) {
        return inst->HandleNativeTryCreateMusicInstance(
            track_index, music_track, event_ref, creation_flags, out_music_instance, method_info);
    }
    if (out_music_instance != nullptr) *out_music_instance = 0u;
    return false;
}

bool DetourRequestMusicStart(std::uint64_t music_instance, const void* method_info) {
    auto* inst = g_active_audio_backend.load(std::memory_order_acquire);
    return inst != nullptr && inst->HandleNativeRequestMusicInstanceStart(music_instance, method_info);
}

bool DetourReleaseMusic(std::uint64_t music_instance, const void* method_info) {
    auto* inst = g_active_audio_backend.load(std::memory_order_acquire);
    return inst != nullptr && inst->HandleNativeReleaseMusicInstance(music_instance, method_info);
}

void DetourReleaseAllMusics(void* music_track, const void* method_info) {
    if (auto* inst = g_active_audio_backend.load(std::memory_order_acquire)) {
        inst->HandleNativeReleaseAllMusics(music_track, method_info);
    }
}

void DetourUpdateMusicTrack(void* music_track, const void* method_info) {
    if (auto* inst = g_active_audio_backend.load(std::memory_order_acquire)) {
        inst->HandleNativeUpdateMusicTrack(music_track, method_info);
    }
}

bool DetourAudioMute(bool mute, const void* method_info) {
    auto* inst = g_active_audio_backend.load(std::memory_order_acquire);
    return inst != nullptr && inst->HandleNativeMute(mute, method_info);
}

bool DetourAudioSetVolume(void* bus_guid, float volume, const void* method_info) {
    auto* inst = g_active_audio_backend.load(std::memory_order_acquire);
    return inst != nullptr && inst->HandleNativeSetVolume(bus_guid, volume, method_info);
}

bool DetourSetGlobalParamByName(void* name_str, float value, const void* method_info) {
    auto* inst = g_active_audio_backend.load(std::memory_order_acquire);
    return inst != nullptr && inst->HandleNativeSetGlobalParamByName(name_str, value, method_info);
}

bool DetourSetGlobalParamById(std::uint64_t param_id, float value, const void* method_info) {
    auto* inst = g_active_audio_backend.load(std::memory_order_acquire);
    return inst != nullptr && inst->HandleNativeSetGlobalParamById(param_id, value, method_info);
}

bool DetourSetMusicTrackParamByName(
    std::int32_t track_index, void* name_str, float value, const void* method_info) {
    auto* inst = g_active_audio_backend.load(std::memory_order_acquire);
    return inst != nullptr && inst->HandleNativeSetMusicTrackParamByName(track_index, name_str, value, method_info);
}

bool DetourSetMusicTrackParamById(
    std::int32_t track_index, std::uint64_t param_id, float value, const void* method_info) {
    auto* inst = g_active_audio_backend.load(std::memory_order_acquire);
    return inst != nullptr && inst->HandleNativeSetMusicTrackParamById(track_index, param_id, value, method_info);
}

std::int32_t DetourEventInstanceStart(std::uint64_t* event_instance, const void* method_info) {
    auto* inst = g_active_audio_backend.load(std::memory_order_acquire);
    return inst != nullptr ? inst->HandleNativeEventInstanceStart(event_instance, method_info) : 0;
}

}  // namespace

bool AudioManagerBindings::CoreBindingsComplete() const noexcept {
    return start_automatically_flag != 0u && mute_fn != nullptr &&
           string_length != nullptr &&
           string_chars != nullptr &&
           gchandle_new != nullptr &&
           gchandle_get_target != nullptr &&
           gchandle_free != nullptr &&
           get_status != nullptr &&
           try_create_music_public_fn != nullptr &&
           request_music_start_fn != nullptr &&
           release_music_fn != nullptr;
}

AudioManagerFmodBackend::AudioManagerFmodBackend(void* game_assembly_module) noexcept
    : game_assembly_module_(game_assembly_module) {}

AudioManagerFmodBackend::AudioManagerFmodBackend(AudioManagerBindings bindings) noexcept
    : bindings_(bindings),
      resolved_(bindings.CoreBindingsComplete()),
      owner_thread_id_(CurrentOsThreadId()) {
    if (resolved_ && bindings_.array_new != nullptr && bindings_.system_object_class != nullptr) {
        if (void* empty_arr = bindings_.array_new(bindings_.system_object_class, 0u)) {
            empty_array_gchandle_ = bindings_.gchandle_new(empty_arr, false);
        }
    }
}

AudioManagerFmodBackend::~AudioManagerFmodBackend() {
    UninstallHooks();
    ReleaseAllHandles();
}

std::uint32_t AudioManagerFmodBackend::CurrentOsThreadId() noexcept {
#ifdef _WIN32
    return static_cast<std::uint32_t>(GetCurrentThreadId());
#else
    return 1u;
#endif
}

bool AudioManagerFmodBackend::IsCurrentThreadMain() const noexcept {
    return owner_thread_id_ == 0u || CurrentOsThreadId() == owner_thread_id_;
}

std::size_t AudioManagerFmodBackend::ResolveActiveSlot() const noexcept {
    if (callbacks_.resolve_active_slot != nullptr) {
        const std::size_t s = callbacks_.resolve_active_slot(callbacks_.user_data);
        return s < kMaxSlots ? s : 0u;
    }
    return 0u;
}

bool AudioManagerFmodBackend::IsNeutralHostMode() const noexcept {
    return callbacks_.is_neutral_host != nullptr && callbacks_.is_neutral_host(callbacks_.user_data);
}

bool AudioManagerFmodBackend::AnySessionBound() const noexcept {
    for (const auto& s : slots_) {
        if (s.session_key.IsValid()) {
            return true;
        }
    }
    return false;
}

core::audio::AudioArbiter* AudioManagerFmodBackend::ResolveArbiter() const noexcept {
    return callbacks_.get_arbiter != nullptr ? callbacks_.get_arbiter(callbacks_.user_data) : nullptr;
}

void* AudioManagerFmodBackend::ResolveHandle(std::uintptr_t handle) const noexcept {
    if (handle == 0u || bindings_.gchandle_get_target == nullptr) {
        return nullptr;
    }
    return bindings_.gchandle_get_target(handle);
}

void AudioManagerFmodBackend::FreeHandle(std::uintptr_t& handle) noexcept {
    if (handle != 0u && bindings_.gchandle_free != nullptr) {
        bindings_.gchandle_free(handle);
    }
    handle = 0u;
}

void AudioManagerFmodBackend::ReleaseAllHandles() noexcept {
    for (auto& slot : slots_) {
        for (auto& [k, entry] : slot.bus_volumes) {
            FreeHandle(entry.bus_guid_gchandle);
        }
        slot.bus_volumes.clear();
        for (auto& [k, entry] : slot.global_params_by_name) {
            FreeHandle(entry.name_gchandle);
        }
        slot.global_params_by_name.clear();
        slot.global_params_by_id.clear();
        for (auto& [k, entry] : slot.track_params_by_name) {
            FreeHandle(entry.name_gchandle);
        }
        slot.track_params_by_name.clear();
        slot.track_params_by_id.clear();
        FreeHandle(slot.listener_provider_gchandle);
        slot = {};
    }
    for (auto& [id, desc] : track_catalog_) {
        FreeHandle(desc.event_guid_gchandle);
        FreeHandle(desc.param_ids_gchandle);
        FreeHandle(desc.param_values_gchandle);
    }
    track_catalog_.clear();
    synthetic_music_.clear();
    active_host_instances_.clear();
    tracked_continuous_events_.clear();
    FreeHandle(empty_array_gchandle_);
}

AudioFmodResolveResult AudioManagerFmodBackend::ResolveSymbols(const AudioManagerTargets& symbols) {
    AudioFmodResolveResult out{};
    if (resolved_) {
        out.ok = true;
        out.detail = "AudioManagerFmodBackend already resolved.";
        return out;
    }
    if (game_assembly_module_ == nullptr) {
        out.detail = "GameAssembly module handle is null.";
        return out;
    }

#if defined(_WIN32) && defined(_M_X64)
    auto mod = reinterpret_cast<HMODULE>(game_assembly_module_);

    void* (*domain_get)() = nullptr;
    const void** (*domain_get_assemblies)(const void*, std::size_t*) = nullptr;
    const void* (*assembly_get_image)(const void*) = nullptr;
    void* (*class_from_name)(const void*, const char*, const char*) = nullptr;
    const void* (*class_get_method_from_name)(void*, const char*, int) = nullptr;
    const void* (*class_get_methods)(void*, void**) = nullptr;
    const char* (*method_get_name)(const void*) = nullptr;
    std::uint32_t (*method_get_param_count)(const void*) = nullptr;
    const void* (*method_get_param)(const void*, std::uint32_t) = nullptr;
    void* (*class_from_type)(const void*) = nullptr;
    void* (*class_get_field_from_name)(void*, const char*) = nullptr;
    const void* (*field_get_type)(void*) = nullptr;
    void* (*class_get_element_class)(void*) = nullptr;

    if (!LoadExport(mod, "il2cpp_domain_get", domain_get) ||
        !LoadExport(mod, "il2cpp_domain_get_assemblies", domain_get_assemblies) ||
        !LoadExport(mod, "il2cpp_assembly_get_image", assembly_get_image) ||
        !LoadExport(mod, "il2cpp_class_from_name", class_from_name) ||
        !LoadExport(mod, "il2cpp_class_get_method_from_name", class_get_method_from_name) ||
        !LoadExport(mod, "il2cpp_class_get_methods", class_get_methods) ||
        !LoadExport(mod, "il2cpp_method_get_name", method_get_name) ||
        !LoadExport(mod, "il2cpp_method_get_param_count", method_get_param_count) ||
        !LoadExport(mod, "il2cpp_method_get_param", method_get_param) ||
        !LoadExport(mod, "il2cpp_class_from_type", class_from_type) ||
        !LoadExport(mod, "il2cpp_class_get_field_from_name", class_get_field_from_name) ||
        !LoadExport(mod, "il2cpp_field_get_type", field_get_type) ||
        !LoadExport(mod, "il2cpp_class_get_element_class", class_get_element_class) ||
        !LoadExport(mod, "il2cpp_string_length", bindings_.string_length) ||
        !LoadExport(mod, "il2cpp_string_chars", bindings_.string_chars) ||
        !LoadExport(mod, "il2cpp_string_new_utf16", bindings_.string_new_utf16) ||
        !LoadExport(mod, "il2cpp_array_length", bindings_.array_length) ||
        !LoadExport(mod, "il2cpp_array_new", bindings_.array_new) ||
        !LoadExport(mod, "il2cpp_class_array_element_size", bindings_.class_array_element_size) ||
        !LoadExport(mod, "il2cpp_field_static_get_value", bindings_.field_static_get_value) ||
        !LoadExport(mod, "il2cpp_gchandle_new", bindings_.gchandle_new) ||
        !LoadExport(mod, "il2cpp_gchandle_get_target", bindings_.gchandle_get_target) ||
        !LoadExport(mod, "il2cpp_gchandle_free", bindings_.gchandle_free) ||
        !LoadExport(mod, "il2cpp_class_get_type", bindings_.class_get_type) ||
        !LoadExport(mod, "il2cpp_type_get_object", bindings_.type_get_object)) {
        out.detail = "Missing required IL2CPP exports for AudioManagerFmodBackend.";
        return out;
    }

    void* domain = domain_get();
    std::size_t assembly_count = 0u;
    const void** assemblies = domain != nullptr ? domain_get_assemblies(domain, &assembly_count) : nullptr;
    if (assemblies == nullptr || assembly_count == 0u) {
        out.detail = "IL2CPP domain has no assemblies.";
        return out;
    }

    auto find_class = [&](const char* ns, const char* name) -> void* {
        for (std::size_t i = 0u; i < assembly_count; ++i) {
            const void* img = assembly_get_image(assemblies[i]);
            if (img != nullptr) {
                if (void* cls = class_from_name(img, ns, name)) {
                    return cls;
                }
            }
        }
        return nullptr;
    };

    void* audio_mgr_cls = find_class(symbols.manager.symbol_namespace.c_str(), symbols.manager.name.c_str());
    void* event_ref_cls = find_class(symbols.event_reference.symbol_namespace.c_str(), symbols.event_reference.name.c_str());
    void* music_flags_cls = find_class(symbols.music_flags.symbol_namespace.c_str(), symbols.music_flags.name.c_str());
    void* sys_obj_cls = find_class("System", "Object");
    void* sys_str_cls = find_class("System", "String");
    void* sys_int32_cls = find_class("System", "Int32");
    void* sys_array_cls = find_class("System", "Array");
    if (!audio_mgr_cls || !event_ref_cls || !sys_obj_cls || !sys_str_cls || !sys_int32_cls || !sys_array_cls) {
        out.detail = "Failed to resolve public Ankama.AudioManagement.AudioManager or core BCL classes.";
        return out;
    }

    bindings_.system_object_class = sys_obj_cls;
    void* flag_field = music_flags_cls
        ? class_get_field_from_name(music_flags_cls, symbols.music_flags_automatic_field.c_str())
        : nullptr;
    std::uint16_t automatic_flag = 0u;
    if (flag_field) bindings_.field_static_get_value(flag_field, &automatic_flag);
    if (!automatic_flag) {
        out.detail = "Missing automatic music start flag.";
        return out;
    }
    bindings_.start_automatically_flag = automatic_flag;
    if (music_flags_cls != nullptr) {
        if (void* ignore_tr_field = class_get_field_from_name(music_flags_cls, "IgnoreTransitionParameter")) {
            std::uint16_t ignore_tr_flag = 0u;
            bindings_.field_static_get_value(ignore_tr_field, &ignore_tr_flag);
            bindings_.ignore_transition_parameter_flag = ignore_tr_flag;
        }
    }

    bindings_.music_tracks_static_field = class_get_field_from_name(audio_mgr_cls, symbols.manager_tracks_field.c_str());
    bindings_.mute_state_static_field = class_get_field_from_name(audio_mgr_cls, symbols.manager_mute_state_field.c_str());
    if (bindings_.music_tracks_static_field != nullptr) {
        const void* arr_type = field_get_type(bindings_.music_tracks_static_field);
        void* arr_cls = arr_type != nullptr ? class_from_type(arr_type) : nullptr;
        bindings_.music_track_element_class = arr_cls != nullptr ? class_get_element_class(arr_cls) : nullptr;
    }

    if (!LoadMethodPointer(class_get_method_from_name(audio_mgr_cls, symbols.manager_get_status_method.c_str(), 0), bindings_.get_status) ||
        !LoadMethodPointer(class_get_method_from_name(sys_array_cls, "GetEnumerator", 0), bindings_.array_get_enumerator) ||
        !LoadMethodPointer(class_get_method_from_name(audio_mgr_cls, symbols.manager_initialize_method.c_str(), 2), fn_initialize_) ||
        !LoadMethodPointer(class_get_method_from_name(audio_mgr_cls, symbols.manager_release_method.c_str(), 0), fn_release_) ||
        !LoadMethodPointer(class_get_method_from_name(audio_mgr_cls, symbols.manager_mute_method.c_str(), 1), fn_mute_) ||
        !LoadMethodPointer(class_get_method_from_name(audio_mgr_cls, symbols.manager_set_volume_method.c_str(), 2), fn_set_volume_) ||
        !LoadMethodPointer(class_get_method_from_name(audio_mgr_cls, symbols.manager_request_music_instance_start_method.c_str(), 1), fn_request_music_start_) ||
        !LoadMethodPointer(class_get_method_from_name(audio_mgr_cls, symbols.manager_release_music_instance_method.c_str(), 1), fn_release_music_) ||
        !LoadMethodPointer(class_get_method_from_name(audio_mgr_cls, symbols.manager_release_all_musics_method.c_str(), 1), fn_release_all_musics_) ||
        !LoadMethodPointer(class_get_method_from_name(audio_mgr_cls, symbols.manager_update_music_track_method.c_str(), 1), fn_update_music_track_) ||
        !LoadMethodPointer(class_get_method_from_name(audio_mgr_cls, symbols.manager_create_music_internal_method.c_str(), 5), fn_try_create_music_priv_)) {
        out.detail = "Failed to resolve required Ankama.AudioManagement.AudioManager methods.";
        return out;
    }
    (void)LoadMethodPointer(class_get_method_from_name(audio_mgr_cls, symbols.manager_pause_method.c_str(), 1), bindings_.pause_fn);
    (void)LoadMethodPointer(class_get_method_from_name(audio_mgr_cls, symbols.manager_try_get_mute_method.c_str(), 1), bindings_.try_get_mute_fn);
    (void)LoadMethodPointer(class_get_method_from_name(audio_mgr_cls, symbols.manager_try_get_volume_method.c_str(), 3), bindings_.try_get_volume_final_fn);
    (void)LoadMethodPointer(class_get_method_from_name(audio_mgr_cls, symbols.manager_get_output_device_count_method.c_str(), 0), bindings_.get_output_device_count_fn);
    (void)LoadMethodPointer(class_get_method_from_name(audio_mgr_cls, symbols.manager_get_selected_output_device_index_method.c_str(), 0), bindings_.get_selected_output_device_index_fn);
    (void)LoadMethodPointer(class_get_method_from_name(audio_mgr_cls, symbols.manager_release_event_instance_method.c_str(), 1), bindings_.release_event_instance_fn);
    if (bindings_.release_event_instance_fn != nullptr) {
        void* rel_ev_ptr = nullptr;
        std::memcpy(&rel_ev_ptr, &bindings_.release_event_instance_fn, sizeof(rel_ev_ptr));
        if (MeasureSafeAudioPrologueBytes(reinterpret_cast<const std::uint8_t*>(rel_ev_ptr), 16u) >= 5u) {
            fn_release_event_ = rel_ev_ptr;
        }
    }
    if (void* ev_inst_cls = find_class("FMOD.Studio", "EventInstance")) {
        (void)LoadMethodPointer(class_get_method_from_name(ev_inst_cls, "getDescription", 1), bindings_.event_instance_get_desc_fn);
        (void)LoadMethodPointer(class_get_method_from_name(ev_inst_cls, "getSystem", 1), bindings_.event_instance_get_system_fn);
        (void)LoadMethodPointer(class_get_method_from_name(ev_inst_cls, "get3DAttributes", 1), bindings_.event_instance_get_3d_attrs_fn);
        (void)LoadMethodPointer(class_get_method_from_name(ev_inst_cls, "getParameterByName", 3), bindings_.event_instance_get_param_by_name_fn);
        (void)LoadMethodPointer(class_get_method_from_name(ev_inst_cls, "getVolume", 2), bindings_.event_instance_get_volume_fn);
        (void)LoadMethodPointer(class_get_method_from_name(ev_inst_cls, "setVolume", 1), bindings_.event_instance_set_volume_fn);
        (void)LoadMethodPointer(class_get_method_from_name(ev_inst_cls, "setPaused", 1), bindings_.event_instance_set_paused_fn);
        (void)LoadMethodPointer(class_get_method_from_name(ev_inst_cls, "stop", 1), bindings_.event_instance_stop_fn);
        (void)LoadMethodPointer(class_get_method_from_name(ev_inst_cls, "getPlaybackState", 1), bindings_.event_instance_get_playback_state_fn);
        void* start_ptr = nullptr;
        if (LoadMethodPointer(class_get_method_from_name(ev_inst_cls, "start", 0), start_ptr) &&
            MeasureSafeAudioPrologueBytes(reinterpret_cast<const std::uint8_t*>(start_ptr), 16u) >= 5u) {
            fn_event_instance_start_ = start_ptr;
        }
    }
    if (void* studio_sys_cls = find_class("FMOD.Studio", "System")) {
        (void)LoadMethodPointer(class_get_method_from_name(studio_sys_cls, "loadBankFile", 3), bindings_.studio_system_load_bank_file_fn);
        (void)LoadMethodPointer(class_get_method_from_name(studio_sys_cls, "getBus", 2), bindings_.studio_system_get_bus_fn);
        (void)LoadMethodPointer(class_get_method_from_name(studio_sys_cls, "getParameterByName", 3), bindings_.studio_system_get_param_by_name_fn);
    }
    if (void* bus_cls = find_class("FMOD.Studio", "Bus")) {
        (void)LoadMethodPointer(class_get_method_from_name(bus_cls, "getVolume", 2), bindings_.bus_get_volume_fn);
    }
    if (void* unity_app_cls = find_class("UnityEngine", "Application")) {
        (void)LoadMethodPointer(class_get_method_from_name(unity_app_cls, "get_streamingAssetsPath", 0), bindings_.app_get_streaming_assets_path_fn);
    }
    if (void* ev_desc_cls = find_class("FMOD.Studio", "EventDescription")) {
        (void)LoadMethodPointer(class_get_method_from_name(ev_desc_cls, "isSnapshot", 1), bindings_.event_desc_is_snapshot_fn);
        (void)LoadMethodPointer(class_get_method_from_name(ev_desc_cls, "isOneshot", 1), bindings_.event_desc_is_oneshot_fn);
        (void)LoadMethodPointer(class_get_method_from_name(ev_desc_cls, "getPath", 1), bindings_.event_desc_get_path_fn);
    }
    (void)LoadMethodPointer(
        class_get_method_from_name(audio_mgr_cls, symbols.manager_update_listener_position_provider_method.c_str(), 1),
        bindings_.update_listener_provider_fn);
    (void)LoadMethodPointer(
        class_get_method_from_name(audio_mgr_cls, symbols.manager_get_current_listener_position_provider_method.c_str(), 0),
        bindings_.get_current_listener_provider_fn);
    (void)LoadMethodPointer(
        class_get_method_from_name(audio_mgr_cls, symbols.manager_get_listener_position_method.c_str(), 3),
        bindings_.get_listener_position_fn);
    if (void* listener_cls = find_class(symbols.listener.symbol_namespace.c_str(), symbols.listener.name.c_str())) {
        if (const void* t = bindings_.class_get_type(listener_cls)) {
            bindings_.listener_provider_type_obj = bindings_.type_get_object(t);
        }
    }
    void* sys_type_cls = find_class("System", "Type");
    if (void* comp_cls = find_class("UnityEngine", "Component")) {
        (void)LoadMethodPointer(
            class_get_method_from_name(comp_cls, "get_gameObject", 0), bindings_.component_get_game_object_fn);
    }
    if (void* beh_cls = find_class("UnityEngine", "Behaviour")) {
        (void)LoadMethodPointer(
            class_get_method_from_name(beh_cls, "set_enabled", 1), bindings_.behaviour_set_enabled_fn);
    }
    if (void* go_cls = find_class("UnityEngine", "GameObject"); go_cls != nullptr && sys_type_cls != nullptr) {
        void* go_iter = nullptr;
        while (const void* m = class_get_methods(go_cls, &go_iter)) {
            const char* mname = method_get_name(m);
            if (!mname || method_get_param_count(m) != 1u) continue;
            const void* p0 = method_get_param(m, 0u);
            if (p0 == nullptr || class_from_type(p0) != sys_type_cls) continue;
            if (std::strcmp(mname, "GetComponent") == 0) {
                (void)LoadMethodPointer(m, bindings_.game_object_get_component_fn);
            } else if (std::strcmp(mname, "AddComponent") == 0) {
                (void)LoadMethodPointer(m, bindings_.game_object_add_component_fn);
            }
        }
    }
    std::memcpy(&bindings_.mute_fn, &fn_mute_, sizeof(bindings_.mute_fn));
    std::memcpy(&bindings_.set_volume_fn, &fn_set_volume_, sizeof(bindings_.set_volume_fn));
    std::memcpy(&bindings_.request_music_start_fn, &fn_request_music_start_, sizeof(bindings_.request_music_start_fn));
    std::memcpy(&bindings_.release_music_fn, &fn_release_music_, sizeof(bindings_.release_music_fn));

    // Resolve exact overloads by parameter types:
    // - TryCreateEventInstance(string eventGuid, out EventInstance) — funnel for all 24 SFX/one-shot APIs.
    // - TryCreateMusicInstance(int trackIndex, AudioEventReference, MusicCreationFlags, out MusicInstance).
    // - SetGlobalParameterValue(string / PARAMETER_ID, float).
    // - SetMusicTrackParameter(int, string / PARAMETER_ID, float).
    void* param_id_cls = find_class("FMOD.Studio", "PARAMETER_ID");
    void* iter = nullptr;
    while (const void* m = class_get_methods(audio_mgr_cls, &iter)) {
        const char* mname = method_get_name(m);
        if (mname == nullptr) continue;
        const std::uint32_t pc = method_get_param_count(m);
        if (pc == 2u && symbols.manager_try_create_event_instance_method == mname) {
            const void* p0 = method_get_param(m, 0u);
            if (p0 != nullptr && class_from_type(p0) == sys_str_cls) {
                (void)LoadMethodPointer(m, fn_try_create_event_);
            }
        } else if (pc == 4u && symbols.manager_try_create_music_instance_method == mname) {
            const void* p0 = method_get_param(m, 0u);
            const void* p1 = method_get_param(m, 1u);
            if (p0 != nullptr && p1 != nullptr &&
                class_from_type(p0) == sys_int32_cls &&
                class_from_type(p1) == event_ref_cls) {
                (void)LoadMethodPointer(m, bindings_.try_create_music_public_fn);
            }
        } else if (pc == 2u && std::strcmp(mname, "SetGlobalParameterValue") == 0) {
            const void* p0 = method_get_param(m, 0u);
            void* p0_cls = p0 != nullptr ? class_from_type(p0) : nullptr;
            void* ptr = nullptr;
            if (p0_cls == sys_str_cls && LoadMethodPointer(m, ptr) &&
                MeasureSafeAudioPrologueBytes(reinterpret_cast<const std::uint8_t*>(ptr), 16u) >= 5u) {
                fn_set_global_param_name_ = ptr;
                std::memcpy(&bindings_.set_global_param_name_fn, &ptr, sizeof(ptr));
            } else if (param_id_cls != nullptr && p0_cls == param_id_cls && LoadMethodPointer(m, ptr) &&
                       MeasureSafeAudioPrologueBytes(reinterpret_cast<const std::uint8_t*>(ptr), 16u) >= 5u) {
                fn_set_global_param_id_ = ptr;
                std::memcpy(&bindings_.set_global_param_id_fn, &ptr, sizeof(ptr));
            }
        } else if (pc == 3u && std::strcmp(mname, "SetMusicTrackParameter") == 0) {
            const void* p0 = method_get_param(m, 0u);
            const void* p1 = method_get_param(m, 1u);
            void* p0_cls = p0 != nullptr ? class_from_type(p0) : nullptr;
            void* p1_cls = p1 != nullptr ? class_from_type(p1) : nullptr;
            void* ptr = nullptr;
            if (p0_cls == sys_int32_cls && p1_cls == sys_str_cls && LoadMethodPointer(m, ptr) &&
                MeasureSafeAudioPrologueBytes(reinterpret_cast<const std::uint8_t*>(ptr), 16u) >= 5u) {
                fn_set_track_param_name_ = ptr;
                std::memcpy(&bindings_.set_music_track_param_name_fn, &ptr, sizeof(ptr));
            } else if (p0_cls == sys_int32_cls && param_id_cls != nullptr && p1_cls == param_id_cls &&
                       LoadMethodPointer(m, ptr) &&
                       MeasureSafeAudioPrologueBytes(reinterpret_cast<const std::uint8_t*>(ptr), 16u) >= 5u) {
                fn_set_track_param_id_ = ptr;
                std::memcpy(&bindings_.set_music_track_param_id_fn, &ptr, sizeof(ptr));
            }
        }
    }

    if (fn_try_create_event_ == nullptr || bindings_.try_create_music_public_fn == nullptr) {
        out.detail = "Failed to resolve TryCreateEventInstance(string, out) or TryCreateMusicInstance(int, AudioEventReference, ...).";
        return out;
    }

    // Validate safe x64 prologues before accepting resolution.
    struct NamedFn {
        const char* name;
        void* fn;
    };
    const std::array<NamedFn, 10> targets{{
        {"AudioManager.Initialize", fn_initialize_},
        {"AudioManager.Release", fn_release_},
        {"AudioManager.TryCreateEventInstance", fn_try_create_event_},
        {"AudioManager.TryCreateMusicInstance(5)", fn_try_create_music_priv_},
        {"AudioManager.RequestMusicInstanceStart", fn_request_music_start_},
        {"AudioManager.ReleaseMusicInstance", fn_release_music_},
        {"AudioManager.ReleaseAllMusics", fn_release_all_musics_},
        {"AudioManager.UpdateMusicTrack", fn_update_music_track_},
        {"AudioManager.Mute", fn_mute_},
        {"AudioManager.SetVolume", fn_set_volume_},
    }};
    for (const auto& t : targets) {
        if (MeasureSafeAudioPrologueBytes(reinterpret_cast<const std::uint8_t*>(t.fn), 16u) < 5u) {
            out.detail = std::string("Unsafe x64 prologue for ") + t.name + ".";
            return out;
        }
    }

    if (void* empty_arr = bindings_.array_new(bindings_.system_object_class, 0u)) {
        empty_array_gchandle_ = bindings_.gchandle_new(empty_arr, false);
    }

    owner_thread_id_ = CurrentOsThreadId();
    resolved_ = bindings_.CoreBindingsComplete();
    out.ok = resolved_;
    const bool has_snap_filter =
        bindings_.release_event_instance_fn != nullptr &&
        bindings_.event_instance_get_desc_fn != nullptr &&
        bindings_.event_desc_is_snapshot_fn != nullptr &&
        bindings_.event_desc_get_path_fn != nullptr;
    out.detail = resolved_
        ? (std::string("AudioManagerFmodBackend resolved cleanly (10 public AudioManager hooks, snap_filter=") +
           (has_snap_filter ? "1)." : "0)."))
        : "AudioManagerFmodBackend core bindings incomplete.";
    return out;
#else
    (void)symbols;
    out.detail = "AudioManagerFmodBackend live resolution requires Windows x64.";
    return out;
#endif
}

bool AudioManagerFmodBackend::InstallHooks() {
    if (!resolved_ || hooks_installed_ || game_assembly_module_ == nullptr) {
        return false;
    }
    AudioManagerFmodBackend* expected = nullptr;
    if (!g_active_audio_backend.compare_exchange_strong(expected, this, std::memory_order_acq_rel)) {
        return false;
    }

    auto install = [](AudioMethodDetour& d, void* target, void* handler) -> bool {
        return d.Install(target, handler) == AudioDetourStatus::Installed;
    };

    const bool ok =
        install(detour_initialize_, fn_initialize_, reinterpret_cast<void*>(&DetourAudioInitialize)) &&
        install(detour_release_, fn_release_, reinterpret_cast<void*>(&DetourAudioRelease)) &&
        install(detour_try_create_event_, fn_try_create_event_, reinterpret_cast<void*>(&DetourTryCreateEventInstance)) &&
        install(detour_try_create_music_priv_, fn_try_create_music_priv_, reinterpret_cast<void*>(&DetourTryCreateMusicPriv)) &&
        install(detour_request_music_start_, fn_request_music_start_, reinterpret_cast<void*>(&DetourRequestMusicStart)) &&
        install(detour_release_music_, fn_release_music_, reinterpret_cast<void*>(&DetourReleaseMusic)) &&
        install(detour_release_all_musics_, fn_release_all_musics_, reinterpret_cast<void*>(&DetourReleaseAllMusics)) &&
        install(detour_update_music_track_, fn_update_music_track_, reinterpret_cast<void*>(&DetourUpdateMusicTrack)) &&
        install(detour_mute_, fn_mute_, reinterpret_cast<void*>(&DetourAudioMute)) &&
        install(detour_set_volume_, fn_set_volume_, reinterpret_cast<void*>(&DetourAudioSetVolume));

    if (!ok) {
        hooks_installed_ = true;
        UninstallHooks();
        return false;
    }

    if (fn_event_instance_start_ != nullptr) {
        (void)install(
            detour_event_instance_start_,
            fn_event_instance_start_,
            reinterpret_cast<void*>(&DetourEventInstanceStart));
    }
    if (fn_release_event_ != nullptr) {
        (void)install(
            detour_release_event_,
            fn_release_event_,
            reinterpret_cast<void*>(&DetourReleaseEventInstance));
    }
    if (fn_set_global_param_name_ != nullptr) {
        (void)install(
            detour_set_global_param_name_,
            fn_set_global_param_name_,
            reinterpret_cast<void*>(&DetourSetGlobalParamByName));
    }
    if (fn_set_global_param_id_ != nullptr) {
        (void)install(
            detour_set_global_param_id_,
            fn_set_global_param_id_,
            reinterpret_cast<void*>(&DetourSetGlobalParamById));
    }
    if (fn_set_track_param_name_ != nullptr) {
        (void)install(
            detour_set_track_param_name_,
            fn_set_track_param_name_,
            reinterpret_cast<void*>(&DetourSetMusicTrackParamByName));
    }
    if (fn_set_track_param_id_ != nullptr) {
        (void)install(
            detour_set_track_param_id_,
            fn_set_track_param_id_,
            reinterpret_cast<void*>(&DetourSetMusicTrackParamById));
    }

    hooks_installed_ = true;
    return true;
}

void AudioManagerFmodBackend::UninstallHooks() {
    if (!hooks_installed_) {
        return;
    }
    AudioManagerFmodBackend* expected = this;
    g_active_audio_backend.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);

    detour_set_track_param_id_.Uninstall();
    detour_set_track_param_name_.Uninstall();
    detour_set_global_param_id_.Uninstall();
    detour_set_global_param_name_.Uninstall();
    detour_release_event_.Uninstall();
    detour_event_instance_start_.Uninstall();
    detour_set_volume_.Uninstall();
    detour_mute_.Uninstall();
    detour_update_music_track_.Uninstall();
    detour_release_all_musics_.Uninstall();
    detour_release_music_.Uninstall();
    detour_request_music_start_.Uninstall();
    detour_try_create_music_priv_.Uninstall();
    detour_try_create_event_.Uninstall();
    detour_release_.Uninstall();
    detour_initialize_.Uninstall();
    hooks_installed_ = false;
}

}  // namespace single_window::adapters::audio::fmod
