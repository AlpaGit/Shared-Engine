#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "Runtime/Adapters/Audio/Fmod/AudioMethodDetour.h"
#include "Runtime/Core/Audio/AudioIntent.h"
#include "Runtime/Core/Audio/AudioPolicy.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionLifetime.h"

namespace single_window::adapters::audio::fmod {

struct AudioManagerTargets {
    struct TypeName {
        std::string symbol_namespace;
        std::string name;
    };
    TypeName event_reference{};
    TypeName music_flags{};
    std::string music_flags_automatic_field{};
    TypeName listener{};
    TypeName manager{};
    std::string manager_tracks_field{};
    std::string manager_mute_state_field{};
    std::string manager_get_status_method{};
    std::string manager_initialize_method{};
    std::string manager_release_method{};
    std::string manager_mute_method{};
    std::string manager_set_volume_method{};
    std::string manager_request_music_instance_start_method{};
    std::string manager_release_music_instance_method{};
    std::string manager_release_all_musics_method{};
    std::string manager_update_music_track_method{};
    std::string manager_try_create_music_instance_method{};
    std::string manager_pause_method{};
    std::string manager_try_get_mute_method{};
    std::string manager_try_get_volume_method{};
    std::string manager_get_output_device_count_method{};
    std::string manager_get_selected_output_device_index_method{};
    std::string manager_release_event_instance_method{};
    std::string manager_update_listener_position_provider_method{};
    std::string manager_get_current_listener_position_provider_method{};
    std::string manager_get_listener_position_method{};
    std::string manager_try_create_event_instance_method{};
    std::string manager_create_music_internal_method{};
};

// Exact 24-byte x64 layout of Ankama.AudioManagement.AudioEventReference.
struct ManagedAudioEventReference {
    void* event_guid = nullptr;
    void* parameter_ids = nullptr;
    void* parameter_values = nullptr;
};
static_assert(sizeof(ManagedAudioEventReference) == 24u);

// Provider-agnostic host callbacks supplied by Bootstrap/Experiments so Adapters/Audio/Fmod
// stays completely decoupled from Adapters/Sessions/Dofus.
struct AudioContextCallbacks {
    std::size_t (*resolve_active_slot)(void* user_data) = nullptr;
    bool (*is_neutral_host)(void* user_data) = nullptr;
    core::audio::AudioArbiter* (*get_arbiter)(void* user_data) = nullptr;
    void* user_data = nullptr;
};

struct AudioFmodResolveResult {
    bool ok = false;
    std::string detail{};
};

struct AudioFmodStats {
    std::uint64_t secondary_inits_shared = 0u;
    std::uint64_t releases_blocked = 0u;
    std::uint64_t music_intents_recorded = 0u;
    std::uint64_t ambience_intents_recorded = 0u;
    std::uint64_t host_tracks_started = 0u;
    std::uint64_t host_tracks_stopped = 0u;
    std::uint64_t neutral_music_dropped = 0u;
    std::uint64_t one_shots_allowed = 0u;
    std::uint64_t one_shots_suppressed = 0u;
    std::uint64_t one_shots_failed = 0u;
    std::uint64_t continuous_events_tracked = 0u;
    std::uint64_t continuous_events_paused = 0u;
    std::uint64_t continuous_events_resumed = 0u;
    std::uint64_t continuous_events_pruned = 0u;
    std::uint64_t continuous_events_stopped_on_close = 0u;
    std::uint64_t multi_window_snapshots_suppressed = 0u;
    std::uint64_t global_params_suppressed = 0u;
    std::uint64_t global_params_replayed = 0u;
    std::uint64_t track_params_suppressed = 0u;
    std::uint64_t track_params_replayed = 0u;
    std::uint64_t listener_switches = 0u;
    std::uint64_t music_track_updates = 0u;
    std::uint64_t volume_calls_applied = 0u;
    std::uint64_t volume_calls_suppressed = 0u;
    std::uint64_t volume_calls_suppressed_neutral = 0u;
    std::uint64_t volume_calls_suppressed_bg = 0u;
    std::uint64_t mute_calls_suppressed = 0u;
    std::uint64_t mute_calls_failed = 0u;
    std::uint64_t mixer_focus_replays = 0u;
};

// Injectable IL2CPP + Ankama.AudioManagement.AudioManager binding table
// (populated dynamically at runtime from public non-obfuscated metadata, or by offline test doubles).
struct AudioManagerBindings {
    using InitializeFn = void* (*)(void* settings, void* platform_settings, const void* method_info);
    using ReleaseFn = void (*)(const void* method_info);
    using GetStatusFn = std::int32_t (*)(const void* method_info);
    using MuteFn = bool (*)(bool mute, const void* method_info);
    using PauseFn = void (*)(bool pause, const void* method_info);
    using SetVolumeFn = bool (*)(void* bus_guid, float volume, const void* method_info);
    using TryGetMuteFn = bool (*)(bool* out_muted, const void* method_info);
    using TryGetVolumeFinalFn = bool (*)(
        void* bus_guid, float* out_volume, float* out_final_volume, const void* method_info);
    using GetIntFn = std::int32_t (*)(const void* method_info);
    using ArrayGetEnumeratorFn = void* (*)(void* array_obj, const void* method_info);
    using TryCreateEventInstanceFn = bool (*)(
        void* event_guid,
        std::uint64_t* out_event_instance,
        const void* method_info);
    using ReleaseEventInstanceFn = void (*)(std::uint64_t event_instance, const void* method_info);
    using EventInstanceGetDescFn = std::int32_t (*)(
        std::uint64_t* event_instance, std::uint64_t* out_desc, const void* method_info);
    using EventInstanceGetSystemFn = std::int32_t (*)(
        std::uint64_t* event_instance, std::uint64_t* out_system, const void* method_info);
    using EventInstanceStartFn = std::int32_t (*)(
        std::uint64_t* event_instance, const void* method_info);
    using EventInstanceSetPausedFn = std::int32_t (*)(
        std::uint64_t* event_instance, bool paused, const void* method_info);
    using EventInstanceStopFn = std::int32_t (*)(
        std::uint64_t* event_instance, std::int32_t stop_mode, const void* method_info);
    using EventInstanceGetPlaybackStateFn = std::int32_t (*)(
        std::uint64_t* event_instance, std::int32_t* out_state, const void* method_info);
    using SetGlobalParamNameFn = bool (*)(void* name_str, float value, const void* method_info);
    using SetGlobalParamIdFn = bool (*)(std::uint64_t param_id, float value, const void* method_info);
    using SetMusicTrackParamNameFn = bool (*)(
        std::int32_t track_index, void* name_str, float value, const void* method_info);
    using SetMusicTrackParamIdFn = bool (*)(
        std::int32_t track_index, std::uint64_t param_id, float value, const void* method_info);
    using EventInstanceGet3DAttributesFn = std::int32_t (*)(
        std::uint64_t* event_instance, float* out_attrs12, const void* method_info);
    using EventInstanceGetParamByName3Fn = std::int32_t (*)(
        std::uint64_t* event_instance,
        void* name_str,
        float* out_value,
        float* out_final_value,
        const void* method_info);
    using EventInstanceGetVolume2Fn = std::int32_t (*)(
        std::uint64_t* event_instance, float* out_vol, float* out_final_vol, const void* method_info);
    using EventInstanceSetVolumeFn = std::int32_t (*)(
        std::uint64_t* event_instance, float volume, const void* method_info);
    using StudioSystemGetBusFn = std::int32_t (*)(
        std::uint64_t* studio_system, void* path_str, std::uint64_t* out_bus, const void* method_info);
    using StudioSystemGetParamByName3Fn = std::int32_t (*)(
        std::uint64_t* studio_system,
        void* name_str,
        float* out_value,
        float* out_final_value,
        const void* method_info);
    using BusGetVolume2Fn = std::int32_t (*)(
        std::uint64_t* bus, float* out_vol, float* out_final_vol, const void* method_info);
    using StudioSystemLoadBankFileFn = std::int32_t (*)(
        std::uint64_t* studio_system,
        void* filename_str,
        std::uint32_t flags,
        std::uint64_t* out_bank,
        const void* method_info);
    using GetManagedStringFn = void* (*)(const void* method_info);
    using EventDescIsSnapshotFn = std::int32_t (*)(
        std::uint64_t* event_desc, bool* out_is_snapshot, const void* method_info);
    using EventDescIsOneshotFn = std::int32_t (*)(
        std::uint64_t* event_desc, bool* out_is_oneshot, const void* method_info);
    using EventDescGetPathFn = std::int32_t (*)(
        std::uint64_t* event_desc, void** out_path_str, const void* method_info);
    using ComponentGetGameObjectFn = void* (*)(void* component, const void* method_info);
    using GameObjectComponentByTypeFn = void* (*)(void* go, void* sys_type, const void* method_info);
    using BehaviourSetEnabledFn = void (*)(void* behaviour, bool enabled, const void* method_info);
    using UpdateListenerProviderFn = void (*)(void* provider, const void* method_info);
    using GetCurrentListenerProviderFn = void* (*)(const void* method_info);
    using GetListenerPosition3Fn = void (*)(
        float* out_pos3, float* out_fwd3, float* out_up3, const void* method_info);
    using TryCreateMusicPublicFn = bool (*)(
        std::int32_t track_index,
        const ManagedAudioEventReference* event_ref,
        std::uint16_t creation_flags,
        std::uint64_t* out_music_instance,
        const void* method_info);
    using TryCreateMusicPrivFn = bool (*)(
        std::int32_t track_index,
        void* music_track,
        const ManagedAudioEventReference* event_ref,
        std::uint16_t creation_flags,
        std::uint64_t* out_music_instance,
        const void* method_info);
    using RequestMusicStartFn = bool (*)(std::uint64_t music_instance, const void* method_info);
    using ReleaseMusicFn = bool (*)(std::uint64_t music_instance, const void* method_info);
    using ReleaseAllMusicsFn = void (*)(void* music_track, const void* method_info);
    using UpdateMusicTrackFn = void (*)(void* music_track, const void* method_info);

    std::int32_t (*string_length)(void* str) = nullptr;
    const wchar_t* (*string_chars)(void* str) = nullptr;
    void* (*string_new_utf16)(const std::uint16_t* text, std::int32_t len) = nullptr;
    std::uint32_t (*array_length)(void* array_obj) = nullptr;
    void* (*array_new)(void* element_class, std::uintptr_t length) = nullptr;
    std::int32_t (*class_array_element_size)(const void* element_class) = nullptr;
    void (*field_static_get_value)(void* field, void* out_val) = nullptr;
    std::uintptr_t (*gchandle_new)(void* obj, bool pinned) = nullptr;
    void* (*gchandle_get_target)(std::uintptr_t handle) = nullptr;
    void (*gchandle_free)(std::uintptr_t handle) = nullptr;
    const void* (*class_get_type)(void* klass) = nullptr;
    void* (*type_get_object)(const void* il2cpp_type) = nullptr;
    std::size_t array_header_bytes = 4u * sizeof(void*);

    void* system_object_class = nullptr;
    void* listener_provider_type_obj = nullptr;
    void* music_tracks_static_field = nullptr;
    void* mute_state_static_field = nullptr;
    void* music_track_element_class = nullptr;
    std::uint16_t start_automatically_flag = 0u;
    std::uint16_t ignore_transition_parameter_flag = 0u;

    GetStatusFn get_status = nullptr;
    ArrayGetEnumeratorFn array_get_enumerator = nullptr;
    MuteFn mute_fn = nullptr;
    PauseFn pause_fn = nullptr;
    SetVolumeFn set_volume_fn = nullptr;
    TryGetMuteFn try_get_mute_fn = nullptr;
    TryGetVolumeFinalFn try_get_volume_final_fn = nullptr;
    GetIntFn get_output_device_count_fn = nullptr;
    GetIntFn get_selected_output_device_index_fn = nullptr;
    ReleaseEventInstanceFn release_event_instance_fn = nullptr;
    EventInstanceSetPausedFn event_instance_set_paused_fn = nullptr;
    EventInstanceStopFn event_instance_stop_fn = nullptr;
    EventInstanceGetPlaybackStateFn event_instance_get_playback_state_fn = nullptr;
    SetGlobalParamNameFn set_global_param_name_fn = nullptr;
    SetGlobalParamIdFn set_global_param_id_fn = nullptr;
    SetMusicTrackParamNameFn set_music_track_param_name_fn = nullptr;
    SetMusicTrackParamIdFn set_music_track_param_id_fn = nullptr;
    EventInstanceGetDescFn event_instance_get_desc_fn = nullptr;
    EventInstanceGetSystemFn event_instance_get_system_fn = nullptr;
    EventInstanceGet3DAttributesFn event_instance_get_3d_attrs_fn = nullptr;
    EventInstanceGetParamByName3Fn event_instance_get_param_by_name_fn = nullptr;
    EventInstanceGetVolume2Fn event_instance_get_volume_fn = nullptr;
    EventInstanceSetVolumeFn event_instance_set_volume_fn = nullptr;
    StudioSystemGetBusFn studio_system_get_bus_fn = nullptr;
    StudioSystemGetParamByName3Fn studio_system_get_param_by_name_fn = nullptr;
    BusGetVolume2Fn bus_get_volume_fn = nullptr;
    StudioSystemLoadBankFileFn studio_system_load_bank_file_fn = nullptr;
    GetManagedStringFn app_get_streaming_assets_path_fn = nullptr;
    EventDescIsSnapshotFn event_desc_is_snapshot_fn = nullptr;
    EventDescIsOneshotFn event_desc_is_oneshot_fn = nullptr;
    EventDescGetPathFn event_desc_get_path_fn = nullptr;
    ComponentGetGameObjectFn component_get_game_object_fn = nullptr;
    GameObjectComponentByTypeFn game_object_get_component_fn = nullptr;
    GameObjectComponentByTypeFn game_object_add_component_fn = nullptr;
    BehaviourSetEnabledFn behaviour_set_enabled_fn = nullptr;
    UpdateListenerProviderFn update_listener_provider_fn = nullptr;
    GetCurrentListenerProviderFn get_current_listener_provider_fn = nullptr;
    GetListenerPosition3Fn get_listener_position_fn = nullptr;
    TryCreateMusicPublicFn try_create_music_public_fn = nullptr;
    RequestMusicStartFn request_music_start_fn = nullptr;
    ReleaseMusicFn release_music_fn = nullptr;

    // Optional offline test override when music_tracks_static_field is not backed by an IL2CPP array.
    std::int32_t (*resolve_music_track_index)(void* music_track) = nullptr;

    bool CoreBindingsComplete() const noexcept;
};

// Multi-session audio backend implementing Core::Audio::IAudioBackend on top of Ankama's
// public non-obfuscated Ankama.AudioManagement.AudioManager (zero obfuscated client symbols,
// zero direct FMOD C headers, zero cross-adapter dependencies).
class AudioManagerFmodBackend final : public core::audio::IAudioBackend {
public:
    static constexpr std::size_t kMaxSlots = 1u + 8u;
    static constexpr std::int32_t kAudioManagerStatusInitialized = 2;

    explicit AudioManagerFmodBackend(void* game_assembly_module) noexcept;
    explicit AudioManagerFmodBackend(AudioManagerBindings bindings) noexcept;
    ~AudioManagerFmodBackend() override;

    AudioManagerFmodBackend(const AudioManagerFmodBackend&) = delete;
    AudioManagerFmodBackend& operator=(const AudioManagerFmodBackend&) = delete;

    void SetContextCallbacks(AudioContextCallbacks callbacks) noexcept { callbacks_ = callbacks; }
    void SetMuteScope(core::audio::AudioMuteScope scope) noexcept { mute_scope_ = scope; }
    core::audio::AudioMuteScope MuteScope() const noexcept { return mute_scope_; }

    AudioFmodResolveResult ResolveSymbols(const AudioManagerTargets& symbols);
    bool InstallHooks();
    void UninstallHooks();

    bool IsResolved() const noexcept { return resolved_; }
    bool AreHooksInstalled() const noexcept { return hooks_installed_; }

    // Session slot lifecycle notifications from the host.
    void BindSessionSlot(std::size_t slot_index, core::sessions::SessionKey key);
    void BindSlotCameraHandle(std::size_t slot_index, std::uintptr_t camera_component_gchandle);
    void UnbindSessionSlot(std::size_t slot_index);
    void SetFocusedSlot(std::size_t slot_index);
    std::size_t PruneStoppedContinuousEvents();
    std::size_t TrackedContinuousEventCount() const noexcept { return tracked_continuous_events_.size(); }

    AudioFmodStats InspectStats() const noexcept { return stats_; }
    std::string FormatLiveDiagnostics() const;

    // core::audio::IAudioBackend implementation.
    bool IsAvailable() const noexcept override;
    core::audio::AudioStartResult StartInstance(
        core::audio::AudioTrackId track,
        core::audio::AudioCategory category,
        core::audio::AudioOwnership ownership,
        core::sessions::SessionKey logical_owner) override;
    core::sessions::ReleaseOutcome StopAndReleaseInstance(
        core::audio::AudioInstanceId instance_id,
        core::audio::AudioOwnership ownership) override;
    bool SetInstanceAudible(core::audio::AudioInstanceId instance_id, bool audible) override;
    bool SupportsVolumeScale(float scale) const noexcept override { return scale == 0.0f || scale == 1.0f; }
    bool SetInstanceVolume(core::audio::AudioInstanceId instance_id, float volume) override;
    bool RequestBorrowedTransition(core::audio::AudioInstanceId instance_id, bool audible) override;

    // Deterministic detour handlers (never noexcept: IL2CPP throws native C++ exceptions on C# throws).
    void* HandleInitialize(
        void* settings,
        void* platform_settings,
        AudioManagerBindings::InitializeFn fallback,
        const void* method_info);
    void HandleRelease(
        AudioManagerBindings::ReleaseFn fallback,
        const void* method_info);
    bool HandleTryCreateEventInstance(
        void* event_guid,
        std::uint64_t* out_event_instance,
        AudioManagerBindings::TryCreateEventInstanceFn fallback,
        const void* method_info);
    bool HandleTryCreateMusicInstance(
        std::int32_t track_index,
        void* music_track,
        const ManagedAudioEventReference* event_ref,
        std::uint16_t creation_flags,
        std::uint64_t* out_music_instance,
        AudioManagerBindings::TryCreateMusicPrivFn fallback,
        const void* method_info);
    bool HandleRequestMusicInstanceStart(
        std::uint64_t music_instance,
        AudioManagerBindings::RequestMusicStartFn fallback,
        const void* method_info);
    bool HandleReleaseMusicInstance(
        std::uint64_t music_instance,
        AudioManagerBindings::ReleaseMusicFn fallback,
        const void* method_info);
    void HandleReleaseAllMusics(
        void* music_track,
        AudioManagerBindings::ReleaseAllMusicsFn fallback,
        const void* method_info);
    void HandleUpdateMusicTrack(
        void* music_track,
        AudioManagerBindings::UpdateMusicTrackFn fallback,
        const void* method_info);
    bool HandleMute(
        bool mute,
        AudioManagerBindings::MuteFn fallback,
        const void* method_info);
    bool HandleSetVolume(
        void* bus_guid,
        float volume,
        AudioManagerBindings::SetVolumeFn fallback,
        const void* method_info);
    void HandleReleaseEventInstance(
        std::uint64_t event_instance,
        AudioManagerBindings::ReleaseEventInstanceFn fallback,
        const void* method_info);
    bool HandleSetGlobalParamByName(
        void* name_str,
        float value,
        AudioManagerBindings::SetGlobalParamNameFn fallback,
        const void* method_info);
    bool HandleSetGlobalParamById(
        std::uint64_t param_id,
        float value,
        AudioManagerBindings::SetGlobalParamIdFn fallback,
        const void* method_info);
    bool HandleSetMusicTrackParamByName(
        std::int32_t track_index,
        void* name_str,
        float value,
        AudioManagerBindings::SetMusicTrackParamNameFn fallback,
        const void* method_info);
    bool HandleSetMusicTrackParamById(
        std::int32_t track_index,
        std::uint64_t param_id,
        float value,
        AudioManagerBindings::SetMusicTrackParamIdFn fallback,
        const void* method_info);
    std::int32_t HandleEventInstanceStart(
        std::uint64_t* event_instance,
        AudioManagerBindings::EventInstanceStartFn fallback,
        const void* method_info);

    // Internal native detour bridges invoked by x64 trampolines.
    void* HandleNativeInitialize(void* settings, void* platform_settings, const void* method_info);
    void HandleNativeRelease(const void* method_info);
    bool HandleNativeTryCreateEventInstance(
        void* event_guid, std::uint64_t* out_event_instance, const void* method_info);
    void HandleNativeReleaseEventInstance(std::uint64_t event_instance, const void* method_info);
    bool HandleNativeTryCreateMusicInstance(
        std::int32_t track_index,
        void* music_track,
        const ManagedAudioEventReference* event_ref,
        std::uint16_t creation_flags,
        std::uint64_t* out_music_instance,
        const void* method_info);
    bool HandleNativeRequestMusicInstanceStart(std::uint64_t music_instance, const void* method_info);
    bool HandleNativeReleaseMusicInstance(std::uint64_t music_instance, const void* method_info);
    void HandleNativeReleaseAllMusics(void* music_track, const void* method_info);
    void HandleNativeUpdateMusicTrack(void* music_track, const void* method_info);
    bool HandleNativeMute(bool mute, const void* method_info);
    bool HandleNativeSetVolume(void* bus_guid, float volume, const void* method_info);
    bool HandleNativeSetGlobalParamByName(void* name_str, float value, const void* method_info);
    bool HandleNativeSetGlobalParamById(std::uint64_t param_id, float value, const void* method_info);
    bool HandleNativeSetMusicTrackParamByName(
        std::int32_t track_index, void* name_str, float value, const void* method_info);
    bool HandleNativeSetMusicTrackParamById(
        std::int32_t track_index, std::uint64_t param_id, float value, const void* method_info);
    std::int32_t HandleNativeEventInstanceStart(std::uint64_t* event_instance, const void* method_info);

private:
    struct TrackDescriptor {
        std::int32_t track_index = 0;
        std::uint16_t creation_flags = 0u;
        std::uintptr_t event_guid_gchandle = 0u;
        std::uintptr_t param_ids_gchandle = 0u;
        std::uintptr_t param_values_gchandle = 0u;
    };

    struct SyntheticMusicRecord {
        std::size_t slot_index = 0u;
        std::int32_t track_index = 0;
        core::audio::AudioTrackId track_id{};
    };

    struct ActiveHostInstance {
        core::audio::AudioTrackId track_id{};
        core::audio::AudioCategory category = core::audio::AudioCategory::Music;
        std::uint64_t fmod_music_instance = 0u;
        bool audible = true;
    };

    struct BusVolumeEntry {
        std::uintptr_t bus_guid_gchandle = 0u;
        float volume = 1.0f;
    };

    struct NamedParamEntry {
        std::uintptr_t name_gchandle = 0u;
        float value = 0.0f;
    };

    struct TrackNamedParamEntry {
        std::int32_t track_index = 0;
        std::uintptr_t name_gchandle = 0u;
        float value = 0.0f;
    };

    struct TrackIdParamKey {
        std::int32_t track_index = 0;
        std::uint64_t param_id = 0u;
        bool operator==(const TrackIdParamKey& other) const noexcept {
            return track_index == other.track_index && param_id == other.param_id;
        }
    };

    struct TrackIdParamKeyHash {
        std::size_t operator()(const TrackIdParamKey& k) const noexcept {
            return std::hash<std::uint64_t>{}(k.param_id) ^ (static_cast<std::size_t>(k.track_index) * 2654435761u);
        }
    };

    struct TrackedContinuousEvent {
        std::size_t slot_index = 0u;
        bool is_snapshot = false;
        bool paused = false;
        bool muted_bg = false;
        float saved_volume = 1.0f;
        bool started = false;
        std::uint8_t unstarted_stopped_polls = 0u;
    };

    struct SlotAudioState {
        core::sessions::SessionKey session_key{};
        std::optional<core::audio::AudioTrackId> music{};
        std::optional<core::audio::AudioTrackId> ambience{};
        std::optional<bool> muted{};
        std::uintptr_t listener_provider_gchandle = 0u;
        std::unordered_map<std::wstring, BusVolumeEntry> bus_volumes{};
        std::unordered_map<std::wstring, NamedParamEntry> global_params_by_name{};
        std::unordered_map<std::uint64_t, float> global_params_by_id{};
        std::unordered_map<std::wstring, TrackNamedParamEntry> track_params_by_name{};
        std::unordered_map<TrackIdParamKey, float, TrackIdParamKeyHash> track_params_by_id{};
    };

    struct InternalDepthGuard {
        std::size_t& depth;
        explicit InternalDepthGuard(std::size_t& d) noexcept : depth(d) { ++depth; }
        ~InternalDepthGuard() noexcept { --depth; }
    };

    static std::uint32_t CurrentOsThreadId() noexcept;
    bool IsCurrentThreadMain() const noexcept;
    std::size_t ResolveActiveSlot() const noexcept;
    bool IsNeutralHostMode() const noexcept;
    bool AnySessionBound() const noexcept;
    template <class Store>
    bool ShouldForwardParameter(std::uint64_t& suppressed, Store store);
    core::audio::AudioArbiter* ResolveArbiter() const noexcept;

    void* ResolveHandle(std::uintptr_t handle) const noexcept;
    void FreeHandle(std::uintptr_t& handle) noexcept;
    std::wstring ReadManagedString(void* il2cpp_str) const;
    std::uint64_t HashTrackKey(
        std::int32_t track_index,
        const ManagedAudioEventReference& event_ref) const;
    core::audio::AudioTrackId RegisterTrackDescriptor(
        std::int32_t track_index,
        const ManagedAudioEventReference& event_ref,
        std::uint16_t creation_flags);
    std::int32_t ResolveTrackIndexFromPointer(void* music_track) const noexcept;
    void ApplySlotTrackIntent(
        std::size_t slot_index,
        std::int32_t track_index,
        std::optional<core::audio::AudioTrackId> track_id);
    void PushSlotIntentToArbiter(std::size_t slot_index);
    void ReplaySlotMixer(std::size_t slot_index);
    void ReplaySlotParameters(std::size_t slot_index);
    void SyncTrackedContinuousEventsForFocus(std::size_t focused_slot);
    void SyncFocusedListenerProvider(std::size_t slot_index);
    void ReleaseAllHandles() noexcept;
    void EnsureStringsBankLoaded(std::uint64_t event_instance);
    void RecordEventTrace(std::size_t slot_index, void* event_guid, std::uint64_t event_instance, const char* status);
    struct EventClassification {
        bool is_snapshot = false;
        bool is_legacy_mute_snapshot = false;
        bool is_oneshot = true;
        bool oneshot_known = false;
    };
    EventClassification ClassifyEventInstance(std::size_t slot_index, void* event_guid, std::uint64_t event_instance);

    AudioManagerBindings::MuteFn ActiveMuteFn() const noexcept;
    AudioManagerBindings::SetVolumeFn ActiveSetVolumeFn() const noexcept;
    AudioManagerBindings::ReleaseEventInstanceFn ActiveReleaseEventInstanceFn() const noexcept;
    AudioManagerBindings::SetGlobalParamNameFn ActiveSetGlobalParamNameFn() const noexcept;
    AudioManagerBindings::SetGlobalParamIdFn ActiveSetGlobalParamIdFn() const noexcept;
    AudioManagerBindings::SetMusicTrackParamNameFn ActiveSetMusicTrackParamNameFn() const noexcept;
    AudioManagerBindings::SetMusicTrackParamIdFn ActiveSetMusicTrackParamIdFn() const noexcept;
    AudioManagerBindings::RequestMusicStartFn ActiveRequestStartFn() const noexcept;
    AudioManagerBindings::ReleaseMusicFn ActiveReleaseMusicFn() const noexcept;

    void* game_assembly_module_ = nullptr;
    AudioManagerBindings bindings_{};
    AudioContextCallbacks callbacks_{};
    bool resolved_ = false;
    bool hooks_installed_ = false;
    std::uint32_t owner_thread_id_ = 0u;
    std::size_t internal_playback_depth_ = 0u;
    std::size_t focused_slot_ = 0u;
    core::audio::AudioMuteScope mute_scope_ = core::audio::AudioMuteScope::GlobalHost;
    bool os_muted_by_arbiter_ = false;
    bool strings_bank_load_attempted_ = false;
    bool strings_bank_loaded_ = false;
    std::int32_t strings_bank_load_rc_ = -1;
    std::uint64_t cached_studio_system_ = 0u;

    std::uintptr_t empty_array_gchandle_ = 0u;
    std::uint32_t next_synthetic_music_seq_ = 1u;
    std::uint64_t next_host_instance_id_ = 1u;

    std::array<SlotAudioState, kMaxSlots> slots_{};
    std::unordered_map<std::uint64_t, TrackDescriptor> track_catalog_{};
    std::unordered_map<std::uint64_t, SyntheticMusicRecord> synthetic_music_{};
    std::unordered_map<std::uint64_t, ActiveHostInstance> active_host_instances_{};
    std::unordered_map<std::uint64_t, TrackedContinuousEvent> tracked_continuous_events_{};
    std::size_t continuous_prune_threshold_ = 64u;
    AudioFmodStats stats_{};
    std::vector<std::string> volume_trace_{};
    std::vector<std::string> snapshot_trace_{};
    std::vector<std::string> event_trace_{};
    std::vector<std::string> start_trace_{};

    // Resolved native entry pointers for detours.
    void* fn_initialize_ = nullptr;
    void* fn_release_ = nullptr;
    void* fn_try_create_event_ = nullptr;
    void* fn_release_event_ = nullptr;
    void* fn_try_create_music_priv_ = nullptr;
    void* fn_request_music_start_ = nullptr;
    void* fn_release_music_ = nullptr;
    void* fn_release_all_musics_ = nullptr;
    void* fn_update_music_track_ = nullptr;
    void* fn_mute_ = nullptr;
    void* fn_set_volume_ = nullptr;
    void* fn_set_global_param_name_ = nullptr;
    void* fn_set_global_param_id_ = nullptr;
    void* fn_set_track_param_name_ = nullptr;
    void* fn_set_track_param_id_ = nullptr;
    void* fn_event_instance_start_ = nullptr;

    AudioMethodDetour detour_initialize_{};
    AudioMethodDetour detour_release_{};
    AudioMethodDetour detour_try_create_event_{};
    AudioMethodDetour detour_release_event_{};
    AudioMethodDetour detour_try_create_music_priv_{};
    AudioMethodDetour detour_request_music_start_{};
    AudioMethodDetour detour_release_music_{};
    AudioMethodDetour detour_release_all_musics_{};
    AudioMethodDetour detour_update_music_track_{};
    AudioMethodDetour detour_mute_{};
    AudioMethodDetour detour_set_volume_{};
    AudioMethodDetour detour_set_global_param_name_{};
    AudioMethodDetour detour_set_global_param_id_{};
    AudioMethodDetour detour_set_track_param_name_{};
    AudioMethodDetour detour_set_track_param_id_{};
    AudioMethodDetour detour_event_instance_start_{};
};

}  // namespace single_window::adapters::audio::fmod
