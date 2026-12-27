#include "Runtime/Adapters/Audio/Fmod/AudioManagerFmodBackend.h"
#include "Runtime/Adapters/Audio/Fmod/AudioManagerFmodInternal.h"

#include <cstdio>
#include <cstring>

namespace single_window::adapters::audio::fmod {

using detail::IsLegacyMultiWindowMuteSnapshot;
using detail::IsSyntheticMusicInstance;
using detail::kSyntheticMusicBit;
using detail::PackMusicInstance;
using detail::TrampolineAs;

void* AudioManagerFmodBackend::HandleInitialize(
    void* settings,
    void* platform_settings,
    AudioManagerBindings::InitializeFn fallback,
    const void* method_info) {
    // AudioManager is a process-wide FMOD singleton. A second Initialize() throws
    // InvalidOperationException and aborts the secondary AudioService coroutine.
    // Returning an empty enumerator completes the coroutine cleanly without reinitializing FMOD.
    if (resolved_ && IsCurrentThreadMain() && bindings_.get_status != nullptr &&
        bindings_.get_status(nullptr) != 0) {
        void* empty_arr = ResolveHandle(empty_array_gchandle_);
        if (empty_arr != nullptr && bindings_.array_get_enumerator != nullptr) {
            if (void* enumerator = bindings_.array_get_enumerator(empty_arr, nullptr)) {
                ++stats_.secondary_inits_shared;
                return enumerator;
            }
        }
    }
    return fallback != nullptr ? fallback(settings, platform_settings, method_info) : nullptr;
}

void AudioManagerFmodBackend::HandleRelease(
    AudioManagerBindings::ReleaseFn fallback,
    const void* method_info) {
    if (resolved_ && IsCurrentThreadMain() && internal_playback_depth_ == 0u) {
        const std::size_t slot = ResolveActiveSlot();
        if (slot > 0u) {
            // Never allow a closing/relogging secondary session to tear down shared FMOD.
            ++stats_.releases_blocked;
            return;
        }
    }
    if (fallback != nullptr) {
        fallback(method_info);
    }
    strings_bank_load_attempted_ = false;
    strings_bank_loaded_ = false;
    strings_bank_load_rc_ = -1;
    cached_studio_system_ = 0u;
}

void AudioManagerFmodBackend::EnsureStringsBankLoaded(std::uint64_t event_instance) {
    if (strings_bank_load_attempted_ || event_instance == 0u ||
        bindings_.event_instance_get_system_fn == nullptr ||
        bindings_.studio_system_load_bank_file_fn == nullptr ||
        bindings_.app_get_streaming_assets_path_fn == nullptr ||
        bindings_.string_new_utf16 == nullptr) {
        return;
    }
    strings_bank_load_attempted_ = true;

    std::uint64_t inst_copy = event_instance;
    std::uint64_t studio_sys = 0u;
    if (bindings_.event_instance_get_system_fn(&inst_copy, &studio_sys, nullptr) != 0 || studio_sys == 0u) {
        return;
    }
    cached_studio_system_ = studio_sys;
    void* streaming_root_obj = bindings_.app_get_streaming_assets_path_fn(nullptr);
    std::wstring bank_path = ReadManagedString(streaming_root_obj);
    if (bank_path.empty()) {
        return;
    }
    bank_path += L"/Content/Audio/Banks/Desktop/Master.strings.bank";
    void* bank_path_str = bindings_.string_new_utf16(
        reinterpret_cast<const std::uint16_t*>(bank_path.c_str()),
        static_cast<std::int32_t>(bank_path.size()));
    if (bank_path_str == nullptr) {
        return;
    }
    std::uint64_t bank_handle = 0u;
    // LOAD_BANK_FLAGS.NORMAL == 0. Loading Master.strings.bank once lets FMOD's own
    // EventDescription.getPath() resolve snapshot paths without hardcoding client GUIDs.
    strings_bank_load_rc_ =
        bindings_.studio_system_load_bank_file_fn(&studio_sys, bank_path_str, 0u, &bank_handle, nullptr);
    strings_bank_loaded_ = (strings_bank_load_rc_ == 0 && bank_handle != 0u);
}

AudioManagerFmodBackend::EventClassification AudioManagerFmodBackend::ClassifyEventInstance(
    std::size_t slot_index, void* event_guid, std::uint64_t event_instance) {
    EventClassification cls{};
    if (event_instance == 0u || bindings_.event_instance_get_desc_fn == nullptr) {
        return cls;
    }
    std::uint64_t inst_copy = event_instance;
    std::uint64_t desc = 0u;
    if (bindings_.event_instance_get_desc_fn(&inst_copy, &desc, nullptr) != 0 || desc == 0u) {
        return cls;
    }
    if (bindings_.event_desc_is_oneshot_fn != nullptr) {
        bool is_oneshot = true;
        if (bindings_.event_desc_is_oneshot_fn(&desc, &is_oneshot, nullptr) == 0) {
            cls.is_oneshot = is_oneshot;
            cls.oneshot_known = true;
        }
    }
    bool is_snapshot = false;
    if (bindings_.event_desc_is_snapshot_fn != nullptr &&
        bindings_.event_desc_is_snapshot_fn(&desc, &is_snapshot, nullptr) == 0 && is_snapshot) {
        cls.is_snapshot = true;
        cls.is_oneshot = false;
        cls.oneshot_known = true;
        if (bindings_.event_desc_get_path_fn != nullptr) {
            void* path_str = nullptr;
            std::wstring path{};
            if (bindings_.event_desc_get_path_fn(&desc, &path_str, nullptr) == 0 && path_str != nullptr) {
                path = ReadManagedString(path_str);
            }
            if (path.empty() && !strings_bank_load_attempted_) {
                EnsureStringsBankLoaded(event_instance);
                path_str = nullptr;
                if (bindings_.event_desc_get_path_fn(&desc, &path_str, nullptr) == 0 && path_str != nullptr) {
                    path = ReadManagedString(path_str);
                }
            }
            // Single-window AudioArbiter owns cross-session and OS-focus audio arbitration.
            // Dofus's legacy multi-window IsNotMaster/HasNotFocus snapshots mute bus:/MUSIQUE
            // and bus:/AMBIANCE to finalVolume=0 across the shared FMOD instance.
            cls.is_legacy_mute_snapshot = IsLegacyMultiWindowMuteSnapshot(path);
            if (snapshot_trace_.size() < 24u) {
                std::wstring label = !path.empty() ? path : (L"guid:" + ReadManagedString(event_guid));
                std::string ascii_label;
                ascii_label.reserve(label.size());
                for (wchar_t ch : label) {
                    ascii_label.push_back(ch < 128 ? static_cast<char>(ch) : '?');
                }
                snapshot_trace_.push_back(
                    "s" + std::to_string(slot_index) + ":" + ascii_label +
                    (cls.is_legacy_mute_snapshot ? "(blocked)" : "(ok)"));
            }
        }
    }
    return cls;
}

void AudioManagerFmodBackend::RecordEventTrace(
    std::size_t slot_index, void* event_guid, std::uint64_t event_instance, const char* status) {
    if (event_trace_.size() >= 48u) {
        return;
    }
    std::wstring label{};
    if (event_instance != 0u &&
        bindings_.event_instance_get_desc_fn != nullptr &&
        bindings_.event_desc_get_path_fn != nullptr) {
        std::uint64_t inst_copy = event_instance;
        std::uint64_t desc = 0u;
        if (bindings_.event_instance_get_desc_fn(&inst_copy, &desc, nullptr) == 0 && desc != 0u) {
            bool is_snap = false;
            if (bindings_.event_desc_is_snapshot_fn != nullptr &&
                bindings_.event_desc_is_snapshot_fn(&desc, &is_snap, nullptr) == 0 && is_snap) {
                return;  // Snapshots are already recorded in snapshot_trace_.
            }
            void* path_str = nullptr;
            if (bindings_.event_desc_get_path_fn(&desc, &path_str, nullptr) == 0 && path_str != nullptr) {
                label = ReadManagedString(path_str);
            }
        }
    }
    if (label.empty()) {
        std::wstring g = ReadManagedString(event_guid);
        label = L"g:" + (g.size() > 8u ? g.substr(0u, 8u) : g);
    }
    if (event_trace_.size() >= 16u && label.rfind(L"event:/Ui/", 0u) == 0u) {
        return;  // Reserve remaining trace slots for non-UI gameplay SFX (footsteps, spells, VFX).
    }
    std::string ascii_label;
    ascii_label.reserve(label.size());
    for (wchar_t ch : label) {
        ascii_label.push_back(ch < 128 ? static_cast<char>(ch) : '?');
    }
    event_trace_.push_back("s" + std::to_string(slot_index) + ":" + ascii_label + "(" + status + ")");
}

bool AudioManagerFmodBackend::HandleTryCreateEventInstance(
    void* event_guid,
    std::uint64_t* out_event_instance,
    AudioManagerBindings::TryCreateEventInstanceFn fallback,
    const void* method_info) {
    std::size_t slot = 0u;
    bool background_slot = false;
    const bool filter_client_call = resolved_ && IsCurrentThreadMain() && internal_playback_depth_ == 0u;
    const bool can_classify_continuous =
        ActiveReleaseEventInstanceFn() != nullptr &&
        bindings_.event_instance_get_desc_fn != nullptr &&
        bindings_.event_instance_set_paused_fn != nullptr &&
        (bindings_.event_desc_is_oneshot_fn != nullptr || bindings_.event_desc_is_snapshot_fn != nullptr);

    if (filter_client_call) {
        slot = ResolveActiveSlot();
        if (IsNeutralHostMode() && slot == 0u) {
            if (out_event_instance != nullptr) *out_event_instance = 0u;
            ++stats_.one_shots_suppressed;
            RecordEventTrace(slot, event_guid, 0u, "sup_neu");
            return false;
        }
        if (slot < kMaxSlots && slots_[slot].session_key.IsValid()) {
            if (auto* arbiter = ResolveArbiter()) {
                // Fast-path reject background calls when we cannot distinguish continuous/snapshot events.
                if (!can_classify_continuous) {
                    const auto st = arbiter->EvaluateClientOneShot(
                        slots_[slot].session_key, core::audio::AudioCategory::OneShotSfx);
                    if (st == core::audio::AudioActionStatus::SuppressedBackground) {
                        if (out_event_instance != nullptr) *out_event_instance = 0u;
                        ++stats_.one_shots_suppressed;
                        RecordEventTrace(slot, event_guid, 0u, "sup_bg");
                        return false;
                    }
                } else {
                    background_slot = (AnySessionBound() && slot != focused_slot_);
                }
            }
        } else if (AnySessionBound() && slot != focused_slot_) {
            if (!can_classify_continuous) {
                if (out_event_instance != nullptr) *out_event_instance = 0u;
                ++stats_.one_shots_suppressed;
                RecordEventTrace(slot, event_guid, 0u, "sup_bg");
                return false;
            }
            background_slot = true;
        }
    }
    const bool ok = fallback != nullptr ? fallback(event_guid, out_event_instance, method_info) : false;
    if (!ok) {
        if (out_event_instance != nullptr) *out_event_instance = 0u;
        if (filter_client_call) {
            ++stats_.one_shots_failed;
            RecordEventTrace(slot, event_guid, 0u, "fail");
        }
        return false;
    }
    if (filter_client_call && out_event_instance != nullptr && *out_event_instance != 0u) {
        const auto cls = ClassifyEventInstance(slot, event_guid, *out_event_instance);
        if (cls.is_legacy_mute_snapshot) {
            if (auto* rel_fn = ActiveReleaseEventInstanceFn()) {
                InternalDepthGuard depth_guard(internal_playback_depth_);
                rel_fn(*out_event_instance, nullptr);
            }
            *out_event_instance = 0u;
            ++stats_.multi_window_snapshots_suppressed;
            ++stats_.one_shots_suppressed;
            return false;
        }
        const bool is_continuous_or_snapshot = cls.is_snapshot || (cls.oneshot_known && !cls.is_oneshot);
        if (is_continuous_or_snapshot) {
            // Non-snapshot continuous events use setVolume(0) in background instead of setPaused(true)
            // so finite gameplay/VFX events still advance to STOPPED and release their native FMOD
            // instances rather than leaking forever while paused. Snapshots have no audio volume and
            // continue using setPaused(true/false) to suspend mixer overrides cleanly.
            const bool use_volume_mute =
                !cls.is_snapshot && bindings_.event_instance_set_volume_fn != nullptr;
            bool pause_now = false;
            bool mute_now = false;
            float saved_vol = 1.0f;
            if (background_slot) {
                std::uint64_t h = *out_event_instance;
                if (use_volume_mute) {
                    if (bindings_.event_instance_get_volume_fn != nullptr) {
                        float v = 1.0f;
                        float fv = 1.0f;
                        if (bindings_.event_instance_get_volume_fn(&h, &v, &fv, nullptr) == 0 && v > 0.0f) {
                            saved_vol = v;
                        }
                    }
                    (void)bindings_.event_instance_set_volume_fn(&h, 0.0f, nullptr);
                    mute_now = true;
                    ++stats_.continuous_events_paused;
                } else if (bindings_.event_instance_set_paused_fn != nullptr) {
                    (void)bindings_.event_instance_set_paused_fn(&h, true, nullptr);
                    pause_now = true;
                    ++stats_.continuous_events_paused;
                }
            }
            tracked_continuous_events_[*out_event_instance] = TrackedContinuousEvent{
                slot, cls.is_snapshot, pause_now, mute_now, saved_vol, false, 0u};
            ++stats_.continuous_events_tracked;
            if (tracked_continuous_events_.size() >= continuous_prune_threshold_) {
                (void)PruneStoppedContinuousEvents();
                const std::size_t live = tracked_continuous_events_.size();
                continuous_prune_threshold_ = live >= 32u ? (live * 2u) : 64u;
            }
            RecordEventTrace(slot, event_guid, *out_event_instance,
                             (pause_now || mute_now) ? "cont_bg" : "cont_fg");
            return true;
        }
        // One-shot SFX: consult AudioArbiter and suppress if backgrounded, muted, or OS unfocused.
        bool suppress_oneshot = background_slot;
        if (slot < kMaxSlots && slots_[slot].session_key.IsValid()) {
            if (auto* arbiter = ResolveArbiter()) {
                const auto st = arbiter->EvaluateClientOneShot(
                    slots_[slot].session_key, core::audio::AudioCategory::OneShotSfx);
                suppress_oneshot = (st == core::audio::AudioActionStatus::SuppressedBackground);
            }
        }
        if (suppress_oneshot) {
            if (auto* rel_fn = ActiveReleaseEventInstanceFn()) {
                InternalDepthGuard depth_guard(internal_playback_depth_);
                rel_fn(*out_event_instance, nullptr);
            }
            *out_event_instance = 0u;
            ++stats_.one_shots_suppressed;
            RecordEventTrace(slot, event_guid, 0u, "sup_bg");
            return false;
        }
        ++stats_.one_shots_allowed;
        RecordEventTrace(slot, event_guid, *out_event_instance, "ok");
    } else if (filter_client_call) {
        ++stats_.one_shots_allowed;
    }
    return true;
}

void AudioManagerFmodBackend::HandleReleaseEventInstance(
    std::uint64_t event_instance,
    AudioManagerBindings::ReleaseEventInstanceFn fallback,
    const void* method_info) {
    if (resolved_ && IsCurrentThreadMain() && event_instance != 0u) {
        tracked_continuous_events_.erase(event_instance);
    }
    if (fallback != nullptr) {
        fallback(event_instance, method_info);
    }
}

template <class Store>
bool AudioManagerFmodBackend::ShouldForwardParameter(std::uint64_t& suppressed, Store store) {
    if (!resolved_ || !IsCurrentThreadMain() || internal_playback_depth_ != 0u) return true;
    const auto slot = ResolveActiveSlot();
    const auto dispatch = core::audio::EvaluateParameterDispatch(
        slot == 0u && IsNeutralHostMode(), AnySessionBound(), slot == focused_slot_);
    if (dispatch != core::audio::AudioParameterDispatch::Ignore) store(slots_[slot]);
    if (dispatch == core::audio::AudioParameterDispatch::StoreAndForward) return true;
    ++suppressed;
    return false;
}

bool AudioManagerFmodBackend::HandleSetGlobalParamByName(
    void* name_str,
    float value,
    AudioManagerBindings::SetGlobalParamNameFn fallback,
    const void* method_info) {
    const bool forward = ShouldForwardParameter(stats_.global_params_suppressed, [&](SlotAudioState& source) {
        const std::wstring key = name_str != nullptr ? ReadManagedString(name_str) : std::wstring{};
        if (key.empty()) return;
        auto& entry = source.global_params_by_name[key];
        if (ResolveHandle(entry.name_gchandle) != name_str) {
            FreeHandle(entry.name_gchandle);
            entry.name_gchandle = bindings_.gchandle_new(name_str, false);
        }
        entry.value = value;
    });
    return !forward || (fallback && fallback(name_str, value, method_info));
}

bool AudioManagerFmodBackend::HandleSetGlobalParamById(
    std::uint64_t param_id,
    float value,
    AudioManagerBindings::SetGlobalParamIdFn fallback,
    const void* method_info) {
    const bool forward = ShouldForwardParameter(stats_.global_params_suppressed, [&](SlotAudioState& source) {
        source.global_params_by_id[param_id] = value;
    });
    return !forward || (fallback && fallback(param_id, value, method_info));
}

bool AudioManagerFmodBackend::HandleSetMusicTrackParamByName(
    std::int32_t track_index,
    void* name_str,
    float value,
    AudioManagerBindings::SetMusicTrackParamNameFn fallback,
    const void* method_info) {
    const bool forward = ShouldForwardParameter(stats_.track_params_suppressed, [&](SlotAudioState& source) {
        const std::wstring name = name_str != nullptr ? ReadManagedString(name_str) : std::wstring{};
        if (name.empty()) return;
        const std::wstring key = std::to_wstring(track_index) + L":" + name;
        auto& entry = source.track_params_by_name[key];
        entry.track_index = track_index;
        if (ResolveHandle(entry.name_gchandle) != name_str) {
            FreeHandle(entry.name_gchandle);
            entry.name_gchandle = bindings_.gchandle_new(name_str, false);
        }
        entry.value = value;
    });
    return !forward || (fallback && fallback(track_index, name_str, value, method_info));
}

bool AudioManagerFmodBackend::HandleSetMusicTrackParamById(
    std::int32_t track_index,
    std::uint64_t param_id,
    float value,
    AudioManagerBindings::SetMusicTrackParamIdFn fallback,
    const void* method_info) {
    const bool forward = ShouldForwardParameter(stats_.track_params_suppressed, [&](SlotAudioState& source) {
        source.track_params_by_id[{track_index, param_id}] = value;
    });
    return !forward || (fallback && fallback(track_index, param_id, value, method_info));
}

bool AudioManagerFmodBackend::HandleTryCreateMusicInstance(
    std::int32_t track_index,
    void* music_track,
    const ManagedAudioEventReference* event_ref,
    std::uint16_t creation_flags,
    std::uint64_t* out_music_instance,
    AudioManagerBindings::TryCreateMusicPrivFn fallback,
    const void* method_info) {
    if (!resolved_ || !IsCurrentThreadMain() || internal_playback_depth_ > 0u) {
        if (fallback != nullptr) {
            return fallback(track_index, music_track, event_ref, creation_flags, out_music_instance, method_info);
        }
        if (out_music_instance != nullptr) *out_music_instance = 0u;
        return false;
    }

    const std::size_t slot = ResolveActiveSlot();
    if (IsNeutralHostMode() && slot == 0u) {
        if (out_music_instance != nullptr) *out_music_instance = 0u;
        ++stats_.neutral_music_dropped;
        return false;
    }
    if (event_ref == nullptr || event_ref->event_guid == nullptr || ReadManagedString(event_ref->event_guid).empty()) {
        if (out_music_instance != nullptr) *out_music_instance = 0u;
        return false;
    }

    const core::audio::AudioTrackId track_id =
        RegisterTrackDescriptor(track_index, *event_ref, creation_flags);
    const std::uint32_t seq = next_synthetic_music_seq_++;
    const std::uint64_t synthetic = PackMusicInstance(track_index, kSyntheticMusicBit | (seq & 0x3FFFFFFFu));
    synthetic_music_.emplace(synthetic, SyntheticMusicRecord{slot, track_index, track_id});
    if (out_music_instance != nullptr) {
        *out_music_instance = synthetic;
    }

    if ((creation_flags & bindings_.start_automatically_flag) != 0u) {
        ApplySlotTrackIntent(slot, track_index, track_id);
    }
    return true;
}

bool AudioManagerFmodBackend::HandleRequestMusicInstanceStart(
    std::uint64_t music_instance,
    AudioManagerBindings::RequestMusicStartFn fallback,
    const void* method_info) {
    if (resolved_ && IsCurrentThreadMain() && internal_playback_depth_ == 0u &&
        IsSyntheticMusicInstance(music_instance)) {
        const auto it = synthetic_music_.find(music_instance);
        if (it == synthetic_music_.end()) {
            return false;
        }
        ApplySlotTrackIntent(it->second.slot_index, it->second.track_index, it->second.track_id);
        return true;
    }
    return fallback != nullptr ? fallback(music_instance, method_info) : false;
}

bool AudioManagerFmodBackend::HandleReleaseMusicInstance(
    std::uint64_t music_instance,
    AudioManagerBindings::ReleaseMusicFn fallback,
    const void* method_info) {
    if (resolved_ && IsCurrentThreadMain() && internal_playback_depth_ == 0u) {
        if (IsSyntheticMusicInstance(music_instance)) {
            const auto it = synthetic_music_.find(music_instance);
            if (it == synthetic_music_.end()) {
                return true;
            }
            const SyntheticMusicRecord rec = it->second;
            synthetic_music_.erase(it);
            if (rec.slot_index < kMaxSlots) {
                auto& slot = slots_[rec.slot_index];
                auto& channel = (rec.track_index == 0) ? slot.music : slot.ambience;
                if (channel.has_value() && *channel == rec.track_id) {
                    channel.reset();
                    PushSlotIntentToArbiter(rec.slot_index);
                }
            }
            return true;
        }
        // Protect active host-owned real FMOD instances from direct client release.
        for (const auto& [id, active] : active_host_instances_) {
            if (active.fmod_music_instance == music_instance) {
                return true;
            }
        }
    }
    return fallback != nullptr ? fallback(music_instance, method_info) : false;
}

void AudioManagerFmodBackend::HandleReleaseAllMusics(
    void* music_track,
    AudioManagerBindings::ReleaseAllMusicsFn fallback,
    const void* method_info) {
    if (resolved_ && IsCurrentThreadMain() && internal_playback_depth_ == 0u) {
        const std::size_t slot = ResolveActiveSlot();
        if (slot > 0u || (IsNeutralHostMode() && AnySessionBound())) {
            if (slot > 0u && slot < kMaxSlots) {
                const std::int32_t track_index = ResolveTrackIndexFromPointer(music_track);
                for (auto it = synthetic_music_.begin(); it != synthetic_music_.end();) {
                    if (it->second.slot_index == slot &&
                        (track_index < 0 || it->second.track_index == track_index)) {
                        it = synthetic_music_.erase(it);
                    } else {
                        ++it;
                    }
                }
                if (track_index < 0) {
                    slots_[slot].music.reset();
                    slots_[slot].ambience.reset();
                } else if (track_index == 0) {
                    slots_[slot].music.reset();
                } else {
                    slots_[slot].ambience.reset();
                }
                PushSlotIntentToArbiter(slot);
            }
            return;
        }
    }
    if (fallback != nullptr) {
        fallback(music_track, method_info);
    }
}

void AudioManagerFmodBackend::HandleUpdateMusicTrack(
    void* music_track,
    AudioManagerBindings::UpdateMusicTrackFn fallback,
    const void* method_info) {
    // AudioManager.PostLateUpdate invokes UpdateMusicTrack outside any session context (slot 0).
    // Mark internal playback depth so StartMusic -> TryCreateEventInstance for host-owned music
    // and ambience tracks is never blocked as neutral-host SFX.
    InternalDepthGuard depth_guard(internal_playback_depth_);
    ++stats_.music_track_updates;
    if (fallback != nullptr) {
        fallback(music_track, method_info);
    }
}

bool AudioManagerFmodBackend::HandleMute(
    bool mute,
    AudioManagerBindings::MuteFn fallback,
    const void* method_info) {
    if (resolved_ && IsCurrentThreadMain() && internal_playback_depth_ == 0u) {
        const std::size_t slot = ResolveActiveSlot();
        const auto decision = core::audio::EvaluateMuteDispatch(
            IsNeutralHostMode(),
            slot == 0u,
            AnySessionBound(),
            slot == focused_slot_,
            mute_scope_);
        if (decision.suppress_as_neutral) {
            ++stats_.mute_calls_suppressed;
            return true;
        }
        if (decision.store_on_source && slot < kMaxSlots) {
            slots_[slot].muted = mute;
        }
        if (decision.suppress_as_background) {
            ++stats_.mute_calls_suppressed;
            return true;
        }
        if (decision.propagate_to_siblings) {
            for (std::size_t i = 0u; i < kMaxSlots; ++i) {
                if (i != slot && slots_[i].muted.has_value()) {
                    slots_[i].muted = mute;
                }
            }
        }
        if (!decision.forward_to_backend) {
            return true;
        }
    }
    const bool ok = fallback != nullptr ? fallback(mute, method_info) : false;
    if (!ok) {
        ++stats_.mute_calls_failed;
    }
    return ok;
}

bool AudioManagerFmodBackend::HandleSetVolume(
    void* bus_guid,
    float volume,
    AudioManagerBindings::SetVolumeFn fallback,
    const void* method_info) {
    auto record_trace = [&](std::size_t slot, const std::wstring& key, const char* tag, bool ok) {
        if (volume_trace_.size() >= 32u) return;
        std::string short_guid;
        for (std::size_t i = 0u; i < key.size() && i < 8u; ++i) {
            short_guid.push_back(key[i] < 128 ? static_cast<char>(key[i]) : '?');
        }
        char buf[96]{};
        std::snprintf(buf, sizeof(buf), "s%zu/f%zu:%s=%.2f(%s:%d)",
                      slot, focused_slot_, short_guid.c_str(), static_cast<double>(volume), tag, ok ? 1 : 0);
        volume_trace_.emplace_back(buf);
    };

    if (resolved_ && IsCurrentThreadMain() && internal_playback_depth_ == 0u) {
        const std::size_t slot = ResolveActiveSlot();
        const std::wstring key = bus_guid != nullptr ? ReadManagedString(bus_guid) : std::wstring{};
        if (IsNeutralHostMode() && slot == 0u && AnySessionBound()) {
            ++stats_.volume_calls_suppressed;
            ++stats_.volume_calls_suppressed_neutral;
            record_trace(slot, key, "neu", true);
            return true;
        }
        if (slot < kMaxSlots && !key.empty()) {
            auto& entry = slots_[slot].bus_volumes[key];
            if (ResolveHandle(entry.bus_guid_gchandle) != bus_guid) {
                FreeHandle(entry.bus_guid_gchandle);
                entry.bus_guid_gchandle = bindings_.gchandle_new(bus_guid, false);
            }
            entry.volume = volume;
        }
        if (AnySessionBound() && slot != focused_slot_) {
            ++stats_.volume_calls_suppressed;
            ++stats_.volume_calls_suppressed_bg;
            record_trace(slot, key, "bg", true);
            return true;
        }
        if (AnySessionBound() && slot == focused_slot_ && !key.empty()) {
            // Audio bus volumes are global client options: propagate an active-tab edit over
            // stale boot-time volumes cached on sibling tabs so switching tabs does not re-mute.
            for (std::size_t i = 0u; i < kMaxSlots; ++i) {
                if (i == slot) continue;
                auto it = slots_[i].bus_volumes.find(key);
                if (it != slots_[i].bus_volumes.end()) {
                    it->second.volume = volume;
                }
            }
        }
        ++stats_.volume_calls_applied;
        const bool ok = fallback != nullptr ? fallback(bus_guid, volume, method_info) : false;
        record_trace(slot, key, "app", ok);
        return ok;
    }
    return fallback != nullptr ? fallback(bus_guid, volume, method_info) : false;
}

std::string AudioManagerFmodBackend::FormatLiveDiagnostics() const {
    std::string out;
    if (!resolved_ || !IsCurrentThreadMain()) {
        return "status=unresolved";
    }
    const std::int32_t st = bindings_.get_status ? bindings_.get_status(nullptr) : -1;
    out += "status=" + std::to_string(st);
    out += " focused_slot=" + std::to_string(focused_slot_);
    out += " os_muted_by_arbiter=" + std::string(os_muted_by_arbiter_ ? "1" : "0");
    out += " str_bank=" + std::string(strings_bank_loaded_ ? "1" : "0") + ":" + std::to_string(strings_bank_load_rc_);

    if (bindings_.mute_state_static_field != nullptr && bindings_.field_static_get_value != nullptr) {
        std::int32_t mute_bits = -1;
        bindings_.field_static_get_value(bindings_.mute_state_static_field, &mute_bits);
        out += " mute_bits=" + std::to_string(mute_bits);
    }
    if (bindings_.try_get_mute_fn != nullptr) {
        bool muted = false;
        const bool ok = bindings_.try_get_mute_fn(&muted, nullptr);
        out += " try_mute=" + std::string(ok ? (muted ? "1" : "0") : "err");
    }
    if (bindings_.get_output_device_count_fn != nullptr) {
        out += " out_devs=" + std::to_string(bindings_.get_output_device_count_fn(nullptr));
    }
    if (bindings_.get_selected_output_device_index_fn != nullptr) {
        out += " sel_dev=" + std::to_string(bindings_.get_selected_output_device_index_fn(nullptr));
    }
    if (bindings_.get_current_listener_provider_fn != nullptr) {
        out += " has_listener=" + std::string(bindings_.get_current_listener_provider_fn(nullptr) != nullptr ? "1" : "0");
    }
    if (bindings_.get_listener_position_fn != nullptr) {
        float pos[3]{}, fwd[3]{}, up[3]{};
        bindings_.get_listener_position_fn(pos, fwd, up, nullptr);
        char lbuf[64]{};
        std::snprintf(lbuf, sizeof(lbuf), " listener=(%.1f,%.1f,%.1f)",
                      static_cast<double>(pos[0]), static_cast<double>(pos[1]), static_cast<double>(pos[2]));
        out += lbuf;
    }
    if (cached_studio_system_ != 0u && bindings_.string_new_utf16 != nullptr) {
        std::uint64_t sys_copy = cached_studio_system_;
        if (bindings_.studio_system_get_param_by_name_fn != nullptr) {
            constexpr wchar_t kZoom[] = L"zoomlevel";
            if (void* zstr = bindings_.string_new_utf16(
                    reinterpret_cast<const std::uint16_t*>(kZoom), static_cast<std::int32_t>(sizeof(kZoom) / sizeof(wchar_t) - 1u))) {
                float zv = -1.0f, zfv = -1.0f;
                const std::int32_t rc = bindings_.studio_system_get_param_by_name_fn(&sys_copy, zstr, &zv, &zfv, nullptr);
                char zbuf[64]{};
                std::snprintf(zbuf, sizeof(zbuf), " zoom=%.1f/%.1f(rc%d)", static_cast<double>(zv), static_cast<double>(zfv), rc);
                out += zbuf;
            }
        }
        if (bindings_.studio_system_get_bus_fn != nullptr && bindings_.bus_get_volume_fn != nullptr) {
            constexpr wchar_t kStepsBus[] = L"bus:/EFFETS/AVATAR/AVATAR ANIM/AVATAR STEPS";
            if (void* bstr = bindings_.string_new_utf16(
                    reinterpret_cast<const std::uint16_t*>(kStepsBus), static_cast<std::int32_t>(sizeof(kStepsBus) / sizeof(wchar_t) - 1u))) {
                std::uint64_t bus_h = 0u;
                const std::int32_t brc = bindings_.studio_system_get_bus_fn(&sys_copy, bstr, &bus_h, nullptr);
                float bv = -1.0f, bfv = -1.0f;
                std::int32_t vrc = -1;
                if (brc == 0 && bus_h != 0u) {
                    vrc = bindings_.bus_get_volume_fn(&bus_h, &bv, &bfv, nullptr);
                }
                char bbuf[80]{};
                std::snprintf(bbuf, sizeof(bbuf), " steps_bus=%.2f/%.2f(rc%d:%d)",
                              static_cast<double>(bv), static_cast<double>(bfv), brc, vrc);
                out += bbuf;
            }
        }
    }

    if (bindings_.try_get_volume_final_fn != nullptr && focused_slot_ < kMaxSlots) {
        out += " buses=[";
        bool first = true;
        for (const auto& [k, entry] : slots_[focused_slot_].bus_volumes) {
            void* guid_str = ResolveHandle(entry.bus_guid_gchandle);
            if (!guid_str) continue;
            float vol = -1.0f;
            float fvol = -1.0f;
            const bool ok = bindings_.try_get_volume_final_fn(guid_str, &vol, &fvol, nullptr);
            if (!first) out += ",";
            first = false;
            std::string sg;
            for (std::size_t i = 0u; i < k.size() && i < 8u; ++i) {
                sg.push_back(k[i] < 128 ? static_cast<char>(k[i]) : '?');
            }
            char buf[96]{};
            std::snprintf(buf, sizeof(buf), "%s:%.2f/%.2f(c%.2f,ok%d)",
                          sg.c_str(), static_cast<double>(vol), static_cast<double>(fvol),
                          static_cast<double>(entry.volume), ok ? 1 : 0);
            out += buf;
        }
        out += "]";
    }

    out += " snaps=[";
    for (std::size_t i = 0u; i < snapshot_trace_.size(); ++i) {
        if (i > 0u) out += ",";
        out += snapshot_trace_[i];
    }
    out += "] events=[";
    for (std::size_t i = 0u; i < event_trace_.size(); ++i) {
        if (i > 0u) out += ",";
        out += event_trace_[i];
    }
    out += "] starts=[";
    for (std::size_t i = 0u; i < start_trace_.size(); ++i) {
        if (i > 0u) out += ",";
        out += start_trace_[i];
    }
    out += "] trace=[";
    for (std::size_t i = 0u; i < volume_trace_.size(); ++i) {
        if (i > 0u) out += ",";
        out += volume_trace_[i];
    }
    out += "]";
    return out;
}

void* AudioManagerFmodBackend::HandleNativeInitialize(
    void* settings, void* platform_settings, const void* method_info) {
    return HandleInitialize(
        settings, platform_settings,
        TrampolineAs<AudioManagerBindings::InitializeFn>(detour_initialize_.Trampoline()),
        method_info);
}

void AudioManagerFmodBackend::HandleNativeRelease(const void* method_info) {
    HandleRelease(TrampolineAs<AudioManagerBindings::ReleaseFn>(detour_release_.Trampoline()), method_info);
}

bool AudioManagerFmodBackend::HandleNativeTryCreateEventInstance(
    void* event_guid, std::uint64_t* out_event_instance, const void* method_info) {
    return HandleTryCreateEventInstance(
        event_guid, out_event_instance,
        TrampolineAs<AudioManagerBindings::TryCreateEventInstanceFn>(detour_try_create_event_.Trampoline()),
        method_info);
}

void AudioManagerFmodBackend::HandleNativeReleaseEventInstance(
    std::uint64_t event_instance, const void* method_info) {
    HandleReleaseEventInstance(
        event_instance,
        TrampolineAs<AudioManagerBindings::ReleaseEventInstanceFn>(detour_release_event_.Trampoline()),
        method_info);
}

bool AudioManagerFmodBackend::HandleNativeTryCreateMusicInstance(
    std::int32_t track_index,
    void* music_track,
    const ManagedAudioEventReference* event_ref,
    std::uint16_t creation_flags,
    std::uint64_t* out_music_instance,
    const void* method_info) {
    return HandleTryCreateMusicInstance(
        track_index, music_track, event_ref, creation_flags, out_music_instance,
        TrampolineAs<AudioManagerBindings::TryCreateMusicPrivFn>(detour_try_create_music_priv_.Trampoline()),
        method_info);
}

bool AudioManagerFmodBackend::HandleNativeRequestMusicInstanceStart(
    std::uint64_t music_instance, const void* method_info) {
    return HandleRequestMusicInstanceStart(
        music_instance,
        TrampolineAs<AudioManagerBindings::RequestMusicStartFn>(detour_request_music_start_.Trampoline()),
        method_info);
}

bool AudioManagerFmodBackend::HandleNativeReleaseMusicInstance(
    std::uint64_t music_instance, const void* method_info) {
    return HandleReleaseMusicInstance(
        music_instance,
        TrampolineAs<AudioManagerBindings::ReleaseMusicFn>(detour_release_music_.Trampoline()),
        method_info);
}

void AudioManagerFmodBackend::HandleNativeReleaseAllMusics(void* music_track, const void* method_info) {
    HandleReleaseAllMusics(
        music_track,
        TrampolineAs<AudioManagerBindings::ReleaseAllMusicsFn>(detour_release_all_musics_.Trampoline()),
        method_info);
}

void AudioManagerFmodBackend::HandleNativeUpdateMusicTrack(void* music_track, const void* method_info) {
    HandleUpdateMusicTrack(
        music_track,
        TrampolineAs<AudioManagerBindings::UpdateMusicTrackFn>(detour_update_music_track_.Trampoline()),
        method_info);
}

bool AudioManagerFmodBackend::HandleNativeMute(bool mute, const void* method_info) {
    return HandleMute(mute, TrampolineAs<AudioManagerBindings::MuteFn>(detour_mute_.Trampoline()), method_info);
}

bool AudioManagerFmodBackend::HandleNativeSetVolume(
    void* bus_guid, float volume, const void* method_info) {
    return HandleSetVolume(
        bus_guid, volume,
        TrampolineAs<AudioManagerBindings::SetVolumeFn>(detour_set_volume_.Trampoline()),
        method_info);
}

bool AudioManagerFmodBackend::HandleNativeSetGlobalParamByName(
    void* name_str, float value, const void* method_info) {
    return HandleSetGlobalParamByName(
        name_str, value,
        TrampolineAs<AudioManagerBindings::SetGlobalParamNameFn>(detour_set_global_param_name_.Trampoline()),
        method_info);
}

bool AudioManagerFmodBackend::HandleNativeSetGlobalParamById(
    std::uint64_t param_id, float value, const void* method_info) {
    return HandleSetGlobalParamById(
        param_id, value,
        TrampolineAs<AudioManagerBindings::SetGlobalParamIdFn>(detour_set_global_param_id_.Trampoline()),
        method_info);
}

bool AudioManagerFmodBackend::HandleNativeSetMusicTrackParamByName(
    std::int32_t track_index, void* name_str, float value, const void* method_info) {
    return HandleSetMusicTrackParamByName(
        track_index, name_str, value,
        TrampolineAs<AudioManagerBindings::SetMusicTrackParamNameFn>(detour_set_track_param_name_.Trampoline()),
        method_info);
}

bool AudioManagerFmodBackend::HandleNativeSetMusicTrackParamById(
    std::int32_t track_index, std::uint64_t param_id, float value, const void* method_info) {
    return HandleSetMusicTrackParamById(
        track_index, param_id, value,
        TrampolineAs<AudioManagerBindings::SetMusicTrackParamIdFn>(detour_set_track_param_id_.Trampoline()),
        method_info);
}

std::int32_t AudioManagerFmodBackend::HandleNativeEventInstanceStart(
    std::uint64_t* event_instance, const void* method_info) {
    return HandleEventInstanceStart(
        event_instance,
        TrampolineAs<AudioManagerBindings::EventInstanceStartFn>(detour_event_instance_start_.Trampoline()),
        method_info);
}

std::int32_t AudioManagerFmodBackend::HandleEventInstanceStart(
    std::uint64_t* event_instance,
    AudioManagerBindings::EventInstanceStartFn fallback,
    const void* method_info) {
    const std::int32_t rc = fallback != nullptr ? fallback(event_instance, method_info) : 0;
    if (!resolved_ || !IsCurrentThreadMain() || event_instance == nullptr || *event_instance == 0u) {
        return rc;
    }
    // Mark started so later STOPPED playback state can be pruned cleanly.
    // Silence background instances immediately after start() (via setVolume(0) for non-snapshot
    // events so they still progress to STOPPED and release naturally, or setPaused(true) for
    // snapshots) so background audio never bleeds into the focused session.
    if (auto it = tracked_continuous_events_.find(*event_instance);
        it != tracked_continuous_events_.end()) {
        if (rc == 0) {
            it->second.started = true;
            it->second.unstarted_stopped_polls = 0u;
        }
        if (it->second.slot_index != focused_slot_) {
            std::uint64_t h = *event_instance;
            if (!it->second.is_snapshot && bindings_.event_instance_set_volume_fn != nullptr) {
                if (!it->second.muted_bg && bindings_.event_instance_get_volume_fn != nullptr) {
                    float v = 1.0f;
                    float fv = 1.0f;
                    if (bindings_.event_instance_get_volume_fn(&h, &v, &fv, nullptr) == 0 && v > 0.0f) {
                        it->second.saved_volume = v;
                    }
                }
                (void)bindings_.event_instance_set_volume_fn(&h, 0.0f, nullptr);
                if (!it->second.muted_bg) {
                    it->second.muted_bg = true;
                    ++stats_.continuous_events_paused;
                }
            } else if (bindings_.event_instance_set_paused_fn != nullptr) {
                (void)bindings_.event_instance_set_paused_fn(&h, true, nullptr);
                if (!it->second.paused) {
                    it->second.paused = true;
                    ++stats_.continuous_events_paused;
                }
            }
        }
    }
    if (start_trace_.size() >= 32u) {
        return rc;
    }
    if (cached_studio_system_ == 0u && bindings_.event_instance_get_system_fn != nullptr) {
        std::uint64_t inst_copy = *event_instance;
        std::uint64_t sys_h = 0u;
        if (bindings_.event_instance_get_system_fn(&inst_copy, &sys_h, nullptr) == 0 && sys_h != 0u) {
            cached_studio_system_ = sys_h;
        }
    }
    std::wstring path{};
    if (bindings_.event_instance_get_desc_fn != nullptr && bindings_.event_desc_get_path_fn != nullptr) {
        std::uint64_t inst_copy = *event_instance;
        std::uint64_t desc = 0u;
        if (bindings_.event_instance_get_desc_fn(&inst_copy, &desc, nullptr) == 0 && desc != 0u) {
            bool is_snap = false;
            if (bindings_.event_desc_is_snapshot_fn != nullptr &&
                bindings_.event_desc_is_snapshot_fn(&desc, &is_snap, nullptr) == 0 && is_snap) {
                return rc;
            }
            void* path_str = nullptr;
            if (bindings_.event_desc_get_path_fn(&desc, &path_str, nullptr) == 0 && path_str != nullptr) {
                path = ReadManagedString(path_str);
            }
        }
    }
    if (start_trace_.size() >= 6u && path.rfind(L"event:/Ui/", 0u) == 0u) {
        return rc;
    }
    std::string ascii_path;
    if (path.empty()) {
        ascii_path = "?";
    } else {
        ascii_path.reserve(path.size());
        for (wchar_t ch : path) {
            ascii_path.push_back(ch < 128 ? static_cast<char>(ch) : '?');
        }
    }
    float attrs[12]{};
    const bool has_3d = bindings_.event_instance_get_3d_attrs_fn != nullptr &&
                        bindings_.event_instance_get_3d_attrs_fn(event_instance, attrs, nullptr) == 0;
    float vol = -1.0f, fvol = -1.0f;
    const bool has_vol = bindings_.event_instance_get_volume_fn != nullptr &&
                         bindings_.event_instance_get_volume_fn(event_instance, &vol, &fvol, nullptr) == 0;
    float isp = -1.0f, ispf = -1.0f;
    bool has_isp = false;
    if (bindings_.event_instance_get_param_by_name_fn != nullptr && bindings_.string_new_utf16 != nullptr) {
        constexpr wchar_t kIsPlayer[] = L"isPlayer";
        if (void* pstr = bindings_.string_new_utf16(
                reinterpret_cast<const std::uint16_t*>(kIsPlayer), static_cast<std::int32_t>(sizeof(kIsPlayer) / sizeof(wchar_t) - 1u))) {
            has_isp = bindings_.event_instance_get_param_by_name_fn(event_instance, pstr, &isp, &ispf, nullptr) == 0;
        }
    }
    char buf[256]{};
    std::snprintf(
        buf, sizeof(buf),
        "s%zu:%s(rc=%d,p=%.0f/%.0f/%.0f,v=%.2f/%.2f,isp=%s)",
        ResolveActiveSlot(),
        ascii_path.c_str(),
        rc,
        has_3d ? static_cast<double>(attrs[0]) : -9999.0,
        has_3d ? static_cast<double>(attrs[1]) : -9999.0,
        has_3d ? static_cast<double>(attrs[2]) : -9999.0,
        has_vol ? static_cast<double>(vol) : -1.0,
        has_vol ? static_cast<double>(fvol) : -1.0,
        has_isp ? (isp > 0.5f ? "1" : "0") : "na");
    start_trace_.emplace_back(buf);
    return rc;
}

}  // namespace single_window::adapters::audio::fmod
