#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/ScopedContextGuard.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace single_window::adapters::sessions::dofus {

void SecondaryCompositorBootstrap::HandleRenderSetWorldPasses(
    bool enabled, StaticBoolCallback fallback, const void* method_info) {
    if (!resolved_ || !IsCurrentThreadMain()) {
        if (fallback != nullptr) fallback(enabled, method_info);
        return;
    }
    if (!render_arbiter_.RequestWorldPasses(active_context_slot_, enabled)) {
        ++render_arbiter_stats_.world_passes_suppressed;
        return;
    }
    if (fallback != nullptr) {
        fallback(enabled, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleRenderPipelineReinit(
    bool enabled, StaticBoolCallback fallback, const void* method_info) {
    if (!resolved_ || !IsCurrentThreadMain()) {
        if (fallback != nullptr) fallback(enabled, method_info);
        return;
    }
    if (!render_arbiter_.CanReinitPipeline(active_context_slot_)) {
        ++render_arbiter_stats_.pipeline_reinit_suppressed;
        return;
    }
    if (fallback != nullptr) {
        fallback(enabled, method_info);
    }
}

void SecondaryCompositorBootstrap::SyncPostProcessVolumeForSlot(std::size_t slot_index) {
    if (!resolved_ || !IsCurrentThreadMain() || slot_index >= kMaxSlots ||
        bindings_.behaviour_set_enabled == nullptr || bindings_.post_process_volume_field == nullptr) {
        return;
    }
    if (slot_index > 0u && !slots_[slot_index].spawned) {
        return;
    }
    void* volume = nullptr;
    if (slot_index == active_context_slot_) {
        if (bindings_.field_static_get_value != nullptr) {
            bindings_.field_static_get_value(bindings_.post_process_volume_field, &volume);
        }
    } else if (post_process_volume_ref_index_ < static_ref_descs_.size()) {
        const auto& refs = slot_index == 0u
            ? primary_static_ref_slots_
            : slots_[slot_index].static_ref_slots;
        if (post_process_volume_ref_index_ < refs.size()) {
            volume = refs[post_process_volume_ref_index_].raw_ptr;
        }
    }
    if (volume == nullptr) {
        return;
    }
    if (bindings_.object_is_alive != nullptr && !bindings_.object_is_alive(volume, nullptr)) {
        return;
    }
    if (ResolveHandle(post_process_weak_volumes_[slot_index]) != volume) {
        FreeHandle(post_process_weak_volumes_[slot_index]);
        post_process_weak_volumes_[slot_index] = AllocCallbackTrackingHandle(volume);
        post_process_hidden_by_arbiter_[slot_index] = false;
    }
    const bool can_read = bindings_.behaviour_get_enabled != nullptr;
    const bool current = can_read && bindings_.behaviour_get_enabled(volume, nullptr);
    // Suppressing a hidden volume must not overwrite the game's desired state.
    if (can_read && (current || !post_process_hidden_by_arbiter_[slot_index])) {
        render_arbiter_.RecordDesiredPostProcessEnabled(slot_index, current);
    }
    const bool target_enabled = render_arbiter_.ShouldVolumeBeEnabled(slot_index);
    post_process_hidden_by_arbiter_[slot_index] =
        (!target_enabled && render_arbiter_.DesiredPostProcessEnabled(slot_index));
    if (!can_read || current != target_enabled) {
        // Enabling a component can synchronously invoke its owner's lifecycle callbacks.
        ScopedContextGuard guard(this, EnterSlotContext(slot_index));
        bindings_.behaviour_set_enabled(volume, target_enabled, nullptr);
    }
    ++render_arbiter_stats_.post_process_volumes_synced;
}

void SecondaryCompositorBootstrap::SyncPostProcessVolumes() {
    if (!resolved_ || !IsCurrentThreadMain()) {
        return;
    }
    for (std::size_t i = 0u; i < kMaxSlots; ++i) {
        if (i == 0u || slots_[i].spawned) {
            SyncPostProcessVolumeForSlot(i);
        }
    }
}

void SecondaryCompositorBootstrap::HandlePostProcessUpdate(
    void* params, ServiceCallback fallback, const void* method_info) {
    // If our arbiter previously hid this session's Volume, expose its logical desired state
    // synchronously across the update call so an explicit vol.enabled = false by the game
    // is observed instead of masked by our own suppression (no URP render runs mid-call).
    const std::size_t slot = active_context_slot_;
    if (resolved_ && IsCurrentThreadMain() && slot < kMaxSlots &&
        post_process_hidden_by_arbiter_[slot] &&
        bindings_.post_process_volume_field != nullptr &&
        bindings_.field_static_get_value != nullptr &&
        bindings_.behaviour_get_enabled != nullptr &&
        bindings_.behaviour_set_enabled != nullptr) {
        void* vol = nullptr;
        bindings_.field_static_get_value(bindings_.post_process_volume_field, &vol);
        if (vol != nullptr && vol == ResolveHandle(post_process_weak_volumes_[slot]) &&
            (!bindings_.object_is_alive || bindings_.object_is_alive(vol, nullptr)) &&
            !bindings_.behaviour_get_enabled(vol, nullptr)) {
            bindings_.behaviour_set_enabled(vol, true, nullptr);
            post_process_hidden_by_arbiter_[slot] = false;
        }
    }
    try {
        if (fallback != nullptr) {
            fallback(params, method_info);
        }
    } catch (...) {
        if (resolved_ && IsCurrentThreadMain()) {
            try {
                SyncPostProcessVolumeForSlot(slot);
            } catch (...) {
            }
        }
        throw;
    }
    if (resolved_ && IsCurrentThreadMain()) {
        SyncPostProcessVolumeForSlot(active_context_slot_);
    }
}


std::int32_t SecondaryCompositorBootstrap::ReadPreLoadMapState(void* state_machine) const noexcept {
    const auto& tracker = bindings_.preload_map_tracker;
    if (state_machine == nullptr) {
        return -2;
    }
    std::int32_t state = -2;
    if (tracker.is_valuetype) {
        std::memcpy(
            &state,
            static_cast<const std::uint8_t*>(state_machine) + tracker.unboxed_state_offset,
            sizeof(state));
        return state;
    }
    if (tracker.state_field != nullptr && bindings_.field_get_value != nullptr) {
        bindings_.field_get_value(state_machine, tracker.state_field, &state);
    }
    return state;
}

void* SecondaryCompositorBootstrap::ReadPreLoadMapClosure(void* state_machine) const noexcept {
    const auto& tracker = bindings_.preload_map_tracker;
    if (state_machine == nullptr) {
        return nullptr;
    }
    void* closure = nullptr;
    if (tracker.is_valuetype) {
        std::memcpy(
            &closure,
            static_cast<const std::uint8_t*>(state_machine) + tracker.unboxed_closure_offset,
            sizeof(closure));
        return closure;
    }
    if (tracker.closure_field != nullptr && bindings_.field_get_value != nullptr) {
        bindings_.field_get_value(state_machine, tracker.closure_field, &closure);
    }
    return closure;
}

void SecondaryCompositorBootstrap::ReleaseMapLoadOperations(std::size_t slot_index) noexcept {
    if (slot_index >= kMaxSlots) {
        return;
    }
    auto& ops = map_load_operations_[slot_index];
    for (auto& op : ops) {
        FreeHandle(op.weak_closure);
    }
    ops.clear();
}

void SecondaryCompositorBootstrap::UpdatePreLoadMapOperation(
    std::size_t slot_index,
    void* closure_before,
    void* closure_after,
    std::int32_t state_after) noexcept {
    if (slot_index >= kMaxSlots || !bindings_.preload_map_tracker.Complete()) {
        return;
    }
    if (slot_index > 0u && !slots_[slot_index].spawned) {
        ReleaseMapLoadOperations(slot_index);
        render_arbiter_.SetMapLoadActive(slot_index, false);
        render_arbiter_.SetMapPassSuspended(slot_index, false);
        ReconcileTargetFrameRate();
        return;
    }

    const std::uint64_t expected_gen = slot_index > 0u ? slots_[slot_index].generation : 0u;
    auto& ops = map_load_operations_[slot_index];
    auto remove_closure = [&](void* target) {
        if (target == nullptr) {
            return;
        }
        std::size_t write = 0u;
        for (std::size_t read = 0u; read < ops.size(); ++read) {
            auto& entry = ops[read];
            void* current = ResolveHandle(entry.weak_closure);
            const bool stale = current == nullptr || (slot_index > 0u && entry.generation != expected_gen);
            if (stale || current == target) {
                FreeHandle(entry.weak_closure);
                continue;
            }
            if (write != read) {
                ops[write] = entry;
            }
            ++write;
        }
        ops.resize(write);
    };

    if (state_after < 0) {
        // PreLoadMap reached a terminal exit (normal, aborted, or exception) after its finally block.
        remove_closure(closure_before);
        if (closure_after != closure_before) {
            remove_closure(closure_after);
        }
    } else if (closure_after != nullptr) {
        if (closure_before != nullptr && closure_before != closure_after) {
            remove_closure(closure_before);
        }
        bool already_tracked = false;
        std::size_t write = 0u;
        for (std::size_t read = 0u; read < ops.size(); ++read) {
            auto& entry = ops[read];
            void* current = ResolveHandle(entry.weak_closure);
            const bool stale = current == nullptr || (slot_index > 0u && entry.generation != expected_gen);
            if (stale) {
                FreeHandle(entry.weak_closure);
                continue;
            }
            if (current == closure_after) {
                already_tracked = true;
            }
            if (write != read) {
                ops[write] = entry;
            }
            ++write;
        }
        ops.resize(write);
        if (!already_tracked) {
            if (const std::uintptr_t weak = AllocCallbackTrackingHandle(closure_after); weak != 0u) {
                ops.push_back({weak, expected_gen});
            }
        }
    }

    render_arbiter_.SetMapLoadActive(slot_index, !ops.empty());
    render_arbiter_.SetMapPassSuspended(slot_index, EvaluateSlotMapPassSuspended(slot_index));
    ReconcileTargetFrameRate();
}

bool SecondaryCompositorBootstrap::EvaluateSlotMapPassSuspended(std::size_t slot_index) noexcept {
    if (slot_index >= kMaxSlots) {
        return false;
    }
    const auto& tracker = bindings_.preload_map_tracker;
    if (!tracker.closure_suspended_field || !bindings_.field_get_value) {
        return false;
    }
    if (slot_index > 0u && !slots_[slot_index].spawned) {
        ReleaseMapLoadOperations(slot_index);
        return false;
    }

    const std::uint64_t expected_gen = slot_index > 0u ? slots_[slot_index].generation : 0u;
    auto& ops = map_load_operations_[slot_index];
    bool any_suspended = false;
    std::size_t write = 0u;
    for (std::size_t read = 0u; read < ops.size(); ++read) {
        auto& entry = ops[read];
        void* closure = ResolveHandle(entry.weak_closure);
        const bool stale = closure == nullptr || (slot_index > 0u && entry.generation != expected_gen);
        if (stale) {
            FreeHandle(entry.weak_closure);
            continue;
        }
        std::uint8_t flag = 0u;
        bindings_.field_get_value(closure, tracker.closure_suspended_field, &flag);
        if (flag != 0u) {
            any_suspended = true;
        }
        if (write != read) {
            ops[write] = entry;
        }
        ++write;
    }
    ops.resize(write);
    return any_suspended;
}

void SecondaryCompositorBootstrap::ObservePreLoadMapStep(
    std::size_t slot_index,
    void* state_machine,
    ServiceCallback step,
    const void* method_info) {
    if (!resolved_ || !IsCurrentThreadMain() || !bindings_.preload_map_tracker.Complete() ||
        state_machine == nullptr) {
        if (step != nullptr) {
            step(state_machine, method_info);
        }
        return;
    }

    if (bindings_.application_get_target_frame_rate != nullptr) {
        render_arbiter_.ObserveBaselineTargetFrameRate(
            bindings_.application_get_target_frame_rate(nullptr));
    }

    struct PreLoadDepthGuard {
        std::size_t& depth;
        explicit PreLoadDepthGuard(std::size_t& d) noexcept : depth(d) { ++depth; }
        ~PreLoadDepthGuard() noexcept { --depth; }
    };

    void* closure_before = ReadPreLoadMapClosure(state_machine);
    auto finalize = [&]() noexcept {
        const std::int32_t state_after = ReadPreLoadMapState(state_machine);
        void* closure_after = ReadPreLoadMapClosure(state_machine);
        UpdatePreLoadMapOperation(slot_index, closure_before, closure_after, state_after);
    };
    try {
        PreLoadDepthGuard depth_guard(preload_map_call_depth_);
        if (step != nullptr) {
            step(state_machine, method_info);
        }
    } catch (...) {
        finalize();
        throw;
    }
    finalize();
}

void SecondaryCompositorBootstrap::HandleApplicationSetTargetFrameRate(
    std::int32_t value,
    SetTargetFrameRateCallback fallback,
    const void* method_info) {
    if (!resolved_ || !IsCurrentThreadMain()) {
        if (fallback != nullptr) {
            fallback(value, method_info);
        }
        return;
    }
    const std::size_t slot = active_context_slot_;
    if (!render_arbiter_.IsTargetFrameRateAuthoritative()) {
        if (slot > 0u && slot < kMaxSlots && slots_[slot].spawned) {
            SyncAuthoritativeFpsFromSlot(slot);
        } else if (visible_slot_ > 0u && visible_slot_ < kMaxSlots && slots_[visible_slot_].spawned) {
            SyncAuthoritativeFpsFromSlot(visible_slot_);
        }
    }
    const bool inside_map_load = preload_map_call_depth_ > 0u;
    const bool accountless = (neutral_host_mode_ && slot == 0u);
    const auto decision = render_arbiter_.RequestTargetFrameRate(
        slot, value, inside_map_load, accountless);
    if (!decision.should_apply) {
        ++render_arbiter_stats_.target_frame_rate_suppressed;
        return;
    }
    if (decision.value != value) {
        ++render_arbiter_stats_.target_frame_rate_restored;
    }
    if (fallback != nullptr) {
        fallback(decision.value, method_info);
    }
}

void SecondaryCompositorBootstrap::SetWindowMinimized(bool minimized) noexcept {
    if (render_arbiter_.IsWindowMinimized() == minimized) {
        return;
    }
    render_arbiter_.SetWindowMinimized(minimized);
    ReconcileTargetFrameRate();
}

void SecondaryCompositorBootstrap::ReconcileTargetFrameRate() noexcept {
    if (!resolved_ || !IsCurrentThreadMain() ||
        bindings_.application_get_target_frame_rate == nullptr) {
        return;
    }
    if (!render_arbiter_.IsTargetFrameRateAuthoritative() &&
        visible_slot_ > 0u && visible_slot_ < kMaxSlots && slots_[visible_slot_].spawned) {
        SyncAuthoritativeFpsFromSlot(visible_slot_);
    }
    SetTargetFrameRateCallback apply_fn = bindings_.application_set_target_frame_rate;
    if (void* tramp = detour_app_set_target_frame_rate_.Trampoline(); tramp != nullptr) {
        std::memcpy(&apply_fn, &tramp, sizeof(apply_fn));
    }
    if (apply_fn == nullptr) {
        return;
    }
    const std::int32_t observed = bindings_.application_get_target_frame_rate(nullptr);
    if (const auto restore = render_arbiter_.ReconcileTargetFrameRate(observed);
        restore.has_value()) {
        apply_fn(*restore, nullptr);
        ++render_arbiter_stats_.target_frame_rate_restored;
    }
}

std::size_t SecondaryCompositorBootstrap::FindSlotByCamera(void* camera) const noexcept {
    if (camera == nullptr) {
        return kMaxSlots;
    }
    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        if (slots_[i].spawned && slots_[i].view.camera_gchandle != 0u &&
            ResolveHandle(slots_[i].view.camera_gchandle) == camera) {
            return i;
        }
    }
    if (primary_camera_gchandle_ != 0u && ResolveHandle(primary_camera_gchandle_) == camera) {
        return 0u;
    }
    if (void* go = UnwrapGameObject(camera);
        go != nullptr && bindings_.game_object_get_scene != nullptr) {
        const std::int32_t scene = bindings_.game_object_get_scene(go, nullptr);
        if (const std::size_t sec_slot = FindSlotByScene(scene); sec_slot > 0u) {
            return sec_slot;
        }
        if (primary_scene_handle_ != 0 && scene == primary_scene_handle_) {
            return 0u;
        }
    }
    return kMaxSlots;
}

void* SecondaryCompositorBootstrap::ResolveLiveMapRenderFeature() noexcept {
    const auto& feature = bindings_.map_render_feature;
    if (!feature.registry || !feature.get_item || !feature.is_active || !feature.set_active ||
        !bindings_.field_static_get_value || !bindings_.runtime_invoke) {
        return nullptr;
    }

    // Read the live dictionary reference first so a graphics pipeline reload that replaces
    // the dictionary invalidates the cached feature without running runtime_invoke every frame.
    void* current_registry = nullptr;
    bindings_.field_static_get_value(feature.registry, &current_registry);
    if (current_registry == nullptr) {
        FreeHandle(cached_map_feature_registry_weak_);
        FreeHandle(cached_map_feature_weak_);
        ++render_arbiter_stats_.map_pass_unavailable;
        return nullptr;
    }

    if (cached_map_feature_registry_weak_ != 0u &&
        ResolveHandle(cached_map_feature_registry_weak_) == current_registry) {
        if (void* cached_pass = ResolveHandle(cached_map_feature_weak_);
            cached_pass != nullptr && (!bindings_.object_is_alive || bindings_.object_is_alive(cached_pass, nullptr))) {
            return cached_pass;
        }
    }

    FreeHandle(cached_map_feature_registry_weak_);
    FreeHandle(cached_map_feature_weak_);

    auto key = feature.key;
    void* args[] = {&key};
    void* error = nullptr;
    ++render_arbiter_stats_.map_pass_lookups;
    void* pass = bindings_.runtime_invoke(feature.get_item, current_registry, args, &error);
    if (error || !pass || (bindings_.object_is_alive && !bindings_.object_is_alive(pass, nullptr))) {
        ++render_arbiter_stats_.map_pass_unavailable;
        return nullptr;
    }

    cached_map_feature_registry_weak_ = AllocCallbackTrackingHandle(current_registry);
    cached_map_feature_weak_ = AllocCallbackTrackingHandle(pass);
    return pass;
}

void SecondaryCompositorBootstrap::ReconcileMapPassForCamera(void* camera) noexcept {
    if (!resolved_ || !IsCurrentThreadMain() || camera == nullptr) {
        return;
    }
    const std::size_t slot = FindSlotByCamera(camera);
    if (slot >= kMaxSlots) {
        return;
    }
    // Keep Unity's native active scene aligned with the rendering camera so RenderSettings
    // (ambient light, skybox, fog) never stays stuck on a hidden session's scene after a
    // background map load created root objects there.
    const std::int32_t target_scene =
        slot == 0u ? primary_scene_handle_ : slots_[slot].view.scene_handle;
    if (target_scene != 0 && target_scene != last_native_active_scene_ &&
        bindings_.scene_manager_set_active_scene != nullptr &&
        bindings_.scene_manager_set_active_scene(target_scene, nullptr)) {
        last_native_active_scene_ = target_scene;
        ++context_switch_profile_.active_scene_syncs;
    }
    if (bindings_.preload_map_tracker.Complete()) {
        render_arbiter_.SetMapLoadActive(slot, !map_load_operations_[slot].empty());
        render_arbiter_.SetMapPassSuspended(slot, EvaluateSlotMapPassSuspended(slot));
    }
    ReconcileTargetFrameRate();
    void* pass = ResolveLiveMapRenderFeature();
    if (pass == nullptr) {
        return;
    }
    const bool desired = render_arbiter_.DesiredMapPassActive(slot);
    const bool current = bindings_.map_render_feature.is_active(pass, nullptr);
    if (desired != current) {
        bindings_.map_render_feature.set_active(pass, desired, nullptr);
        ++render_arbiter_stats_.map_pass_changes;
    }
}

void SecondaryCompositorBootstrap::HandleMapTransition(
    void* service, void* argument, TransitionCallback original, const void* method_info) {
    if (!resolved_ || !IsCurrentThreadMain() || !service || !bindings_.transition_camera_field ||
        !bindings_.transition_view_field) {
        original(service, argument, method_info);
        return;
    }
    void* camera = nullptr;
    bindings_.field_get_value(service, bindings_.transition_camera_field, &camera);
    const auto slot = FindSlotByCameraService(camera);
    ++population_[slot].transition_calls;
    if (!slot) {
        original(service, argument, method_info);
        return;
    }

    // Instantiation and synchronous callbacks use the active scene before the prefab is returned.
    const auto previous = EnterSlotContext(slot);
    ScopedContextGuard guard(this, previous);
    if (previous != slot) ++population_[slot].transition_redirects;
    original(service, argument, method_info);
    if (FindSlotByCameraService(camera) != slot) return;

    void* view = nullptr;
    bindings_.field_get_value(service, bindings_.transition_view_field, &view);
    void* root = UnwrapGameObject(view);
    if (!root) return;
    AttachObjectToSecondaryScene(slot, root);
    const auto& target = slots_[slot].view;
    if (bindings_.game_object_get_scene && bindings_.game_object_get_layer &&
        bindings_.game_object_get_scene(root, nullptr) == target.scene_handle &&
        bindings_.game_object_get_layer(root, nullptr) == target.isolated_layer)
        ++population_[slot].transition_roots_verified;
}

void SecondaryCompositorBootstrap::HandleCameraServiceCtor(
    void* camera_service, void (*fallback)(void*, const void*), const void* method_info) {
    if (fallback != nullptr) {
        fallback(camera_service, method_info);
    }
    if (resolved_ && IsCurrentThreadMain() && camera_service != nullptr &&
        active_context_slot_ > 0u && active_context_slot_ < kMaxSlots &&
        slots_[active_context_slot_].spawned) {
        UpdatePinnedStaticHandle(slots_[active_context_slot_].camera_service_gchandle, camera_service);
    }
}

SecondaryUniTaskReturn* SecondaryCompositorBootstrap::HandleMapRendererLoadCamera(
    SecondaryUniTaskReturn* out_ret, void* map_renderer, void* camera,
    SecondaryUniTaskReturn* (*fallback)(SecondaryUniTaskReturn*, void*, void*, const void*),
    const void* method_info) {
    std::uintptr_t prev_token = CurrentContextToken();
    void* target_camera = camera;
    if (resolved_ && IsCurrentThreadMain() && map_renderer != nullptr) {
        std::size_t slot = FindSlotByMapRenderer(map_renderer);
        if (slot == 0u && active_context_slot_ > 0u) {
            TryCaptureSlotMapRenderer(active_context_slot_, map_renderer);
            slot = active_context_slot_;
        }
        if (slot > 0u && slot < kMaxSlots && slots_[slot].spawned) {
            prev_token = EnterSlotContext(slot);
            if (void* slot_cam = ResolveHandle(slots_[slot].view.camera_gchandle)) {
                target_camera = slot_cam;
            }
        }
    }
    ScopedContextGuard guard(this, prev_token);
    SecondaryUniTaskReturn* ret =
        fallback != nullptr ? fallback(out_ret, map_renderer, target_camera, method_info) : out_ret;
    if (active_context_slot_ > 0u) {
        AttachSecondaryMapRoots(active_context_slot_, map_renderer);
    }
    return ret;
}

void SecondaryCompositorBootstrap::ClearMapEnvironmentSnapshot(std::size_t slot_index) noexcept {
    map_env_store_.ClearSnapshot(slot_index, [this](std::uintptr_t& handle) noexcept {
        FreeHandle(handle);
    });
}

template <class Fill>
bool SecondaryCompositorBootstrap::ShouldForwardShaderWrite(Fill fill) {
    if (!IsCurrentThreadMain() || !environment_capture_.owner) return true;
    const auto capture = environment_capture_;
    const auto owner = *capture.owner;
    if (!IsContextTokenValid(owner)) return false;
    ShaderEnvEntry entry{};
    if (fill(entry)) {
        if (!IsContextTokenValid(owner)) {
            FreeHandle(entry.texture_weak_gchandle);
            return false;
        }
        try {
            map_env_store_.RecordProperty(DecodeContextSlot(owner), entry);
        } catch (...) {
            FreeHandle(entry.texture_weak_gchandle);
            throw;
        }
    }
    if (!capture.forward) ++render_arbiter_stats_.map_environment_suppressed;
    return capture.forward;
}

void SecondaryCompositorBootstrap::HandleShaderSetGlobalFloatId(
    std::int32_t name_id, float value, ShaderSetFloatIdCallback fallback, const void* method_info) {
    // Synchronization takes precedence only for numeric float properties.
    if (IsCurrentThreadMain() && sync_time_capture_.owner) {
        const auto owner = *sync_time_capture_.owner;
        if (!IsContextTokenValid(owner)) return;
        map_env_store_.SetSyncTime(DecodeContextSlot(owner), SlotSyncTime{true, name_id, value});
        if (!sync_time_capture_.forward) {
            ++render_arbiter_stats_.map_sync_time_suppressed;
        } else if (fallback) {
            fallback(name_id, value, method_info);
        }
        return;
    }
    if (!ShouldForwardShaderWrite([&](ShaderEnvEntry& entry) {
        entry.kind = ShaderEnvEntry::Kind::Float;
        entry.name_id = name_id;
        entry.float_value = value;
        return true;
    })) return;
    if (fallback != nullptr) {
        fallback(name_id, value, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleShaderSetGlobalFloatName(
    void* name_str, float value, ShaderSetFloatNameCallback fallback, const void* method_info) {
    if (!ShouldForwardShaderWrite([&](ShaderEnvEntry& entry) {
        if (!name_str || !bindings_.shader_property_to_id) return false;
        entry.kind = ShaderEnvEntry::Kind::Float;
        entry.name_id = bindings_.shader_property_to_id(name_str, nullptr);
        entry.float_value = value;
        return true;
    })) return;
    if (fallback != nullptr) {
        fallback(name_str, value, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleShaderSetGlobalVectorId(
    std::int32_t name_id, const ShaderVec4* value, ShaderSetVec4Callback fallback, const void* method_info) {
    if (!ShouldForwardShaderWrite([&](ShaderEnvEntry& entry) {
        if (!value) return false;
        entry.kind = ShaderEnvEntry::Kind::Vector;
        entry.name_id = name_id;
        entry.vec4_value = *value;
        return true;
    })) return;
    if (fallback != nullptr) {
        fallback(name_id, value, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleShaderSetGlobalColorId(
    std::int32_t name_id, const ShaderVec4* value, ShaderSetVec4Callback fallback, const void* method_info) {
    if (!ShouldForwardShaderWrite([&](ShaderEnvEntry& entry) {
        if (!value) return false;
        entry.kind = ShaderEnvEntry::Kind::Color;
        entry.name_id = name_id;
        entry.vec4_value = *value;
        return true;
    })) return;
    if (fallback != nullptr) {
        fallback(name_id, value, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleShaderSetGlobalMatrixId(
    std::int32_t name_id, const ShaderMat4* value, ShaderSetMat4Callback fallback, const void* method_info) {
    if (!ShouldForwardShaderWrite([&](ShaderEnvEntry& entry) {
        if (!value) return false;
        entry.kind = ShaderEnvEntry::Kind::Matrix;
        entry.name_id = name_id;
        entry.mat4_value = *value;
        return true;
    })) return;
    if (fallback != nullptr) {
        fallback(name_id, value, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleShaderSetGlobalTextureId(
    std::int32_t name_id, void* texture, ShaderSetTextureCallback fallback, const void* method_info) {
    if (!ShouldForwardShaderWrite([&](ShaderEnvEntry& entry) {
        entry.kind = ShaderEnvEntry::Kind::Texture;
        entry.name_id = name_id;
        if (texture) entry.texture_weak_gchandle = AllocCallbackTrackingHandle(texture);
        return true;
    })) return;
    if (fallback != nullptr) {
        fallback(name_id, texture, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleShaderSetKeyword(
    const std::uint32_t* keyword, bool value, ShaderSetKeywordCallback fallback, const void* method_info) {
    if (!ShouldForwardShaderWrite([&](ShaderEnvEntry& entry) {
        if (!keyword) return false;
        entry.kind = ShaderEnvEntry::Kind::Keyword;
        entry.keyword_index = *keyword;
        entry.bool_value = value;
        return true;
    })) return;
    if (fallback != nullptr) {
        fallback(keyword, value, method_info);
    }
}

bool SecondaryCompositorBootstrap::ReplayMapEnvironmentForSlot(std::size_t slot_index) {
    if (!resolved_ || !IsCurrentThreadMain() || slot_index >= kMaxSlots) {
        return false;
    }
    if (slot_index > 0u && !slots_[slot_index].spawned) {
        return false;
    }
    const auto owner = EncodeContextToken(slot_index, slots_[slot_index].generation);
    const auto& snapshot = map_env_store_.SnapshotOf(slot_index);
    const auto sync_time = map_env_store_.SyncTimeOf(slot_index);
    if (snapshot.empty() && !sync_time.captured) {
        return false;
    }

    auto resolve_trampoline = [](const SessionMethodDetour& detour, auto fallback_fn) {
        using Fn = decltype(fallback_fn);
        Fn fn = fallback_fn;
        if (void* tramp = detour.Trampoline(); tramp != nullptr) {
            std::memcpy(&fn, &tramp, sizeof(fn));
        }
        return fn;
    };

    const auto set_float = resolve_trampoline(detour_shader_set_global_float_id_, bindings_.shader_set_global_float_id);
    const auto set_vec = resolve_trampoline(
        detour_shader_set_global_vector_id_,
        reinterpret_cast<ShaderSetVec4Callback>(bindings_.shader_set_global_vector_id));
    const auto set_color = resolve_trampoline(
        detour_shader_set_global_color_id_,
        reinterpret_cast<ShaderSetVec4Callback>(bindings_.shader_set_global_color_id));
    const auto set_mat = resolve_trampoline(
        detour_shader_set_global_matrix_id_,
        reinterpret_cast<ShaderSetMat4Callback>(bindings_.shader_set_global_matrix_id));
    const auto set_tex = resolve_trampoline(detour_shader_set_global_texture_id_, bindings_.shader_set_global_texture_id);
    const auto set_kw = resolve_trampoline(detour_shader_set_keyword_, bindings_.shader_set_keyword);

    // Replay captured global GPU shader properties directly via UnityEngine.Shader trampolines
    // because Dofus clears MapRenderer's temporary MapData dictionary one frame after load.
    try {
        std::uint64_t replayed_props = 0u;
        // A setter can retire the owner and clear the snapshot before returning.
        for (std::size_t i = 0u; i < snapshot.size(); ++i) {
            const auto entry = snapshot[i];
            switch (entry.kind) {
                case ShaderEnvEntry::Kind::Float:
                    if (set_float != nullptr) {
                        set_float(entry.name_id, entry.float_value, nullptr);
                        ++replayed_props;
                    }
                    break;
                case ShaderEnvEntry::Kind::Vector:
                    if (set_vec != nullptr) {
                        set_vec(entry.name_id, &entry.vec4_value, nullptr);
                        ++replayed_props;
                    }
                    break;
                case ShaderEnvEntry::Kind::Color:
                    if (set_color != nullptr) {
                        set_color(entry.name_id, &entry.vec4_value, nullptr);
                        ++replayed_props;
                    }
                    break;
                case ShaderEnvEntry::Kind::Matrix:
                    if (set_mat != nullptr) {
                        set_mat(entry.name_id, &entry.mat4_value, nullptr);
                        ++replayed_props;
                    }
                    break;
                case ShaderEnvEntry::Kind::Texture:
                    if (set_tex != nullptr) {
                        void* tex = ResolveHandle(entry.texture_weak_gchandle);
                        if (tex != nullptr && bindings_.object_is_alive != nullptr &&
                            !bindings_.object_is_alive(tex, nullptr)) {
                            tex = nullptr;
                        }
                        if (!IsContextTokenValid(owner)) return false;
                        set_tex(entry.name_id, tex, nullptr);
                        ++replayed_props;
                    }
                    break;
                case ShaderEnvEntry::Kind::Keyword:
                    if (set_kw != nullptr) {
                        const std::uint32_t kw = entry.keyword_index;
                        set_kw(&kw, entry.bool_value, nullptr);
                        ++replayed_props;
                    }
                    break;
            }
            if (!IsContextTokenValid(owner)) return false;
        }
        if (sync_time.captured && set_float != nullptr) {
            set_float(sync_time.shader_id, sync_time.offset, nullptr);
            if (!IsContextTokenValid(owner)) return false;
            ++render_arbiter_stats_.map_sync_time_replayed;
            ++replayed_props;
        }
        render_arbiter_stats_.map_environment_properties_replayed += replayed_props;
        return replayed_props > 0u;
    } catch (...) {
        ++render_arbiter_stats_.map_environment_failed;
        return false;
    }
}

void SecondaryCompositorBootstrap::HandleMapRendererApplyEnvironment(
    void* map_renderer, ServiceCallback fallback, const void* method_info) {
    if (!resolved_ || !IsCurrentThreadMain() || map_renderer == nullptr) {
        if (fallback != nullptr) {
            fallback(map_renderer, method_info);
        }
        return;
    }

    ++render_arbiter_stats_.map_environment_observed;
    std::size_t slot = FindSlotByMapRenderer(map_renderer);
    if (slot == 0u && bindings_.map_renderer_root_object_field != nullptr &&
        bindings_.field_get_value != nullptr && bindings_.game_object_get_scene != nullptr) {
        void* root_go = nullptr;
        bindings_.field_get_value(map_renderer, bindings_.map_renderer_root_object_field, &root_go);
        if (root_go != nullptr && (!bindings_.object_is_alive || bindings_.object_is_alive(root_go, nullptr))) {
            const std::size_t scene_slot = FindSlotByScene(bindings_.game_object_get_scene(root_go, nullptr));
            if (scene_slot > 0u) {
                slot = scene_slot;
            }
        }
    }
    if (slot == 0u && active_context_slot_ > 0u && active_context_slot_ < kMaxSlots &&
        slots_[active_context_slot_].spawned &&
        ResolveHandle(primary_map_renderer_gchandle_) != map_renderer) {
        slot = active_context_slot_;
    }
    TryCaptureSlotMapRenderer(slot, map_renderer);

    ClearMapEnvironmentSnapshot(slot);
    RunShaderCapture(ShaderSource::Environment, slot, map_renderer, fallback, method_info);
}

void SecondaryCompositorBootstrap::RunShaderCapture(
    ShaderSource kind, std::size_t slot, void* source, ServiceCallback fallback, const void* method_info) {
    const bool forward_live = render_arbiter_.ShouldForwardMapEnvironmentWrite(slot);
    auto& capture = kind == ShaderSource::Environment ? environment_capture_ : sync_time_capture_;
    struct RestoreCapture {
        ShaderCapture& target;
        ShaderCapture previous;
        ~RestoreCapture() noexcept { target = previous; }
    };
    {
        ScopedContextGuard context(this, EnterSlotContext(slot));
        if (active_context_slot_ != slot) return;
        const auto owner = CurrentContextToken();
        RestoreCapture restore{capture, capture};
        capture = {owner, forward_live};
        if (fallback) fallback(source, method_info);
        if (!IsContextTokenValid(owner)) return;
    }
    const std::uint64_t env_sig = map_env_store_.ComputeSignature(
        slot, [this](std::uintptr_t h) noexcept { return ResolveHandle(h); });
    render_arbiter_.RecordMapEnvironmentApplied(slot, forward_live, env_sig);
    if (kind == ShaderSource::Environment && !forward_live) {
        try {
            SyncPostProcessVolumes();
        } catch (...) {
        }
    }
}

std::size_t SecondaryCompositorBootstrap::FindSlotByShaderFrequencyManager(void* freq_manager) const noexcept {
    if (freq_manager == nullptr) {
        return 0u;
    }
    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        if (slots_[i].spawned && ResolveHandle(slots_[i].shader_freq_manager_gchandle) == freq_manager) {
            return i;
        }
    }
    return 0u;
}

void SecondaryCompositorBootstrap::HandleShaderFrequencySynchronize(
    void* freq_manager, ServiceCallback fallback, const void* method_info) {
    if (!resolved_ || !IsCurrentThreadMain() || freq_manager == nullptr) {
        if (fallback != nullptr) {
            fallback(freq_manager, method_info);
        }
        return;
    }

    ++render_arbiter_stats_.map_sync_time_observed;
    std::size_t slot = FindSlotByShaderFrequencyManager(freq_manager);
    if (slot == 0u && active_context_slot_ > 0u && active_context_slot_ < kMaxSlots &&
        slots_[active_context_slot_].spawned &&
        ResolveHandle(primary_shader_freq_manager_gchandle_) != freq_manager) {
        slot = active_context_slot_;
        UpdatePinnedStaticHandle(slots_[slot].shader_freq_manager_gchandle, freq_manager);
    } else if (slot == 0u) {
        if (visible_slot_ > 0u) {
            ++render_arbiter_stats_.map_sync_time_neutral;
        } else {
            UpdatePinnedStaticHandle(primary_shader_freq_manager_gchandle_, freq_manager);
        }
    }

    RunShaderCapture(ShaderSource::SyncTime, slot, freq_manager, fallback, method_info);
}

}  // namespace single_window::adapters::sessions::dofus
