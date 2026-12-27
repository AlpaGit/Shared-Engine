#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/ScopedContextGuard.h"

#include <atomic>
#include <cstring>
#include <utility>

namespace single_window::adapters::sessions::dofus {

namespace {

std::atomic<SecondaryCompositorBootstrap*> g_active_secondary_bootstrap{nullptr};

void DetourCompositorAwake(void* self, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeCompositorAwake(self, method_info);
    }
}

void DetourBusNetworkDispatch(
    void* bus, void* a1, void* a2, void* a3, void* a4, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeBusNetworkDispatch(bus, a1, a2, a3, a4, method_info);
    }
}

template <std::size_t Idx>
void DetourBusZeroArg(void* bus, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeBusZeroArg(Idx, bus, method_info);
    }
}

template <std::size_t Idx>
void DetourStateMachineMoveNext(void* state_machine, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeStateMachineMoveNext(Idx, state_machine, method_info);
    }
}

using MoveNextDetourFn = void (*)(void*, const void*);

template <std::size_t... Is>
constexpr std::array<MoveNextDetourFn, sizeof...(Is)> MakeStateMachineDetourTable(
    std::index_sequence<Is...>) noexcept {
    return {{&DetourStateMachineMoveNext<Is>...}};
}

constexpr auto kStateMachineDetours = MakeStateMachineDetourTable(
    std::make_index_sequence<SecondaryCompositorBootstrap::kMaxStateMachineDetours>{});

constexpr std::array<MoveNextDetourFn, 4> kBusZeroArgDetours{{
    &DetourBusZeroArg<0>,
    &DetourBusZeroArg<1>,
    &DetourBusZeroArg<2>,
    &DetourBusZeroArg<3>,
}};

void* DetourCameraGetMain(const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst == nullptr) {
        return nullptr;
    }
    using Fn = void* (*)(const void*);
    Fn orig = nullptr;
    void* tramp = inst->TrampolineCameraGetMain();
    std::memcpy(&orig, &tramp, sizeof(orig));
    return inst->ResolveContextCamera(orig, method_info);
}

void* DetourFindGameObjectWithTag(void* tag_str, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst == nullptr) {
        return nullptr;
    }
    using Fn = void* (*)(void*, const void*);
    Fn orig = nullptr;
    void* tramp = inst->TrampolineFindWithTag();
    std::memcpy(&orig, &tramp, sizeof(orig));
    return inst->ResolveFindGameObjectWithTag(tag_str, orig, method_info);
}

std::int32_t DetourSceneManagerGetActiveScene(const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst == nullptr) {
        return 0;
    }
    using Fn = std::int32_t (*)(const void*);
    Fn orig = nullptr;
    void* tramp = inst->TrampolineGetActiveScene();
    std::memcpy(&orig, &tramp, sizeof(orig));
    return inst->ResolveActiveScene(orig, method_info);
}

void DetourGameObjectInternalCreate(void* self, void* name, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst == nullptr) {
        return;
    }
    using Fn = void (*)(void*, void*, const void*);
    Fn orig = nullptr;
    void* tramp = inst->TrampolineCreateGameObject();
    std::memcpy(&orig, &tramp, sizeof(orig));
    inst->HandleCreateGameObject(self, name, orig, method_info);
}

void* DetourObjectInternalCloneSingle(void* data, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst == nullptr) {
        return nullptr;
    }
    using Fn = void* (*)(void*, const void*);
    Fn orig = nullptr;
    void* tramp = inst->TrampolineCloneSingle();
    std::memcpy(&orig, &tramp, sizeof(orig));
    return inst->HandleCloneSingleObject(data, orig, method_info);
}

void* DetourObjectInternalInstantiateSingle(
    void* data, const void* pos_ptr, const void* rot_ptr, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst == nullptr) {
        return nullptr;
    }
    using Fn = void* (*)(void*, const void*, const void*, const void*);
    Fn orig = nullptr;
    void* tramp = inst->TrampolineInstantiateSingle();
    std::memcpy(&orig, &tramp, sizeof(orig));
    return inst->HandleInstantiateSingleObject(data, pos_ptr, rot_ptr, orig, method_info);
}

void DetourObjectDontDestroyOnLoad(void* obj, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst == nullptr) {
        return;
    }
    using Fn = void (*)(void*, const void*);
    Fn orig = nullptr;
    void* tramp = inst->TrampolineDontDestroy();
    std::memcpy(&orig, &tramp, sizeof(orig));
    inst->HandleDontDestroyOnLoad(obj, orig, method_info);
}

void DetourLocalizedInit(const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst == nullptr) {
        return;
    }
    using Fn = void (*)(const void*);
    Fn orig = nullptr;
    void* tramp = inst->TrampolineLocInit();
    std::memcpy(&orig, &tramp, sizeof(orig));
    inst->HandleLocalizedInit(orig, method_info);
}

SecondaryUniTaskReturn* DetourDataCenterLoadData(
    SecondaryUniTaskReturn* out_ret, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst == nullptr) {
        if (out_ret != nullptr) {
            *out_ret = {};
        }
        return out_ret;
    }
    using Fn = SecondaryUniTaskReturn* (*)(SecondaryUniTaskReturn*, const void*);
    Fn orig = nullptr;
    void* tramp = inst->TrampolineDcLoadData();
    std::memcpy(&orig, &tramp, sizeof(orig));
    return inst->HandleDataCenterLoadData(out_ret, orig, method_info);
}

void DetourDataCenterLoadPhase(std::int32_t phase, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst == nullptr) {
        return;
    }
    using Fn = void (*)(std::int32_t, const void*);
    Fn orig = nullptr;
    void* tramp = inst->TrampolineDcLoadPhase();
    std::memcpy(&orig, &tramp, sizeof(orig));
    inst->HandleDataCenterLoadPhase(phase, orig, method_info);
}

SecondaryUniTaskReturn* DetourLauncherConnect(
    SecondaryUniTaskReturn* out_ret, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst == nullptr) {
        if (out_ret != nullptr) {
            *out_ret = {};
        }
        return out_ret;
    }
    using Fn = SecondaryUniTaskReturn* (*)(SecondaryUniTaskReturn*, const void*);
    Fn orig = nullptr;
    void* tramp = inst->TrampolineLauncherConnect();
    std::memcpy(&orig, &tramp, sizeof(orig));
    return inst->HandleLauncherConnect(out_ret, orig, method_info);
}

void DetourLauncherDisconnect(const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst == nullptr) {
        return;
    }
    using Fn = void (*)(const void*);
    Fn orig = nullptr;
    void* tramp = inst->TrampolineLauncherDisconnect();
    std::memcpy(&orig, &tramp, sizeof(orig));
    inst->HandleLauncherDisconnect(orig, method_info);
}

void DetourApplicationQuit(const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst == nullptr) {
        return;
    }
    using Fn = void (*)(const void*);
    Fn orig = nullptr;
    void* tramp = inst->TrampolineAppQuit();
    std::memcpy(&orig, &tramp, sizeof(orig));
    inst->HandleApplicationQuit(orig, method_info);
}

void DetourApplicationSetTargetFrameRate(std::int32_t value, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst == nullptr) {
        return;
    }
    SecondaryCompositorBootstrap::SetTargetFrameRateCallback orig = nullptr;
    void* tramp = inst->TrampolineAppSetTargetFrameRate();
    std::memcpy(&orig, &tramp, sizeof(orig));
    inst->HandleApplicationSetTargetFrameRate(value, orig, method_info);
}

void DetourUiLayersAddView(
    void* ui_layers_service, void* layer_obj, void* view_obj, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeUiLayersAddView(ui_layers_service, layer_obj, view_obj, method_info);
    }
}

void DetourUiLayersInit(void* ui_layers_service, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeUiLayersInit(ui_layers_service, method_info);
    }
}

void DetourRenderSetWorldPasses(bool enabled, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire))
        inst->HandleNativeRenderSetWorldPasses(enabled, method_info);
}

void DetourRenderPipelineReinit(bool enabled, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire))
        inst->HandleNativeRenderPipelineReinit(enabled, method_info);
}

void DetourPostProcessUpdate(void* params, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire))
        inst->HandleNativePostProcessUpdate(params, method_info);
}

void DetourTransitionPrepare(void* service, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire))
        inst->HandleNativeTransitionPrepare(service, method_info);
}

void DetourTransitionStart(void* service, void* callback, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire))
        inst->HandleNativeTransitionStart(service, callback, method_info);
}

void DetourMinimapUpdate(void* banner, std::int32_t area, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativeMinimapUpdate(banner, area, method_info);
    }
}

void DetourCartographyDraw(void* view, bool refresh, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativeCartographyDraw(view, refresh, method_info);
    }
}

void DetourHudVisibility(void* service, void* event, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativeHudVisibility(service, event, method_info);
    }
}

void DetourUiLayersClear(void* ui_layers_service, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeUiLayersClear(ui_layers_service, method_info);
    }
}

void* DetourViewHubDefaultLayer(void* view_hub, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    return inst != nullptr ? inst->HandleNativeViewHubDefaultLayer(view_hub, method_info) : nullptr;
}

void DetourDelegateListAdd(void* delegate_list, void* action_delegate, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeDelegateListAdd(delegate_list, action_delegate, method_info);
    }
}

void DetourDelegateListRemove(void* delegate_list, void* action_delegate, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeDelegateListRemove(delegate_list, action_delegate, method_info);
    }
}

void DetourDelegateListClear(void* delegate_list, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeDelegateListClear(delegate_list, method_info);
    }
}

void DetourAsyncOpInvokeCompletionEvent(void* async_op, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeAsyncOpInvokeCompletionEvent(async_op, method_info);
    }
}

void DetourTweenAddActive(void* tween, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeTweenAddActive(tween, method_info);
    }
}

void DetourTweenDespawn(void* tween, bool modify_active_lists, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeTweenDespawn(tween, modify_active_lists, method_info);
    }
}

bool DetourTweenOnCallback(void* callback, void* tween, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    return inst != nullptr && inst->HandleNativeTweenOnCallback(callback, tween, method_info);
}

template <std::size_t Kind>
void DetourUniTaskSetStateMachine(void* state_machine_ref, void** runner_field_ref, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeUniTaskSetStateMachine(Kind, state_machine_ref, runner_field_ref, method_info);
    }
}

template <std::size_t Kind>
void DetourUniTaskRun(void* runner, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeUniTaskRun(Kind, runner, method_info);
    }
}

template <std::size_t Kind>
void DetourUniTaskReturn(void* runner, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeUniTaskReturn(Kind, runner, method_info);
    }
}

template <std::size_t Kind>
bool DetourUniTaskTryReturn(void* runner, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    return inst != nullptr && inst->HandleNativeUniTaskTryReturn(Kind, runner, method_info);
}

using UniTaskSetSmDetourFn = void (*)(void*, void**, const void*);
using UniTaskRunDetourFn = void (*)(void*, const void*);
using UniTaskReturnDetourFn = void (*)(void*, const void*);
using UniTaskTryReturnDetourFn = bool (*)(void*, const void*);

constexpr std::array<UniTaskSetSmDetourFn, 3> kUniTaskSetSmDetours{{
    &DetourUniTaskSetStateMachine<0>,
    &DetourUniTaskSetStateMachine<1>,
    &DetourUniTaskSetStateMachine<2>,
}};
constexpr std::array<UniTaskRunDetourFn, 3> kUniTaskRunDetours{{
    &DetourUniTaskRun<0>,
    &DetourUniTaskRun<1>,
    &DetourUniTaskRun<2>,
}};
constexpr std::array<UniTaskReturnDetourFn, 3> kUniTaskReturnDetours{{
    &DetourUniTaskReturn<0>,
    &DetourUniTaskReturn<1>,
    &DetourUniTaskReturn<2>,
}};
constexpr std::array<UniTaskTryReturnDetourFn, 3> kUniTaskTryReturnDetours{{
    &DetourUniTaskTryReturn<0>,
    &DetourUniTaskTryReturn<1>,
    &DetourUniTaskTryReturn<2>,
}};

void DetourEventDispatcherProcessEvent(void* dispatcher, void* evt, void* panel, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeEventDispatcherProcessEvent(dispatcher, evt, panel, method_info);
    }
}

void DetourPanelTickSchedulingUpdaters(void* panel, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativePanelTickSchedulingUpdaters(panel, method_info);
    }
}

void DetourPanelUpdateForRepaint(void* panel, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativePanelUpdateForRepaint(panel, method_info);
    }
}

void DetourPanelRepaint(void* panel, void* evt, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativePanelRepaint(panel, evt, method_info);
    }
}

void DetourInputActionCallListeners(
    void* state,
    std::int32_t action_index,
    void* action_map,
    std::int32_t phase,
    void* listeners,
    void* callback_name,
    const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativeInputActionCallListeners(
            state, action_index, action_map, phase, listeners, callback_name, method_info);
    }
}

void DetourAccountOptions(void* service, const void* info) {
    if (auto* host = g_active_secondary_bootstrap.load(std::memory_order_acquire))
        host->HandleNativeAccountOptions(service, info);
}

void DetourCharacterEntry(void* service, const void* info) {
    if (auto* host = g_active_secondary_bootstrap.load(std::memory_order_acquire))
        host->HandleNativeCharacterEntry(service, info);
}

void DetourCellUpdate(void* selection, const void* info) {
    if (auto* host = g_active_secondary_bootstrap.load(std::memory_order_acquire))
        host->HandleNativeCellUpdate(selection, info);
}

void DetourCellRemove(void* selection, void* cells, const void* info) {
    if (auto* host = g_active_secondary_bootstrap.load(std::memory_order_acquire))
        host->HandleNativeCellRemove(selection, cells, info);
}

void DetourCursorUpdate(void* service, const void* info) {
    if (auto* host = g_active_secondary_bootstrap.load(std::memory_order_acquire))
        host->HandleNativeCursorUpdate(service, info);
}

void DetourDofusCursorSet(
    std::int32_t layer, std::int64_t cursor_type, std::int32_t cursor_state, void* target,
    const void* method_info) {
    if (auto* host = g_active_secondary_bootstrap.load(std::memory_order_acquire))
        host->HandleNativeDofusCursorSet(layer, cursor_type, cursor_state, target, method_info);
}

void DetourDofusCursorRemove(std::int32_t layer, void* key, const void* method_info) {
    if (auto* host = g_active_secondary_bootstrap.load(std::memory_order_acquire))
        host->HandleNativeDofusCursorRemove(layer, key, method_info);
}

void DetourActionsAssigned(void* service, void* asset, const void* info) {
    if (auto* host = g_active_secondary_bootstrap.load(std::memory_order_acquire))
        host->HandleNativeActionsAssigned(service, asset, info);
}

bool DetourOptionLoaded(void* option, const void* info) {
    auto* host = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    return host && host->HandleNativeOptionLoaded(option, info);
}

void* DetourOptionsLoadAll(void* options_service, std::int32_t binding, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    return inst != nullptr ? inst->HandleNativeOptionsLoadAll(options_service, binding, method_info) : nullptr;
}

void DetourOptionsSaveAll(void* options_service, bool create_backup, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeOptionsSaveAll(options_service, create_backup, method_info);
    }
}

void DetourOptionsGameStopped(void* options_service, void* evt, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativeOptionsGameStopped(options_service, evt, method_info);
    }
}

void DetourOptionsContainerSave(void* container, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativeOptionsContainerSave(container, method_info);
    }
}

template <std::size_t Idx>
void DetourOptionWrite(void* option, std::uintptr_t value_arg, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativeOptionWrite(Idx, option, value_arg, method_info);
    }
}

constexpr std::array<SecondaryCompositorBootstrap::OptionWriteCallback,
                     SecondaryCompositorBootstrap::kMaxOptionWriteDetours> kOptionWriteDetours{{
    &DetourOptionWrite<0>,
    &DetourOptionWrite<1>,
    &DetourOptionWrite<2>,
    &DetourOptionWrite<3>,
}};

void DetourOptionsTabInit(
    void* tab, bool force, bool player_connected, std::int32_t category, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativeOptionsTabInit(tab, force, player_connected, category, method_info);
    }
}

void DetourOptionsSubscribeAfterLoad(void* options_service, void* action, std::int32_t binding, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeOptionsSubscribeAfterLoad(options_service, action, binding, method_info);
    }
}

void DetourCameraServiceCtor(void* camera_service, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeCameraServiceCtor(camera_service, method_info);
    }
}

SecondaryUniTaskReturn* DetourMapRendererLoadCamera(
    SecondaryUniTaskReturn* out_ret, void* map_renderer, void* camera, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst == nullptr) {
        if (out_ret != nullptr) *out_ret = {};
        return out_ret;
    }
    return inst->HandleNativeMapRendererLoadCamera(out_ret, map_renderer, camera, method_info);
}

void DetourMapRendererApplyEnvironment(void* map_renderer, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativeMapRendererApplyEnvironment(map_renderer, method_info);
    }
}

void DetourShaderFrequencySynchronize(void* freq_manager, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativeShaderFrequencySynchronize(freq_manager, method_info);
    }
}

void DetourShaderSetGlobalFloatId(std::int32_t name_id, float value, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativeShaderSetGlobalFloatId(name_id, value, method_info);
    }
}

void DetourShaderSetGlobalFloatName(void* name_str, float value, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativeShaderSetGlobalFloatName(name_str, value, method_info);
    }
}

void DetourShaderSetGlobalVectorId(
    std::int32_t name_id, const SecondaryCompositorBootstrap::ShaderVec4* value, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativeShaderSetGlobalVectorId(name_id, value, method_info);
    }
}

void DetourShaderSetGlobalColorId(
    std::int32_t name_id, const SecondaryCompositorBootstrap::ShaderVec4* value, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativeShaderSetGlobalColorId(name_id, value, method_info);
    }
}

void DetourShaderSetGlobalMatrixId(
    std::int32_t name_id, const SecondaryCompositorBootstrap::ShaderMat4* value, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativeShaderSetGlobalMatrixId(name_id, value, method_info);
    }
}

void DetourShaderSetGlobalTextureId(std::int32_t name_id, void* texture, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativeShaderSetGlobalTextureId(name_id, texture, method_info);
    }
}

void DetourShaderSetKeyword(const std::uint32_t* keyword, bool value, const void* method_info) {
    if (auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire)) {
        inst->HandleNativeShaderSetKeyword(keyword, value, method_info);
    }
}

void DetourEntityManagerInit(void* manager, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeEntityManagerInit(manager, method_info);
    }
}

void DetourEntityPopulate(void* population, void* entity_info, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeEntityPopulate(population, entity_info, method_info);
    }
}

void* DetourEntityBuild(
    void* render_service, void* entity_info, void* a2, std::uint8_t a3, std::uint8_t a4, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    return inst != nullptr ? inst->HandleNativeEntityBuild(render_service, entity_info, a2, a3, a4, method_info) : nullptr;
}

void* DetourEntityBuildLook(
    void* render_service, std::int64_t id, void* look, void* a3, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    return inst != nullptr ? inst->HandleNativeEntityBuildLook(render_service, id, look, a3, method_info) : nullptr;
}

void DetourEntityRecycle(void* animated_entity, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeEntityRecycle(animated_entity, method_info);
    }
}

bool DetourEntityVisibility(void* animated_entity, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    return inst != nullptr && inst->HandleNativeEntityVisibility(animated_entity, method_info);
}

void DetourEntityMove(void* animated_entity, std::int32_t cell_id, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeEntityMove(animated_entity, cell_id, method_info);
    }
}

void DetourActorConverterInit(void* converter_service, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeActorConverterInit(converter_service, method_info);
    }
}

void* DetourActorConverterCreateTyped(void* converter_service, std::int64_t id, std::int32_t kind, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    return inst != nullptr ? inst->HandleNativeActorConverterCreateTyped(converter_service, id, kind, method_info) : nullptr;
}

void DetourActorConverterConvert(void* converter_service, void* actor, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeActorConverterConvert(converter_service, actor, method_info);
    }
}

void DetourActorConverterRegisterRegistry(void* registry, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeActorConverterRegisterRegistry(registry, method_info);
    }
}

void DetourWindowTitleApply(void* title_service, void* title_str, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeWindowTitleApply(title_service, title_str, method_info);
    }
}

void DetourWindowFocusBringToFront(const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeWindowFocusBringToFront(method_info);
    }
}

void DetourMapControllerUpdate(void* map_controller, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeMapControllerUpdate(map_controller, method_info);
    }
}

void DetourFloorElementOnEnable(void* floor_element, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeFloorElementOnEnable(floor_element, method_info);
    }
}

void DetourSwitchToThreadPoolUnsafe(void* awaiter, void* continuation, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeSwitchToThreadPoolUnsafe(awaiter, continuation, method_info);
    }
}

void DetourReloginTokenWait(void* state_machine, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeReloginTokenWait(state_machine, method_info);
    }
}

void DetourAuthScreenCtor(void* evt, bool auto_connect, bool show_login_ui, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeAuthScreenCtor(evt, auto_connect, show_login_ui, method_info);
    }
}

void DetourConsoleServiceReset(void* service, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeConsoleServiceReset(service, method_info);
    }
}

void DetourAudioMasterStart(void* audio_master, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeAudioMasterStart(audio_master, method_info);
    }
}

void DetourAnimatedSoundTrigger(void* state_machine, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeAnimatedSoundTrigger(state_machine, method_info);
    }
}

void DetourVfxSoundUpdate(void* vfx_sound, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeVfxSoundUpdate(vfx_sound, method_info);
    }
}

void DetourFightInputCheckerUpdate(void* input_checker, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeFightInputCheckerUpdate(input_checker, method_info);
    }
}

void DetourApplyAnimatedSkins(void* animated, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeApplyAnimatedSkins(animated, method_info);
    }
}

void DetourApplySkinListMoveNext(void* state_machine, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeApplySkinListMoveNext(state_machine, method_info);
    }
}

void DetourAnimator2DAddSkin(void* animator, void* skin_asset, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeAnimator2DAddSkin(animator, skin_asset, method_info);
    }
}

bool DetourLruIntTryGetValue(void* cache, std::int32_t key, void** out_value, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        return inst->HandleNativeLruIntTryGetValue(cache, key, out_value, method_info);
    }
    if (out_value != nullptr) *out_value = nullptr;
    return false;
}

bool DetourLruStrTryGetValue(void* cache, void* key, void** out_value, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        return inst->HandleNativeLruStrTryGetValue(cache, key, out_value, method_info);
    }
    if (out_value != nullptr) *out_value = nullptr;
    return false;
}

void* DetourResolveEntityLook(void* service, void* entity_info, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        return inst->HandleNativeResolveEntityLook(service, entity_info, method_info);
    }
    return nullptr;
}

void DetourSlotRefresh(void* slot_element, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeSlotRefresh(slot_element, method_info);
    }
}

void* DetourCleanAnimatedDefinitions(void* cache, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        return inst->HandleNativeCleanAnimatedDefinitions(cache, method_info);
    }
    return nullptr;
}

void DetourCleanAnimatedSkins(void* cache, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeCleanAnimatedSkins(cache, method_info);
    }
}

void DetourReleaseLiveAnimatedAsset(void* asset, const void* method_info) {
    auto* inst = g_active_secondary_bootstrap.load(std::memory_order_acquire);
    if (inst != nullptr) {
        inst->HandleNativeReleaseLiveAnimatedAsset(asset, method_info);
    }
}

}  // namespace

bool SecondaryCompositorBootstrap::InstallHooks() {
    if (!resolved_ || hooks_installed_ || game_assembly_module_ == nullptr) {
        return false;
    }
    SecondaryCompositorBootstrap* expected = nullptr;
    if (!g_active_secondary_bootstrap.compare_exchange_strong(
            expected, this, std::memory_order_acq_rel)) {
        return false;
    }

    auto install_or_fail = [&](SessionMethodDetour& detour, void* target, void* handler) -> bool {
        return detour.Install(target, handler) == SessionDetourStatus::Installed;
    };

    bool ok =
        install_or_fail(detour_compositor_awake_, fn_compositor_awake_, reinterpret_cast<void*>(&DetourCompositorAwake)) &&
        install_or_fail(detour_bus_network_dispatch_, fn_bus_network_dispatch_, reinterpret_cast<void*>(&DetourBusNetworkDispatch)) &&
        install_or_fail(detour_loc_init_, fn_loc_init_, reinterpret_cast<void*>(&DetourLocalizedInit)) &&
        install_or_fail(detour_dc_load_data_, fn_dc_load_data_, reinterpret_cast<void*>(&DetourDataCenterLoadData)) &&
        install_or_fail(detour_dc_load_phase_, fn_dc_load_phase_, reinterpret_cast<void*>(&DetourDataCenterLoadPhase)) &&
        install_or_fail(detour_launcher_connect_, fn_launcher_connect_, reinterpret_cast<void*>(&DetourLauncherConnect)) &&
        install_or_fail(detour_launcher_disconnect_, fn_launcher_disconnect_, reinterpret_cast<void*>(&DetourLauncherDisconnect)) &&
        install_or_fail(detour_app_quit_, fn_app_quit_, reinterpret_cast<void*>(&DetourApplicationQuit)) &&
        (fn_app_set_target_frame_rate_ == nullptr || install_or_fail(detour_app_set_target_frame_rate_, fn_app_set_target_frame_rate_, reinterpret_cast<void*>(&DetourApplicationSetTargetFrameRate))) &&
        install_or_fail(detour_camera_main_, fn_camera_main_, reinterpret_cast<void*>(&DetourCameraGetMain)) &&
        install_or_fail(detour_find_with_tag_, fn_find_with_tag_, reinterpret_cast<void*>(&DetourFindGameObjectWithTag)) &&
        install_or_fail(detour_active_scene_, fn_active_scene_, reinterpret_cast<void*>(&DetourSceneManagerGetActiveScene)) &&
        install_or_fail(detour_create_game_object_, fn_create_game_object_, reinterpret_cast<void*>(&DetourGameObjectInternalCreate)) &&
        install_or_fail(detour_clone_single_, fn_clone_single_, reinterpret_cast<void*>(&DetourObjectInternalCloneSingle)) &&
        install_or_fail(detour_instantiate_single_, fn_instantiate_single_, reinterpret_cast<void*>(&DetourObjectInternalInstantiateSingle)) &&
        install_or_fail(detour_dont_destroy_, fn_dont_destroy_, reinterpret_cast<void*>(&DetourObjectDontDestroyOnLoad)) &&
        install_or_fail(detour_ui_layers_add_view_, fn_ui_layers_add_view_, reinterpret_cast<void*>(&DetourUiLayersAddView)) &&
        install_or_fail(detour_ui_layers_init_, fn_ui_layers_init_, reinterpret_cast<void*>(&DetourUiLayersInit)) &&
        install_or_fail(detour_minimap_update_, fn_minimap_update_, reinterpret_cast<void*>(&DetourMinimapUpdate)) &&
        install_or_fail(detour_render_set_world_passes_, fn_render_set_world_passes_, reinterpret_cast<void*>(&DetourRenderSetWorldPasses)) &&
        install_or_fail(detour_render_pipeline_reinit_, fn_render_pipeline_reinit_, reinterpret_cast<void*>(&DetourRenderPipelineReinit)) &&
        install_or_fail(detour_post_process_update_, fn_post_process_update_, reinterpret_cast<void*>(&DetourPostProcessUpdate)) &&
        install_or_fail(detour_transition_prepare_, fn_transition_prepare_, reinterpret_cast<void*>(&DetourTransitionPrepare)) &&
        install_or_fail(detour_transition_start_, fn_transition_start_, reinterpret_cast<void*>(&DetourTransitionStart)) &&
        install_or_fail(detour_cartography_draw_, fn_cartography_draw_, reinterpret_cast<void*>(&DetourCartographyDraw)) &&
        install_or_fail(detour_hud_visibility_, fn_hud_visibility_, reinterpret_cast<void*>(&DetourHudVisibility)) &&
        install_or_fail(detour_ui_layers_clear_, fn_ui_layers_clear_, reinterpret_cast<void*>(&DetourUiLayersClear)) &&
        install_or_fail(detour_view_hub_default_layer_, fn_view_hub_default_layer_, reinterpret_cast<void*>(&DetourViewHubDefaultLayer)) &&
        install_or_fail(detour_delegate_list_add_, fn_delegate_list_add_, reinterpret_cast<void*>(&DetourDelegateListAdd)) &&
        install_or_fail(detour_delegate_list_remove_, fn_delegate_list_remove_, reinterpret_cast<void*>(&DetourDelegateListRemove)) &&
        install_or_fail(detour_delegate_list_clear_, fn_delegate_list_clear_, reinterpret_cast<void*>(&DetourDelegateListClear)) &&
        install_or_fail(detour_async_op_invoke_completion_, fn_async_op_invoke_completion_, reinterpret_cast<void*>(&DetourAsyncOpInvokeCompletionEvent)) &&
        install_or_fail(detour_tween_add_active_, fn_tween_add_active_, reinterpret_cast<void*>(&DetourTweenAddActive)) &&
        install_or_fail(detour_tween_despawn_, fn_tween_despawn_, reinterpret_cast<void*>(&DetourTweenDespawn)) &&
        install_or_fail(detour_tween_on_callback_, fn_tween_on_callback_, reinterpret_cast<void*>(&DetourTweenOnCallback)) &&
        install_or_fail(detour_event_dispatcher_process_, fn_event_dispatcher_process_, reinterpret_cast<void*>(&DetourEventDispatcherProcessEvent)) &&
        (fn_panel_tick_scheduling_ == nullptr || install_or_fail(detour_panel_tick_scheduling_, fn_panel_tick_scheduling_, reinterpret_cast<void*>(&DetourPanelTickSchedulingUpdaters))) &&
        (fn_panel_update_for_repaint_ == nullptr || install_or_fail(detour_panel_update_for_repaint_, fn_panel_update_for_repaint_, reinterpret_cast<void*>(&DetourPanelUpdateForRepaint))) &&
        (fn_panel_repaint_ == nullptr || install_or_fail(detour_panel_repaint_, fn_panel_repaint_, reinterpret_cast<void*>(&DetourPanelRepaint))) &&
        install_or_fail(detour_input_action_call_listeners_, fn_input_action_call_listeners_, reinterpret_cast<void*>(&DetourInputActionCallListeners)) &&
        install_or_fail(detour_option_loaded_, fn_option_loaded_, reinterpret_cast<void*>(&DetourOptionLoaded)) &&
        install_or_fail(detour_options_load_all_, fn_options_load_all_, reinterpret_cast<void*>(&DetourOptionsLoadAll)) &&
        install_or_fail(detour_account_options_, fn_account_options_, reinterpret_cast<void*>(&DetourAccountOptions)) &&
        install_or_fail(detour_character_entry_, fn_character_entry_, reinterpret_cast<void*>(&DetourCharacterEntry)) &&
        install_or_fail(detour_cell_update_, fn_cell_update_, reinterpret_cast<void*>(&DetourCellUpdate)) &&
        install_or_fail(detour_cell_remove_, fn_cell_remove_, reinterpret_cast<void*>(&DetourCellRemove)) &&
        install_or_fail(detour_cursor_update_, fn_cursor_update_, reinterpret_cast<void*>(&DetourCursorUpdate)) &&
        (fn_dofus_cursor_set_ == nullptr || install_or_fail(detour_dofus_cursor_set_, fn_dofus_cursor_set_, reinterpret_cast<void*>(&DetourDofusCursorSet))) &&
        (fn_dofus_cursor_remove_ == nullptr || install_or_fail(detour_dofus_cursor_remove_, fn_dofus_cursor_remove_, reinterpret_cast<void*>(&DetourDofusCursorRemove))) &&
        install_or_fail(detour_actions_assigned_, fn_actions_assigned_, reinterpret_cast<void*>(&DetourActionsAssigned)) &&
        install_or_fail(detour_options_save_all_, fn_options_save_all_, reinterpret_cast<void*>(&DetourOptionsSaveAll)) &&
        install_or_fail(detour_options_game_stopped_, fn_options_game_stopped_, reinterpret_cast<void*>(&DetourOptionsGameStopped)) &&
        install_or_fail(detour_options_container_save_, fn_options_container_save_, reinterpret_cast<void*>(&DetourOptionsContainerSave)) &&
        (fn_options_tab_init_ == nullptr || install_or_fail(detour_options_tab_init_, fn_options_tab_init_, reinterpret_cast<void*>(&DetourOptionsTabInit))) &&
        install_or_fail(detour_options_subscribe_after_load_, fn_options_subscribe_after_load_, reinterpret_cast<void*>(&DetourOptionsSubscribeAfterLoad)) &&
        install_or_fail(detour_camera_service_ctor_, fn_camera_service_ctor_, reinterpret_cast<void*>(&DetourCameraServiceCtor)) &&
        install_or_fail(detour_map_renderer_load_camera_, fn_map_renderer_load_camera_, reinterpret_cast<void*>(&DetourMapRendererLoadCamera)) &&
        install_or_fail(detour_map_renderer_apply_environment_, fn_map_renderer_apply_environment_, reinterpret_cast<void*>(&DetourMapRendererApplyEnvironment)) &&
        (fn_shader_frequency_synchronize_ == nullptr || install_or_fail(detour_shader_frequency_synchronize_, fn_shader_frequency_synchronize_, reinterpret_cast<void*>(&DetourShaderFrequencySynchronize))) &&
        (fn_shader_set_global_float_id_ == nullptr || install_or_fail(detour_shader_set_global_float_id_, fn_shader_set_global_float_id_, reinterpret_cast<void*>(&DetourShaderSetGlobalFloatId))) &&
        (fn_shader_set_global_float_name_ == nullptr || install_or_fail(detour_shader_set_global_float_name_, fn_shader_set_global_float_name_, reinterpret_cast<void*>(&DetourShaderSetGlobalFloatName))) &&
        (fn_shader_set_global_vector_id_ == nullptr || install_or_fail(detour_shader_set_global_vector_id_, fn_shader_set_global_vector_id_, reinterpret_cast<void*>(&DetourShaderSetGlobalVectorId))) &&
        (fn_shader_set_global_color_id_ == nullptr || install_or_fail(detour_shader_set_global_color_id_, fn_shader_set_global_color_id_, reinterpret_cast<void*>(&DetourShaderSetGlobalColorId))) &&
        (fn_shader_set_global_matrix_id_ == nullptr || install_or_fail(detour_shader_set_global_matrix_id_, fn_shader_set_global_matrix_id_, reinterpret_cast<void*>(&DetourShaderSetGlobalMatrixId))) &&
        (fn_shader_set_global_texture_id_ == nullptr || install_or_fail(detour_shader_set_global_texture_id_, fn_shader_set_global_texture_id_, reinterpret_cast<void*>(&DetourShaderSetGlobalTextureId))) &&
        (fn_shader_set_keyword_ == nullptr || install_or_fail(detour_shader_set_keyword_, fn_shader_set_keyword_, reinterpret_cast<void*>(&DetourShaderSetKeyword))) &&
        install_or_fail(detour_entity_manager_init_, fn_entity_manager_init_, reinterpret_cast<void*>(&DetourEntityManagerInit)) &&
        install_or_fail(detour_entity_populate_, fn_entity_populate_, reinterpret_cast<void*>(&DetourEntityPopulate)) &&
        install_or_fail(detour_entity_build_, fn_entity_build_, reinterpret_cast<void*>(&DetourEntityBuild)) &&
        install_or_fail(detour_entity_build_look_, fn_entity_build_look_, reinterpret_cast<void*>(&DetourEntityBuildLook)) &&
        install_or_fail(detour_entity_recycle_, fn_entity_recycle_, reinterpret_cast<void*>(&DetourEntityRecycle)) &&
        install_or_fail(detour_entity_visibility_, fn_entity_visibility_, reinterpret_cast<void*>(&DetourEntityVisibility)) &&
        install_or_fail(detour_entity_move_, fn_entity_move_, reinterpret_cast<void*>(&DetourEntityMove)) &&
        install_or_fail(detour_actor_converter_init_, fn_actor_converter_init_, reinterpret_cast<void*>(&DetourActorConverterInit)) &&
        install_or_fail(detour_actor_converter_create_typed_, fn_actor_converter_create_typed_, reinterpret_cast<void*>(&DetourActorConverterCreateTyped)) &&
        install_or_fail(detour_actor_converter_convert_, fn_actor_converter_convert_, reinterpret_cast<void*>(&DetourActorConverterConvert)) &&
        install_or_fail(detour_actor_converter_register_registry_, fn_actor_converter_register_registry_, reinterpret_cast<void*>(&DetourActorConverterRegisterRegistry)) &&
        install_or_fail(detour_window_title_apply_, fn_window_title_apply_, reinterpret_cast<void*>(&DetourWindowTitleApply)) &&
        (fn_window_focus_bring_to_front_ == nullptr || install_or_fail(detour_window_focus_bring_to_front_, fn_window_focus_bring_to_front_, reinterpret_cast<void*>(&DetourWindowFocusBringToFront))) &&
        install_or_fail(detour_map_controller_update_, fn_map_controller_update_, reinterpret_cast<void*>(&DetourMapControllerUpdate)) &&
        install_or_fail(detour_floor_element_on_enable_, fn_floor_element_on_enable_, reinterpret_cast<void*>(&DetourFloorElementOnEnable)) &&
        install_or_fail(detour_switch_threadpool_unsafe_, fn_switch_threadpool_unsafe_, reinterpret_cast<void*>(&DetourSwitchToThreadPoolUnsafe)) &&
        install_or_fail(detour_relogin_token_wait_, fn_relogin_token_wait_, reinterpret_cast<void*>(&DetourReloginTokenWait)) &&
        install_or_fail(detour_auth_screen_ctor_, fn_auth_screen_ctor_, reinterpret_cast<void*>(&DetourAuthScreenCtor)) &&
        install_or_fail(detour_console_service_reset_, fn_console_service_reset_, reinterpret_cast<void*>(&DetourConsoleServiceReset)) &&
        install_or_fail(detour_audio_master_start_, fn_audio_master_start_, reinterpret_cast<void*>(&DetourAudioMasterStart)) &&
        install_or_fail(detour_animated_sound_trigger_, fn_animated_sound_trigger_, reinterpret_cast<void*>(&DetourAnimatedSoundTrigger)) &&
        install_or_fail(detour_vfx_sound_update_, fn_vfx_sound_update_, reinterpret_cast<void*>(&DetourVfxSoundUpdate)) &&
        install_or_fail(detour_fight_input_checker_update_, fn_fight_input_checker_update_, reinterpret_cast<void*>(&DetourFightInputCheckerUpdate)) &&
        (fn_apply_animated_skins_ == nullptr || install_or_fail(detour_apply_animated_skins_, fn_apply_animated_skins_, reinterpret_cast<void*>(&DetourApplyAnimatedSkins))) &&
        (fn_apply_skin_list_move_next_ == nullptr || install_or_fail(detour_apply_skin_list_move_next_, fn_apply_skin_list_move_next_, reinterpret_cast<void*>(&DetourApplySkinListMoveNext))) &&
        (fn_animator2d_add_skin_ == nullptr || install_or_fail(detour_animator2d_add_skin_, fn_animator2d_add_skin_, reinterpret_cast<void*>(&DetourAnimator2DAddSkin))) &&
        (fn_lru_int_try_get_ == nullptr || install_or_fail(detour_lru_int_try_get_, fn_lru_int_try_get_, reinterpret_cast<void*>(&DetourLruIntTryGetValue))) &&
        (fn_lru_str_try_get_ == nullptr || install_or_fail(detour_lru_str_try_get_, fn_lru_str_try_get_, reinterpret_cast<void*>(&DetourLruStrTryGetValue))) &&
        (fn_resolve_entity_look_ == nullptr || install_or_fail(detour_resolve_entity_look_, fn_resolve_entity_look_, reinterpret_cast<void*>(&DetourResolveEntityLook))) &&
        (fn_slot_refresh_ == nullptr || install_or_fail(detour_slot_refresh_, fn_slot_refresh_, reinterpret_cast<void*>(&DetourSlotRefresh))) &&
        (fn_clean_animated_defs_ == nullptr || install_or_fail(detour_clean_animated_defs_, fn_clean_animated_defs_, reinterpret_cast<void*>(&DetourCleanAnimatedDefinitions))) &&
        (fn_clean_animated_skins_ == nullptr || install_or_fail(detour_clean_animated_skins_, fn_clean_animated_skins_, reinterpret_cast<void*>(&DetourCleanAnimatedSkins))) &&
        (fn_release_live_animated_asset_ == nullptr || install_or_fail(detour_release_live_animated_asset_, fn_release_live_animated_asset_, reinterpret_cast<void*>(&DetourReleaseLiveAnimatedAsset)));

    for (std::size_t r = 0u; ok && r < kUniTaskRunnerKindCount; ++r) {
        if (fn_unitask_set_sm_[r] != nullptr) {
            ok = install_or_fail(detour_unitask_set_sm_[r], fn_unitask_set_sm_[r], reinterpret_cast<void*>(kUniTaskSetSmDetours[r]));
        }
        if (ok && fn_unitask_run_[r] != nullptr) {
            ok = install_or_fail(detour_unitask_run_[r], fn_unitask_run_[r], reinterpret_cast<void*>(kUniTaskRunDetours[r]));
        }
        if (ok && fn_unitask_return_[r] != nullptr) {
            ok = install_or_fail(detour_unitask_return_[r], fn_unitask_return_[r], reinterpret_cast<void*>(kUniTaskReturnDetours[r]));
        }
        if (ok && fn_unitask_try_return_[r] != nullptr) {
            ok = install_or_fail(detour_unitask_try_return_[r], fn_unitask_try_return_[r], reinterpret_cast<void*>(kUniTaskTryReturnDetours[r]));
        }
    }

    for (std::size_t i = 0u; ok && i < option_write_hook_count_; ++i) {
        ok = install_or_fail(
            detour_option_write_[i],
            fn_option_write_[i],
            reinterpret_cast<void*>(kOptionWriteDetours[i]));
    }
    for (std::size_t i = 0u; ok && i < 4u; ++i) {
        ok = install_or_fail(detour_bus_zero_arg_[i], fn_bus_zero_arg_[i], reinterpret_cast<void*>(kBusZeroArgDetours[i]));
    }
    for (std::size_t i = 0u; ok && i < state_machine_hook_count_; ++i) {
        ok = install_or_fail(
            state_machine_hooks_[i].detour,
            state_machine_hooks_[i].target_fn,
            reinterpret_cast<void*>(kStateMachineDetours[i]));
    }

    if (!ok) {
        hooks_installed_ = true;
        UninstallHooks();
        return false;
    }

    hooks_installed_ = true;
    return true;
}

void SecondaryCompositorBootstrap::UninstallHooks() {
    if (!hooks_installed_) {
        return;
    }
    if (active_context_slot_ != 0u) {
        SwitchStaticContext(active_context_slot_, 0u);
    }
    SecondaryCompositorBootstrap* expected = this;
    g_active_secondary_bootstrap.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);

    for (std::size_t i = 0u; i < state_machine_hook_count_; ++i) {
        state_machine_hooks_[i].detour.Uninstall();
    }
    for (auto& d : detour_bus_zero_arg_) {
        d.Uninstall();
    }
    for (std::size_t r = 0u; r < kUniTaskRunnerKindCount; ++r) {
        detour_unitask_try_return_[r].Uninstall();
        detour_unitask_return_[r].Uninstall();
        detour_unitask_run_[r].Uninstall();
        detour_unitask_set_sm_[r].Uninstall();
    }
    for (std::size_t s = 1u; s < kMaxSlots; ++s) {
        ReleaseDeferredSkins(s);
    }
    ReleasePendingEntityPopulations();
    ReleaseAllDeferredAnimatedAssets();
    detour_release_live_animated_asset_.Uninstall();
    detour_clean_animated_skins_.Uninstall();
    detour_clean_animated_defs_.Uninstall();
    detour_slot_refresh_.Uninstall();
    detour_resolve_entity_look_.Uninstall();
    detour_lru_str_try_get_.Uninstall();
    detour_lru_int_try_get_.Uninstall();
    detour_animator2d_add_skin_.Uninstall();
    detour_apply_skin_list_move_next_.Uninstall();
    detour_apply_animated_skins_.Uninstall();
    detour_fight_input_checker_update_.Uninstall();
    detour_vfx_sound_update_.Uninstall();
    detour_animated_sound_trigger_.Uninstall();
    detour_audio_master_start_.Uninstall();
    detour_console_service_reset_.Uninstall();
    detour_auth_screen_ctor_.Uninstall();
    detour_relogin_token_wait_.Uninstall();
    detour_switch_threadpool_unsafe_.Uninstall();
    detour_floor_element_on_enable_.Uninstall();
    detour_map_controller_update_.Uninstall();
    pending_focus_request_token_.reset();
    detour_window_focus_bring_to_front_.Uninstall();
    detour_window_title_apply_.Uninstall();
    detour_actor_converter_register_registry_.Uninstall();
    detour_actor_converter_convert_.Uninstall();
    detour_actor_converter_create_typed_.Uninstall();
    detour_actor_converter_init_.Uninstall();
    detour_entity_move_.Uninstall();
    detour_entity_visibility_.Uninstall();
    detour_entity_recycle_.Uninstall();
    detour_entity_build_look_.Uninstall();
    detour_entity_build_.Uninstall();
    detour_entity_populate_.Uninstall();
    detour_entity_manager_init_.Uninstall();
    detour_shader_set_keyword_.Uninstall();
    detour_shader_set_global_texture_id_.Uninstall();
    detour_shader_set_global_matrix_id_.Uninstall();
    detour_shader_set_global_color_id_.Uninstall();
    detour_shader_set_global_vector_id_.Uninstall();
    detour_shader_set_global_float_name_.Uninstall();
    detour_shader_set_global_float_id_.Uninstall();
    detour_shader_frequency_synchronize_.Uninstall();
    detour_map_renderer_apply_environment_.Uninstall();
    detour_map_renderer_load_camera_.Uninstall();
    detour_camera_service_ctor_.Uninstall();
    detour_options_subscribe_after_load_.Uninstall();
    detour_options_tab_init_.Uninstall();
    for (std::size_t i = 0u; i < option_write_hook_count_; ++i) {
        detour_option_write_[i].Uninstall();
    }
    detour_options_container_save_.Uninstall();
    detour_options_game_stopped_.Uninstall();
    detour_options_save_all_.Uninstall();
    detour_actions_assigned_.Uninstall();
    detour_dofus_cursor_remove_.Uninstall();
    detour_dofus_cursor_set_.Uninstall();
    detour_cursor_update_.Uninstall();
    detour_cell_remove_.Uninstall();
    detour_cell_update_.Uninstall();
    detour_character_entry_.Uninstall();
    detour_account_options_.Uninstall();
    detour_options_load_all_.Uninstall();
    detour_option_loaded_.Uninstall();
    detour_input_action_call_listeners_.Uninstall();
    detour_panel_repaint_.Uninstall();
    detour_panel_update_for_repaint_.Uninstall();
    detour_panel_tick_scheduling_.Uninstall();
    detour_event_dispatcher_process_.Uninstall();
    detour_tween_on_callback_.Uninstall();
    detour_tween_despawn_.Uninstall();
    detour_tween_add_active_.Uninstall();
    detour_async_op_invoke_completion_.Uninstall();
    detour_delegate_list_clear_.Uninstall();
    detour_delegate_list_remove_.Uninstall();
    detour_delegate_list_add_.Uninstall();
    detour_view_hub_default_layer_.Uninstall();
    detour_ui_layers_clear_.Uninstall();
    detour_minimap_update_.Uninstall();
    detour_transition_start_.Uninstall();
    detour_post_process_update_.Uninstall();
    detour_render_pipeline_reinit_.Uninstall();
    detour_render_set_world_passes_.Uninstall();
    detour_transition_prepare_.Uninstall();
    detour_cartography_draw_.Uninstall();
    detour_hud_visibility_.Uninstall();
    detour_ui_layers_init_.Uninstall();
    detour_ui_layers_add_view_.Uninstall();
    detour_dont_destroy_.Uninstall();
    detour_instantiate_single_.Uninstall();
    detour_clone_single_.Uninstall();
    detour_create_game_object_.Uninstall();
    detour_active_scene_.Uninstall();
    detour_find_with_tag_.Uninstall();
    detour_camera_main_.Uninstall();
    detour_app_set_target_frame_rate_.Uninstall();
    detour_app_quit_.Uninstall();
    detour_launcher_disconnect_.Uninstall();
    detour_launcher_connect_.Uninstall();
    detour_dc_load_phase_.Uninstall();
    detour_dc_load_data_.Uninstall();
    detour_loc_init_.Uninstall();
    detour_bus_network_dispatch_.Uninstall();
    detour_compositor_awake_.Uninstall();
    hooks_installed_ = false;
}

}  // namespace single_window::adapters::sessions::dofus
