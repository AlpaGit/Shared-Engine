#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/ScopedContextGuard.h"

#include <cstring>

namespace single_window::adapters::sessions::dofus {

void SecondaryCompositorBootstrap::HandleNativeCompositorAwake(
    void* self, const void* method_info) {
    const std::uintptr_t prev_token = EnterCompositorContext(self);
    ScopedContextGuard guard(this, prev_token);
    if (void* tramp = detour_compositor_awake_.Trampoline(); tramp != nullptr) {
        using Fn = void (*)(void*, const void*);
        Fn orig = nullptr;
        std::memcpy(&orig, &tramp, sizeof(orig));
        orig(self, method_info);
    }
    if (active_context_slot_ > 0u) {
        TryCaptureSlotBus(active_context_slot_, self);
    }
}

std::size_t SecondaryCompositorBootstrap::ComputeStateMachineThisOffset(
    std::size_t il2cpp_field_offset,
    bool is_valuetype) noexcept {
    constexpr std::size_t kIl2CppObjectHeaderBytes = 2u * sizeof(void*);
    if (is_valuetype && il2cpp_field_offset >= kIl2CppObjectHeaderBytes) {
        return il2cpp_field_offset - kIl2CppObjectHeaderBytes;
    }
    return il2cpp_field_offset;
}

void* SecondaryCompositorBootstrap::ReadStateMachineThis(
    void* state_machine,
    void* this_field,
    bool is_valuetype,
    std::size_t unboxed_offset) const noexcept {
    if (state_machine == nullptr) {
        return nullptr;
    }
    void* owner = nullptr;
    if (is_valuetype) {
        std::memcpy(
            &owner,
            static_cast<const std::uint8_t*>(state_machine) + unboxed_offset,
            sizeof(owner));
    } else if (this_field != nullptr && bindings_.field_get_value != nullptr) {
        bindings_.field_get_value(state_machine, this_field, &owner);
    }
    return owner;
}

void SecondaryCompositorBootstrap::HandleNativeStateMachineMoveNext(
    std::size_t idx, void* state_machine, const void* method_info) {
    if (idx >= state_machine_hook_count_) {
        return;
    }
    const auto& hook = state_machine_hooks_[idx];
    if (hook.owner_kind == StateMachineOwnerKind::PreviewInline) {
        using Fn = void (*)(void*, const void*);
        Fn orig = nullptr;
        if (void* tramp = hook.detour.Trampoline(); tramp != nullptr) {
            std::memcpy(&orig, &tramp, sizeof(orig));
        }
        HandlePreviewInlineStep(state_machine, orig, method_info);
        return;
    }
    void* owner = ReadStateMachineThis(
        state_machine, hook.this_field, hook.is_valuetype, hook.unboxed_this_offset);

    std::uintptr_t prev_token = CurrentContextToken();
    if (owner != nullptr) {
        switch (hook.owner_kind) {
            case StateMachineOwnerKind::Compositor:
                prev_token = EnterCompositorContext(owner);
                break;
            case StateMachineOwnerKind::EventBus:
                prev_token = EnterBusContext(owner);
                break;
            case StateMachineOwnerKind::MinimapFilter:
                prev_token = EnterCartographyContext(owner);
                break;
            case StateMachineOwnerKind::ViewHub:
            case StateMachineOwnerKind::MapService:
                prev_token = EnterBusOwnerContext(owner, hook.context_field);
                break;
            case StateMachineOwnerKind::MapRenderer: {
                const std::size_t mr_slot = FindSlotByMapRenderer(owner);
                if (mr_slot > 0u) {
                    prev_token = EnterSlotContext(mr_slot);
                } else if (active_context_slot_ > 0u) {
                    // Synchronous first step invoked from a secondary MapService context: bind owner now
                    // so subsequent async Addressables continuations resume in the same session slot.
                    TryCaptureSlotMapRenderer(active_context_slot_, owner);
                } else {
                    TryCaptureSlotMapRenderer(0u, owner);
                }
                break;
            }
            case StateMachineOwnerKind::CameraService: {
                const std::size_t cs_slot = FindSlotByCameraService(owner);
                if (cs_slot > 0u) {
                    prev_token = EnterSlotContext(cs_slot);
                } else if (active_context_slot_ > 0u && active_context_slot_ < kMaxSlots &&
                           slots_[active_context_slot_].spawned) {
                    UpdatePinnedStaticHandle(slots_[active_context_slot_].camera_service_gchandle, owner);
                }
                break;
            }
            case StateMachineOwnerKind::PreviewInline:
            case StateMachineOwnerKind::None:
                break;
        }
        const bool is_pure_context_sm =
            hook.owner_kind != StateMachineOwnerKind::Compositor &&
            hook.owner_kind != StateMachineOwnerKind::MapService &&
            hook.owner_kind != StateMachineOwnerKind::MapRenderer &&
            hook.owner_kind != StateMachineOwnerKind::CameraService &&
            hook.owner_kind != StateMachineOwnerKind::PreviewInline &&
            hook.owner_kind != StateMachineOwnerKind::None;
        if (is_pure_context_sm && DecodeContextSlot(prev_token) != active_context_slot_) {
            RecordStateMachineMismatch(hook.owner_kind, hook.owner_class);
        }
    }

    ScopedContextGuard guard(this, prev_token);
    if (void* tramp = hook.detour.Trampoline(); tramp != nullptr) {
        using Fn = void (*)(void*, const void*);
        Fn orig = nullptr;
        std::memcpy(&orig, &tramp, sizeof(orig));
        if (hook.tracks_map_load_operation) {
            ObservePreLoadMapStep(active_context_slot_, state_machine, orig, method_info);
        } else {
            orig(state_machine, method_info);
        }
    }
    if (hook.owner_kind == StateMachineOwnerKind::Compositor && owner != nullptr && active_context_slot_ > 0u) {
        TryCaptureSlotBus(active_context_slot_, owner);
    } else if (hook.owner_kind == StateMachineOwnerKind::MapService && owner != nullptr &&
               bindings_.map_service_renderer_field != nullptr) {
        void* renderer = nullptr;
        bindings_.field_get_value(owner, bindings_.map_service_renderer_field, &renderer);
        if (renderer != nullptr) {
            TryCaptureSlotMapRenderer(active_context_slot_, renderer);
        }
        if (active_context_slot_ > 0u) {
            AttachSecondaryMapRoots(active_context_slot_, renderer);
        }
    } else if (hook.owner_kind == StateMachineOwnerKind::MapRenderer && owner != nullptr &&
               active_context_slot_ > 0u) {
        AttachSecondaryMapRoots(active_context_slot_, owner);
    } else if (hook.owner_kind == StateMachineOwnerKind::CameraService && owner != nullptr &&
               active_context_slot_ > 0u) {
        UnifyCameraServiceForSlot(active_context_slot_, owner);
    }
}

void SecondaryCompositorBootstrap::HandleNativeBusNetworkDispatch(
    void* bus, void* a1, void* a2, void* a3, void* a4, const void* method_info) {
    const std::uintptr_t prev_token = EnterBusContext(bus);
    ScopedContextGuard guard(this, prev_token);
    if (void* tramp = detour_bus_network_dispatch_.Trampoline(); tramp != nullptr) {
        using Fn = void (*)(void*, void*, void*, void*, void*, const void*);
        Fn orig = nullptr;
        std::memcpy(&orig, &tramp, sizeof(orig));
        orig(bus, a1, a2, a3, a4, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleNativeBusZeroArg(
    std::size_t idx, void* bus, const void* method_info) {
    if (idx >= detour_bus_zero_arg_.size()) {
        return;
    }
    const std::uintptr_t prev_token = EnterBusContext(bus);
    ScopedContextGuard guard(this, prev_token);
    if (void* tramp = detour_bus_zero_arg_[idx].Trampoline(); tramp != nullptr) {
        using Fn = void (*)(void*, const void*);
        Fn orig = nullptr;
        std::memcpy(&orig, &tramp, sizeof(orig));
        orig(bus, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleNativeUiLayersAddView(
    void* ui_layers_service, void* layer_obj, void* view_obj, const void* method_info) {
    using Fn = void (*)(void*, void*, void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_ui_layers_add_view_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleUiLayersAddView(ui_layers_service, layer_obj, view_obj, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeUiLayersInit(
    void* ui_layers_service, const void* method_info) {
    using Fn = void (*)(void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_ui_layers_init_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleUiLayersZeroArg(ui_layers_service, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeMinimapUpdate(
    void* banner, std::int32_t area, const void* method_info) {
    auto* original = reinterpret_cast<MinimapUpdateCallback>(detour_minimap_update_.Trampoline());
    HandleMinimapUpdate(banner, area, original, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeRenderSetWorldPasses(bool enabled, const void* method_info) {
    StaticBoolCallback orig = nullptr;
    if (void* tramp = detour_render_set_world_passes_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleRenderSetWorldPasses(enabled, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeRenderPipelineReinit(bool enabled, const void* method_info) {
    StaticBoolCallback orig = nullptr;
    if (void* tramp = detour_render_pipeline_reinit_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleRenderPipelineReinit(enabled, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativePostProcessUpdate(void* params, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_post_process_update_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandlePostProcessUpdate(params, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeTransitionPrepare(void* service, const void* method_info) {
    if (void* trampoline = detour_transition_prepare_.Trampoline()) {
        HandleMapTransition(service, trampoline, [](void* owner, void* fn, const void* info) {
            reinterpret_cast<void (*)(void*, const void*)>(fn)(owner, info);
        }, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleNativeTransitionStart(
    void* service, void* callback, const void* method_info) {
    if (auto original = reinterpret_cast<TransitionCallback>(detour_transition_start_.Trampoline()))
        HandleMapTransition(service, callback, original, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeCartographyDraw(
    void* view, bool refresh, const void* method_info) {
    auto* original = reinterpret_cast<CartographyDrawCallback>(detour_cartography_draw_.Trampoline());
    HandleCartographyDraw(view, refresh, original, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeHudVisibility(
    void* service, void* event, const void* method_info) {
    auto* original = reinterpret_cast<HudVisibilityCallback>(detour_hud_visibility_.Trampoline());
    HandleHudVisibility(service, event, original, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeUiLayersClear(
    void* ui_layers_service, const void* method_info) {
    using Fn = void (*)(void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_ui_layers_clear_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleUiLayersZeroArg(ui_layers_service, orig, method_info);
}

void* SecondaryCompositorBootstrap::HandleNativeViewHubDefaultLayer(
    void* view_hub, const void* method_info) {
    using Fn = void* (*)(void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_view_hub_default_layer_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    return HandleViewHubDefaultLayer(view_hub, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeDelegateListAdd(
    void* delegate_list, void* action_delegate, const void* method_info) {
    DelegateListCallback orig = nullptr;
    if (void* tramp = detour_delegate_list_add_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleDelegateListAdd(delegate_list, action_delegate, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeDelegateListRemove(
    void* delegate_list, void* action_delegate, const void* method_info) {
    DelegateListCallback orig = nullptr;
    if (void* tramp = detour_delegate_list_remove_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleDelegateListRemove(delegate_list, action_delegate, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeDelegateListClear(
    void* delegate_list, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_delegate_list_clear_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleDelegateListClear(delegate_list, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeAsyncOpInvokeCompletionEvent(
    void* async_op, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_async_op_invoke_completion_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleAsyncOpInvokeCompletionEvent(async_op, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeTweenAddActive(
    void* tween, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_tween_add_active_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleTweenAddActive(tween, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeTweenDespawn(
    void* tween, bool modify_active_lists, const void* method_info) {
    TweenDespawnCallback orig = nullptr;
    if (void* tramp = detour_tween_despawn_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleTweenDespawn(tween, modify_active_lists, orig, method_info);
}

bool SecondaryCompositorBootstrap::HandleNativeTweenOnCallback(
    void* callback, void* tween, const void* method_info) {
    TweenOnCallbackFn orig = nullptr;
    if (void* tramp = detour_tween_on_callback_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    return HandleTweenOnCallback(callback, tween, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeUniTaskSetStateMachine(
    std::size_t runner_kind, void* state_machine_ref, void** runner_field_ref, const void* method_info) {
    if (runner_kind >= kUniTaskRunnerKindCount) {
        return;
    }
    UniTaskSetStateMachineFn orig = nullptr;
    if (void* tramp = detour_unitask_set_sm_[runner_kind].Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleUniTaskSetStateMachine(state_machine_ref, runner_field_ref, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeUniTaskRun(
    std::size_t runner_kind, void* runner, const void* method_info) {
    if (runner_kind >= kUniTaskRunnerKindCount) {
        return;
    }
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_unitask_run_[runner_kind].Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleUniTaskRun(runner, orig, method_info, runner_kind);
}

void SecondaryCompositorBootstrap::HandleNativeUniTaskReturn(
    std::size_t runner_kind, void* runner, const void* method_info) {
    if (runner_kind >= kUniTaskRunnerKindCount) {
        return;
    }
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_unitask_return_[runner_kind].Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleUniTaskReturn(runner, orig, method_info);
}

bool SecondaryCompositorBootstrap::HandleNativeUniTaskTryReturn(
    std::size_t runner_kind, void* runner, const void* method_info) {
    if (runner_kind >= kUniTaskRunnerKindCount) {
        return false;
    }
    UniTaskTryReturnFn orig = nullptr;
    if (void* tramp = detour_unitask_try_return_[runner_kind].Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    return HandleUniTaskTryReturn(runner, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeEventDispatcherProcessEvent(
    void* dispatcher, void* evt, void* panel, const void* method_info) {
    using Fn = void (*)(void*, void*, void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_event_dispatcher_process_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleEventDispatcherProcessEvent(dispatcher, evt, panel, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativePanelTickSchedulingUpdaters(
    void* panel, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_panel_tick_scheduling_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandlePanelScopedZeroArg(panel, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativePanelUpdateForRepaint(
    void* panel, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_panel_update_for_repaint_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandlePanelUpdateForRepaint(panel, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativePanelRepaint(
    void* panel, void* evt, const void* method_info) {
    ActionsCallback orig = nullptr;
    if (void* tramp = detour_panel_repaint_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandlePanelRepaint(panel, evt, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeAccountOptions(void* service, const void* info) {
    HandleAccountOptions(service, reinterpret_cast<ServiceCallback>(detour_account_options_.Trampoline()), info);
}

void SecondaryCompositorBootstrap::HandleNativeCharacterEntry(void* service, const void* info) {
    HandleCharacterEntry(service, reinterpret_cast<ServiceCallback>(detour_character_entry_.Trampoline()), info);
}

void SecondaryCompositorBootstrap::HandleNativeCellUpdate(void* selection, const void* info) {
    HandleCellSelection(selection, nullptr, reinterpret_cast<ServiceCallback>(detour_cell_update_.Trampoline()), nullptr, info);
}

void SecondaryCompositorBootstrap::HandleNativeCellRemove(void* selection, void* cells, const void* info) {
    HandleCellSelection(selection, cells, nullptr, reinterpret_cast<ActionsCallback>(detour_cell_remove_.Trampoline()), info);
}

void SecondaryCompositorBootstrap::HandleNativeInputActionCallListeners(
    void* state,
    std::int32_t action_index,
    void* action_map,
    std::int32_t phase,
    void* listeners,
    void* callback_name,
    const void* method_info) {
    InputActionCallListenersFn orig = nullptr;
    if (void* tramp = detour_input_action_call_listeners_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleInputActionCallListeners(
        state, action_index, action_map, phase, listeners, callback_name, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeCursorUpdate(void* service, const void* info) {
    HandleCursorUpdate(service, reinterpret_cast<ServiceCallback>(detour_cursor_update_.Trampoline()), info);
}

void SecondaryCompositorBootstrap::HandleNativeDofusCursorSet(
    std::int32_t layer, std::int64_t cursor_type, std::int32_t cursor_state, void* target,
    const void* method_info) {
    DofusCursorSetFn orig = nullptr;
    if (void* tramp = detour_dofus_cursor_set_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleDofusCursorSet(layer, cursor_type, cursor_state, target, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeDofusCursorRemove(
    std::int32_t layer, void* key, const void* method_info) {
    DofusCursorRemoveFn orig = nullptr;
    if (void* tramp = detour_dofus_cursor_remove_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleDofusCursorRemove(layer, key, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeActionsAssigned(void* service, void* asset, const void* info) {
    HandleActionsAssigned(service, asset, reinterpret_cast<ActionsCallback>(detour_actions_assigned_.Trampoline()), info);
}

bool SecondaryCompositorBootstrap::HandleNativeOptionLoaded(void* option, const void* info) const {
    return HandleOptionLoaded(option, reinterpret_cast<OptionCheck>(detour_option_loaded_.Trampoline()), info);
}

void* SecondaryCompositorBootstrap::HandleNativeOptionsLoadAll(
    void* options_service, std::int32_t binding, const void* method_info) {
    using Fn = void* (*)(void*, std::int32_t, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_options_load_all_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    return HandleOptionsLoadAll(options_service, binding, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeOptionsSaveAll(
    void* options_service, bool create_backup, const void* method_info) {
    using Fn = void (*)(void*, bool, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_options_save_all_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleOptionsSaveAll(options_service, create_backup, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeOptionsGameStopped(
    void* options_service, void* evt, const void* method_info) {
    ActionsCallback orig = nullptr;
    if (void* tramp = detour_options_game_stopped_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleOptionsGameStopped(options_service, evt, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeOptionsContainerSave(
    void* container, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_options_container_save_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleOptionsContainerSave(container, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeOptionWrite(
    std::size_t idx, void* option, std::uintptr_t value_arg, const void* method_info) {
    if (idx >= option_write_hook_count_) {
        return;
    }
    OptionWriteCallback orig = nullptr;
    if (void* tramp = detour_option_write_[idx].Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleOptionWrite(option, value_arg, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeOptionsTabInit(
    void* tab, bool force, bool player_connected, std::int32_t category, const void* method_info) {
    OptionsTabInitCallback orig = nullptr;
    if (void* tramp = detour_options_tab_init_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleOptionsTabInit(tab, force, player_connected, category, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeOptionsSubscribeAfterLoad(
    void* options_service, void* action, std::int32_t binding, const void* method_info) {
    using Fn = void (*)(void*, void*, std::int32_t, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_options_subscribe_after_load_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleOptionsSubscribeAfterLoad(options_service, action, binding, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeCameraServiceCtor(
    void* camera_service, const void* method_info) {
    using Fn = void (*)(void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_camera_service_ctor_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleCameraServiceCtor(camera_service, orig, method_info);
}

SecondaryUniTaskReturn* SecondaryCompositorBootstrap::HandleNativeMapRendererLoadCamera(
    SecondaryUniTaskReturn* out_ret, void* map_renderer, void* camera, const void* method_info) {
    using Fn = SecondaryUniTaskReturn* (*)(SecondaryUniTaskReturn*, void*, void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_map_renderer_load_camera_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    return HandleMapRendererLoadCamera(out_ret, map_renderer, camera, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeMapRendererApplyEnvironment(
    void* map_renderer, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_map_renderer_apply_environment_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleMapRendererApplyEnvironment(map_renderer, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeShaderFrequencySynchronize(
    void* freq_manager, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_shader_frequency_synchronize_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleShaderFrequencySynchronize(freq_manager, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeShaderSetGlobalFloatId(
    std::int32_t name_id, float value, const void* method_info) {
    ShaderSetFloatIdCallback orig = nullptr;
    if (void* tramp = detour_shader_set_global_float_id_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleShaderSetGlobalFloatId(name_id, value, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeShaderSetGlobalFloatName(
    void* name_str, float value, const void* method_info) {
    ShaderSetFloatNameCallback orig = nullptr;
    if (void* tramp = detour_shader_set_global_float_name_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleShaderSetGlobalFloatName(name_str, value, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeShaderSetGlobalVectorId(
    std::int32_t name_id, const ShaderVec4* value, const void* method_info) {
    ShaderSetVec4Callback orig = nullptr;
    if (void* tramp = detour_shader_set_global_vector_id_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleShaderSetGlobalVectorId(name_id, value, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeShaderSetGlobalColorId(
    std::int32_t name_id, const ShaderVec4* value, const void* method_info) {
    ShaderSetVec4Callback orig = nullptr;
    if (void* tramp = detour_shader_set_global_color_id_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleShaderSetGlobalColorId(name_id, value, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeShaderSetGlobalMatrixId(
    std::int32_t name_id, const ShaderMat4* value, const void* method_info) {
    ShaderSetMat4Callback orig = nullptr;
    if (void* tramp = detour_shader_set_global_matrix_id_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleShaderSetGlobalMatrixId(name_id, value, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeShaderSetGlobalTextureId(
    std::int32_t name_id, void* texture, const void* method_info) {
    ShaderSetTextureCallback orig = nullptr;
    if (void* tramp = detour_shader_set_global_texture_id_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleShaderSetGlobalTextureId(name_id, texture, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeShaderSetKeyword(
    const std::uint32_t* keyword, bool value, const void* method_info) {
    ShaderSetKeywordCallback orig = nullptr;
    if (void* tramp = detour_shader_set_keyword_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleShaderSetKeyword(keyword, value, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeEntityManagerInit(
    void* manager, const void* method_info) {
    using Fn = void (*)(void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_entity_manager_init_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleEntityManagerInit(manager, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeEntityPopulate(
    void* population, void* entity_info, const void* method_info) {
    using Fn = void (*)(void*, void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_entity_populate_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleEntityPopulate(population, entity_info, orig, method_info);
}

void* SecondaryCompositorBootstrap::HandleNativeEntityBuild(
    void* render_service, void* entity_info, void* a2, std::uint8_t a3, std::uint8_t a4, const void* method_info) {
    using Fn = void* (*)(void*, void*, void*, std::uint8_t, std::uint8_t, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_entity_build_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    return HandleEntityBuild(render_service, entity_info, a2, a3, a4, orig, method_info);
}

void* SecondaryCompositorBootstrap::HandleNativeEntityBuildLook(
    void* render_service, std::int64_t id, void* look, void* a3, const void* method_info) {
    using Fn = void* (*)(void*, std::int64_t, void*, void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_entity_build_look_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    return HandleEntityBuildLook(render_service, id, look, a3, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeEntityRecycle(
    void* animated_entity, const void* method_info) {
    using Fn = void (*)(void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_entity_recycle_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleEntityRecycle(animated_entity, orig, method_info);
}

bool SecondaryCompositorBootstrap::HandleNativeEntityVisibility(
    void* animated_entity, const void* method_info) {
    using Fn = bool (*)(void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_entity_visibility_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    return HandleEntityVisibility(animated_entity, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeEntityMove(
    void* animated_entity, std::int32_t cell_id, const void* method_info) {
    using Fn = void (*)(void*, std::int32_t, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_entity_move_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleEntityMove(animated_entity, cell_id, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeActorConverterInit(
    void* converter_service, const void* method_info) {
    using Fn = void (*)(void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_actor_converter_init_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleActorConverterInit(converter_service, orig, method_info);
}

void* SecondaryCompositorBootstrap::HandleNativeActorConverterCreateTyped(
    void* converter_service, std::int64_t id, std::int32_t kind, const void* method_info) {
    using Fn = void* (*)(void*, std::int64_t, std::int32_t, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_actor_converter_create_typed_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    return HandleActorConverterCreateTyped(converter_service, id, kind, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeActorConverterConvert(
    void* converter_service, void* actor, const void* method_info) {
    using Fn = void (*)(void*, void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_actor_converter_convert_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleActorConverterConvert(converter_service, actor, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeActorConverterRegisterRegistry(
    void* registry, const void* method_info) {
    using Fn = void (*)(void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_actor_converter_register_registry_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleActorConverterRegisterRegistry(registry, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeWindowTitleApply(
    void* title_service, void* title_str, const void* method_info) {
    using Fn = void (*)(void*, void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_window_title_apply_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleWindowTitleApply(title_service, title_str, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeWindowFocusBringToFront(const void* method_info) {
    StaticVoidCallback orig = nullptr;
    if (void* tramp = detour_window_focus_bring_to_front_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleWindowFocusBringToFront(orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeMapControllerUpdate(
    void* map_controller, const void* method_info) {
    using Fn = void (*)(void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_map_controller_update_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleMapControllerUpdate(map_controller, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeFloorElementOnEnable(
    void* floor_element, const void* method_info) {
    using Fn = void (*)(void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_floor_element_on_enable_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleFloorElementOnEnable(floor_element, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeSwitchToThreadPoolUnsafe(
    void* awaiter, void* continuation, const void* method_info) {
    using Fn = void (*)(void*, void*, const void*);
    Fn orig = nullptr;
    if (void* tramp = detour_switch_threadpool_unsafe_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleSwitchToThreadPool(awaiter, continuation, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeReloginTokenWait(
    void* state_machine, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_relogin_token_wait_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleReloginTokenWait(state_machine, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeAuthScreenCtor(
    void* evt, bool auto_connect, bool show_login_ui, const void* method_info) {
    AuthScreenCtorFn orig = nullptr;
    if (void* tramp = detour_auth_screen_ctor_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleAuthScreenCtor(evt, auto_connect, show_login_ui, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeConsoleServiceReset(
    void* service, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_console_service_reset_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleConsoleServiceReset(service, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeAudioMasterStart(
    void* audio_master, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_audio_master_start_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleAudioMasterStart(audio_master, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeAnimatedSoundTrigger(
    void* state_machine, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_animated_sound_trigger_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleAnimatedSoundTrigger(state_machine, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeVfxSoundUpdate(
    void* vfx_sound, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_vfx_sound_update_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleVfxSoundUpdate(vfx_sound, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeFightInputCheckerUpdate(
    void* input_checker, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_fight_input_checker_update_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleFightInputCheckerUpdate(input_checker, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeApplyAnimatedSkins(
    void* animated, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_apply_animated_skins_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleApplyAnimatedSkins(animated, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeApplySkinListMoveNext(
    void* state_machine, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_apply_skin_list_move_next_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleApplySkinListMoveNext(state_machine, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeAnimator2DAddSkin(
    void* animator, void* skin_asset, const void* method_info) {
    ActionsCallback orig = nullptr;
    if (void* tramp = detour_animator2d_add_skin_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleAnimator2DAddSkin(animator, skin_asset, orig, method_info);
}

bool SecondaryCompositorBootstrap::HandleNativeLruIntTryGetValue(
    void* cache, std::int32_t key, void** out_value, const void* method_info) {
    LruIntTryGetFn orig = nullptr;
    if (void* tramp = detour_lru_int_try_get_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    return HandleLruIntTryGetValue(cache, key, out_value, orig, method_info);
}

bool SecondaryCompositorBootstrap::HandleNativeLruStrTryGetValue(
    void* cache, void* key, void** out_value, const void* method_info) {
    LruStrTryGetFn orig = nullptr;
    if (void* tramp = detour_lru_str_try_get_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    return HandleLruStrTryGetValue(cache, key, out_value, orig, method_info);
}

void* SecondaryCompositorBootstrap::HandleNativeResolveEntityLook(
    void* service, void* entity_info, const void* method_info) {
    ResolveEntityLookFn orig = nullptr;
    if (void* tramp = detour_resolve_entity_look_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    return HandleResolveEntityLook(service, entity_info, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeSlotRefresh(
    void* slot_element, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_slot_refresh_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleSlotRefresh(slot_element, orig, method_info);
}

void* SecondaryCompositorBootstrap::HandleNativeCleanAnimatedDefinitions(
    void* cache, const void* method_info) {
    CleanAnimatedDefsFn orig = nullptr;
    if (void* tramp = detour_clean_animated_defs_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    return HandleCleanAnimatedDefinitions(cache, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeCleanAnimatedSkins(
    void* cache, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_clean_animated_skins_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleCleanAnimatedSkins(cache, orig, method_info);
}

void SecondaryCompositorBootstrap::HandleNativeReleaseLiveAnimatedAsset(
    void* asset, const void* method_info) {
    ServiceCallback orig = nullptr;
    if (void* tramp = detour_release_live_animated_asset_.Trampoline(); tramp != nullptr) {
        std::memcpy(&orig, &tramp, sizeof(orig));
    }
    HandleReleaseLiveAnimatedAsset(asset, orig, method_info);
}

}  // namespace single_window::adapters::sessions::dofus
