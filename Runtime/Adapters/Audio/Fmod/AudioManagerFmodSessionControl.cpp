#include "Runtime/Adapters/Audio/Fmod/AudioManagerFmodBackend.h"
#include "Runtime/Adapters/Audio/Fmod/AudioManagerFmodInternal.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace single_window::adapters::audio::fmod {

namespace {

using detail::TrampolineAs;

std::uint64_t Fnv1aMix(std::uint64_t h, const void* data, std::size_t bytes) noexcept {
    const auto* p = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0u; i < bytes; ++i) {
        h ^= static_cast<std::uint64_t>(p[i]);
        h *= 1099511628211ULL;
    }
    return h;
}

}  // namespace

AudioManagerBindings::MuteFn AudioManagerFmodBackend::ActiveMuteFn() const noexcept {
    if (detour_mute_.IsInstalled()) {
        return TrampolineAs<AudioManagerBindings::MuteFn>(detour_mute_.Trampoline());
    }
    return bindings_.mute_fn;
}

AudioManagerBindings::SetVolumeFn AudioManagerFmodBackend::ActiveSetVolumeFn() const noexcept {
    if (detour_set_volume_.IsInstalled()) {
        return TrampolineAs<AudioManagerBindings::SetVolumeFn>(detour_set_volume_.Trampoline());
    }
    return bindings_.set_volume_fn;
}

AudioManagerBindings::ReleaseEventInstanceFn AudioManagerFmodBackend::ActiveReleaseEventInstanceFn() const noexcept {
    if (detour_release_event_.IsInstalled()) {
        return TrampolineAs<AudioManagerBindings::ReleaseEventInstanceFn>(detour_release_event_.Trampoline());
    }
    return bindings_.release_event_instance_fn;
}

AudioManagerBindings::SetGlobalParamNameFn AudioManagerFmodBackend::ActiveSetGlobalParamNameFn() const noexcept {
    if (detour_set_global_param_name_.IsInstalled()) {
        return TrampolineAs<AudioManagerBindings::SetGlobalParamNameFn>(detour_set_global_param_name_.Trampoline());
    }
    return bindings_.set_global_param_name_fn;
}

AudioManagerBindings::SetGlobalParamIdFn AudioManagerFmodBackend::ActiveSetGlobalParamIdFn() const noexcept {
    if (detour_set_global_param_id_.IsInstalled()) {
        return TrampolineAs<AudioManagerBindings::SetGlobalParamIdFn>(detour_set_global_param_id_.Trampoline());
    }
    return bindings_.set_global_param_id_fn;
}

AudioManagerBindings::SetMusicTrackParamNameFn AudioManagerFmodBackend::ActiveSetMusicTrackParamNameFn() const noexcept {
    if (detour_set_track_param_name_.IsInstalled()) {
        return TrampolineAs<AudioManagerBindings::SetMusicTrackParamNameFn>(detour_set_track_param_name_.Trampoline());
    }
    return bindings_.set_music_track_param_name_fn;
}

AudioManagerBindings::SetMusicTrackParamIdFn AudioManagerFmodBackend::ActiveSetMusicTrackParamIdFn() const noexcept {
    if (detour_set_track_param_id_.IsInstalled()) {
        return TrampolineAs<AudioManagerBindings::SetMusicTrackParamIdFn>(detour_set_track_param_id_.Trampoline());
    }
    return bindings_.set_music_track_param_id_fn;
}

AudioManagerBindings::RequestMusicStartFn AudioManagerFmodBackend::ActiveRequestStartFn() const noexcept {
    if (detour_request_music_start_.IsInstalled()) {
        return TrampolineAs<AudioManagerBindings::RequestMusicStartFn>(detour_request_music_start_.Trampoline());
    }
    return bindings_.request_music_start_fn;
}

AudioManagerBindings::ReleaseMusicFn AudioManagerFmodBackend::ActiveReleaseMusicFn() const noexcept {
    if (detour_release_music_.IsInstalled()) {
        return TrampolineAs<AudioManagerBindings::ReleaseMusicFn>(detour_release_music_.Trampoline());
    }
    return bindings_.release_music_fn;
}

std::wstring AudioManagerFmodBackend::ReadManagedString(void* il2cpp_str) const {
    if (il2cpp_str == nullptr || bindings_.string_length == nullptr || bindings_.string_chars == nullptr) {
        return {};
    }
    const std::int32_t len = bindings_.string_length(il2cpp_str);
    if (len <= 0 || len > 4096) {
        return {};
    }
    const wchar_t* chars = bindings_.string_chars(il2cpp_str);
    if (chars == nullptr) {
        return {};
    }
    return std::wstring(chars, static_cast<std::size_t>(len));
}

std::uint64_t AudioManagerFmodBackend::HashTrackKey(
    std::int32_t track_index,
    const ManagedAudioEventReference& event_ref) const {
    std::uint64_t h = 14695981039346656037ULL;
    h = Fnv1aMix(h, &track_index, sizeof(track_index));
    const std::wstring guid = ReadManagedString(event_ref.event_guid);
    if (!guid.empty()) {
        h = Fnv1aMix(h, guid.data(), guid.size() * sizeof(wchar_t));
    }
    if (event_ref.parameter_ids != nullptr && bindings_.array_length != nullptr) {
        const std::uint32_t n = bindings_.array_length(event_ref.parameter_ids);
        h = Fnv1aMix(h, &n, sizeof(n));
        if (n > 0u && n <= 64u) {
            const auto* raw = static_cast<const std::uint8_t*>(event_ref.parameter_ids) + bindings_.array_header_bytes;
            h = Fnv1aMix(h, raw, static_cast<std::size_t>(n) * sizeof(std::uint64_t));
        }
    }
    if (event_ref.parameter_values != nullptr && bindings_.array_length != nullptr) {
        const std::uint32_t n = bindings_.array_length(event_ref.parameter_values);
        h = Fnv1aMix(h, &n, sizeof(n));
        if (n > 0u && n <= 64u) {
            const auto* raw = static_cast<const std::uint8_t*>(event_ref.parameter_values) + bindings_.array_header_bytes;
            h = Fnv1aMix(h, raw, static_cast<std::size_t>(n) * sizeof(float));
        }
    }
    return h != 0u ? h : 1u;
}

core::audio::AudioTrackId AudioManagerFmodBackend::RegisterTrackDescriptor(
    std::int32_t track_index,
    const ManagedAudioEventReference& event_ref,
    std::uint16_t creation_flags) {
    const std::uint64_t key = HashTrackKey(track_index, event_ref);
    if (track_catalog_.find(key) == track_catalog_.end()) {
        TrackDescriptor desc{};
        desc.track_index = track_index;
        desc.creation_flags = creation_flags;
        if (event_ref.event_guid != nullptr) {
            desc.event_guid_gchandle = bindings_.gchandle_new(event_ref.event_guid, false);
        }
        if (event_ref.parameter_ids != nullptr) {
            desc.param_ids_gchandle = bindings_.gchandle_new(event_ref.parameter_ids, false);
        }
        if (event_ref.parameter_values != nullptr) {
            desc.param_values_gchandle = bindings_.gchandle_new(event_ref.parameter_values, false);
        }
        track_catalog_.emplace(key, desc);
    }
    return core::audio::AudioTrackId{key};
}

std::int32_t AudioManagerFmodBackend::ResolveTrackIndexFromPointer(void* music_track) const noexcept {
    if (music_track == nullptr) {
        return -1;
    }
    if (bindings_.resolve_music_track_index != nullptr) {
        return bindings_.resolve_music_track_index(music_track);
    }
    if (bindings_.music_tracks_static_field == nullptr ||
        bindings_.music_track_element_class == nullptr ||
        bindings_.field_static_get_value == nullptr ||
        bindings_.array_length == nullptr ||
        bindings_.class_array_element_size == nullptr) {
        return -1;
    }
    void* tracks_arr = nullptr;
    bindings_.field_static_get_value(bindings_.music_tracks_static_field, &tracks_arr);
    if (tracks_arr == nullptr) {
        return -1;
    }
    const std::uint32_t count = bindings_.array_length(tracks_arr);
    const std::int32_t stride = bindings_.class_array_element_size(bindings_.music_track_element_class);
    if (count == 0u || stride <= 0) {
        return -1;
    }
    const auto base = reinterpret_cast<std::uintptr_t>(tracks_arr) + bindings_.array_header_bytes;
    const auto ptr = reinterpret_cast<std::uintptr_t>(music_track);
    const auto stride_u = static_cast<std::uintptr_t>(stride);
    if (ptr < base || ptr >= base + static_cast<std::uintptr_t>(count) * stride_u) {
        return -1;
    }
    if (((ptr - base) % stride_u) != 0u) {
        return -1;
    }
    return static_cast<std::int32_t>((ptr - base) / stride_u);
}

void AudioManagerFmodBackend::PushSlotIntentToArbiter(std::size_t slot_index) {
    if (slot_index >= kMaxSlots) {
        return;
    }
    const auto& slot = slots_[slot_index];
    if (!slot.session_key.IsValid()) {
        return;
    }
    if (auto* arbiter = ResolveArbiter()) {
        core::audio::SessionAudioIntent intent{};
        intent.owner = slot.session_key;
        intent.music = slot.music;
        intent.ambience = slot.ambience;
        intent.background_rule = core::audio::BackgroundAudioRule::MuteAll;
        intent.user_muted = false;
        intent.volume_scale = 1.0f;
        (void)arbiter->SetSessionIntent(intent);
    }
}

void AudioManagerFmodBackend::ApplySlotTrackIntent(
    std::size_t slot_index,
    std::int32_t track_index,
    std::optional<core::audio::AudioTrackId> track_id) {
    if (slot_index >= kMaxSlots) {
        return;
    }
    auto& slot = slots_[slot_index];
    if (track_index == 0) {
        slot.music = track_id;
        if (track_id.has_value()) ++stats_.music_intents_recorded;
    } else {
        slot.ambience = track_id;
        if (track_id.has_value()) ++stats_.ambience_intents_recorded;
    }
    PushSlotIntentToArbiter(slot_index);
}

void AudioManagerFmodBackend::ReplaySlotMixer(std::size_t slot_index) {
    if (!resolved_ || !IsCurrentThreadMain() || slot_index >= kMaxSlots || !IsAvailable()) {
        return;
    }
    const auto& slot = slots_[slot_index];
    bool replayed = false;
    InternalDepthGuard depth_guard(internal_playback_depth_);

    if (auto* mute_fn = ActiveMuteFn(); mute_fn != nullptr && !os_muted_by_arbiter_) {
        if (slot.muted.has_value()) {
            mute_fn(*slot.muted, nullptr);
            replayed = true;
        }
    }
    if (auto* set_vol_fn = ActiveSetVolumeFn(); set_vol_fn != nullptr) {
        for (const auto& [k, entry] : slot.bus_volumes) {
            if (void* guid_str = ResolveHandle(entry.bus_guid_gchandle)) {
                set_vol_fn(guid_str, entry.volume, nullptr);
                replayed = true;
            }
        }
    }
    if (replayed) {
        ++stats_.mixer_focus_replays;
    }
}

void AudioManagerFmodBackend::ReplaySlotParameters(std::size_t slot_index) {
    if (!resolved_ || !IsCurrentThreadMain() || slot_index >= kMaxSlots || !IsAvailable()) {
        return;
    }
    const auto& slot = slots_[slot_index];
    InternalDepthGuard depth_guard(internal_playback_depth_);
    if (auto* fn = ActiveSetGlobalParamNameFn()) {
        for (const auto& [k, entry] : slot.global_params_by_name) {
            if (void* name_str = ResolveHandle(entry.name_gchandle)) {
                (void)fn(name_str, entry.value, nullptr);
                ++stats_.global_params_replayed;
            }
        }
    }
    if (auto* fn = ActiveSetGlobalParamIdFn()) {
        for (const auto& [pid, val] : slot.global_params_by_id) {
            (void)fn(pid, val, nullptr);
            ++stats_.global_params_replayed;
        }
    }
    if (auto* fn = ActiveSetMusicTrackParamNameFn()) {
        for (const auto& [k, entry] : slot.track_params_by_name) {
            if (void* name_str = ResolveHandle(entry.name_gchandle)) {
                (void)fn(entry.track_index, name_str, entry.value, nullptr);
                ++stats_.track_params_replayed;
            }
        }
    }
    if (auto* fn = ActiveSetMusicTrackParamIdFn()) {
        for (const auto& [key, val] : slot.track_params_by_id) {
            (void)fn(key.track_index, key.param_id, val, nullptr);
            ++stats_.track_params_replayed;
        }
    }
}

std::size_t AudioManagerFmodBackend::PruneStoppedContinuousEvents() {
    if (!resolved_ || !IsCurrentThreadMain() ||
        bindings_.event_instance_get_playback_state_fn == nullptr ||
        tracked_continuous_events_.empty()) {
        return 0u;
    }
    constexpr std::int32_t kFmodPlaybackStopped = 2;
    constexpr std::uint8_t kMaxUnstartedStoppedPolls = 4u;
    std::size_t pruned = 0u;
    for (auto it = tracked_continuous_events_.begin(); it != tracked_continuous_events_.end();) {
        std::uint64_t handle = it->first;
        std::int32_t state = 0;
        const std::int32_t rc = bindings_.event_instance_get_playback_state_fn(&handle, &state, nullptr);
        if (rc != 0 || (state == kFmodPlaybackStopped && it->second.started)) {
            it = tracked_continuous_events_.erase(it);
            ++pruned;
            ++stats_.continuous_events_pruned;
            continue;
        }
        if (state != kFmodPlaybackStopped) {
            it->second.started = true;
            it->second.unstarted_stopped_polls = 0u;
        } else if (!it->second.is_snapshot) {
            // Never-started non-snapshot instances that remain STOPPED across several periodic
            // prune sweeps (~20s) were abandoned before start(); drop them to prevent unbounded growth.
            if (++it->second.unstarted_stopped_polls >= kMaxUnstartedStoppedPolls) {
                it = tracked_continuous_events_.erase(it);
                ++pruned;
                ++stats_.continuous_events_pruned;
                continue;
            }
        }
        ++it;
    }
    return pruned;
}

void AudioManagerFmodBackend::SyncTrackedContinuousEventsForFocus(std::size_t focused_slot) {
    if (!resolved_ || !IsCurrentThreadMain()) {
        return;
    }
    if (bindings_.event_instance_set_paused_fn == nullptr &&
        bindings_.event_instance_set_volume_fn == nullptr) {
        return;
    }
    (void)PruneStoppedContinuousEvents();
    for (auto it = tracked_continuous_events_.begin(); it != tracked_continuous_events_.end();) {
        std::uint64_t handle = it->first;
        const bool should_silence = (it->second.slot_index != focused_slot);
        if (!it->second.is_snapshot && bindings_.event_instance_set_volume_fn != nullptr) {
            if (it->second.muted_bg != should_silence) {
                float target_vol = it->second.saved_volume;
                if (should_silence) {
                    if (bindings_.event_instance_get_volume_fn != nullptr) {
                        float v = 1.0f;
                        float fv = 1.0f;
                        if (bindings_.event_instance_get_volume_fn(&handle, &v, &fv, nullptr) == 0 && v > 0.0f) {
                            it->second.saved_volume = v;
                        }
                    }
                    target_vol = 0.0f;
                }
                const std::int32_t rc = bindings_.event_instance_set_volume_fn(&handle, target_vol, nullptr);
                if (rc != 0) {
                    it = tracked_continuous_events_.erase(it);
                    ++stats_.continuous_events_pruned;
                    continue;
                }
                it->second.muted_bg = should_silence;
                if (should_silence) {
                    ++stats_.continuous_events_paused;
                } else {
                    ++stats_.continuous_events_resumed;
                }
            }
        } else if (bindings_.event_instance_set_paused_fn != nullptr) {
            if (it->second.paused != should_silence) {
                const std::int32_t rc = bindings_.event_instance_set_paused_fn(&handle, should_silence, nullptr);
                if (rc != 0) {
                    it = tracked_continuous_events_.erase(it);
                    ++stats_.continuous_events_pruned;
                    continue;
                }
                it->second.paused = should_silence;
                if (should_silence) {
                    ++stats_.continuous_events_paused;
                } else {
                    ++stats_.continuous_events_resumed;
                }
            }
        }
        ++it;
    }
}

void AudioManagerFmodBackend::BindSessionSlot(std::size_t slot_index, core::sessions::SessionKey key) {
    if (slot_index >= kMaxSlots || !key.IsValid()) {
        return;
    }
    slots_[slot_index].session_key = key;
    if (slots_[slot_index].music.has_value() || slots_[slot_index].ambience.has_value()) {
        PushSlotIntentToArbiter(slot_index);
    }
}

void AudioManagerFmodBackend::BindSlotCameraHandle(
    std::size_t slot_index, std::uintptr_t camera_component_gchandle) {
    if (!resolved_ || !IsCurrentThreadMain() || slot_index >= kMaxSlots || camera_component_gchandle == 0u ||
        bindings_.listener_provider_type_obj == nullptr ||
        bindings_.component_get_game_object_fn == nullptr ||
        bindings_.game_object_get_component_fn == nullptr ||
        bindings_.game_object_add_component_fn == nullptr ||
        bindings_.behaviour_set_enabled_fn == nullptr) {
        return;
    }
    if (ResolveHandle(slots_[slot_index].listener_provider_gchandle) != nullptr) {
        return;
    }
    void* camera_comp = ResolveHandle(camera_component_gchandle);
    if (camera_comp == nullptr) {
        return;
    }
    void* cam_go = bindings_.component_get_game_object_fn(camera_comp, nullptr);
    if (cam_go == nullptr) {
        return;
    }
    void* provider = bindings_.game_object_get_component_fn(cam_go, bindings_.listener_provider_type_obj, nullptr);
    if (provider == nullptr) {
        // Secondary session cameras are created without AudioManagerListenerPositionProvider.
        // Attach the public Ankama provider so FMOD 3D spatialized sounds (footsteps, spells,
        // map emitters) track the focused tab's camera instead of the hidden neutral host.
        provider = bindings_.game_object_add_component_fn(cam_go, bindings_.listener_provider_type_obj, nullptr);
    }
    if (provider == nullptr) {
        return;
    }
    FreeHandle(slots_[slot_index].listener_provider_gchandle);
    slots_[slot_index].listener_provider_gchandle = bindings_.gchandle_new(provider, false);
    if (slot_index != focused_slot_) {
        bindings_.behaviour_set_enabled_fn(provider, false, nullptr);
    } else {
        SyncFocusedListenerProvider(slot_index);
    }
}

void AudioManagerFmodBackend::SyncFocusedListenerProvider(std::size_t slot_index) {
    if (!resolved_ || !IsCurrentThreadMain() || slot_index >= kMaxSlots ||
        bindings_.behaviour_set_enabled_fn == nullptr) {
        return;
    }
    for (std::size_t i = 0u; i < kMaxSlots; ++i) {
        if (i == slot_index) continue;
        if (void* other = ResolveHandle(slots_[i].listener_provider_gchandle)) {
            bindings_.behaviour_set_enabled_fn(other, false, nullptr);
        }
    }
    if (void* focused = ResolveHandle(slots_[slot_index].listener_provider_gchandle)) {
        bindings_.behaviour_set_enabled_fn(focused, true, nullptr);
        if (bindings_.update_listener_provider_fn != nullptr && IsAvailable()) {
            bindings_.update_listener_provider_fn(focused, nullptr);
        }
        ++stats_.listener_switches;
    }
}

void AudioManagerFmodBackend::UnbindSessionSlot(std::size_t slot_index) {
    if (slot_index >= kMaxSlots) {
        return;
    }
    for (auto it = synthetic_music_.begin(); it != synthetic_music_.end();) {
        if (it->second.slot_index == slot_index) {
            it = synthetic_music_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = tracked_continuous_events_.begin(); it != tracked_continuous_events_.end();) {
        if (it->second.slot_index == slot_index) {
            if (bindings_.event_instance_stop_fn != nullptr) {
                std::uint64_t handle = it->first;
                (void)bindings_.event_instance_stop_fn(&handle, 1 /* FMOD_STUDIO_STOP_IMMEDIATE */, nullptr);
                ++stats_.continuous_events_stopped_on_close;
            }
            it = tracked_continuous_events_.erase(it);
        } else {
            ++it;
        }
    }
    auto& slot = slots_[slot_index];
    if (void* prov = ResolveHandle(slot.listener_provider_gchandle);
        prov != nullptr && bindings_.behaviour_set_enabled_fn != nullptr) {
        bindings_.behaviour_set_enabled_fn(prov, false, nullptr);
    }
    FreeHandle(slot.listener_provider_gchandle);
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
    slot = {};
}

void AudioManagerFmodBackend::SetFocusedSlot(std::size_t slot_index) {
    if (slot_index >= kMaxSlots) {
        return;
    }
    focused_slot_ = slot_index;
    ReplaySlotMixer(slot_index);
    ReplaySlotParameters(slot_index);
    SyncTrackedContinuousEventsForFocus(slot_index);
    SyncFocusedListenerProvider(slot_index);
}

bool AudioManagerFmodBackend::IsAvailable() const noexcept {
    if (!resolved_ || !IsCurrentThreadMain() || bindings_.get_status == nullptr) {
        return false;
    }
    return bindings_.get_status(nullptr) == kAudioManagerStatusInitialized;
}

core::audio::AudioStartResult AudioManagerFmodBackend::StartInstance(
    core::audio::AudioTrackId track,
    core::audio::AudioCategory category,
    core::audio::AudioOwnership ownership,
    core::sessions::SessionKey /*logical_owner*/) {
    core::audio::AudioStartResult out{};
    if (!IsAvailable() || !track.IsValid()) {
        return out;
    }
    if (ownership != core::audio::AudioOwnership::HostOwned) {
        // SessionOwned fire-and-forget SFX are evaluated via EvaluateClientOneShot at TryCreateEventInstance.
        return out;
    }
    const auto it = track_catalog_.find(track.value);
    if (it == track_catalog_.end() || bindings_.try_create_music_public_fn == nullptr) {
        return out;
    }

    const TrackDescriptor& desc = it->second;
    ManagedAudioEventReference ref{};
    ref.event_guid = ResolveHandle(desc.event_guid_gchandle);
    ref.parameter_ids = ResolveHandle(desc.param_ids_gchandle);
    ref.parameter_values = ResolveHandle(desc.param_values_gchandle);
    if (ref.event_guid == nullptr) {
        return out;
    }

    std::uint64_t fmod_music = 0u;
    const auto start_fn = ActiveRequestStartFn();
    const auto release_fn = ActiveReleaseMusicFn();
    if (!start_fn || !release_fn) return out;
    bool started = false;
    {
        InternalDepthGuard depth_guard(internal_playback_depth_);
        // Clear StartAutomatically so we explicitly start the instance via RequestMusicInstanceStart,
        // and set IgnoreTransitionParameter so ReleaseMusicInstance -> StopMusic invokes
        // FMOD EventInstance.stop(ALLOWFADEOUT) instead of leaving outgoing tracks playing across tabs.
        const std::uint16_t flags = static_cast<std::uint16_t>(
            (desc.creation_flags & static_cast<std::uint16_t>(~bindings_.start_automatically_flag)) |
            bindings_.ignore_transition_parameter_flag);
        if (bindings_.try_create_music_public_fn(desc.track_index, &ref, flags, &fmod_music, nullptr) &&
            fmod_music != 0u) {
            started = start_fn(fmod_music, nullptr);
            if (!started) (void)release_fn(fmod_music, nullptr);
        }
    }
    if (!started) {
        return out;
    }

    const core::audio::AudioInstanceId host_id{next_host_instance_id_++};
    active_host_instances_.emplace(host_id.value, ActiveHostInstance{track, category, fmod_music, true});
    ++stats_.host_tracks_started;
    out.ok = true;
    out.instance_id = host_id;
    return out;
}

core::sessions::ReleaseOutcome AudioManagerFmodBackend::StopAndReleaseInstance(
    core::audio::AudioInstanceId instance_id,
    core::audio::AudioOwnership /*ownership*/) {
    const auto it = active_host_instances_.find(instance_id.value);
    if (it == active_host_instances_.end()) {
        return core::sessions::ReleaseOutcome::Completed;
    }
    const std::uint64_t fmod_music = it->second.fmod_music_instance;
    const auto release_fn = ActiveReleaseMusicFn();
    if (!fmod_music || !IsAvailable() || !release_fn) return core::sessions::ReleaseOutcome::Failed;
    InternalDepthGuard depth_guard(internal_playback_depth_);
    if (!release_fn(fmod_music, nullptr)) return core::sessions::ReleaseOutcome::Failed;
    active_host_instances_.erase(instance_id.value);
    ++stats_.host_tracks_stopped;
    return core::sessions::ReleaseOutcome::Completed;
}

bool AudioManagerFmodBackend::SetInstanceAudible(core::audio::AudioInstanceId instance_id, bool audible) {
    auto it = active_host_instances_.find(instance_id.value);
    if (it == active_host_instances_.end()) {
        return false;
    }
    if (!IsAvailable()) return false;
    bool any_audible = audible;
    for (const auto& [id, inst] : active_host_instances_) {
        if (id != instance_id.value && inst.audible) {
            any_audible = true;
            break;
        }
    }
    const bool want_os_mute = !any_audible;
    if (want_os_mute != os_muted_by_arbiter_) {
        const auto mute_fn = ActiveMuteFn();
        if (!mute_fn) return false;
        const bool slot_muted = focused_slot_ < kMaxSlots && slots_[focused_slot_].muted.value_or(false);
        InternalDepthGuard depth_guard(internal_playback_depth_);
        if (!mute_fn(want_os_mute || slot_muted, nullptr)) return false;
        os_muted_by_arbiter_ = want_os_mute;
    }
    it->second.audible = audible;
    return true;
}

bool AudioManagerFmodBackend::SetInstanceVolume(core::audio::AudioInstanceId instance_id, float volume) {
    // The music ID is opaque. Fractional user gains belong to the separate bus mixer.
    return SupportsVolumeScale(volume) && SetInstanceAudible(instance_id, volume > 0.0f);
}

bool AudioManagerFmodBackend::RequestBorrowedTransition(
    core::audio::AudioInstanceId /*instance_id*/, bool /*audible*/) {
    // Borrowed tracks have no mapping to a controllable music ID in this adapter.
    return false;
}

}  // namespace single_window::adapters::audio::fmod
