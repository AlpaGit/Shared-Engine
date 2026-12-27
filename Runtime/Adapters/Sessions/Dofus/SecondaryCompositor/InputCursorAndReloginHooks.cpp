#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/ScopedContextGuard.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace single_window::adapters::sessions::dofus {

void SecondaryCompositorBootstrap::HandleAccountOptions(void* service, ServiceCallback next, const void* info) {
    // Account subscribers construct the HUD after the nested load has returned.
    const auto slot = ServiceSlot(service, bindings_.options_bus_field);
    ScopedContextGuard guard(this, EnterSlotContext(slot));
    if (next) next(service, info);
}

void SecondaryCompositorBootstrap::HandleCharacterEntry(void* service, ServiceCallback next, const void* info) {
    // The character flag and subscribers are updated only after LoadAllOptionsManager returns.
    const auto entry_start = std::chrono::steady_clock::now();
    struct EntryTimerGuard {
        std::uint64_t& out_ns;
        std::chrono::steady_clock::time_point start;
        ~EntryTimerGuard() noexcept {
            out_ns += static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - start)
                    .count());
        }
    } entry_timer{context_switch_profile_.character_entry_wall_ns, entry_start};
    const auto slot = ServiceSlot(service, bindings_.options_bus_field);
    const auto previous = EnterSlotContext(slot);
    ScopedContextGuard guard(this, previous);
    TrackOptions(service);
    if (slot < kMaxSlots && next) ++action_owners_[slot].character_entries;
    if (next) next(service, info);
}

void SecondaryCompositorBootstrap::HandleReloginTokenWait(
    void* state_machine, ServiceCallback fallback, const void* method_info) {
    if (!fallback) return;
    if (!resolved_ || !IsCurrentThreadMain() || state_machine == nullptr || !bindings_.relogin_sm_offsets_valid) {
        fallback(state_machine, method_info);
        return;
    }
    std::size_t slot = kMaxSlots;
    if (bindings_.connection_bus_field != nullptr && bindings_.field_get_value != nullptr) {
        void* auth_service = nullptr;
        std::memcpy(
            &auth_service,
            static_cast<const std::uint8_t*>(state_machine) + bindings_.relogin_sm_this_offset,
            sizeof(auth_service));
        if (auth_service != nullptr) {
            slot = ServiceSlot(auth_service, bindings_.connection_bus_field);
        }
    }
    if (slot >= kMaxSlots) {
        slot = active_context_slot_;
    }

    bool step_timed_out = false;
    if (slot < kMaxSlots) {
        std::int32_t state = 0;
        float elapsed = 0.0f;
        std::memcpy(
            &state,
            static_cast<const std::uint8_t*>(state_machine) + bindings_.relogin_sm_state_offset,
            sizeof(state));
        std::memcpy(
            &elapsed,
            static_cast<const std::uint8_t*>(state_machine) + bindings_.relogin_sm_elapsed_offset,
            sizeof(elapsed));
        const auto decision = relogin_wait_guards_[slot].PrepareMoveNext(
            state_machine, state, elapsed, MonotonicMsNow());
        if (decision.started) ++relogin_stats_.wait_starts;
        if (decision.grace_clamped) ++relogin_stats_.grace_clamps;
        if (decision.timed_out) {
            ++relogin_stats_.timeouts;
            step_timed_out = true;
        }
        if (decision.rewrite_elapsed) {
            std::memcpy(
                static_cast<std::uint8_t*>(state_machine) + bindings_.relogin_sm_elapsed_offset,
                &decision.adjusted_elapsed,
                sizeof(decision.adjusted_elapsed));
        }
    }

    // A nested wait temporarily replaces the outer timeout, even for the same owner.
    ScopedContextGuard ctx_guard(this, EnterSlotContext(slot));
    const auto owner = CurrentContextToken();
    struct TimeoutScope {
        std::optional<std::uintptr_t>& current;
        std::optional<std::uintptr_t> previous;
        ~TimeoutScope() noexcept { current = previous; }
    } timeout_scope{relogin_timeout_owner_, relogin_timeout_owner_};
    relogin_timeout_owner_ = step_timed_out ? std::optional{owner} : std::nullopt;

    struct MoveNextExitGuard {
        SecondaryCompositorBootstrap& host;
        std::uintptr_t owner;
        ReloginWaitGuard* wait_guard = nullptr;
        void* sm = nullptr;
        std::size_t state_offset = 0u;
        ~MoveNextExitGuard() noexcept {
            if (wait_guard != nullptr && sm != nullptr && host.IsContextTokenValid(owner)) {
                std::int32_t state_after = 0;
                std::memcpy(
                    &state_after,
                    static_cast<const std::uint8_t*>(sm) + state_offset,
                    sizeof(state_after));
                wait_guard->FinishMoveNext(sm, state_after);
            }
        }
    };
    MoveNextExitGuard exit_guard{
        *this, owner,
        slot < kMaxSlots ? &relogin_wait_guards_[slot] : nullptr,
        state_machine,
        bindings_.relogin_sm_state_offset};
    fallback(state_machine, method_info);
}

void SecondaryCompositorBootstrap::HandleAuthScreenCtor(
    void* evt, bool auto_connect, bool show_login_ui, AuthScreenCtorFn fallback, const void* method_info) {
    if (!fallback) return;
    const bool from_relogin_timeout = IsCurrentThreadMain() && relogin_timeout_owner_ &&
        *relogin_timeout_owner_ == CurrentContextToken() && IsContextTokenValid(*relogin_timeout_owner_);
    const auto flags = NormalizeAuthScreenFlags(auto_connect, show_login_ui, from_relogin_timeout);
    if (flags.promoted) {
        ++relogin_stats_.auth_promoted;
    } else if (!from_relogin_timeout && !auto_connect && !show_login_ui) {
        ++relogin_stats_.empty_auth_outside_wait;
    }
    fallback(evt, flags.auto_connect, flags.show_login_ui, method_info);
}

void SecondaryCompositorBootstrap::HandleConsoleServiceReset(
    void* service, ServiceCallback fallback, const void* method_info) {
    if (!fallback) return;
    if (!resolved_ || !IsCurrentThreadMain() || service == nullptr) {
        fallback(service, method_info);
        return;
    }
    std::size_t slot = ServiceSlot(service, bindings_.console_service_bus_field);
    if (slot >= kMaxSlots) {
        slot = active_context_slot_;
    }
    void* console_obj = nullptr;
    if (bindings_.console_service_console_field != nullptr && bindings_.field_get_value != nullptr) {
        bindings_.field_get_value(service, bindings_.console_service_console_field, &console_obj);
    }
    const bool has_live_console =
        console_obj != nullptr && (!bindings_.object_is_alive || bindings_.object_is_alive(console_obj, nullptr));
    if (!ShouldRunConsoleServiceReset(slot > 0u, has_live_console)) {
        ++relogin_stats_.console_resets_skipped;
        return;
    }
    fallback(service, method_info);
}

void SecondaryCompositorBootstrap::HandleAudioMasterStart(
    void* audio_master, ServiceCallback fallback, const void* method_info) {
    // Dofus's multi-process AudioMaster service binds a fixed local TCP port so only the
    // first OS process plays world/animated/VFX SFX; secondary sessions stay isMaster=false
    // and drop footsteps/spells before AudioManager. In single-window mode, in-process audio
    // arbitration handles focus and background silencing, so every session stays master.
    if (resolved_ && IsCurrentThreadMain() && audio_master != nullptr &&
        bindings_.audio_master_is_master_field != nullptr && bindings_.field_set_value != nullptr) {
        std::uint8_t is_master = 1u;
        bindings_.field_set_value(audio_master, bindings_.audio_master_is_master_field, &is_master);
        ++audio_master_overrides_count_;
        return;
    }
    if (fallback != nullptr) {
        fallback(audio_master, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleAnimatedSoundTrigger(
    void* state_machine, ServiceCallback fallback, const void* method_info) {
    // Animator2D.Update triggers frame-driven animation sounds (footsteps, creature SFX)
    // in the neutral PlayerLoop (slot 0), where static PlaySoundDelegate points to the
    // neutral host whose map is never loaded. Route into the entity's owning session slot.
    std::uintptr_t prev_token = CurrentContextToken();
    if (resolved_ && IsCurrentThreadMain() && state_machine != nullptr) {
        void* animated = ReadStateMachineThis(
            state_machine,
            bindings_.animated_sound_sm_this_field,
            bindings_.animated_sound_sm_is_valuetype,
            bindings_.animated_sound_sm_this_offset);
        const std::size_t slot = FindSlotByAnimatedEntity(animated);
        if (slot > 0u && slot < kMaxSlots && slots_[slot].spawned) {
            prev_token = EnterSlotContext(slot);
            ++audio_animated_sounds_routed_count_;
        }
    }
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(state_machine, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleVfxSoundUpdate(
    void* vfx_sound, ServiceCallback fallback, const void* method_info) {
    // VfxSoundEvents.Update runs in the neutral PlayerLoop and reads a static
    // PlaySoundDelegate. Route into the VFX GameObject's owning session scene.
    std::uintptr_t prev_token = CurrentContextToken();
    if (resolved_ && IsCurrentThreadMain() && vfx_sound != nullptr &&
        bindings_.game_object_get_scene != nullptr) {
        if (void* go = UnwrapGameObject(vfx_sound)) {
            const std::size_t slot = FindSlotByScene(bindings_.game_object_get_scene(go, nullptr));
            if (slot > 0u && slot < kMaxSlots && slots_[slot].spawned) {
                prev_token = EnterSlotContext(slot);
                ++audio_vfx_sounds_routed_count_;
            }
        }
    }
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(vfx_sound, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleFightInputCheckerUpdate(
    void* input_checker, ServiceCallback fallback, const void* method_info) {
    // Core.Services.Fight.InputChecker.Update runs in the neutral PlayerLoop, polls global
    // Input.anyKeyDown / Input.mousePosition, and invokes its combat callback directly.
    // Suppress hidden sessions so background tabs ignore foreground input, and route the
    // visible session into its owning context before invoking its callback.
    std::uintptr_t prev_token = CurrentContextToken();
    if (resolved_ && IsCurrentThreadMain() && input_checker != nullptr &&
        bindings_.game_object_get_scene != nullptr) {
        if (void* go = UnwrapGameObject(input_checker)) {
            const std::size_t slot = FindSlotByScene(bindings_.game_object_get_scene(go, nullptr));
            if (slot > 0u && slot < kMaxSlots && slots_[slot].spawned) {
                if (slot != visible_slot_) {
                    ++fight_input_checker_suppressed_count_;
                    return;
                }
                prev_token = EnterSlotContext(slot);
                ++fight_input_checker_routed_count_;
            }
        }
    }
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(input_checker, method_info);
    }
}

void* SecondaryCompositorBootstrap::ResolveActionAssetForManager(void* manager) const noexcept {
    if (!manager || !bindings_.actions_manager_player_input_field ||
        !bindings_.player_input_actions_field || !bindings_.field_get_value) {
        return nullptr;
    }
    if (bindings_.object_is_alive && !bindings_.object_is_alive(manager, nullptr)) {
        return nullptr;
    }
    void* player_input = nullptr;
    bindings_.field_get_value(manager, bindings_.actions_manager_player_input_field, &player_input);
    if (!player_input || (bindings_.object_is_alive && !bindings_.object_is_alive(player_input, nullptr))) {
        return nullptr;
    }
    void* actions_asset = nullptr;
    bindings_.field_get_value(player_input, bindings_.player_input_actions_field, &actions_asset);
    if (!actions_asset || (bindings_.object_is_alive && !bindings_.object_is_alive(actions_asset, nullptr))) {
        return nullptr;
    }
    return actions_asset;
}

std::size_t SecondaryCompositorBootstrap::FindSlotByInputActionAsset(void* asset) noexcept {
    if (!asset || !resolved_ || !IsCurrentThreadMain()) {
        return kMaxSlots;
    }
    // A cached match can become stale when PlayerInput swaps assets, even if the
    // old asset is still alive. Check the bounded set of live managers directly.
    std::size_t owner = kMaxSlots;
    for (std::size_t i = 0; i < kMaxSlots; ++i) {
        if (i != 0 && !slots_[i].spawned) continue;
        if (ResolveActionAssetForManager(ResolveHandle(action_owners_[i].manager)) != asset) continue;
        if (owner != kMaxSlots) {
            ++input_routing_stats_.asset_shared_conflicts;
            return kMaxSlots;
        }
        owner = i;
    }
    return owner;
}

void SecondaryCompositorBootstrap::HandleInputActionCallListeners(
    void* state,
    std::int32_t action_index,
    void* action_map,
    std::int32_t phase,
    void* listeners,
    void* callback_name,
    InputActionCallListenersFn fallback,
    const void* method_info) {
    if (!fallback) return;
    if (!resolved_ || !IsCurrentThreadMain()) {
        fallback(state, action_index, action_map, phase, listeners, callback_name, method_info);
        return;
    }
    void* asset = nullptr;
    if (action_map && bindings_.input_action_map_asset_field && bindings_.field_get_value) {
        bindings_.field_get_value(action_map, bindings_.input_action_map_asset_field, &asset);
    }
    const auto owner = FindSlotByInputActionAsset(asset);
    if (owner < kMaxSlots) {
        ++input_routing_stats_.listeners_routed;
        if (active_context_slot_ != owner) ++input_routing_stats_.listeners_context_switches;
    } else {
        ++input_routing_stats_.listeners_unmatched;
    }
    // Global Unity listeners still need delivery. Never let them borrow a player's context.
    const auto prev_token = EnterSlotContext(owner < kMaxSlots ? owner : 0u);
    ScopedContextGuard guard(this, prev_token);
    fallback(state, action_index, action_map, phase, listeners, callback_name, method_info);
}

void SecondaryCompositorBootstrap::HandleCursorUpdate(void* service, ServiceCallback next, const void* info) {
    const auto slot = ServiceSlot(service, bindings_.cursor_bus_field);
    if (slot != kMaxSlots && slot != visible_slot_) {
        ++action_owners_[slot].cursor_updates_skipped;
        return;
    }
    const auto previous = EnterSlotContext(slot);
    ScopedContextGuard guard(this, previous);
    if (next) next(service, info);
}

void SecondaryCompositorBootstrap::HandleDofusCursorSet(
    std::int32_t layer, std::int64_t cursor_type, std::int32_t cursor_state, void* target,
    DofusCursorSetFn fallback, const void* method_info) {
    if (resolved_ && IsCurrentThreadMain() &&
        active_context_slot_ > 0u && active_context_slot_ != visible_slot_) {
        ++cursor_bg_mutations_blocked_count_;
        return;
    }
    if (fallback != nullptr) {
        fallback(layer, cursor_type, cursor_state, target, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleDofusCursorRemove(
    std::int32_t layer, void* key, DofusCursorRemoveFn fallback, const void* method_info) {
    if (resolved_ && IsCurrentThreadMain() &&
        active_context_slot_ > 0u && active_context_slot_ != visible_slot_) {
        ++cursor_bg_mutations_blocked_count_;
        return;
    }
    if (fallback != nullptr) {
        fallback(layer, key, method_info);
    }
}

void SecondaryCompositorBootstrap::ResetCursorLayersForTabSwitch() {
    if (!resolved_ || !IsCurrentThreadMain() || !bindings_.dofus_cursor_enable_layers) {
        return;
    }
    void* layers_array = ResolveHandle(cursor_all_layers_array_gchandle_);
    if (layers_array == nullptr) {
        if (!bindings_.cursor_layer_enum_class || !bindings_.array_new || !bindings_.gchandle_new) {
            return;
        }
        layers_array = bindings_.array_new(bindings_.cursor_layer_enum_class, 4u);
        if (layers_array == nullptr) {
            return;
        }
        auto* elems = reinterpret_cast<std::int32_t*>(
            static_cast<std::uint8_t*>(layers_array) + bindings_.array_header_bytes);
        for (std::size_t i = 0u; i < 4u; ++i) {
            elems[i] = bindings_.cursor_layer_values[i];
        }
        cursor_all_layers_array_gchandle_ = bindings_.gchandle_new(layers_array, false);
    }
    if (bindings_.dofus_cursor_set_lock_state != nullptr) {
        bindings_.dofus_cursor_set_lock_state(false, nullptr);
    }
    bindings_.dofus_cursor_enable_layers(false, layers_array, nullptr);
    ++cursor_resets_on_switch_count_;
}

SecondaryCompositorBootstrap::InteractionSnapshot
SecondaryCompositorBootstrap::InspectInteraction(std::size_t index) const noexcept {
    if (index >= kMaxSlots || !IsCurrentThreadMain()) return {};
    const auto& owner = action_owners_[index];
    void* manager = ResolveHandle(owner.manager);
    const bool alive = manager && (!bindings_.object_is_alive || bindings_.object_is_alive(manager, nullptr));
    return {alive, alive && owner.blocked, owner.cursor_updates_skipped, owner.character_entries};
}

void SecondaryCompositorBootstrap::SetActionsBlocked(std::size_t index, bool blocked, bool reassigned) {
    auto& owner = action_owners_[index];
    if (owner.blocked == blocked && !(blocked && reassigned)) return;
    void* manager = ResolveHandle(owner.manager);
    if (!manager || (bindings_.object_is_alive && !bindings_.object_is_alive(manager, nullptr))) return;
    const auto previous = EnterSlotContext(index);
    ScopedContextGuard guard(this, previous);
    owner.blocked = blocked;
    // The manager's blocker set preserves other clients' locks and the current gameplay mode.
    auto apply = blocked ? bindings_.block_actions : bindings_.unblock_actions;
    apply(manager, manager, nullptr);
}

void SecondaryCompositorBootstrap::ReleaseActionOwner(std::size_t index) noexcept {
    try {
        SetActionsBlocked(index, false);
    } catch (...) {
    }
    FreeHandle(action_owners_[index].manager);
    action_owners_[index] = {};
}

void SecondaryCompositorBootstrap::HandleActionsAssigned(void* service, void* asset, ActionsCallback next, const void* info) {
    auto slot = ServiceSlot(service, bindings_.input_bus_field);
    const auto previous = EnterSlotContext(slot);
    ScopedContextGuard guard(this, previous);
    if (next) next(service, asset, info);
    if (!resolved_ || !IsCurrentThreadMain() || !service || !bindings_.action_manager_field ||
        !bindings_.block_actions || !bindings_.unblock_actions) return;
    // Input setup can run before the first compositor observation. Verify its bus at registration.
    if (slot == kMaxSlots && !primary_compositor_gchandle_ && bindings_.input_bus_field) {
        void* bus = nullptr;
        bindings_.field_get_value(service, bindings_.input_bus_field, &bus);
        if (!bus) return;
        UpdatePinnedStaticHandle(initial_input_bus_, bus);
        if (initial_input_bus_) slot = 0;
    }
    if (slot == kMaxSlots) return;
    void* manager = nullptr;
    bindings_.field_get_value(service, bindings_.action_manager_field, &manager);
    if (!manager) return;
    for (std::size_t i = 0; i < kMaxSlots; ++i) {
        if (i != slot && ResolveHandle(action_owners_[i].manager) == manager) return;
    }
    auto& owner = action_owners_[slot];
    if (ResolveHandle(owner.manager) != manager) {
        SetActionsBlocked(slot, false);
        FreeHandle(owner.manager);
        owner.blocked = false;
        owner.manager = bindings_.gchandle_new(manager, false);
    }
    // Detect shared assets at assignment as well as dispatch.
    (void)FindSlotByInputActionAsset(ResolveActionAssetForManager(manager));
    SetActionsBlocked(slot, slot != visible_slot_, true);
}

void SecondaryCompositorBootstrap::SetVisibleSlot(std::size_t slot_index) {
    if (slot_index >= kMaxSlots) {
        return;
    }
    const auto previous_slot = visible_slot_;
    visible_slot_ = slot_index;
    if (previous_slot != slot_index) {
        bg_ui_deferral_.OnSlotHidden(previous_slot);
    }
    (void)bg_ui_deferral_.OnSlotActivated(slot_index);
    InvalidatePanelCaches();
    const auto prev_applied_env_slot = render_arbiter_.AppliedMapEnvironmentContext();
    render_arbiter_stats_.last_visible_slot_error_mask = 0u;
    const auto render_plan = render_arbiter_.SetVisibleContext(slot_index);

    // Every post-visibility sync step calls into managed IL2CPP code; isolate failures per step
    // so a transient managed exception never aborts SetSessionViewVisible or blocks tab switching.
    auto record_sync_error = [&](std::uint32_t bit) noexcept {
        render_arbiter_stats_.last_visible_slot_error_mask |= bit;
        ++render_arbiter_stats_.visible_slot_sync_errors;
    };

    if (resolved_ && IsCurrentThreadMain() && previous_slot != slot_index) {
        try {
            SetActionsBlocked(previous_slot, true);
            SetActionsBlocked(slot_index, false);
        } catch (...) {
            record_sync_error(0x01u);
        }
        try {
            ResetCursorLayersForTabSwitch();
        } catch (...) {
            record_sync_error(0x20u);
        }
    }
    if (resolved_ && IsCurrentThreadMain()) {
        if (render_plan.apply_world_passes && hooks_installed_) {
            if (void* tramp = detour_render_set_world_passes_.Trampoline(); tramp != nullptr) {
                StaticBoolCallback orig = nullptr;
                std::memcpy(&orig, &tramp, sizeof(orig));
                try {
                    ScopedContextGuard guard(this, EnterSlotContext(slot_index));
                    orig(render_plan.world_passes_enabled, nullptr);
                    ++render_arbiter_stats_.world_passes_replayed;
                } catch (...) {
                    record_sync_error(0x02u);
                }
            }
        }
        bool should_replay_env = render_plan.apply_map_environment;
        if (!should_replay_env && render_plan.map_environment_shared_hit) {
            const bool exact_match =
                prev_applied_env_slot < kMaxSlots &&
                map_env_store_.HasIdenticalEnvironment(
                    prev_applied_env_slot,
                    slot_index,
                    [this](std::uintptr_t h) noexcept { return ResolveHandle(h); });
            if (exact_match) {
                ++render_arbiter_stats_.map_environment_shared_skips;
            } else {
                should_replay_env = true;
            }
        }
        if (should_replay_env) {
            const auto failed_before = render_arbiter_stats_.map_environment_failed;
            if (ReplayMapEnvironmentForSlot(slot_index)) {
                ++render_arbiter_stats_.map_environment_replayed;
            } else {
                render_arbiter_.InvalidateAppliedMapEnvironment();
                if (render_arbiter_stats_.map_environment_failed > failed_before) {
                    record_sync_error(0x04u);
                }
            }
        }
        try {
            SyncPostProcessVolumes();
        } catch (...) {
            record_sync_error(0x08u);
        }
        if (slot_index > 0u && !render_arbiter_.IsTargetFrameRateAuthoritative()) {
            SyncAuthoritativeFpsFromSlot(slot_index);
        }
        ReconcileTargetFrameRate();
        if (slot_index > 0u && slots_[slot_index].minimap_draw_deferred && hooks_installed_) {
            const bool deferred_refresh = slots_[slot_index].minimap_draw_refresh;
            slots_[slot_index].minimap_draw_deferred = false;
            slots_[slot_index].minimap_draw_refresh = false;
            if (void* tramp = detour_cartography_draw_.Trampoline(); tramp != nullptr) {
                void* minimap_view = ResolveHandle(slots_[slot_index].weak_minimap);
                if (minimap_view != nullptr &&
                    (!bindings_.object_is_alive || bindings_.object_is_alive(minimap_view, nullptr))) {
                    CartographyDrawCallback orig = nullptr;
                    std::memcpy(&orig, &tramp, sizeof(orig));
                    try {
                        ScopedContextGuard guard(this, EnterSlotContext(slot_index));
                        orig(minimap_view, deferred_refresh, nullptr);
                        ++population_[slot_index].minimap_draws_replayed;
                    } catch (...) {
                        record_sync_error(0x40u);
                    }
                }
            }
        }
    }
    if (!resolved_ || !IsCurrentThreadMain() || !hooks_installed_) {
        return;
    }
    void* tramp = detour_window_title_apply_.Trampoline();
    if (tramp == nullptr) {
        return;
    }
    void* service = ResolveHandle(
        slot_index == 0u ? primary_window_title_service_gchandle_ : slots_[slot_index].window_title_service_gchandle);
    void* title = ResolveHandle(
        slot_index == 0u ? primary_window_title_str_gchandle_ : slots_[slot_index].window_title_str_gchandle);
    if (service == nullptr || title == nullptr) {
        return;
    }
    using Fn = void (*)(void*, void*, const void*);
    Fn orig = nullptr;
    std::memcpy(&orig, &tramp, sizeof(orig));
    try {
        const std::uintptr_t prev_token = EnterSlotContext(slot_index);
        ScopedContextGuard guard(this, prev_token);
        orig(service, title, nullptr);
    } catch (...) {
        record_sync_error(0x10u);
    }
}


bool SecondaryCompositorBootstrap::IsHiddenPanelBlockedInputEvent(void* evt) const noexcept {
    if (evt == nullptr || bindings_.event_base_get_categories == nullptr) {
        return false;
    }
    // Unity 6000.3 EventCategory bitmask for user/interactive input categories:
    // Pointer(1), PointerMove(2), PointerDown(3), EnterLeave(4), EnterLeaveWindow(5),
    // Keyboard(6), Focus(11), Navigation(14), Command(15), Tooltip(16), DragAndDrop(17), IMGUI(18).
    // Layout/lifecycle categories (Geometry, Style, ChangeValue, Bind, ChangePanel, StyleTransition)
    // remain unobstructed so hidden UIs stay logically alive and up to date in the background.
    constexpr std::int32_t kBlockedInputCategoryMask = 0x0007C87E;
    const std::int32_t categories = bindings_.event_base_get_categories(evt, nullptr);
    if ((categories & kBlockedInputCategoryMask) == 0) {
        return false;
    }
    // Allow teardown/exit events (blur, focus-out, pointer/mouse/drag leave, cancel, capture-out)
    // so outgoing gestures and focus transfers finish cleanly when a tab is hidden.
    if (bindings_.object_get_class != nullptr) {
        void* evt_cls = bindings_.object_get_class(evt);
        for (void* allowed : bindings_.hidden_panel_allowed_event_classes) {
            if (allowed != nullptr && evt_cls == allowed) {
                return false;
            }
        }
    }
    return true;
}

void SecondaryCompositorBootstrap::HandleEventDispatcherProcessEvent(
    void* dispatcher, void* evt, void* panel,
    void (*fallback)(void*, void*, void*, const void*), const void* method_info) {
    std::uintptr_t prev_token = CurrentContextToken();
    if (resolved_ && IsCurrentThreadMain() && panel != nullptr) {
        const std::size_t slot = FindSlotByPanel(panel);
        if (slot > 0u) {
            if (slot != visible_slot_ && IsHiddenPanelBlockedInputEvent(evt)) {
                if (bindings_.event_base_stop_immediate != nullptr) {
                    bindings_.event_base_stop_immediate(evt, nullptr);
                }
                ++hidden_panel_inputs_blocked_count_;
                return;
            }
            prev_token = EnterSlotContext(slot);
            ++panel_events_scoped_count_;
        }
    }
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(dispatcher, evt, panel, method_info);
    }
}

void SecondaryCompositorBootstrap::HandlePanelScopedZeroArg(
    void* panel, ServiceCallback fallback, const void* method_info) {
    std::uintptr_t prev_token = CurrentContextToken();
    if (resolved_ && IsCurrentThreadMain() && panel != nullptr) {
        const std::size_t slot = FindSlotByPanel(panel);
        if (slot > 0u) {
            prev_token = EnterSlotContext(slot);
            ++panel_updates_scoped_count_;
        }
    }
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(panel, method_info);
    }
}

void SecondaryCompositorBootstrap::HandlePanelUpdateForRepaint(
    void* panel, ServiceCallback fallback, const void* method_info) {
    std::uintptr_t prev_token = CurrentContextToken();
    if (resolved_ && IsCurrentThreadMain() && panel != nullptr) {
        const std::size_t slot = FindSlotByPanel(panel);
        if (slot > 0u) {
            if (bg_ui_deferral_.ShouldDefer(
                    slot,
                    VisibilityRoleForSlot(slot),
                    core::sessions::PanelWorkKind::UpdateForRepaint,
                    MonotonicMsNow())) {
                return;
            }
            prev_token = EnterSlotContext(slot);
            ++panel_updates_scoped_count_;
        }
    }
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(panel, method_info);
    }
}

void SecondaryCompositorBootstrap::HandlePanelRepaint(
    void* panel, void* evt, ActionsCallback fallback, const void* method_info) {
    std::uintptr_t prev_token = CurrentContextToken();
    if (resolved_ && IsCurrentThreadMain() && panel != nullptr) {
        const std::size_t slot = FindSlotByPanel(panel);
        if (slot > 0u) {
            if (bg_ui_deferral_.ShouldDefer(
                    slot,
                    VisibilityRoleForSlot(slot),
                    core::sessions::PanelWorkKind::Repaint,
                    MonotonicMsNow())) {
                return;
            }
            prev_token = EnterSlotContext(slot);
            ++panel_updates_scoped_count_;
        }
    }
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(panel, evt, method_info);
    }
}


}  // namespace single_window::adapters::sessions::dofus
