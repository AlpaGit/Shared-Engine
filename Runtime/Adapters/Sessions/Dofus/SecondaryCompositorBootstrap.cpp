#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/ScopedContextGuard.h"

#include <utility>

namespace single_window::adapters::sessions::dofus {

SecondaryCompositorBootstrap::SecondaryCompositorBootstrap(
    void* game_assembly_module,
    SecondaryCompositorTargetSymbols targets) noexcept
    : game_assembly_module_(game_assembly_module),
      targets_(std::move(targets)) {
    render_arbiter_.SetVisibleContext(0u);
}

SecondaryCompositorBootstrap::SecondaryCompositorBootstrap(
    SecondaryCompositorBindings bindings) noexcept
    : bindings_(bindings),
      resolved_(bindings.CoreBindingsComplete()),
      owner_thread_id_(CurrentOsThreadId()) {
    render_arbiter_.SetVisibleContext(0u);
}

SecondaryCompositorBootstrap::~SecondaryCompositorBootstrap() {
    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        DestroySecondaryCompositor(i);
    }
    ReleaseActionOwner(0);
    FreeHandle(initial_input_bus_);
    UninstallHooks();
    FreeHandle(primary_compositor_gchandle_);
    FreeHandle(primary_bus_gchandle_);
    FreeHandle(primary_window_title_service_gchandle_);
    FreeHandle(primary_window_title_str_gchandle_);
    FreeHandle(primary_zaap_link_gchandle_);
    FreeHandle(primary_layers_list_gchandle_);
    for (auto& h : primary_layer_gchandles_) {
        FreeHandle(h);
    }
    FreeHandle(primary_map_renderer_gchandle_);
    FreeHandle(primary_shader_freq_manager_gchandle_);
    FreeHandle(cached_map_feature_registry_weak_);
    FreeHandle(cached_map_feature_weak_);
    FreeHandle(cursor_all_layers_array_gchandle_);
    for (std::size_t i = 0u; i < kMaxSlots; ++i) {
        ReleaseMapLoadOperations(i);
        ClearMapEnvironmentSnapshot(i);
        map_env_store_.ResetSyncTime(i);
    }
    for (auto& h : post_process_weak_volumes_) {
        FreeHandle(h);
    }
    post_process_hidden_by_arbiter_.fill(false);
    ReleaseAllTrackedDelegateCallbacks();
    ReleaseAllTrackedTweens();
    ReleaseAllTrackedUniTaskRunners();
    ReleasePendingEntityPopulations();
    ReleaseAllDeferredAnimatedAssets();
    ReleasePrimaryStaticIsolation();
}

void* SecondaryCompositorBootstrap::ResolveHandle(std::uintptr_t gchandle) const noexcept {
    if (gchandle == 0u || bindings_.gchandle_get_target == nullptr) {
        return nullptr;
    }
    return bindings_.gchandle_get_target(gchandle);
}

void SecondaryCompositorBootstrap::FreeHandle(std::uintptr_t& gchandle) noexcept {
    if (gchandle != 0u && bindings_.gchandle_free != nullptr) {
        bindings_.gchandle_free(gchandle);
    }
    gchandle = 0u;
}

bool SecondaryCompositorBootstrap::IsCurrentThreadMain() const noexcept {
    return owner_thread_id_ == 0u || CurrentOsThreadId() == owner_thread_id_;
}

void SecondaryCompositorBootstrap::RegisterPrimaryCompositor(
    void* primary_compositor,
    std::uintptr_t primary_camera_gchandle) noexcept {
    if (!resolved_ || primary_compositor == nullptr) {
        return;
    }
    if (owner_thread_id_ == 0u) {
        owner_thread_id_ = CurrentOsThreadId();
    }
    if (primary_camera_gchandle != 0u) {
        primary_camera_gchandle_ = primary_camera_gchandle;
    }
    if (ResolveHandle(primary_compositor_gchandle_) == primary_compositor) {
        return;
    }
    FreeHandle(primary_compositor_gchandle_);
    FreeHandle(primary_bus_gchandle_);
    primary_compositor_gchandle_ = bindings_.gchandle_new(primary_compositor, false);
    void* bus = nullptr;
    bindings_.field_get_value(primary_compositor, bindings_.compositor_bus_field, &bus);
    if (initial_input_bus_) {
        if (ResolveHandle(initial_input_bus_) != bus) ReleaseActionOwner(0);
        FreeHandle(initial_input_bus_);
    }
    if (bus != nullptr) {
        primary_bus_gchandle_ = bindings_.gchandle_new(bus, false);
    }
    EnsurePrimaryStaticsCaptured();
}

bool SecondaryCompositorBootstrap::SpawnSecondaryCompositor(
    std::size_t slot_index,
    const SecondarySlotViewBinding& view_binding,
    std::string* failure_detail) {
    auto fail = [&](const char* msg) -> bool {
        if (failure_detail != nullptr) {
            *failure_detail = msg;
        }
        return false;
    };

    if (!resolved_) {
        return fail("SecondaryCompositorBootstrap not resolved.");
    }
    if (slot_index == 0u || slot_index >= kMaxSlots) {
        return fail("Invalid secondary slot index.");
    }
    if (slots_[slot_index].spawned) {
        return fail("Secondary slot already spawned.");
    }
    if (view_binding.scene_handle == 0 || view_binding.zaap_link_gchandle == 0u ||
        view_binding.camera_gchandle == 0u || view_binding.ui_object_gchandle == 0u ||
        view_binding.ui_document_gchandle == 0u) {
        return fail("Incomplete SecondarySlotViewBinding.");
    }

    if (!EnsurePrimaryStaticsCaptured()) {
        return fail("Primary context is unavailable.");
    }
    bg_ui_deferral_.ResetSlot(slot_index);

    // Create inactive GameObject so we can register its GameCompositor handle BEFORE Awake() runs.
    void* go = bindings_.object_new(bindings_.game_object_class);
    if (go == nullptr) {
        return fail("Failed to allocate secondary compositor GameObject.");
    }
    const std::string go_name = "SingleWindowCompositor_Slot" + std::to_string(slot_index + 1u);
    void* il2cpp_name = bindings_.string_new(go_name.c_str());
    void* ctor_args[1]{il2cpp_name};
    void* exc = nullptr;
    bindings_.runtime_invoke(bindings_.game_object_ctor, go, ctor_args, &exc);
    if (exc != nullptr) {
        return fail("GameObject(.ctor) threw an exception.");
    }

    bindings_.game_object_set_active(go, false, nullptr);

    const void* comp_type = bindings_.class_get_type(bindings_.game_compositor_class);
    void* comp_sys_type = comp_type ? bindings_.type_get_object(comp_type) : nullptr;
    if (comp_sys_type == nullptr) {
        bindings_.object_destroy(go, nullptr);
        return fail("Failed to resolve System.Type for secondary compositor.");
    }

    void* comp_obj = bindings_.game_object_add_component(go, comp_sys_type, nullptr);
    if (comp_obj == nullptr) {
        bindings_.object_destroy(go, nullptr);
        return fail("AddComponent for secondary compositor returned null.");
    }

    const std::uintptr_t go_handle = bindings_.gchandle_new(go, true);
    const std::uintptr_t comp_handle = bindings_.gchandle_new(comp_obj, true);
    if (go_handle == 0u || comp_handle == 0u) {
        std::uintptr_t h1 = go_handle;
        std::uintptr_t h2 = comp_handle;
        FreeHandle(h1);
        FreeHandle(h2);
        bindings_.object_destroy(go, nullptr);
        return fail("Failed to pin 64-bit GC handles for secondary compositor.");
    }

    auto& slot = slots_[slot_index];
    population_[slot_index] = {};
    slot = {};
    slot.generation = next_slot_generation_++;
    slot.compositor_go_gchandle = go_handle;
    slot.compositor_gchandle = comp_handle;
    slot.view = view_binding;

    // Finish fallible allocation before publishing the slot or touching the active context.
    if (!EnsureSlotStaticIsolationPrepared(slot_index)) {
        DestroySecondaryCompositor(slot_index);
        return fail("static_isolation_prepare_failed");
    }
    if (!EnsureSlotLayersCloned(slot_index)) {
        DestroySecondaryCompositor(slot_index);
        return fail("ui_layers_clone_failed");
    }
    // Concurrent sessions can exceed DOTween's default 200-tweener capacity during loading/combat.
    if (!dotween_capacity_configured_ && bindings_.dotween_set_capacity != nullptr) {
        bindings_.dotween_set_capacity(1000, 125, nullptr);
        dotween_capacity_configured_ = true;
    }
    slot.spawned = true;
    InvalidatePanelCaches(slot_index);

    // Keep compositor host GameObject alive across scene operations; DestroySecondaryCompositor cleans it up.
    bindings_.object_dont_destroy_on_load(go, nullptr);

    // Activate GameCompositor strictly inside this slot's isolated context so Awake() and
    // synchronous initialization steps immediately observe Account N's Scene, Camera, UIDocument,
    // ZaapLink, UI layers, and CachedDataService flags.
    const std::uintptr_t prev_token = EnterCompositorContext(comp_obj);
    {
        ScopedContextGuard guard(this, prev_token);
        bindings_.game_object_set_active(go, true, nullptr);
        TryCaptureSlotBus(slot_index, comp_obj);
    }

    return true;
}

bool SecondaryCompositorBootstrap::PollSecondaryCompositorRunning(
    std::size_t slot_index,
    void** out_compositor_instance) noexcept {
    if (out_compositor_instance != nullptr) {
        *out_compositor_instance = nullptr;
    }
    if (!resolved_ || slot_index == 0u || slot_index >= kMaxSlots) {
        return false;
    }
    auto& slot = slots_[slot_index];
    if (!slot.spawned || slot.quit_intercepted) {
        return false;
    }
    void* comp = ResolveHandle(slot.compositor_gchandle);
    if (comp == nullptr) {
        return false;
    }
    TryCaptureSlotBus(slot_index, comp);
    std::uint8_t running = 0u;
    bindings_.field_get_value(comp, bindings_.compositor_running_field, &running);
    slot.compositor_running = (running != 0u);
    if (slot.compositor_running && slot.event_bus_gchandle != 0u) {
        if (out_compositor_instance != nullptr) {
            *out_compositor_instance = comp;
        }
        return true;
    }
    return false;
}

bool SecondaryCompositorBootstrap::DestroySecondaryCompositor(std::size_t slot_index) noexcept {
    if (slot_index == 0u || slot_index >= kMaxSlots) {
        return false;
    }
    auto& slot = slots_[slot_index];
    if (!slot.spawned && slot.compositor_go_gchandle == 0u && slot.compositor_gchandle == 0u &&
        slot.event_bus_gchandle == 0u && slot.ui_layers_list_gchandle == 0u) {
        return true;
    }

    // Detach the visible owner before discarding its pipeline state.
    if (visible_slot_ == slot_index) {
        visible_slot_ = 0u;
    }
    if (pending_focus_request_token_ && DecodeContextSlot(*pending_focus_request_token_) == slot_index) {
        pending_focus_request_token_.reset();
    }
    bg_ui_deferral_.ResetSlot(slot_index);

    // Disable this slot's PostProcess Volume and run GameObject OnDisable inside the
    // closing slot's own static context so teardown never mutates another active account.
    if (void* volume = ResolveHandle(post_process_weak_volumes_[slot_index]);
        volume != nullptr &&
        (!bindings_.object_is_alive || bindings_.object_is_alive(volume, nullptr)) &&
        bindings_.behaviour_set_enabled != nullptr) {
        ScopedContextGuard guard(this, EnterSlotContext(slot_index));
        try {
            if (!bindings_.behaviour_get_enabled || bindings_.behaviour_get_enabled(volume, nullptr)) {
                bindings_.behaviour_set_enabled(volume, false, nullptr);
            }
        } catch (...) {
        }
    }

    if (void* go = ResolveHandle(slot.compositor_go_gchandle);
        go != nullptr && (!bindings_.object_is_alive || bindings_.object_is_alive(go, nullptr))) {
        ScopedContextGuard guard(this, EnterSlotContext(slot_index));
        try {
            if (bindings_.game_object_set_active != nullptr) {
                bindings_.game_object_set_active(go, false, nullptr);
            }
            if (bindings_.object_destroy != nullptr) {
                bindings_.object_destroy(go, nullptr);
            }
        } catch (...) {
        }
    }

    if (active_context_slot_ == slot_index) {
        SwitchStaticContext(slot_index, 0u);
    }
    // Restore the primary native active scene before UnloadSceneAsync can target this slot's scene.
    if (last_native_active_scene_ != 0 && last_native_active_scene_ == slot.view.scene_handle) {
        if (bindings_.scene_manager_set_active_scene && primary_scene_handle_ != 0 &&
            bindings_.scene_manager_set_active_scene(primary_scene_handle_, nullptr)) {
            last_native_active_scene_ = primary_scene_handle_;
        } else {
            last_native_active_scene_ = 0;
        }
    }
    ReleaseActionOwner(slot_index);
    ReleaseMapLoadOperations(slot_index);
    ReleaseDeferredSkins(slot_index);
    ReleasePendingEntityPopulations(slot_index);
    live_animated_assets_frame_ = -1;
    InvalidatePanelCaches(slot_index);

    FreeHandle(slot.compositor_go_gchandle);
    FreeHandle(slot.compositor_gchandle);
    FreeHandle(slot.event_bus_gchandle);
    FreeHandle(slot.camera_service_gchandle);
    FreeHandle(slot.window_title_service_gchandle);
    FreeHandle(slot.window_title_str_gchandle);
    FreeHandle(slot.ui_tracker_doc_gchandle);
    FreeHandle(slot.ui_tracker_root_gchandle);
    FreeHandle(slot.ui_layers_list_gchandle);
    for (auto& h : slot.ui_layer_gchandles) {
        FreeHandle(h);
    }
    FreeHandle(slot.weak_minimap);
    FreeHandle(slot.weak_widget_manager);
    FreeHandle(slot.weak_options_service);
    for (auto& h : slot.weak_option_containers) {
        FreeHandle(h);
    }
    FreeHandle(slot.map_renderer_gchandle);
    FreeHandle(slot.shader_freq_manager_gchandle);
    ReleaseSlotStaticIsolation(slot_index);
    FreeHandle(post_process_weak_volumes_[slot_index]);
    post_process_hidden_by_arbiter_[slot_index] = false;
    ClearMapEnvironmentSnapshot(slot_index);
    map_env_store_.ResetSyncTime(slot_index);
    render_arbiter_.ResetContext(slot_index);
    relogin_wait_guards_[slot_index].Reset();
    population_[slot_index] = {};
    slot = {};
    if (!HasSecondarySlotSpawned() && live_asset_guard_.DeferredCount() > 0u) {
        PrepareLiveAnimatedAssets(true);
        PurgeDeferredAnimatedAssets(false);
    }
    return true;
}

SecondaryCompositorSlotSnapshot SecondaryCompositorBootstrap::InspectSlot(
    std::size_t slot_index) const noexcept {
    SecondaryCompositorSlotSnapshot snap{};
    if (slot_index == 0u || slot_index >= kMaxSlots) {
        return snap;
    }
    const auto& slot = slots_[slot_index];
    snap.spawned = slot.spawned;
    snap.compositor_running = slot.compositor_running;
    snap.bus_bound = slot.event_bus_gchandle != 0u;
    snap.layers_cloned = slot.layers_cloned;
    snap.quit_intercepted = slot.quit_intercepted;
    snap.compositor_instance = ResolveHandle(slot.compositor_gchandle);
    snap.event_bus_instance = ResolveHandle(slot.event_bus_gchandle);
    return snap;
}

void SecondaryCompositorBootstrap::HandleLocalizedInit(
    void (*fallback)(const void*), const void* method_info) {
    if (IsCurrentThreadMain() && active_context_slot_ > 0u) {
        return;
    }
    if (fallback != nullptr) {
        fallback(method_info);
    }
}

SecondaryUniTaskReturn* SecondaryCompositorBootstrap::HandleDataCenterLoadData(
    SecondaryUniTaskReturn* out_ret,
    SecondaryUniTaskReturn* (*fallback)(SecondaryUniTaskReturn*, const void*),
    const void* method_info) {
    if (IsCurrentThreadMain() && active_context_slot_ > 0u) {
        if (out_ret != nullptr) {
            *out_ret = {};
        }
        return out_ret;
    }
    return fallback != nullptr ? fallback(out_ret, method_info) : out_ret;
}

void SecondaryCompositorBootstrap::HandleDataCenterLoadPhase(
    std::int32_t phase,
    void (*fallback)(std::int32_t, const void*),
    const void* method_info) {
    if (IsCurrentThreadMain() && active_context_slot_ > 0u) {
        return;
    }
    if (fallback != nullptr) {
        fallback(phase, method_info);
    }
}

SecondaryUniTaskReturn* SecondaryCompositorBootstrap::HandleLauncherConnect(
    SecondaryUniTaskReturn* out_ret,
    SecondaryUniTaskReturn* (*fallback)(SecondaryUniTaskReturn*, const void*),
    const void* method_info) {
    if (IsCurrentThreadMain() && active_context_slot_ > 0u && active_context_slot_ < kMaxSlots) {
        // Never fall through to LauncherConnection.Connect() in a secondary context, because
        // the stock method reads Account 1's ZAAP_* process environment variables.
        if (out_ret != nullptr) {
            *out_ret = {};
        }
        return out_ret;
    }
    return fallback != nullptr ? fallback(out_ret, method_info) : out_ret;
}

void SecondaryCompositorBootstrap::HandleLauncherDisconnect(
    void (*fallback)(const void*), const void* method_info) {
    if (IsCurrentThreadMain() && active_context_slot_ > 0u) {
        // Secondary ZaapLink lifetime is explicitly owned by SingleWindowLiveHost / ZaapBootstrapBackend.
        return;
    }
    if (fallback != nullptr) {
        fallback(method_info);
    }
}

void SecondaryCompositorBootstrap::HandleApplicationQuit(
    void (*fallback)(const void*), const void* method_info) {
    if (IsCurrentThreadMain() && active_context_slot_ > 0u && active_context_slot_ < kMaxSlots) {
        // Prevent a secondary session failure from terminating the primary Unity host process.
        slots_[active_context_slot_].quit_intercepted = true;
        return;
    }
    if (fallback != nullptr) {
        fallback(method_info);
    }
}

const char* SecondaryCompositorBootstrap::StateMachineOwnerKindName(std::size_t kind) noexcept {
    switch (static_cast<StateMachineOwnerKind>(kind)) {
        case StateMachineOwnerKind::None: return "None";
        case StateMachineOwnerKind::Compositor: return "Compositor";
        case StateMachineOwnerKind::EventBus: return "EventBus";
        case StateMachineOwnerKind::ViewHub: return "ViewHub";
        case StateMachineOwnerKind::MapService: return "MapService";
        case StateMachineOwnerKind::MapRenderer: return "MapRenderer";
        case StateMachineOwnerKind::CameraService: return "CameraService";
        case StateMachineOwnerKind::PreviewInline: return "PreviewInline";
        case StateMachineOwnerKind::MinimapFilter: return "MinimapFilter";
    }
    return "Unknown";
}

}  // namespace single_window::adapters::sessions::dofus
