#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "Runtime/Adapters/Sessions/Dofus/SessionMethodDetour.h"
#include "Runtime/Core/Rendering/GlobalRenderArbiter.h"
#include "Runtime/Core/Sessions/BackgroundWorkPolicy.h"
#include "Runtime/Core/Sessions/OptionsSyncPolicy.h"
#include "Runtime/Adapters/Sessions/Dofus/ReloginPolicy.h"
#include "Runtime/SharedAssets/Retention/LiveAssetGuard.h"

#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/AsyncReflectionCache.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/BindingsTable.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/DiagnosticStats.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/InternalState.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/MapEnvironmentStore.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/PanelLookupCache.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/TargetSymbols.h"

namespace single_window::adapters::sessions::dofus {

struct BindingsDiscoveryContext;

// Instantiates and isolates secondary Dofus GameCompositor instances inside a single
// Unity process and single visible window without binary call-site patching or RenderTextures.
// All static Dofus singletons (LauncherConnection.s_zaapLink, CachedDataService flags,
// UI layer descriptors, and cached UI document pointers) are swapped strictly within RAII
// main-thread context scopes keyed by Compositor / EventBus / LauncherService ownership.
class SecondaryCompositorBootstrap {
public:
    static constexpr std::size_t kMaxSlots = 1u + 8u;
    static constexpr std::size_t kMaxStateMachineDetours = 160u;
    static constexpr std::size_t kMaxOptionWriteDetours = 4u;
    static constexpr std::size_t kLayerCount = secondary_compositor::kLayerCount;

    explicit SecondaryCompositorBootstrap(
        void* game_assembly_module,
        SecondaryCompositorTargetSymbols targets) noexcept;
    explicit SecondaryCompositorBootstrap(
        SecondaryCompositorBindings bindings) noexcept;
    ~SecondaryCompositorBootstrap();

    SecondaryCompositorBootstrap(const SecondaryCompositorBootstrap&) = delete;
    SecondaryCompositorBootstrap& operator=(const SecondaryCompositorBootstrap&) = delete;

    SecondaryCompositorResolveResult ResolveSymbols();
    bool InstallHooks();
    void UninstallHooks();

    bool IsResolved() const noexcept { return resolved_; }
    bool AreHooksInstalled() const noexcept { return hooks_installed_; }

    // Slot zero identifies the client compositor even when it has no account.
    // The optional primary_camera_gchandle is non-owning (owned by ExplicitUnityView) and
    // binds slot 0's camera for beginCameraRendering pass reconciliation.
    void RegisterPrimaryCompositor(
        void* primary_compositor,
        std::uintptr_t primary_camera_gchandle = 0u) noexcept;

    // Instantiates GameObject + GameCompositor for slot_index (1..kMaxSlots-1) under
    // isolated session context using the caller's already-staged Scene/Camera/UIDocument/ZaapLink.
    bool SpawnSecondaryCompositor(
        std::size_t slot_index,
        const SecondarySlotViewBinding& view_binding,
        std::string* failure_detail = nullptr);

    // Polls whether slot_index's GameCompositor has completed Compose() (isRunning == true)
    // and bound a distinct EventBus.
    bool PollSecondaryCompositorRunning(
        std::size_t slot_index,
        void** out_compositor_instance = nullptr) noexcept;

    // Destroys slot_index's GameCompositor GameObject and frees all 64-bit GC handles. Idempotent.
    bool DestroySecondaryCompositor(std::size_t slot_index) noexcept;

    using UiAttachment = secondary_compositor::UiAttachment;
    using OptionsStats = secondary_compositor::OptionsStats;
    using FirstMapUpdate = secondary_compositor::FirstMapUpdate;
    using PopulationSnapshot = secondary_compositor::PopulationSnapshot;
    using InteractionSnapshot = secondary_compositor::InteractionSnapshot;
    using ContextSwitchProfileStats = secondary_compositor::ContextSwitchProfileStats;
    using RenderArbiterStats = secondary_compositor::RenderArbiterStats;
    using MismatchSiteStat = secondary_compositor::MismatchSiteStat;
    using AsyncCallbackStats = secondary_compositor::AsyncCallbackStats;
    using InputRoutingStats = secondary_compositor::InputRoutingStats;
    using ReloginStats = secondary_compositor::ReloginStats;
    using AssetRetentionStats = secondary_compositor::AssetRetentionStats;
    static constexpr std::size_t kStateMachineOwnerKindSlots = secondary_compositor::kStateMachineOwnerKindSlots;
    static constexpr std::size_t kMaxMismatchSites = secondary_compositor::kMaxMismatchSites;

    UiAttachment InspectUiAttachment(std::size_t index) const noexcept;
    SecondaryCompositorSlotSnapshot InspectSlot(std::size_t slot_index) const noexcept;
    std::size_t ActiveContextSlot() const noexcept { return active_context_slot_; }
    void SetVisibleSlot(std::size_t slot_index);
    std::size_t VisibleSlot() const noexcept { return visible_slot_; }
    void SetLazyBackgroundUiEnabled(bool enabled) noexcept { bg_ui_deferral_.SetEnabled(enabled); }
    bool IsLazyBackgroundUiEnabled() const noexcept { return bg_ui_deferral_.IsEnabled(); }
    void SetSharedMapEnvironmentEnabled(bool enabled) noexcept {
        render_arbiter_.SetMapEnvironmentSharingEnabled(enabled);
    }
    bool IsSharedMapEnvironmentEnabled() const noexcept {
        return render_arbiter_.IsMapEnvironmentSharingEnabled();
    }
    core::sessions::BackgroundUiDeferralStats InspectBackgroundUiDeferral() const noexcept {
        return bg_ui_deferral_.Stats();
    }
    void SetNeutralHostMode(bool neutral) noexcept { neutral_host_mode_ = neutral; }
    bool IsNeutralHostMode() const noexcept { return neutral_host_mode_; }
    bool SaveSlotOptions(std::size_t slot_index);
    OptionsStats InspectOptionsStats() const noexcept { return options_stats_; }
    PopulationSnapshot InspectPopulation(std::size_t index) const noexcept {
        return index < kMaxSlots && IsCurrentThreadMain() ? population_[index] : PopulationSnapshot{};
    }
    InteractionSnapshot InspectInteraction(std::size_t index) const noexcept;
    std::uint64_t ContextSwitchCount() const noexcept { return context_switch_count_; }
    std::uint64_t ContextSwitchWallNs() const noexcept { return context_switch_wall_ns_; }
    ContextSwitchProfileStats InspectContextSwitchProfile() const noexcept {
        return context_switch_profile_;
    }
    std::uint64_t CameraUnifiedCount() const noexcept { return camera_unified_count_; }
    RenderArbiterStats InspectRenderArbiter() const noexcept { return render_arbiter_stats_; }
    InputRoutingStats InspectInputRouting() const noexcept { return input_routing_stats_; }
    ReloginStats InspectRelogin() const noexcept { return relogin_stats_; }
    static const char* StateMachineOwnerKindName(std::size_t kind) noexcept;
    AsyncCallbackStats InspectAsyncCallbacks() const noexcept { return async_callback_stats_; }
    std::uint64_t WorldRootsIsolatedCount() const noexcept { return world_roots_isolated_count_; }
    std::uint64_t PanelEventsScopedCount() const noexcept { return panel_events_scoped_count_; }
    std::uint64_t PanelUpdatesScopedCount() const noexcept { return panel_updates_scoped_count_; }
    std::uint64_t CursorResetsOnSwitchCount() const noexcept { return cursor_resets_on_switch_count_; }
    std::uint64_t CursorBgMutationsBlockedCount() const noexcept { return cursor_bg_mutations_blocked_count_; }
    std::uint64_t HiddenPanelInputsBlockedCount() const noexcept { return hidden_panel_inputs_blocked_count_; }
    std::uint64_t WindowTitleSuppressedCount() const noexcept { return window_title_suppressed_count_; }
    std::uint64_t AudioMasterOverridesCount() const noexcept { return audio_master_overrides_count_; }
    std::uint64_t AudioAnimatedSoundsRoutedCount() const noexcept { return audio_animated_sounds_routed_count_; }
    std::uint64_t AudioVfxSoundsRoutedCount() const noexcept { return audio_vfx_sounds_routed_count_; }
    std::uint64_t FightInputCheckerRoutedCount() const noexcept { return fight_input_checker_routed_count_; }
    std::uint64_t FightInputCheckerSuppressedCount() const noexcept { return fight_input_checker_suppressed_count_; }
    std::uint64_t SlotRefreshesRoutedCount() const noexcept { return slot_refreshes_routed_count_; }
    AssetRetentionStats InspectAssetRetention() const noexcept { return asset_retention_stats_; }
    std::size_t PendingEntityPopulationCount() const noexcept { return pending_entity_populations_.size(); }
    std::size_t DeferredAnimatedAssetCount() const noexcept { return live_asset_guard_.DeferredCount(); }
    std::size_t PurgeIdleDeferredAnimatedAssets(void (*release_override)(void*, const void*) = nullptr);
    std::size_t PendingDeferredSkinsCount() const noexcept {
        std::size_t total = 0u;
        for (std::size_t i = 1u; i < kMaxSlots; ++i) {
            total += slots_[i].pending_skins.size();
        }
        return total;
    }
    std::size_t TrackedUniTaskCount() const noexcept {
        std::lock_guard<std::mutex> lock(unitask_mutex_);
        return tracked_unitask_runners_.size();
    }
    std::size_t TrackedDelegateCount() const noexcept { return tracked_delegate_callbacks_.size(); }
    std::size_t TrackedTweenCount() const noexcept { return tracked_tweens_.size(); }
    std::size_t IsolatedStaticRefCount() const noexcept { return static_ref_descs_.size(); }
    std::size_t IsolatedStaticValCount() const noexcept { return static_val_descs_.size(); }
    std::size_t DirectStaticRefBoundCount() const noexcept { return direct_static_refs_bound_; }
    std::size_t DirectStaticValBoundCount() const noexcept { return direct_static_vals_bound_; }

    // Registers a managed class or individual static field for per-slot static context isolation.
    // Used by ResolveSymbols() at startup and directly by deterministic offline tests.
    bool RegisterAuctionCollection(void* owner, void* item_class);
    StaticIsolationClassStatus RegisterStaticIsolationClass(
        void* klass,
        bool include_readonly_collections,
        void* action_bar_lines_field = nullptr,
        const std::vector<std::string>& exclude_fields = {});
    bool RegisterStaticIsolationRefField(
        void* owner_class,
        void* field,
        void* field_type_class,
        bool alloc_for_secondary,
        bool seed_action_bar_lines,
        bool is_readonly_ref_array = false);

    // Only use a slot directly for synchronous projection after validating the session key.
    std::uintptr_t EnterSlotContext(std::size_t target_slot) noexcept;
    std::uintptr_t EnterCompositorContext(void* compositor_instance) noexcept;
    std::uintptr_t EnterBusContext(void* event_bus_instance) noexcept;
    void* FindUniqueNestedType(void* owner, const std::string& name) const noexcept;
    void* FindUniqueInstanceField(void* type, void* member_type, bool inherited = false) const noexcept;
    std::uintptr_t EnterBusOwnerContext(void* owner, void* bus_field) noexcept;
    void LeaveContext(std::uintptr_t token) noexcept;
    std::uintptr_t CurrentContextToken() const noexcept;
    bool IsContextTokenValid(std::uintptr_t token) const noexcept;
    static std::size_t DecodeContextSlot(std::uintptr_t token) noexcept;
    static std::uintptr_t EncodeContextToken(std::size_t slot, std::uint64_t generation) noexcept;

    // Deterministic hook handlers (invoked by x64 detours in-game and directly in offline tests).
    // Never mark handlers that invoke managed IL2CPP trampolines/fallbacks noexcept: on Windows x64,
    // IL2CPP throws native C++ Il2CppExceptionWrapper exceptions for C# exceptions, and unwinding
    // through a noexcept frame turns any caught C# exception into std::terminate() (0xc0000409/7).
    void* ResolveContextCamera(void* (*fallback)(const void*), const void* method_info);
    void* ResolveFindGameObjectWithTag(
        void* tag_str,
        void* (*fallback)(void*, const void*),
        const void* method_info);
    std::int32_t ResolveActiveScene(
        std::int32_t (*fallback)(const void*),
        const void* method_info);
    // Lazily synchronizes Unity's native active scene right before root GameObject creation
    // or unparented prefab instantiation, avoiding SetActiveScene on every context switch.
    void SyncNativeActiveSceneForCurrentContext() noexcept;
    void HandleCreateGameObject(
        void* self,
        void* name,
        void (*fallback)(void*, void*, const void*),
        const void* method_info);
    void* HandleCloneSingleObject(
        void* data,
        void* (*fallback)(void*, const void*),
        const void* method_info);
    void* HandleInstantiateSingleObject(
        void* data,
        const void* pos_ptr,
        const void* rot_ptr,
        void* (*fallback)(void*, const void*, const void*, const void*),
        const void* method_info);
    void HandleDontDestroyOnLoad(
        void* obj,
        void (*fallback)(void*, const void*),
        const void* method_info);
    void HandleLocalizedInit(
        void (*fallback)(const void*),
        const void* method_info);
    SecondaryUniTaskReturn* HandleDataCenterLoadData(
        SecondaryUniTaskReturn* out_ret,
        SecondaryUniTaskReturn* (*fallback)(SecondaryUniTaskReturn*, const void*),
        const void* method_info);
    void HandleDataCenterLoadPhase(
        std::int32_t phase,
        void (*fallback)(std::int32_t, const void*),
        const void* method_info);
    SecondaryUniTaskReturn* HandleLauncherConnect(
        SecondaryUniTaskReturn* out_ret,
        SecondaryUniTaskReturn* (*fallback)(SecondaryUniTaskReturn*, const void*),
        const void* method_info);
    void HandleLauncherDisconnect(
        void (*fallback)(const void*),
        const void* method_info);
    void HandleApplicationQuit(
        void (*fallback)(const void*),
        const void* method_info);
    using SetTargetFrameRateCallback = void (*)(std::int32_t, const void*);
    void HandleApplicationSetTargetFrameRate(
        std::int32_t value,
        SetTargetFrameRateCallback fallback,
        const void* method_info);
    void ReconcileTargetFrameRate() noexcept;
    void SetWindowMinimized(bool minimized) noexcept;
    bool IsWindowMinimized() const noexcept { return render_arbiter_.IsWindowMinimized(); }
    std::int32_t CurrentTargetFrameRate() const noexcept {
        return (resolved_ && IsCurrentThreadMain() && bindings_.application_get_target_frame_rate != nullptr)
            ? bindings_.application_get_target_frame_rate(nullptr)
            : 0;
    }
    std::int32_t DesiredTargetFrameRateOrZero() const noexcept {
        return render_arbiter_.DesiredTargetFrameRate().value_or(0);
    }
    bool IsTargetFrameRateAuthoritative() const noexcept {
        return render_arbiter_.IsTargetFrameRateAuthoritative();
    }
    void SyncAuthoritativeFpsFromSlot(std::size_t slot_index);

    // Remaps a primary Core.Services.UI.Common.Layer pointer to slot_index's cloned Layer
    // when an async Addressables UI load retains an out-of-context Layer reference.
    void* RemapLayerForSlot(std::size_t slot_index, void* layer_obj) noexcept;

    // Routes UiLayers.AddView(Layer, View) into the owning service instance's session context and
    // remaps any primary Layer pointer to the secondary slot's cloned Layer.
    void HandleUiLayersAddView(
        void* ui_layers_service,
        void* layer_obj,
        void* view_obj,
        void (*fallback)(void*, void*, void*, const void*),
        const void* method_info);

    std::uintptr_t EnterCartographyContext(void* view) noexcept;
    const char* InspectMinimap(std::size_t index, const char** state = nullptr) const noexcept;
    using MinimapUpdateCallback = void (*)(void*, std::int32_t, const void*);
    void HandleMinimapUpdate(void* banner, std::int32_t area, MinimapUpdateCallback callback,
                             const void* method_info);
    using CartographyDrawCallback = void (*)(void*, bool, const void*);
    void HandleCartographyDraw(void* view, bool refresh, CartographyDrawCallback callback,
                               const void* method_info);
    using HudVisibilityCallback = void (*)(void*, void*, const void*);
    void HandleHudVisibility(void* service, void* event, HudVisibilityCallback callback,
                             const void* method_info);

    void HandleUiLayersZeroArg(
        void* ui_layers_service,
        void (*fallback)(void*, const void*),
        const void* method_info);

    // Routes view-hub default-layer lookup into the owning view hub's session context
    // and remaps any primary Layer reference to the secondary slot's cloned Layer.
    void* HandleViewHubDefaultLayer(
        void* view_hub,
        void* (*fallback)(void*, const void*),
        const void* method_info);

    // Intercepts DelegateList<T> registration (Add / Remove / Clear) and
    // AsyncOperationBase<T>.InvokeCompletionEvent to capture individual FIFO (slot, generation)
    // ownership per callback, skip retired-generation callbacks, and isolate multi-session
    // completion lists while delegating list cleanup back to Unity's own DelegateList<T>.Clear().
    using DelegateListCallback = void (*)(void*, void*, const void*);
    void HandleDelegateListAdd(
        void* delegate_list,
        void* action_delegate,
        DelegateListCallback fallback,
        const void* method_info);
    void HandleDelegateListRemove(
        void* delegate_list,
        void* action_delegate,
        DelegateListCallback fallback,
        const void* method_info);
    void HandleDelegateListClear(
        void* delegate_list,
        void (*fallback)(void*, const void*),
        const void* method_info);
    void HandleAsyncOpInvokeCompletionEvent(
        void* async_op,
        void (*fallback)(void*, const void*),
        const void* method_info);

    // Intercepts DOTween TweenManager.AddActiveTween / Despawn and Tween.OnTweenCallback
    // to bind each active Tween to its creating (slot, generation), clean up on pool recycle,
    // and execute every tween callback inside its validated owner context.
    using TweenDespawnCallback = void (*)(void*, bool, const void*);
    using TweenOnCallbackFn = bool (*)(void*, void*, const void*);
    void HandleTweenAddActive(
        void* tween,
        void (*fallback)(void*, const void*),
        const void* method_info);
    void HandleTweenDespawn(
        void* tween,
        bool modify_active_lists,
        TweenDespawnCallback fallback,
        const void* method_info);
    bool HandleTweenOnCallback(
        void* callback,
        void* tween,
        TweenOnCallbackFn fallback,
        const void* method_info);

    // Intercepts UniTask's three shared generic state-machine runners
    // (AsyncUniTaskVoid<T>, AsyncUniTask<T>, AsyncUniTask<T, R>) to bind each pooled runner
    // to its creating (slot, generation) at SetStateMachine, restore that context on Run,
    // and clear tracking before the runner returns to TaskPool.
    using UniTaskSetStateMachineFn = void (*)(void*, void**, const void*);
    using UniTaskTryReturnFn = bool (*)(void*, const void*);
    void HandleUniTaskSetStateMachine(
        void* state_machine_ref,
        void** runner_field_ref,
        UniTaskSetStateMachineFn fallback,
        const void* method_info);
    void HandleUniTaskRun(
        void* runner,
        void (*fallback)(void*, const void*),
        const void* method_info,
        std::size_t runner_kind = 0u);
    void HandleUniTaskReturn(
        void* runner,
        void (*fallback)(void*, const void*),
        const void* method_info);
    bool HandleUniTaskTryReturn(
        void* runner,
        UniTaskTryReturnFn fallback,
        const void* method_info);

    // World, camera, entity, UI-panel, options, and window-title isolation handlers.
    using ServiceCallback = void (*)(void*, const void*);
    using ActionsCallback = void (*)(void*, void*, const void*);
    void HandleCellSelection(void* selection, void* cells, ServiceCallback update, ActionsCallback remove,
                             const void* info);
    using InputActionCallListenersFn = void (*)(
        void* state,
        std::int32_t action_index,
        void* action_map,
        std::int32_t phase,
        void* listeners,
        void* callback_name,
        const void* method_info);
    void HandleInputActionCallListeners(
        void* state,
        std::int32_t action_index,
        void* action_map,
        std::int32_t phase,
        void* listeners,
        void* callback_name,
        InputActionCallListenersFn fallback,
        const void* method_info);
    void HandleAccountOptions(void* service, ServiceCallback next, const void* info);
    void HandleCharacterEntry(void* service, ServiceCallback next, const void* info);
    void HandleReloginTokenWait(void* state_machine, ServiceCallback fallback, const void* method_info);
    using AuthScreenCtorFn = void (*)(void*, bool, bool, const void*);
    void HandleAuthScreenCtor(
        void* evt, bool auto_connect, bool show_login_ui, AuthScreenCtorFn fallback, const void* method_info);
    void HandleConsoleServiceReset(void* service, ServiceCallback fallback, const void* method_info);
    void HandleAudioMasterStart(void* audio_master, ServiceCallback fallback, const void* method_info);
    void HandleAnimatedSoundTrigger(void* state_machine, ServiceCallback fallback, const void* method_info);
    void HandleVfxSoundUpdate(void* vfx_sound, ServiceCallback fallback, const void* method_info);
    void HandleFightInputCheckerUpdate(void* input_checker, ServiceCallback fallback, const void* method_info);
    void HandleCursorUpdate(void* service, ServiceCallback next, const void* info);
    using DofusCursorSetFn = void (*)(std::int32_t, std::int64_t, std::int32_t, void*, const void*);
    using DofusCursorRemoveFn = void (*)(std::int32_t, void*, const void*);
    void HandleDofusCursorSet(
        std::int32_t layer, std::int64_t cursor_type, std::int32_t cursor_state, void* target,
        DofusCursorSetFn fallback, const void* method_info);
    void HandleDofusCursorRemove(
        std::int32_t layer, void* key, DofusCursorRemoveFn fallback, const void* method_info);
    void HandleActionsAssigned(void* service, void* asset, ActionsCallback next, const void* info);
    void HandleEventDispatcherProcessEvent(
        void* dispatcher, void* evt, void* panel,
        void (*fallback)(void*, void*, void*, const void*), const void* method_info);
    // Scopes UI Toolkit panel-driven callbacks (scheduled timers like TooltipManipulator/banners,
    // layout/bindings, and generateVisualContent repaints like AreaChartElement hover callbacks)
    // to the owning session of the panel being updated or repainted.
    void HandlePanelScopedZeroArg(
        void* panel, ServiceCallback fallback, const void* method_info);
    void HandlePanelUpdateForRepaint(
        void* panel, ServiceCallback fallback, const void* method_info);
    void HandlePanelRepaint(
        void* panel, void* evt, ActionsCallback fallback, const void* method_info);
    using OptionCheck = bool (*)(void*, const void*);
    using OptionWriteCallback = void (*)(void*, std::uintptr_t, const void*);
    using OptionsTabInitCallback = void (*)(void*, bool, bool, std::int32_t, const void*);
    bool HandleOptionLoaded(void* option, OptionCheck original, const void* info) const;
    void* HandleOptionsLoadAll(
        void* options_service, std::int32_t binding,
        void* (*fallback)(void*, std::int32_t, const void*), const void* method_info);
    void HandleOptionsSaveAll(
        void* options_service, bool create_backup,
        void (*fallback)(void*, bool, const void*), const void* method_info);
    void HandleOptionsGameStopped(
        void* options_service, void* evt,
        ActionsCallback fallback, const void* method_info);
    void HandleOptionsContainerSave(
        void* container, ServiceCallback fallback, const void* method_info);
    void HandleOptionWrite(
        void* option, std::uintptr_t value_arg,
        OptionWriteCallback fallback, const void* method_info);
    void HandleOptionsTabInit(
        void* tab, bool force, bool player_connected, std::int32_t category,
        OptionsTabInitCallback fallback, const void* method_info);
    void HandleOptionsSubscribeAfterLoad(
        void* options_service, void* action, std::int32_t binding,
        void (*fallback)(void*, void*, std::int32_t, const void*), const void* method_info);
    using StaticBoolCallback = void (*)(bool, const void*);
    void HandleRenderSetWorldPasses(bool enabled, StaticBoolCallback fallback, const void* method_info);
    void HandleRenderPipelineReinit(bool enabled, StaticBoolCallback fallback, const void* method_info);
    void HandlePostProcessUpdate(void* params, ServiceCallback fallback, const void* method_info);
    void SyncPostProcessVolumes();
    void SyncPostProcessVolumeForSlot(std::size_t slot_index);
    // Tracks per-slot PreLoadMap loading operations (closure lifetime and completion flag)
    // without touching the shared URP map pass during context switches.
    void ObservePreLoadMapStep(
        std::size_t slot_index,
        void* state_machine,
        ServiceCallback step,
        const void* method_info);
    // Applies the rendering camera's logical map-pass state right before URP AddRenderPasses.
    void ReconcileMapPassForCamera(void* camera) noexcept;
    bool IsSlotMapPassSuspended(std::size_t slot_index) const noexcept {
        return render_arbiter_.IsMapPassSuspended(slot_index);
    }
    using TransitionCallback = void (*)(void*, void*, const void*);
    void HandleMapTransition(void* service, void* argument, TransitionCallback original, const void* method_info);
    void HandleCameraServiceCtor(
        void* camera_service, void (*fallback)(void*, const void*), const void* method_info);
    SecondaryUniTaskReturn* HandleMapRendererLoadCamera(
        SecondaryUniTaskReturn* out_ret, void* map_renderer, void* camera,
        SecondaryUniTaskReturn* (*fallback)(SecondaryUniTaskReturn*, void*, void*, const void*),
        const void* method_info);
    using ShaderVec4 = secondary_compositor::ShaderVec4;
    using ShaderMat4 = secondary_compositor::ShaderMat4;
    using ShaderSetFloatIdCallback = void (*)(std::int32_t, float, const void*);
    using ShaderSetFloatNameCallback = void (*)(void*, float, const void*);
    using ShaderSetVec4Callback = void (*)(std::int32_t, const ShaderVec4*, const void*);
    using ShaderSetMat4Callback = void (*)(std::int32_t, const ShaderMat4*, const void*);
    using ShaderSetTextureCallback = void (*)(std::int32_t, void*, const void*);
    using ShaderSetKeywordCallback = void (*)(const std::uint32_t*, bool, const void*);

    void HandleMapRendererApplyEnvironment(
        void* map_renderer, ServiceCallback fallback, const void* method_info);
    void HandleShaderFrequencySynchronize(
        void* freq_manager, ServiceCallback fallback, const void* method_info);
    bool ReplayMapEnvironmentForSlot(std::size_t slot_index);
    void HandleShaderSetGlobalFloatId(
        std::int32_t name_id, float value, ShaderSetFloatIdCallback fallback, const void* method_info);
    void HandleShaderSetGlobalFloatName(
        void* name_str, float value, ShaderSetFloatNameCallback fallback, const void* method_info);
    void HandleShaderSetGlobalVectorId(
        std::int32_t name_id, const ShaderVec4* value, ShaderSetVec4Callback fallback, const void* method_info);
    void HandleShaderSetGlobalColorId(
        std::int32_t name_id, const ShaderVec4* value, ShaderSetVec4Callback fallback, const void* method_info);
    void HandleShaderSetGlobalMatrixId(
        std::int32_t name_id, const ShaderMat4* value, ShaderSetMat4Callback fallback, const void* method_info);
    void HandleShaderSetGlobalTextureId(
        std::int32_t name_id, void* texture, ShaderSetTextureCallback fallback, const void* method_info);
    void HandleShaderSetKeyword(
        const std::uint32_t* keyword, bool value, ShaderSetKeywordCallback fallback, const void* method_info);

    void HandleNativeShaderFrequencySynchronize(void* freq_manager, const void* method_info);
    void HandleNativeShaderSetGlobalFloatId(std::int32_t name_id, float value, const void* method_info);
    void HandleNativeShaderSetGlobalFloatName(void* name_str, float value, const void* method_info);
    void HandleNativeShaderSetGlobalVectorId(std::int32_t name_id, const ShaderVec4* value, const void* method_info);
    void HandleNativeShaderSetGlobalColorId(std::int32_t name_id, const ShaderVec4* value, const void* method_info);
    void HandleNativeShaderSetGlobalMatrixId(std::int32_t name_id, const ShaderMat4* value, const void* method_info);
    void HandleNativeShaderSetGlobalTextureId(std::int32_t name_id, void* texture, const void* method_info);
    void HandleNativeShaderSetKeyword(const std::uint32_t* keyword, bool value, const void* method_info);
    void HandleEntityManagerInit(
        void* manager, void (*fallback)(void*, const void*), const void* method_info);
    bool HandleEntityPopulate(
        void* population, void* entity_info,
        void (*fallback)(void*, void*, const void*), const void* method_info);
    using ResolveEntityLookFn = void* (*)(void*, void*, const void*);
    void* HandleResolveEntityLook(
        void* service, void* entity_info,
        ResolveEntityLookFn fallback, const void* method_info);
    void FlushPendingEntityPopulations(
        std::uint64_t now_ms_override = 0u,
        void (*populate_override)(void*, void*, const void*) = nullptr,
        ResolveEntityLookFn resolve_look_override = nullptr);
    void HandleSlotRefresh(
        void* slot_element, ServiceCallback fallback, const void* method_info);
    using CleanAnimatedDefsFn = void* (*)(void*, const void*);
    void* HandleCleanAnimatedDefinitions(
        void* cache, CleanAnimatedDefsFn fallback, const void* method_info);
    void HandleCleanAnimatedSkins(
        void* cache, ServiceCallback fallback, const void* method_info);
    void HandleReleaseLiveAnimatedAsset(
        void* asset, ServiceCallback fallback, const void* method_info);
    void PurgeDeferredAnimatedAssets(
        bool force_all = false,
        ServiceCallback release_override = nullptr);
    void* HandleEntityBuild(
        void* render_service, void* entity_info, void* a2, std::uint8_t a3, std::uint8_t a4,
        void* (*fallback)(void*, void*, void*, std::uint8_t, std::uint8_t, const void*),
        const void* method_info);
    void* HandleEntityBuildLook(
        void* render_service, std::int64_t id, void* look, void* a3,
        void* (*fallback)(void*, std::int64_t, void*, void*, const void*),
        const void* method_info);
    void HandleEntityRecycle(
        void* animated_entity, void (*fallback)(void*, const void*), const void* method_info);
    bool HandleEntityVisibility(
        void* animated_entity, bool (*fallback)(void*, const void*), const void* method_info);
    void HandleEntityMove(
        void* animated_entity, std::int32_t cell_id,
        void (*fallback)(void*, std::int32_t, const void*), const void* method_info);
    void HandleActorConverterInit(
        void* converter_service, void (*fallback)(void*, const void*), const void* method_info);
    void* HandleActorConverterCreateTyped(
        void* converter_service, std::int64_t id, std::int32_t kind,
        void* (*fallback)(void*, std::int64_t, std::int32_t, const void*), const void* method_info);
    void HandleActorConverterConvert(
        void* converter_service, void* actor,
        void (*fallback)(void*, void*, const void*), const void* method_info);
    void HandleActorConverterRegisterRegistry(
        void* registry, void (*fallback)(void*, const void*), const void* method_info);
    void HandleWindowTitleApply(
        void* title_service, void* title_str,
        void (*fallback)(void*, void*, const void*), const void* method_info);
    using StaticVoidCallback = void (*)(const void*);
    void HandleWindowFocusBringToFront(StaticVoidCallback fallback, const void* method_info);
    std::optional<std::size_t> ConsumePendingFocusRequest() noexcept {
        const auto token = pending_focus_request_token_;
        pending_focus_request_token_.reset();
        if (!token || !IsContextTokenValid(*token)) return std::nullopt;
        return DecodeContextSlot(*token);
    }
    std::uint64_t WindowFocusRequestsCount() const noexcept { return window_focus_requests_count_; }
    std::uint64_t WindowFocusSwitchesRequestedCount() const noexcept { return window_focus_switches_requested_; }
    void HandleMapControllerUpdate(
        void* map_controller, void (*fallback)(void*, const void*), const void* method_info);
    void HandlePreviewInlineStep(
        void* state_machine, ServiceCallback fallback, const void* method_info);
    void HandleSwitchToThreadPool(
        void* awaiter, void* continuation, ActionsCallback fallback, const void* method_info);
    void HandleFloorElementOnEnable(
        void* floor_element, void (*fallback)(void*, const void*), const void* method_info);
    void HandleApplyAnimatedSkins(
        void* animated, ServiceCallback fallback, const void* method_info);
    void HandleApplySkinListMoveNext(
        void* state_machine, ServiceCallback fallback, const void* method_info);
    void HandleAnimator2DAddSkin(
        void* animator, void* skin_asset, ActionsCallback fallback, const void* method_info);
    using DeferredSkinClockFn = std::uint64_t (*)() noexcept;
    void SetDeferredSkinClockForTesting(DeferredSkinClockFn clock_fn) noexcept {
        deferred_skin_clock_fn_ = clock_fn;
    }
    void DrainDeferredSkins(ServiceCallback apply_skins_override = nullptr);
    using LruIntTryGetFn = bool (*)(void*, std::int32_t, void**, const void*);
    using LruStrTryGetFn = bool (*)(void*, void*, void**, const void*);
    bool HandleLruIntTryGetValue(
        void* cache, std::int32_t key, void** out_value, LruIntTryGetFn fallback, const void* method_info);
    bool HandleLruStrTryGetValue(
        void* cache, void* key, void** out_value, LruStrTryGetFn fallback, const void* method_info);

    // Computes the unboxed field offset for value-type (struct) async state machines on x64 IL2CPP.
    // IL2CPP FieldInfo offsets always include the 16-byte Il2CppObject header (2 * sizeof(void*));
    // MoveNext on a struct state machine receives an unboxed pointer without that header.
    static std::size_t ComputeStateMachineThisOffset(
        std::size_t il2cpp_field_offset,
        bool is_valuetype) noexcept;

    // The owner can be the receiver or a captured service argument.
    void* ReadStateMachineThis(
        void* state_machine,
        void* this_field,
        bool is_valuetype,
        std::size_t unboxed_offset) const noexcept;

    // Internal native detour bridges.
    void HandleNativeCompositorAwake(void* self, const void* method_info);
    void HandleNativeStateMachineMoveNext(std::size_t idx, void* state_machine, const void* method_info);
    void HandleNativeBusNetworkDispatch(
        void* bus, void* a1, void* a2, void* a3, void* a4, const void* method_info);
    void HandleNativeBusZeroArg(std::size_t idx, void* bus, const void* method_info);
    void HandleNativeUiLayersAddView(
        void* ui_layers_service, void* layer_obj, void* view_obj, const void* method_info);
    void HandleNativeUiLayersInit(void* ui_layers_service, const void* method_info);
    void HandleNativeMinimapUpdate(void* banner, std::int32_t area, const void* method_info);
    void HandleNativeCartographyDraw(void* view, bool refresh, const void* method_info);
    void HandleNativeHudVisibility(void* service, void* event, const void* method_info);
    void HandleNativeUiLayersClear(void* ui_layers_service, const void* method_info);
    void* HandleNativeViewHubDefaultLayer(void* view_hub, const void* method_info);
    void HandleNativeDelegateListAdd(void* delegate_list, void* action_delegate, const void* method_info);
    void HandleNativeDelegateListRemove(void* delegate_list, void* action_delegate, const void* method_info);
    void HandleNativeDelegateListClear(void* delegate_list, const void* method_info);
    void HandleNativeAsyncOpInvokeCompletionEvent(void* async_op, const void* method_info);
    void HandleNativeTweenAddActive(void* tween, const void* method_info);
    void HandleNativeTweenDespawn(void* tween, bool modify_active_lists, const void* method_info);
    bool HandleNativeTweenOnCallback(void* callback, void* tween, const void* method_info);
    void HandleNativeUniTaskSetStateMachine(
        std::size_t runner_kind, void* state_machine_ref, void** runner_field_ref, const void* method_info);
    void HandleNativeUniTaskRun(std::size_t runner_kind, void* runner, const void* method_info);
    void HandleNativeUniTaskReturn(std::size_t runner_kind, void* runner, const void* method_info);
    bool HandleNativeUniTaskTryReturn(std::size_t runner_kind, void* runner, const void* method_info);
    void HandleNativeEventDispatcherProcessEvent(void* dispatcher, void* evt, void* panel, const void* method_info);
    void HandleNativePanelTickSchedulingUpdaters(void* panel, const void* method_info);
    void HandleNativePanelUpdateForRepaint(void* panel, const void* method_info);
    void HandleNativePanelRepaint(void* panel, void* evt, const void* method_info);
    bool HandleNativeOptionLoaded(void* option, const void* info) const;
    void* HandleNativeOptionsLoadAll(void* options_service, std::int32_t binding, const void* method_info);
    void HandleNativeAccountOptions(void* service, const void* info);
    void HandleNativeCharacterEntry(void* service, const void* info);
    void HandleNativeInputActionCallListeners(
        void* state,
        std::int32_t action_index,
        void* action_map,
        std::int32_t phase,
        void* listeners,
        void* callback_name,
        const void* method_info);
    void HandleNativeCellUpdate(void* selection, const void* info);
    void HandleNativeCellRemove(void* selection, void* cells, const void* info);
    void HandleNativeCursorUpdate(void* service, const void* info);
    void HandleNativeDofusCursorSet(
        std::int32_t layer, std::int64_t cursor_type, std::int32_t cursor_state, void* target,
        const void* method_info);
    void HandleNativeDofusCursorRemove(std::int32_t layer, void* key, const void* method_info);
    void HandleNativeActionsAssigned(void* service, void* asset, const void* info);
    void HandleNativeOptionsSaveAll(void* options_service, bool create_backup, const void* method_info);
    void HandleNativeOptionsGameStopped(void* options_service, void* evt, const void* method_info);
    void HandleNativeOptionsContainerSave(void* container, const void* method_info);
    void HandleNativeOptionWrite(std::size_t idx, void* option, std::uintptr_t value_arg, const void* method_info);
    void HandleNativeOptionsTabInit(
        void* tab, bool force, bool player_connected, std::int32_t category, const void* method_info);
    void HandleNativeOptionsSubscribeAfterLoad(void* options_service, void* action, std::int32_t binding, const void* method_info);
    void HandleNativeRenderSetWorldPasses(bool enabled, const void* method_info);
    void HandleNativeRenderPipelineReinit(bool enabled, const void* method_info);
    void HandleNativePostProcessUpdate(void* params, const void* method_info);
    void HandleNativeTransitionPrepare(void* service, const void* method_info);
    void HandleNativeTransitionStart(void* service, void* callback, const void* method_info);
    void HandleNativeCameraServiceCtor(void* camera_service, const void* method_info);
    SecondaryUniTaskReturn* HandleNativeMapRendererLoadCamera(
        SecondaryUniTaskReturn* out_ret, void* map_renderer, void* camera, const void* method_info);
    void HandleNativeMapRendererApplyEnvironment(void* map_renderer, const void* method_info);
    void HandleNativeEntityManagerInit(void* manager, const void* method_info);
    void HandleNativeEntityPopulate(void* population, void* entity_info, const void* method_info);
    void* HandleNativeResolveEntityLook(void* service, void* entity_info, const void* method_info);
    void HandleNativeSlotRefresh(void* slot_element, const void* method_info);
    void* HandleNativeCleanAnimatedDefinitions(void* cache, const void* method_info);
    void HandleNativeCleanAnimatedSkins(void* cache, const void* method_info);
    void HandleNativeReleaseLiveAnimatedAsset(void* asset, const void* method_info);
    void* HandleNativeEntityBuild(
        void* render_service, void* entity_info, void* a2, std::uint8_t a3, std::uint8_t a4, const void* method_info);
    void* HandleNativeEntityBuildLook(
        void* render_service, std::int64_t id, void* look, void* a3, const void* method_info);
    void HandleNativeEntityRecycle(void* animated_entity, const void* method_info);
    bool HandleNativeEntityVisibility(void* animated_entity, const void* method_info);
    void HandleNativeEntityMove(void* animated_entity, std::int32_t cell_id, const void* method_info);
    void HandleNativeActorConverterInit(void* converter_service, const void* method_info);
    void* HandleNativeActorConverterCreateTyped(void* converter_service, std::int64_t id, std::int32_t kind, const void* method_info);
    void HandleNativeActorConverterConvert(void* converter_service, void* actor, const void* method_info);
    void HandleNativeActorConverterRegisterRegistry(void* registry, const void* method_info);
    void HandleNativeWindowTitleApply(void* title_service, void* title_str, const void* method_info);
    void HandleNativeWindowFocusBringToFront(const void* method_info);
    void HandleNativeMapControllerUpdate(void* map_controller, const void* method_info);
    void HandleNativeSwitchToThreadPoolUnsafe(void* awaiter, void* continuation, const void* method_info);
    void HandleNativeFloorElementOnEnable(void* floor_element, const void* method_info);
    void HandleNativeReloginTokenWait(void* state_machine, const void* method_info);
    void HandleNativeAuthScreenCtor(void* evt, bool auto_connect, bool show_login_ui, const void* method_info);
    void HandleNativeConsoleServiceReset(void* service, const void* method_info);
    void HandleNativeAudioMasterStart(void* audio_master, const void* method_info);
    void HandleNativeAnimatedSoundTrigger(void* state_machine, const void* method_info);
    void HandleNativeVfxSoundUpdate(void* vfx_sound, const void* method_info);
    void HandleNativeFightInputCheckerUpdate(void* input_checker, const void* method_info);
    void HandleNativeApplyAnimatedSkins(void* animated, const void* method_info);
    void HandleNativeApplySkinListMoveNext(void* state_machine, const void* method_info);
    void HandleNativeAnimator2DAddSkin(void* animator, void* skin_asset, const void* method_info);
    bool HandleNativeLruIntTryGetValue(void* cache, std::int32_t key, void** out_value, const void* method_info);
    bool HandleNativeLruStrTryGetValue(void* cache, void* key, void** out_value, const void* method_info);

    void* TrampolineCameraGetMain() const noexcept { return detour_camera_main_.Trampoline(); }
    void* TrampolineFindWithTag() const noexcept { return detour_find_with_tag_.Trampoline(); }
    void* TrampolineGetActiveScene() const noexcept { return detour_active_scene_.Trampoline(); }
    void* TrampolineCreateGameObject() const noexcept { return detour_create_game_object_.Trampoline(); }
    void* TrampolineCloneSingle() const noexcept { return detour_clone_single_.Trampoline(); }
    void* TrampolineInstantiateSingle() const noexcept { return detour_instantiate_single_.Trampoline(); }
    void* TrampolineDontDestroy() const noexcept { return detour_dont_destroy_.Trampoline(); }
    void* TrampolineLocInit() const noexcept { return detour_loc_init_.Trampoline(); }
    void* TrampolineDcLoadData() const noexcept { return detour_dc_load_data_.Trampoline(); }
    void* TrampolineDcLoadPhase() const noexcept { return detour_dc_load_phase_.Trampoline(); }
    void* TrampolineLauncherConnect() const noexcept { return detour_launcher_connect_.Trampoline(); }
    void* TrampolineLauncherDisconnect() const noexcept { return detour_launcher_disconnect_.Trampoline(); }
    void* TrampolineAppQuit() const noexcept { return detour_app_quit_.Trampoline(); }
    void* TrampolineAppSetTargetFrameRate() const noexcept {
        return detour_app_set_target_frame_rate_.Trampoline();
    }

private:
    using StateMachineOwnerKind = secondary_compositor::StateMachineOwnerKind;
    using StaticRefDescriptor = secondary_compositor::StaticRefDescriptor;
    using StaticValDescriptor = secondary_compositor::StaticValDescriptor;
    using StateMachineHookSlot = secondary_compositor::StateMachineHookSlot;
    using TrackedMapLoadOperation = secondary_compositor::TrackedMapLoadOperation;
    using OptionEntry = secondary_compositor::OptionEntry;
    using TrackedDelegateCallback = secondary_compositor::TrackedDelegateCallback;
    using TrackedTweenOwner = secondary_compositor::TrackedTweenOwner;
    using TrackedUniTaskRunner = secondary_compositor::TrackedUniTaskRunner;
    using PinnedStaticRef = secondary_compositor::PinnedStaticRef;
    using ResolvedCallbackOwner = secondary_compositor::ResolvedCallbackOwner;
    using ActionOwner = secondary_compositor::ActionOwner;
    using EntityPopulateAttempt = secondary_compositor::EntityPopulateAttempt;
    using PendingEntityPopulation = secondary_compositor::PendingEntityPopulation;
    using PendingPopulationKey = secondary_compositor::PendingPopulationKey;
    using PendingPopulationKeyHash = secondary_compositor::PendingPopulationKeyHash;
    using SlotState = secondary_compositor::SlotState;

    void ObserveWidgetManager(std::size_t slot, void* manager) noexcept;
    void TrackOptions(void* service);
    std::size_t FindSlotByOptionContainer(void* container) const noexcept;
    std::size_t FindSlotByOption(void* option, const OptionEntry** out_entry = nullptr) const noexcept;
    unsigned PropagateSharedOption(
        std::size_t source_slot,
        void* source_container,
        const SecondaryCompositorBindings::SharedOptionBinding& opt);
    void SyncAllSharedOptionsFromSlot(std::size_t source_slot, void* options_service);

    std::size_t FindSlotByCompositor(void* compositor_instance) const noexcept;
    std::size_t FindSlotByBus(void* event_bus_instance) const noexcept;
    std::size_t FindSlotByProvider(void* source, void* provider_field = nullptr) const noexcept;
    std::size_t FindSlotByScene(std::int32_t scene_handle) const noexcept;
    std::size_t FindSlotByCameraService(void* camera_service) const noexcept;
    std::size_t FindSlotByPanel(void* panel) const noexcept;
    void InvalidatePanelCaches(std::size_t slot_index = kMaxSlots) noexcept;
    bool IsHiddenPanelBlockedInputEvent(void* evt) const noexcept;
    void* LiveEntityGameObject(void* animated_entity) const noexcept;
    std::size_t FindSlotByAnimatedEntity(void* animated_entity) const noexcept;
    std::size_t FindSlotByMapRenderer(void* map_renderer_instance) const noexcept;
    std::size_t FindSlotByShaderFrequencyManager(void* freq_manager) const noexcept;
    void* UnwrapGameObject(void* unity_obj) const noexcept;
    void EnsureSecondaryLayer(std::size_t slot, void* game_object) noexcept;
    void ApplyLayerToSecondaryObject(std::size_t slot_index, void* game_object) noexcept;
    void AttachObjectToSecondaryScene(std::size_t slot_index, void* unity_obj) noexcept;
    void AttachSecondaryEntityFactoryRoots(std::size_t slot_index) noexcept;
    void AttachSecondaryMapRoots(std::size_t slot_index, void* map_renderer) noexcept;
    void UnifyCameraServiceForSlot(std::size_t slot_index, void* camera_service) noexcept;
    bool ResolveDelegateSlotAndRemapLayer(
        void* delegate_obj,
        bool& out_is_ui_loader,
        std::size_t& out_slot) noexcept;
    std::uintptr_t AllocCallbackTrackingHandle(void* obj) noexcept;
    void PruneDeadTrackedDelegateCallbacks() noexcept;
    void ReleaseAllTrackedDelegateCallbacks() noexcept;
    void TrackDelegateListCallback(
        void* delegate_list,
        void* action_delegate,
        std::size_t owner_slot,
        std::uint64_t owner_generation);
    void UntrackDelegateListCallback(void* delegate_list, void* action_delegate) noexcept;
    void UntrackDelegateListAll(void* delegate_list) noexcept;
    ResolvedCallbackOwner ResolveDelegateListCallbackOwnerAt(
        void* delegate_list,
        void* action_delegate,
        std::size_t occurrence_index) noexcept;
    bool InvokeSingleDelegateListCallback(void* action_delegate, void* res_ptr) noexcept;
    void* CreateOperationCanceledException() noexcept;
    void RecordStateMachineMismatch(StateMachineOwnerKind kind, void* owner_class) noexcept;
    void PruneDeadTrackedTweens() noexcept;
    void ReleaseAllTrackedTweens() noexcept;
    void TrackTweenOwner(void* tween, std::size_t owner_slot, std::uint64_t owner_generation);
    void UntrackTweenOwner(void* tween) noexcept;
    ResolvedCallbackOwner ResolveTweenOwner(void* tween) const noexcept;
    void PruneDeadTrackedUniTaskRunnersLocked() noexcept;
    void ReleaseAllTrackedUniTaskRunners() noexcept;
    void TrackUniTaskRunner(void* runner, std::size_t owner_slot, std::uint64_t owner_generation);
    void UntrackUniTaskRunner(void* runner) noexcept;
    ResolvedCallbackOwner ResolveUniTaskRunnerOwner(void* runner) const noexcept;
    void TryCaptureSlotBus(std::size_t slot_index, void* compositor_instance) noexcept;
    void TryCaptureSlotMapRenderer(std::size_t slot_index, void* map_renderer_instance) noexcept;
    bool ResolveOptionalFeaturesAndStateMachines(
        const BindingsDiscoveryContext& ctx,
        SecondaryCompositorResolveResult& out);
    bool EnsurePrimaryStaticsCaptured() noexcept;
    bool EnsureSlotLayersCloned(std::size_t slot_index) noexcept;
    bool IsDedicatedStaticField(void* field) const noexcept;
    bool IsConstructibleCollectionClass(void* type_class) const noexcept;
    bool IsSupportedReadonlyRefArrayClass(void* type_class) const noexcept;
    bool IsImmutableStaticType(void* type_class, std::array<void*, 16>& visited, std::size_t visited_count, int depth) const noexcept;
    void* ConstructZeroArgObject(void* klass) noexcept;
    bool IsRefArrayAllNull(void* host_array) const noexcept;
    void* AllocSecondaryRefArray(const StaticRefDescriptor& desc, void* host_array) noexcept;
    bool SeedActionBarLines(void* list_class, void* list_obj) noexcept;
    void EnsurePrimaryStaticIsolationCaptured() noexcept;
    bool EnsureSlotStaticIsolationPrepared(std::size_t slot_index) noexcept;
    void SwitchSlotStaticIsolation(std::size_t from_slot, std::size_t to_slot) noexcept;
    void ReleaseSlotStaticIsolation(std::size_t slot_index) noexcept;
    void ReleasePrimaryStaticIsolation() noexcept;
    void UpdatePinnedStaticHandle(std::uintptr_t& handle, void* current_obj) noexcept;
    void UpdatePinnedStaticRef(PinnedStaticRef& ref, void* current_obj) noexcept;
    std::int32_t ReadPreLoadMapState(void* state_machine) const noexcept;
    void* ReadPreLoadMapClosure(void* state_machine) const noexcept;
    void UpdatePreLoadMapOperation(
        std::size_t slot_index,
        void* closure_before,
        void* closure_after,
        std::int32_t state_after) noexcept;
    bool EvaluateSlotMapPassSuspended(std::size_t slot_index) noexcept;
    void ReleaseMapLoadOperations(std::size_t slot_index) noexcept;
    void ReleaseDeferredSkins(std::size_t slot_index) noexcept;
    template <class Build>
    void* BuildSessionEntity(void* render_service, Build build);
    template <class Update>
    void UpdateSessionEntity(void* animated_entity, Update update);
    template <class Key>
    bool TryGetCachedValue(
        const SecondaryCompositorBindings::LruCacheBinding& lru, void* cache, Key key, void** out_value,
        bool (*fallback)(void*, Key, void**, const void*), const void* method_info);
    void RemovePendingPopulationAt(std::size_t index) noexcept;
    std::optional<std::size_t> FindPendingPopulation(const PendingEntityPopulation& entry) const noexcept;
    void ReleasePendingEntityPopulations(std::size_t slot_index = kMaxSlots) noexcept;
    void DeferEntityPopulation(
        std::size_t slot_index,
        void* population,
        void* entity_info,
        void* look_source) noexcept;
    bool HasSecondarySlotSpawned() const noexcept;
    void* EnsureScratchRootList() noexcept;
    void CollectSceneAnimatedAssets(std::int32_t scene_handle, std::vector<std::uintptr_t>& out);
    void PrepareLiveAnimatedAssets(bool force_rescan = false);
    void ReleaseAllDeferredAnimatedAssets() noexcept;
    std::uint64_t MonotonicMsNow() const noexcept;
    void FlushCoalescedSetCustomisation(void* animator);
    std::uint64_t NowDeferredSkinClockNs() const noexcept;
    void* ResolveRootGameObject(void* game_object) const noexcept;
    bool IsSharedAnimatedPoolRoot(void* root_go) const noexcept;
    void RestoreSharedPoolObjectVisuals(void* game_object) noexcept;
    void DetachSharedAnimatedPoolToDontDestroyOnLoad(void* pool_root) noexcept;
    bool EnqueueDeferredSkin(std::size_t slot_index, void* animated) noexcept;
    std::size_t DrainSlotDeferredSkins(
        std::size_t slot_index,
        std::uint64_t phase_start_ns,
        std::size_t background_processed_this_frame,
        ServiceCallback apply_fn);
    std::size_t FindSlotByCamera(void* camera) const noexcept;
    void* ResolveLiveMapRenderFeature() noexcept;
    void BindInitialWorld(std::size_t owner, void* view);
    void SwitchStaticContext(std::size_t from_slot, std::size_t to_slot) noexcept;
    void* ResolveHandle(std::uintptr_t gchandle) const noexcept;
    void FreeHandle(std::uintptr_t& gchandle) noexcept;
    bool IsUiDocumentTag(void* il2cpp_str) const noexcept;
    static std::uint32_t CurrentOsThreadId() noexcept;
    bool IsCurrentThreadMain() const noexcept;

    void* game_assembly_module_ = nullptr;
    SecondaryCompositorTargetSymbols targets_{};
    SecondaryCompositorBindings bindings_{};
    bool resolved_ = false;
    bool hooks_installed_ = false;

    std::uint32_t owner_thread_id_ = 0u;
    std::size_t active_context_slot_ = 0u;
    std::size_t visible_slot_ = 0u;
    bool neutral_host_mode_ = false;
    bool option_sync_in_progress_ = false;
    OptionsStats options_stats_{};
    std::size_t preview_inline_depth_ = 0u;
    std::array<PopulationSnapshot, kMaxSlots> population_{};
    std::array<ActionOwner, kMaxSlots> action_owners_{};
    std::uintptr_t initial_input_bus_ = 0;
    std::size_t ServiceSlot(void* service, void* field) const noexcept;
    void* ResolveActionAssetForManager(void* manager) const noexcept;
    std::size_t FindSlotByInputActionAsset(void* asset) noexcept;
    void SetActionsBlocked(std::size_t index, bool blocked, bool reassigned = false);
    void ResetCursorLayersForTabSwitch();
    void ReleaseActionOwner(std::size_t index) noexcept;
    InputRoutingStats input_routing_stats_{};
    std::array<ReloginWaitGuard, kMaxSlots> relogin_wait_guards_{};
    std::optional<std::uintptr_t> relogin_timeout_owner_{};
    ReloginStats relogin_stats_{};
    bool primary_statics_captured_ = false;
    std::uintptr_t primary_compositor_gchandle_ = 0u;
    std::uintptr_t primary_bus_gchandle_ = 0u;
    std::uintptr_t primary_window_title_service_gchandle_ = 0u;
    std::uintptr_t primary_window_title_str_gchandle_ = 0u;
    std::uintptr_t primary_zaap_link_gchandle_ = 0u;
    std::uintptr_t primary_layers_list_gchandle_ = 0u;
    std::array<std::uintptr_t, kLayerCount> primary_layer_gchandles_{};
    std::array<std::uint8_t, 3> primary_option_flags_{};
    void* primary_tracker_doc_raw_ = nullptr;
    void* primary_tracker_root_raw_ = nullptr;
    std::int32_t primary_scene_handle_ = 0;
    std::int32_t last_native_active_scene_ = 0;
    std::uintptr_t primary_camera_gchandle_ = 0u;
    std::uintptr_t primary_map_renderer_gchandle_ = 0u;
    std::uint64_t context_switch_count_ = 0;
    std::uint64_t context_switch_wall_ns_ = 0;
    mutable ContextSwitchProfileStats context_switch_profile_{};
    mutable secondary_compositor::PanelLookupCache non_secondary_panel_cache_{};
    std::uint64_t camera_unified_count_ = 0;
    std::uint64_t next_slot_generation_ = 1u;
    core::rendering::GlobalRenderArbiter render_arbiter_{};
    RenderArbiterStats render_arbiter_stats_{};
    std::uintptr_t cached_map_feature_registry_weak_ = 0u;
    std::uintptr_t cached_map_feature_weak_ = 0u;
    std::array<std::vector<TrackedMapLoadOperation>, kMaxSlots> map_load_operations_{};
    std::size_t preload_map_call_depth_ = 0u;
    std::size_t post_process_volume_ref_index_ = static_cast<std::size_t>(-1);
    std::array<std::uintptr_t, kMaxSlots> post_process_weak_volumes_{};
    std::array<bool, kMaxSlots> post_process_hidden_by_arbiter_{};
    using ShaderEnvEntry = secondary_compositor::ShaderEnvEntry;
    using SlotSyncTime = secondary_compositor::SlotSyncTime;
    void ClearMapEnvironmentSnapshot(std::size_t slot_index) noexcept;

    std::uintptr_t primary_shader_freq_manager_gchandle_ = 0u;
    secondary_compositor::MapEnvironmentStore<kMaxSlots> map_env_store_{};
    struct ShaderCapture {
        std::optional<std::uintptr_t> owner;
        bool forward = true;
    };
    ShaderCapture environment_capture_{};
    ShaderCapture sync_time_capture_{};
    enum class ShaderSource { Environment, SyncTime };
    void RunShaderCapture(ShaderSource kind, std::size_t slot, void* source,
                          ServiceCallback fallback, const void* method_info);
    template <class Fill>
    bool ShouldForwardShaderWrite(Fill fill);
    AsyncCallbackStats async_callback_stats_{};
    // Keyed by raw non-moving Boehm GC object pointer; every lookup verifies the paired weak
    // GCHandle still resolves to the key so address reuse after collection is never misattributed.
    std::unordered_map<void*, std::vector<TrackedDelegateCallback>> tracked_delegate_callbacks_{};
    std::size_t tracked_delegate_total_ = 0u;
    std::size_t delegate_prune_threshold_ = 256u;
    std::unordered_map<void*, TrackedTweenOwner> tracked_tweens_{};
    std::size_t tween_prune_threshold_ = 256u;
    secondary_compositor::AsyncReflectionCache async_reflection_cache_{};
    mutable std::mutex unitask_mutex_{};
    std::unordered_map<void*, TrackedUniTaskRunner> tracked_unitask_runners_{};
    std::size_t unitask_prune_threshold_ = 256u;
    bool dotween_capacity_configured_ = false;
    core::sessions::SessionPersistenceRole PersistenceRoleForSlot(std::size_t slot) const noexcept {
        if (neutral_host_mode_) {
            // In neutral host mode, only live spawned player slots own on-disk preferences.
            // Slot 0, torn-down slots, and uncaptured startup buses stay AccountlessShell.
            return (slot > 0u && slot < kMaxSlots && slots_[slot].spawned)
                ? core::sessions::SessionPersistenceRole::PlayerSession
                : core::sessions::SessionPersistenceRole::AccountlessShell;
        }
        return slot < kMaxSlots
            ? core::sessions::SessionPersistenceRole::PlayerSession
            : core::sessions::SessionPersistenceRole::AccountlessShell;
    }
    core::sessions::SessionVisibilityRole VisibilityRoleForSlot(std::size_t slot) const noexcept {
        if (visible_slot_ == 0u || slot == 0u) {
            return core::sessions::SessionVisibilityRole::Unassigned;
        }
        return slot == visible_slot_
            ? core::sessions::SessionVisibilityRole::Foreground
            : core::sessions::SessionVisibilityRole::Background;
    }
    core::sessions::RebuildCoalesceScope<std::uintptr_t> skin_coalesce_state_{};
    core::sessions::BackgroundUiDeferralPolicy<kMaxSlots> bg_ui_deferral_{};
    bool draining_deferred_skins_ = false;
    std::size_t skin_drain_cursor_ = 1u;
    DeferredSkinClockFn deferred_skin_clock_fn_ = nullptr;
    std::uint64_t world_roots_isolated_count_ = 0;
    std::uint64_t panel_events_scoped_count_ = 0;
    std::uint64_t panel_updates_scoped_count_ = 0;
    std::uint64_t cursor_resets_on_switch_count_ = 0;
    std::uint64_t cursor_bg_mutations_blocked_count_ = 0;
    std::uintptr_t cursor_all_layers_array_gchandle_ = 0u;
    std::uint64_t hidden_panel_inputs_blocked_count_ = 0;
    std::uint64_t window_title_suppressed_count_ = 0;
    std::uint64_t window_focus_requests_count_ = 0;
    std::uint64_t window_focus_switches_requested_ = 0;
    std::optional<std::uintptr_t> pending_focus_request_token_{};
    std::uint64_t audio_master_overrides_count_ = 0;
    std::uint64_t audio_animated_sounds_routed_count_ = 0;
    std::uint64_t audio_vfx_sounds_routed_count_ = 0;
    std::uint64_t fight_input_checker_routed_count_ = 0;
    std::uint64_t fight_input_checker_suppressed_count_ = 0;
    std::uint64_t slot_refreshes_routed_count_ = 0;
    AssetRetentionStats asset_retention_stats_{};
    shared_assets::retention::LiveAssetGuard live_asset_guard_{};
    std::int32_t live_animated_assets_frame_ = -1;
    std::uintptr_t scratch_root_list_gchandle_ = 0u;
    bool purging_deferred_animated_assets_ = false;
    EntityPopulateAttempt* populate_in_progress_ = nullptr;
    bool entity_populate_passthrough_ = false;
    bool flushing_pending_populations_ = false;
    std::vector<PendingEntityPopulation> pending_entity_populations_{};
    std::unordered_map<PendingPopulationKey, std::size_t, PendingPopulationKeyHash> pending_entity_pop_index_{};
    std::size_t pending_entity_flush_cursor_ = 0u;
    std::uint64_t next_pending_population_flush_ms_ = 0u;
    void* ResolveDirectStaticFieldAddress(void* field) const noexcept;
    bool primary_static_isolation_captured_ = false;
    bool direct_static_ref_write_safe_ = false;
    std::size_t direct_static_refs_bound_ = 0u;
    std::size_t direct_static_vals_bound_ = 0u;
    std::vector<void*> static_isolation_classes_{};
    std::vector<StaticRefDescriptor> static_ref_descs_{};
    std::vector<StaticValDescriptor> static_val_descs_{};
    std::vector<PinnedStaticRef> primary_static_ref_slots_{};
    std::vector<std::array<std::uint8_t, 8>> primary_static_val_slots_{};

    std::array<SlotState, kMaxSlots> slots_{};

    // Resolved native entry pointers for detours.
    void* fn_compositor_awake_ = nullptr;
    void* fn_bus_network_dispatch_ = nullptr;
    std::array<void*, 4> fn_bus_zero_arg_{};
    void* fn_loc_init_ = nullptr;
    void* fn_dc_load_data_ = nullptr;
    void* fn_dc_load_phase_ = nullptr;
    void* fn_launcher_connect_ = nullptr;
    void* fn_launcher_disconnect_ = nullptr;
    void* fn_app_quit_ = nullptr;
    void* fn_app_set_target_frame_rate_ = nullptr;
    void* fn_camera_main_ = nullptr;
    void* fn_find_with_tag_ = nullptr;
    void* fn_active_scene_ = nullptr;
    void* fn_create_game_object_ = nullptr;
    void* fn_clone_single_ = nullptr;
    void* fn_instantiate_single_ = nullptr;
    void* fn_dont_destroy_ = nullptr;
    void* fn_ui_layers_add_view_ = nullptr;
    void* fn_ui_layers_init_ = nullptr;
    void* fn_render_set_world_passes_ = nullptr;
    SessionMethodDetour detour_render_set_world_passes_{};
    void* fn_render_pipeline_reinit_ = nullptr;
    SessionMethodDetour detour_render_pipeline_reinit_{};
    void* fn_post_process_update_ = nullptr;
    SessionMethodDetour detour_post_process_update_{};
    void* fn_transition_prepare_ = nullptr;
    void* fn_transition_start_ = nullptr;
    SessionMethodDetour detour_transition_prepare_{};
    SessionMethodDetour detour_transition_start_{};
    void* fn_minimap_update_ = nullptr;
    void* fn_cartography_draw_ = nullptr;
    void* fn_hud_visibility_ = nullptr;
    void* fn_ui_layers_clear_ = nullptr;
    void* fn_view_hub_default_layer_ = nullptr;
    void* fn_delegate_list_add_ = nullptr;
    void* fn_delegate_list_remove_ = nullptr;
    void* fn_delegate_list_clear_ = nullptr;
    void* fn_async_op_invoke_completion_ = nullptr;
    static constexpr std::size_t kUniTaskRunnerKindCount = 3u;
    void* fn_tween_add_active_ = nullptr;
    void* fn_tween_despawn_ = nullptr;
    void* fn_tween_on_callback_ = nullptr;
    std::array<void*, kUniTaskRunnerKindCount> fn_unitask_set_sm_{};
    std::array<void*, kUniTaskRunnerKindCount> fn_unitask_run_{};
    std::array<void*, kUniTaskRunnerKindCount> fn_unitask_return_{};
    std::array<void*, kUniTaskRunnerKindCount> fn_unitask_try_return_{};
    void* fn_event_dispatcher_process_ = nullptr;
    void* fn_panel_tick_scheduling_ = nullptr;
    void* fn_panel_update_for_repaint_ = nullptr;
    void* fn_panel_repaint_ = nullptr;
    void* fn_input_action_call_listeners_ = nullptr;
    void* fn_option_loaded_ = nullptr;
    void* fn_options_load_all_ = nullptr;
    void* fn_account_options_ = nullptr;
    void* fn_character_entry_ = nullptr;
    void* fn_cell_update_ = nullptr;
    void* fn_cell_remove_ = nullptr;
    void* fn_cursor_update_ = nullptr;
    void* fn_dofus_cursor_set_ = nullptr;
    void* fn_dofus_cursor_remove_ = nullptr;
    void* fn_actions_assigned_ = nullptr;
    void* fn_options_save_all_ = nullptr;
    void* fn_options_game_stopped_ = nullptr;
    void* fn_options_container_save_ = nullptr;
    std::array<void*, kMaxOptionWriteDetours> fn_option_write_{};
    std::size_t option_write_hook_count_ = 0u;
    void* fn_options_tab_init_ = nullptr;
    void* fn_options_subscribe_after_load_ = nullptr;
    void* fn_camera_service_ctor_ = nullptr;
    void* fn_map_renderer_load_camera_ = nullptr;
    void* fn_map_renderer_apply_environment_ = nullptr;
    void* fn_shader_frequency_synchronize_ = nullptr;
    void* fn_shader_set_global_float_id_ = nullptr;
    void* fn_shader_set_global_float_name_ = nullptr;
    void* fn_shader_set_global_vector_id_ = nullptr;
    void* fn_shader_set_global_color_id_ = nullptr;
    void* fn_shader_set_global_matrix_id_ = nullptr;
    void* fn_shader_set_global_texture_id_ = nullptr;
    void* fn_shader_set_keyword_ = nullptr;
    void* fn_entity_manager_init_ = nullptr;
    void* fn_entity_populate_ = nullptr;
    void* fn_resolve_entity_look_ = nullptr;
    void* fn_slot_refresh_ = nullptr;
    void* fn_clean_animated_defs_ = nullptr;
    void* fn_clean_animated_skins_ = nullptr;
    void* fn_release_live_animated_asset_ = nullptr;
    void* fn_entity_build_ = nullptr;
    void* fn_entity_build_look_ = nullptr;
    void* fn_entity_recycle_ = nullptr;
    void* fn_entity_visibility_ = nullptr;
    void* fn_entity_move_ = nullptr;
    void* fn_actor_converter_init_ = nullptr;
    void* fn_actor_converter_create_typed_ = nullptr;
    void* fn_actor_converter_convert_ = nullptr;
    void* fn_actor_converter_register_registry_ = nullptr;
    void* fn_window_title_apply_ = nullptr;
    void* fn_window_focus_bring_to_front_ = nullptr;
    void* fn_map_controller_update_ = nullptr;
    void* fn_floor_element_on_enable_ = nullptr;
    void* fn_switch_threadpool_unsafe_ = nullptr;
    void* fn_relogin_token_wait_ = nullptr;
    void* fn_auth_screen_ctor_ = nullptr;
    void* fn_console_service_reset_ = nullptr;
    void* fn_audio_master_start_ = nullptr;
    void* fn_animated_sound_trigger_ = nullptr;
    void* fn_vfx_sound_update_ = nullptr;
    void* fn_fight_input_checker_update_ = nullptr;
    void* fn_apply_animated_skins_ = nullptr;
    void* fn_apply_skin_list_move_next_ = nullptr;
    void* fn_animator2d_add_skin_ = nullptr;
    void* fn_lru_int_try_get_ = nullptr;
    void* fn_lru_str_try_get_ = nullptr;

    SessionMethodDetour detour_compositor_awake_{};
    SessionMethodDetour detour_bus_network_dispatch_{};
    std::array<SessionMethodDetour, 4> detour_bus_zero_arg_{};
    SessionMethodDetour detour_loc_init_{};
    SessionMethodDetour detour_dc_load_data_{};
    SessionMethodDetour detour_dc_load_phase_{};
    SessionMethodDetour detour_launcher_connect_{};
    SessionMethodDetour detour_launcher_disconnect_{};
    SessionMethodDetour detour_app_quit_{};
    SessionMethodDetour detour_app_set_target_frame_rate_{};
    SessionMethodDetour detour_camera_main_{};
    SessionMethodDetour detour_find_with_tag_{};
    SessionMethodDetour detour_active_scene_{};
    SessionMethodDetour detour_create_game_object_{};
    SessionMethodDetour detour_clone_single_{};
    SessionMethodDetour detour_instantiate_single_{};
    SessionMethodDetour detour_dont_destroy_{};
    SessionMethodDetour detour_ui_layers_add_view_{};
    SessionMethodDetour detour_ui_layers_init_{};
    SessionMethodDetour detour_minimap_update_{};
    SessionMethodDetour detour_cartography_draw_{};
    SessionMethodDetour detour_hud_visibility_{};
    SessionMethodDetour detour_ui_layers_clear_{};
    SessionMethodDetour detour_view_hub_default_layer_{};
    SessionMethodDetour detour_delegate_list_add_{};
    SessionMethodDetour detour_delegate_list_remove_{};
    SessionMethodDetour detour_delegate_list_clear_{};
    SessionMethodDetour detour_async_op_invoke_completion_{};
    SessionMethodDetour detour_tween_add_active_{};
    SessionMethodDetour detour_tween_despawn_{};
    SessionMethodDetour detour_tween_on_callback_{};
    std::array<SessionMethodDetour, kUniTaskRunnerKindCount> detour_unitask_set_sm_{};
    std::array<SessionMethodDetour, kUniTaskRunnerKindCount> detour_unitask_run_{};
    std::array<SessionMethodDetour, kUniTaskRunnerKindCount> detour_unitask_return_{};
    std::array<SessionMethodDetour, kUniTaskRunnerKindCount> detour_unitask_try_return_{};
    SessionMethodDetour detour_event_dispatcher_process_{};
    SessionMethodDetour detour_panel_tick_scheduling_{};
    SessionMethodDetour detour_panel_update_for_repaint_{};
    SessionMethodDetour detour_panel_repaint_{};
    SessionMethodDetour detour_input_action_call_listeners_{};
    SessionMethodDetour detour_option_loaded_{};
    SessionMethodDetour detour_options_load_all_{};
    SessionMethodDetour detour_account_options_{};
    SessionMethodDetour detour_character_entry_{};
    SessionMethodDetour detour_cell_update_{};
    SessionMethodDetour detour_cell_remove_{};
    SessionMethodDetour detour_cursor_update_{};
    SessionMethodDetour detour_dofus_cursor_set_{};
    SessionMethodDetour detour_dofus_cursor_remove_{};
    SessionMethodDetour detour_actions_assigned_{};
    SessionMethodDetour detour_options_save_all_{};
    SessionMethodDetour detour_options_game_stopped_{};
    SessionMethodDetour detour_options_container_save_{};
    std::array<SessionMethodDetour, kMaxOptionWriteDetours> detour_option_write_{};
    SessionMethodDetour detour_options_tab_init_{};
    SessionMethodDetour detour_options_subscribe_after_load_{};
    SessionMethodDetour detour_camera_service_ctor_{};
    SessionMethodDetour detour_map_renderer_load_camera_{};
    SessionMethodDetour detour_map_renderer_apply_environment_{};
    SessionMethodDetour detour_shader_frequency_synchronize_{};
    SessionMethodDetour detour_shader_set_global_float_id_{};
    SessionMethodDetour detour_shader_set_global_float_name_{};
    SessionMethodDetour detour_shader_set_global_vector_id_{};
    SessionMethodDetour detour_shader_set_global_color_id_{};
    SessionMethodDetour detour_shader_set_global_matrix_id_{};
    SessionMethodDetour detour_shader_set_global_texture_id_{};
    SessionMethodDetour detour_shader_set_keyword_{};
    SessionMethodDetour detour_entity_manager_init_{};
    SessionMethodDetour detour_entity_populate_{};
    SessionMethodDetour detour_resolve_entity_look_{};
    SessionMethodDetour detour_slot_refresh_{};
    SessionMethodDetour detour_clean_animated_defs_{};
    SessionMethodDetour detour_clean_animated_skins_{};
    SessionMethodDetour detour_release_live_animated_asset_{};
    SessionMethodDetour detour_entity_build_{};
    SessionMethodDetour detour_entity_build_look_{};
    SessionMethodDetour detour_entity_recycle_{};
    SessionMethodDetour detour_entity_visibility_{};
    SessionMethodDetour detour_entity_move_{};
    SessionMethodDetour detour_actor_converter_init_{};
    SessionMethodDetour detour_actor_converter_create_typed_{};
    SessionMethodDetour detour_actor_converter_convert_{};
    SessionMethodDetour detour_actor_converter_register_registry_{};
    SessionMethodDetour detour_window_title_apply_{};
    SessionMethodDetour detour_window_focus_bring_to_front_{};
    SessionMethodDetour detour_map_controller_update_{};
    SessionMethodDetour detour_floor_element_on_enable_{};
    SessionMethodDetour detour_switch_threadpool_unsafe_{};
    SessionMethodDetour detour_relogin_token_wait_{};
    SessionMethodDetour detour_auth_screen_ctor_{};
    SessionMethodDetour detour_console_service_reset_{};
    SessionMethodDetour detour_audio_master_start_{};
    SessionMethodDetour detour_animated_sound_trigger_{};
    SessionMethodDetour detour_vfx_sound_update_{};
    SessionMethodDetour detour_fight_input_checker_update_{};
    SessionMethodDetour detour_apply_animated_skins_{};
    SessionMethodDetour detour_apply_skin_list_move_next_{};
    SessionMethodDetour detour_animator2d_add_skin_{};
    SessionMethodDetour detour_lru_int_try_get_{};
    SessionMethodDetour detour_lru_str_try_get_{};

    std::array<StateMachineHookSlot, kMaxStateMachineDetours> state_machine_hooks_{};
    std::size_t state_machine_hook_count_ = 0u;
};

}  // namespace single_window::adapters::sessions::dofus
