#include "Runtime/Bootstrap/Host/CompatibilityHostBuilder.h"

#include <string>
#include <utility>

#include "Runtime/Adapters/Compatibility/Dofus/SemanticSymbolKey.h"

namespace single_window::bootstrap::host {

namespace {

constexpr std::uint32_t kLifecycleCapabilitiesMask =
    static_cast<std::uint32_t>(core::diagnostics::CapabilityId::MainThreadIdentity) |
    static_cast<std::uint32_t>(core::diagnostics::CapabilityId::StableFrameBoundary) |
    static_cast<std::uint32_t>(core::diagnostics::CapabilityId::HostShutdownHook);

constexpr std::uint32_t kSessionCapabilitiesMask =
    static_cast<std::uint32_t>(core::diagnostics::CapabilityId::SessionFactory) |
    static_cast<std::uint32_t>(core::diagnostics::CapabilityId::SessionTeardown) |
    static_cast<std::uint32_t>(core::diagnostics::CapabilityId::ExclusiveOwnerBinding) |
    static_cast<std::uint32_t>(core::diagnostics::CapabilityId::SessionObservation);

}  // namespace

adapters::lifecycle::dofus::HostBoundaryConfig BuildLifecycleConfig(
    const adapters::compatibility::dofus::ProfileLoadResult& load_result,
    adapters::lifecycle::dofus::DofusLifecycleHooks hooks) {
    adapters::lifecycle::dofus::HostBoundaryConfig cfg{};
    cfg.readiness = load_result.ToReadinessResult();
    cfg.hooks = std::move(hooks);
    if (load_result.Succeeded()) {
        cfg.provider_revision = load_result.profile->MakeProviderRevision("dofus-lifecycle");
        // Optional counters belong exclusively to ICounterProvider, never HostBoundary.
        cfg.available_capabilities_mask =
            load_result.profile->EffectiveCapabilitiesMask() & kLifecycleCapabilitiesMask;
    } else {
        cfg.available_capabilities_mask = 0u;
    }
    return cfg;
}

adapters::lifecycle::dofus::HostBoundaryConfig BuildLifecycleConfig(
    const adapters::compatibility::dofus::ValidatedCompatibilityProfile& profile,
    adapters::lifecycle::dofus::DofusLifecycleHooks hooks) {
    adapters::lifecycle::dofus::HostBoundaryConfig cfg{};
    cfg.provider_revision = profile.MakeProviderRevision("dofus-lifecycle");
    cfg.readiness = profile.ToReadinessResult();
    cfg.available_capabilities_mask =
        profile.EffectiveCapabilitiesMask() & kLifecycleCapabilitiesMask;
    cfg.hooks = std::move(hooks);
    return cfg;
}

adapters::sessions::dofus::SessionEndpointConfig BuildSessionConfig(
    const adapters::compatibility::dofus::ProfileLoadResult& load_result,
    adapters::sessions::dofus::DofusSessionHooks hooks) {
    adapters::sessions::dofus::SessionEndpointConfig cfg{};
    cfg.hooks = std::move(hooks);
    if (load_result.Succeeded()) {
        cfg.provider_revision = load_result.profile->MakeProviderRevision("dofus-sessions");
        cfg.available_capabilities_mask =
            load_result.profile->EffectiveCapabilitiesMask() & kSessionCapabilitiesMask;
    } else {
        cfg.available_capabilities_mask = 0u;
    }
    return cfg;
}

adapters::sessions::dofus::SessionEndpointConfig BuildSessionConfig(
    const adapters::compatibility::dofus::ValidatedCompatibilityProfile& profile,
    adapters::sessions::dofus::DofusSessionHooks hooks) {
    adapters::sessions::dofus::SessionEndpointConfig cfg{};
    cfg.provider_revision = profile.MakeProviderRevision("dofus-sessions");
    cfg.available_capabilities_mask =
        profile.EffectiveCapabilitiesMask() & kSessionCapabilitiesMask;
    cfg.hooks = std::move(hooks);
    return cfg;
}

adapters::sessions::dofus::SessionEndpointConfig BuildControlledSessionConfig(
    const adapters::compatibility::dofus::ProfileLoadResult& load_result,
    const core::diagnostics::IHostLifecycleProvider& lifecycle,
    const adapters::sessions::dofus::SessionObjectBindings* objects,
    adapters::sessions::dofus::DofusSessionHooks operations,
    adapters::sessions::dofus::ResolveOwnedObjects resolve) {
    if (!load_result.Succeeded() || !objects || !objects->Complete() || !resolve || !operations.open_session) {
        return {};
    }
    auto can_open = [&lifecycle]() {
        return lifecycle.IsOnMainThread() && lifecycle.IsRegistered() &&
            lifecycle.MainThreadStatus() == core::diagnostics::MainThreadIdentityStatus::Verified;
    };
    // Control takes an owner, never caller-selected client handles. Recheck
    // thread evidence after callbacks, without preventing cleanup on conflict.
    operations.open_session = [can_open, open = std::move(operations.open_session)](
        auto key, auto obligation, const core::diagnostics::SessionEndpointOpenRequest& request)
        -> std::optional<core::diagnostics::SessionServiceHandles> {
        if (!can_open()) {
            return std::nullopt;
        }
        core::diagnostics::SessionEndpointOpenRequest intent{};
        intent.owner = request.owner;
        intent.release_deadline = request.release_deadline;
        return open(key, obligation, intent);
    };
    auto config = BuildSessionConfig(load_result, std::move(operations));
    config.resolve_objects = [can_open, bindings = *objects, resolve = std::move(resolve)](
        const auto& registry, auto key, auto owner, const auto& handles) -> adapters::sessions::dofus::OwnedSessionObjects {
        if (!can_open()) {
            return {};
        }
        const auto live = resolve(key, handles);
        // Never inspect a stale or unrooted transfer, even if its handles match.
        if (!can_open() || registry.StateOf(key) != core::sessions::SessionState::Opening ||
            !live.lease || live.key != key || live.owner != owner || !bindings.Matches(live)) {
            return {};
        }
        return live;
    };
    return config;
}

adapters::lifecycle::dofus::LifecycleTargetSymbols BuildLifecycleTargetSymbols(
    const adapters::compatibility::dofus::ValidatedCompatibilityProfile& profile) {
    using adapters::compatibility::dofus::SemanticSymbolKey;
    const auto& syms = profile.Symbols();
    adapters::lifecycle::dofus::LifecycleTargetSymbols out{};
    const auto& base = syms.Get(SemanticSymbolKey::LifecycleCompositorBaseType);
    const auto& upd = syms.Get(SemanticSymbolKey::LifecycleCompositorUpdateMethod);
    const auto& comp = syms.Get(SemanticSymbolKey::LifecycleCompositorType);
    const auto& quit = syms.Get(SemanticSymbolKey::LifecycleCompositorQuitMethod);
    const auto& frame_cnt = syms.Get(SemanticSymbolKey::LifecycleTimeFrameCountMethod);
    const auto& sync_t = syms.Get(SemanticSymbolKey::LifecycleSyncContextType);
    const auto& sync_cur = syms.Get(SemanticSymbolKey::LifecycleSyncContextGetCurrentMethod);
    const auto& usync_t = syms.Get(SemanticSymbolKey::LifecycleUnitySyncContextType);
    const auto& usync_tid = syms.Get(SemanticSymbolKey::LifecycleUnitySyncContextMainThreadIdMethod);
    const auto& thr_t = syms.Get(SemanticSymbolKey::LifecycleThreadType);
    const auto& thr_cur = syms.Get(SemanticSymbolKey::LifecycleThreadGetCurrentMethod);
    const auto& thr_id = syms.Get(SemanticSymbolKey::LifecycleThreadManagedIdMethod);

    out.compositor_base_namespace = std::string(base.NamespaceView());
    out.compositor_base_type = std::string(base.TargetView());
    out.compositor_update_method = std::string(upd.TargetView());
    out.game_compositor_namespace = std::string(comp.NamespaceView());
    out.game_compositor_type = std::string(comp.TargetView());
    out.game_compositor_quit_method = std::string(quit.TargetView());
    out.time_namespace = std::string(frame_cnt.NamespaceView());
    out.time_type = std::string(frame_cnt.OwnerTypeView());
    out.time_frame_count_method = std::string(frame_cnt.TargetView());
    out.sync_context_namespace = std::string(sync_t.NamespaceView());
    out.sync_context_type = std::string(sync_t.TargetView());
    out.sync_context_get_current_method = std::string(sync_cur.TargetView());
    out.unity_sync_context_namespace = std::string(usync_t.NamespaceView());
    out.unity_sync_context_type = std::string(usync_t.TargetView());
    out.unity_sync_context_main_thread_id_method = std::string(usync_tid.TargetView());
    out.thread_namespace = std::string(thr_t.NamespaceView());
    out.thread_type = std::string(thr_t.TargetView());
    out.thread_get_current_method = std::string(thr_cur.TargetView());
    out.thread_managed_id_method = std::string(thr_id.TargetView());
    return out;
}

adapters::sessions::dofus::SessionTargetSymbols BuildSessionTargetSymbols(
    const adapters::compatibility::dofus::ValidatedCompatibilityProfile& profile) {
    using adapters::compatibility::dofus::SemanticSymbolKey;
    const auto& syms = profile.Symbols();
    adapters::sessions::dofus::SessionTargetSymbols out{};
    const auto& comp = syms.Get(SemanticSymbolKey::LifecycleCompositorType);
    const auto& base = syms.Get(SemanticSymbolKey::LifecycleCompositorBaseType);
    const auto& bus_t = syms.Get(SemanticSymbolKey::SessionEventBusType);
    const auto& conn_t = syms.Get(SemanticSymbolKey::SessionConnectionType);
    const auto& net_t = syms.Get(SemanticSymbolKey::SessionNetworkManagerType);
    const auto& obj_t = syms.Get(SemanticSymbolKey::SessionObjectType);
    const auto& dict_t = syms.Get(SemanticSymbolKey::SessionDictionaryType);
    const auto& coll_t = syms.Get(SemanticSymbolKey::SessionCollectionType);
    const auto& trans_t = syms.Get(SemanticSymbolKey::SessionTransportType);
    const auto& chan_t = syms.Get(SemanticSymbolKey::SessionChannelType);
    const auto& opts_t = syms.Get(SemanticSymbolKey::SessionOptionsType);

    out.game_compositor_namespace = comp.symbol_namespace;
    out.game_compositor_type = comp.target;
    out.compositor_base_namespace = base.symbol_namespace;
    out.compositor_base_type = base.target;
    out.compositor_running_field = syms.Get(SemanticSymbolKey::SessionCompositorRunningField).target;
    out.compositor_bus_field = syms.Get(SemanticSymbolKey::SessionCompositorBusField).target;
    out.compositor_registry_field = syms.Get(SemanticSymbolKey::SessionCompositorRegistryField).target;
    out.event_bus_namespace = bus_t.symbol_namespace;
    out.event_bus_type = bus_t.target;
    out.connection_namespace = conn_t.symbol_namespace;
    out.connection_type = conn_t.target;
    out.connection_bus_field = syms.Get(SemanticSymbolKey::SessionConnectionBusField).target;
    out.connection_network_manager_field = syms.Get(SemanticSymbolKey::SessionConnectionNetworkManagerField).target;
    out.network_manager_namespace = net_t.symbol_namespace;
    out.network_manager_type = net_t.target;
    out.network_manager_game_transport_field = syms.Get(SemanticSymbolKey::SessionNetworkManagerGameTransportField).target;
    out.object_namespace = obj_t.symbol_namespace;
    out.object_type = obj_t.target;
    out.dictionary_namespace = dict_t.symbol_namespace;
    out.dictionary_type = dict_t.target;
    out.dictionary_get_values_method = syms.Get(SemanticSymbolKey::SessionDictionaryGetValuesMethod).target;
    out.collection_namespace = coll_t.symbol_namespace;
    out.collection_type = coll_t.target;
    out.collection_get_count_method = syms.Get(SemanticSymbolKey::SessionCollectionGetCountMethod).target;
    out.collection_copy_to_method = syms.Get(SemanticSymbolKey::SessionCollectionCopyToMethod).target;
    out.transport_namespace = trans_t.symbol_namespace;
    out.transport_type = trans_t.target;
    out.transport_bus_field = syms.Get(SemanticSymbolKey::SessionTransportBusField).target;
    out.transport_channel_field = syms.Get(SemanticSymbolKey::SessionTransportChannelField).target;
    out.transport_is_connected_method = syms.Get(SemanticSymbolKey::SessionTransportIsConnectedMethod).target;
    out.transport_disconnect_method = syms.Get(SemanticSymbolKey::SessionTransportDisconnectMethod).target;
    out.channel_namespace = chan_t.symbol_namespace;
    out.channel_type = chan_t.target;
    out.options_namespace = opts_t.symbol_namespace;
    out.options_type = opts_t.target;
    out.options_bus_field = syms.Get(SemanticSymbolKey::SessionOptionsBusField).target;
    out.game_options_field = syms.Get(SemanticSymbolKey::SessionOptionsGameField).target;
    out.preset_options_field = syms.Get(SemanticSymbolKey::SessionOptionsPresetsField).target;
    out.options_save_all_method = syms.Get(SemanticSymbolKey::SessionOptionsSaveAllMethod).target;
    return out;
}

adapters::audio::fmod::AudioManagerTargets BuildAudioTargetSymbols(
    const adapters::compatibility::dofus::ValidatedCompatibilityProfile& profile) {
    using adapters::compatibility::dofus::SemanticSymbolKey;
    const auto& syms = profile.Symbols();
    adapters::audio::fmod::AudioManagerTargets out{};
    const auto type_name = [&](SemanticSymbolKey key) {
        const auto& symbol = syms.Get(key);
        return adapters::audio::fmod::AudioManagerTargets::TypeName{
            symbol.symbol_namespace, symbol.target};
    };
    out.event_reference = type_name(SemanticSymbolKey::AudioEventReferenceType);
    out.music_flags = type_name(SemanticSymbolKey::AudioMusicFlagsType);
    out.music_flags_automatic_field = syms.Get(SemanticSymbolKey::AudioMusicFlagsAutomaticField).target;
    out.listener = type_name(SemanticSymbolKey::AudioListenerType);
    out.manager = type_name(SemanticSymbolKey::AudioManagerType);
    out.manager_tracks_field = syms.Get(SemanticSymbolKey::AudioManagerTracksField).target;
    out.manager_mute_state_field = syms.Get(SemanticSymbolKey::AudioManagerMuteStateField).target;
    out.manager_get_status_method = syms.Get(SemanticSymbolKey::AudioManagerGetStatusMethod).target;
    out.manager_initialize_method = syms.Get(SemanticSymbolKey::AudioManagerInitializeMethod).target;
    out.manager_release_method = syms.Get(SemanticSymbolKey::AudioManagerReleaseMethod).target;
    out.manager_mute_method = syms.Get(SemanticSymbolKey::AudioManagerMuteMethod).target;
    out.manager_set_volume_method = syms.Get(SemanticSymbolKey::AudioManagerSetVolumeMethod).target;
    out.manager_request_music_instance_start_method = syms.Get(SemanticSymbolKey::AudioManagerRequestMusicInstanceStartMethod).target;
    out.manager_release_music_instance_method = syms.Get(SemanticSymbolKey::AudioManagerReleaseMusicInstanceMethod).target;
    out.manager_release_all_musics_method = syms.Get(SemanticSymbolKey::AudioManagerReleaseAllMusicsMethod).target;
    out.manager_update_music_track_method = syms.Get(SemanticSymbolKey::AudioManagerUpdateMusicTrackMethod).target;
    out.manager_try_create_music_instance_method = syms.Get(SemanticSymbolKey::AudioManagerTryCreateMusicInstanceMethod).target;
    out.manager_pause_method = syms.Get(SemanticSymbolKey::AudioManagerPauseMethod).target;
    out.manager_try_get_mute_method = syms.Get(SemanticSymbolKey::AudioManagerTryGetMuteMethod).target;
    out.manager_try_get_volume_method = syms.Get(SemanticSymbolKey::AudioManagerTryGetVolumeMethod).target;
    out.manager_get_output_device_count_method = syms.Get(SemanticSymbolKey::AudioManagerGetOutputDeviceCountMethod).target;
    out.manager_get_selected_output_device_index_method = syms.Get(SemanticSymbolKey::AudioManagerGetSelectedOutputDeviceIndexMethod).target;
    out.manager_release_event_instance_method = syms.Get(SemanticSymbolKey::AudioManagerReleaseEventInstanceMethod).target;
    out.manager_update_listener_position_provider_method = syms.Get(SemanticSymbolKey::AudioManagerUpdateListenerPositionProviderMethod).target;
    out.manager_get_current_listener_position_provider_method = syms.Get(SemanticSymbolKey::AudioManagerGetCurrentListenerPositionProviderMethod).target;
    out.manager_get_listener_position_method = syms.Get(SemanticSymbolKey::AudioManagerGetListenerPositionMethod).target;
    out.manager_try_create_event_instance_method = syms.Get(SemanticSymbolKey::AudioManagerTryCreateEventInstanceMethod).target;
    out.manager_create_music_internal_method = syms.Get(SemanticSymbolKey::AudioManagerCreateMusicInternalMethod).target;
    return out;
}

adapters::sessions::dofus::SecondaryCompositorTargetSymbols BuildSecondaryCompositorTargetSymbols(
    const adapters::compatibility::dofus::ValidatedCompatibilityProfile& profile) {
    using adapters::compatibility::dofus::SemanticSymbolKey;
    const auto& syms = profile.Symbols();
    adapters::sessions::dofus::SecondaryCompositorTargetSymbols out{};
    const auto& base = syms.Get(SemanticSymbolKey::LifecycleCompositorBaseType);
    const auto& comp = syms.Get(SemanticSymbolKey::LifecycleCompositorType);
    const auto& launcher = syms.Get(SemanticSymbolKey::SessionLauncherServiceType);
    const auto& bus = syms.Get(SemanticSymbolKey::SessionEventBusType);
    const auto& layers = syms.Get(SemanticSymbolKey::SessionUiLayersType);
    const auto& layer = syms.Get(SemanticSymbolKey::SessionUiLayerType);
    const auto& tracker = syms.Get(SemanticSymbolKey::SessionUiTrackerType);
    const auto& opts = syms.Get(SemanticSymbolKey::SessionOptionsType);

    out.compositor_base_namespace = base.symbol_namespace;
    out.compositor_base_type = base.target;
    out.compositor_awake_method = syms.Get(SemanticSymbolKey::LifecycleCompositorAwakeMethod).target;
    out.compositor_running_field = syms.Get(SemanticSymbolKey::SessionCompositorRunningField).target;
    out.game_compositor_namespace = comp.symbol_namespace;
    out.game_compositor_type = comp.target;
    out.compositor_bus_field = syms.Get(SemanticSymbolKey::SessionCompositorBusField).target;
    out.world_provider_type = syms.Get(SemanticSymbolKey::SessionWorldProviderType).target;
    out.world_provider_bus_field = syms.Get(SemanticSymbolKey::SessionWorldProviderBusField).target;
    out.launcher_service_namespace = launcher.symbol_namespace;
    out.launcher_service_type = launcher.target;
    out.launcher_service_bus_field = syms.Get(SemanticSymbolKey::SessionLauncherServiceBusField).target;
    out.event_bus_namespace = bus.symbol_namespace;
    out.event_bus_type = bus.target;
    out.event_bus_network_dispatch_method = syms.Get(SemanticSymbolKey::SessionEventBusNetworkDispatchMethod).target;
    out.event_bus_process_queue_methods[0] = syms.Get(SemanticSymbolKey::SessionEventBusProcessQueueMethod).target;
    out.event_bus_process_queue_methods[1] = syms.Get(SemanticSymbolKey::SessionEventBusProcessQueueAlt1Method).target;
    out.event_bus_process_queue_methods[2] = syms.Get(SemanticSymbolKey::SessionEventBusProcessQueueAlt2Method).target;
    out.event_bus_process_queue_methods[3] = syms.Get(SemanticSymbolKey::SessionEventBusProcessQueueAlt3Method).target;
    out.ui_layers_namespace = layers.symbol_namespace;
    out.ui_layers_type = layers.target;
    out.ui_layers_bus_field = syms.Get(SemanticSymbolKey::SessionUiLayersBusField).target;
    out.ui_layers_add_view_method = syms.Get(SemanticSymbolKey::SessionUiLayersAddViewMethod).target;
    out.ui_layers_init_layers_method = syms.Get(SemanticSymbolKey::SessionUiLayersInitLayersMethod).target;
    out.ui_layers_hud_visibility_method = syms.Get(SemanticSymbolKey::SessionUiLayersHudVisibilityMethod).target;
    out.ui_layers_clear_layers_method = syms.Get(SemanticSymbolKey::SessionUiLayersClearLayersMethod).target;
    out.ui_layers_list_field = syms.Get(SemanticSymbolKey::SessionUiLayersListField).target;
    out.ui_layers_slot_fields[0] = syms.Get(SemanticSymbolKey::SessionUiLayersLayer0Field).target;
    out.ui_layers_slot_fields[1] = syms.Get(SemanticSymbolKey::SessionUiLayersLayer1Field).target;
    out.ui_layers_slot_fields[2] = syms.Get(SemanticSymbolKey::SessionUiLayersLayer2Field).target;
    out.ui_layers_slot_fields[3] = syms.Get(SemanticSymbolKey::SessionUiLayersLayer3Field).target;
    out.ui_layers_slot_fields[4] = syms.Get(SemanticSymbolKey::SessionUiLayersLayer4Field).target;
    out.ui_layers_slot_fields[5] = syms.Get(SemanticSymbolKey::SessionUiLayersLayer5Field).target;
    out.ui_layers_slot_fields[6] = syms.Get(SemanticSymbolKey::SessionUiLayersLayer6Field).target;
    out.ui_layers_slot_fields[7] = syms.Get(SemanticSymbolKey::SessionUiLayersLayer7Field).target;
    out.ui_layers_slot_fields[8] = syms.Get(SemanticSymbolKey::SessionUiLayersLayer8Field).target;
    out.ui_layers_slot_fields[9] = syms.Get(SemanticSymbolKey::SessionUiLayersLayer9Field).target;
    out.ui_layer_namespace = layer.symbol_namespace;
    out.ui_layer_type = layer.target;
    out.ui_layer_order_field = syms.Get(SemanticSymbolKey::SessionUiLayerOrderField).target;
    out.ui_layer_name_field = syms.Get(SemanticSymbolKey::SessionUiLayerNameField).target;
    out.ui_tracker_namespace = tracker.symbol_namespace;
    out.ui_tracker_type = tracker.target;
    out.ui_tracker_document_field = syms.Get(SemanticSymbolKey::SessionUiTrackerDocumentField).target;
    out.ui_tracker_root_field = syms.Get(SemanticSymbolKey::SessionUiTrackerRootField).target;
    out.ui_tracker_active_element_field = syms.Get(SemanticSymbolKey::SessionUiTrackerActiveElementField).target;
    out.options_namespace = opts.symbol_namespace;
    out.option_containers = {syms.Get(SemanticSymbolKey::SessionOptionsGameField).target,
                             syms.Get(SemanticSymbolKey::SessionOptionsPresetsField).target};
    out.options_type = opts.target;
    out.view_hub_base_type = syms.Get(SemanticSymbolKey::SessionViewHubBaseType).target;
    out.view_hub_bus_field = syms.Get(SemanticSymbolKey::SessionViewHubBusField).target;
    out.view_hub_default_layer_method = syms.Get(SemanticSymbolKey::SessionViewHubDefaultLayerMethod).target;
    out.view_loader_closure_type = syms.Get(SemanticSymbolKey::SessionViewLoaderClosureType).target;
    out.view_loader_hub_field = syms.Get(SemanticSymbolKey::SessionViewLoaderHubField).target;
    out.view_loader_layer_field = syms.Get(SemanticSymbolKey::SessionViewLoaderLayerField).target;
    out.map_service_type = syms.Get(SemanticSymbolKey::SessionMapServiceType).target;
    out.map_service_bus_field = syms.Get(SemanticSymbolKey::SessionMapServiceBusField).target;
    auto field_target = [&](SemanticSymbolKey key) {
        const auto& binding = syms.Get(key);
        return decltype(out.selection_renderer_field){binding.owner_type, binding.target};
    };
    out.selection_renderer_field = field_target(SemanticSymbolKey::SessionSelectionRendererField);
    out.cells_bus_field = field_target(SemanticSymbolKey::SessionCellsBusField);
    out.map_service_cells_field = field_target(SemanticSymbolKey::SessionMapServiceCellsField);
    auto refresh_target = [&](SemanticSymbolKey key) {
        const auto& binding = syms.Get(key);
        return adapters::sessions::dofus::SecondaryCompositorTargetSymbols::ViewRefresh{
            {binding.symbol_namespace, binding.owner_type}, binding.target};
    };
    out.preview_engine_type = syms.Get(SemanticSymbolKey::SessionPreviewEngineType).target;
    out.cartography_draw_method = syms.Get(SemanticSymbolKey::SessionCartographyDrawMethod).target;
    out.cartography_view_bus_field = field_target(SemanticSymbolKey::SessionCartographyViewBusField);
    out.cartography_view_textures_field = field_target(SemanticSymbolKey::SessionCartographyViewTexturesField);
    out.map_service_renderer_field = syms.Get(SemanticSymbolKey::SessionMapServiceRendererField).target;
    out.map_service_tiles_parent_field = syms.Get(SemanticSymbolKey::SessionMapServiceTilesParentField).target;
    out.map_renderer_type = syms.Get(SemanticSymbolKey::SessionMapRendererType).target;
    out.map_renderer_load_camera_method = syms.Get(SemanticSymbolKey::SessionMapRendererLoadCameraMethod).target;
    out.map_renderer_apply_environment_method = syms.Get(SemanticSymbolKey::SessionMapRendererApplyEnvironmentMethod).target;
    out.map_renderer_root_object_field = syms.Get(SemanticSymbolKey::SessionMapRendererRootObjectField).target;
    out.camera_service_type = syms.Get(SemanticSymbolKey::SessionCameraServiceType).target;
    out.camera_service_camera_field = syms.Get(SemanticSymbolKey::SessionCameraServiceCameraField).target;
    out.entity_manager_type = syms.Get(SemanticSymbolKey::SessionEntityManagerType).target;
    out.entity_manager_bus_field = syms.Get(SemanticSymbolKey::SessionEntityManagerBusField).target;
    out.entity_manager_init_method = syms.Get(SemanticSymbolKey::SessionEntityManagerInitMethod).target;
    out.entity_population_type = syms.Get(SemanticSymbolKey::SessionEntityPopulationType).target;
    out.entity_population_registry_field = syms.Get(SemanticSymbolKey::SessionEntityPopulationRegistryField).target;
    out.entity_population_populate_method = syms.Get(SemanticSymbolKey::SessionEntityPopulationPopulateMethod).target;
    out.entity_render_type = syms.Get(SemanticSymbolKey::SessionEntityRenderType).target;
    out.entity_render_bus_field = syms.Get(SemanticSymbolKey::SessionEntityRenderBusField).target;
    out.entity_render_build_entity_method = syms.Get(SemanticSymbolKey::SessionEntityRenderBuildEntityMethod).target;
    out.entity_render_build_look_method = syms.Get(SemanticSymbolKey::SessionEntityRenderBuildLookMethod).target;
    out.entity_factory_type = syms.Get(SemanticSymbolKey::SessionEntityFactoryType).target;
    out.entity_factory_recycle_method = syms.Get(SemanticSymbolKey::SessionEntityFactoryRecycleMethod).target;
    out.entity_factory_root_a_field = syms.Get(SemanticSymbolKey::SessionEntityFactoryRootAField).target;
    out.entity_factory_root_b_field = syms.Get(SemanticSymbolKey::SessionEntityFactoryRootBField).target;
    out.entity_factory_pool_parent_field = syms.Get(SemanticSymbolKey::SessionEntityFactoryPoolParentField).target;
    out.entity_visibility_type = syms.Get(SemanticSymbolKey::SessionEntityVisibilityType).target;
    out.entity_visibility_check_method = syms.Get(SemanticSymbolKey::SessionEntityVisibilityCheckMethod).target;
    out.entity_move_type = syms.Get(SemanticSymbolKey::SessionEntityMoveType).target;
    out.entity_move_method = syms.Get(SemanticSymbolKey::SessionEntityMoveMethod).target;
    const auto& anim_obj = syms.Get(SemanticSymbolKey::SessionAnimatedEntityObjectField);
    out.animated_entity_namespace = anim_obj.symbol_namespace;
    out.animated_entity_type = anim_obj.owner_type;
    out.animated_entity_object_field = anim_obj.target;
    out.animated_sound_state_machine_type = syms.Get(SemanticSymbolKey::SessionAnimatedEntitySoundStateMachineType).target;
    out.animated_apply_skins_method = syms.Get(SemanticSymbolKey::SessionAnimatedEntityApplySkinsMethod).target;
    out.animated_apply_skin_list_sm_type = syms.Get(SemanticSymbolKey::SessionAnimatedEntityApplySkinListSmType).target;
    const auto& anim_add_skin = syms.Get(SemanticSymbolKey::SessionAnimator2DAddSkinMethod);
    out.animator2d_namespace = anim_add_skin.symbol_namespace;
    out.animator2d_type = anim_add_skin.owner_type;
    out.animator2d_add_skin_method = anim_add_skin.target;
    const auto& anim_irend = syms.Get(SemanticSymbolKey::SessionAnimator2DRendererInterfaceType);
    out.animator2d_renderer_interface_namespace = anim_irend.symbol_namespace;
    out.animator2d_renderer_interface_type = anim_irend.target;
    const auto& anim_cust = syms.Get(SemanticSymbolKey::SessionAnimator2DCustomisableRendererType);
    out.animator2d_customisable_renderer_namespace = anim_cust.symbol_namespace;
    out.animator2d_customisable_renderer_type = anim_cust.target;
    const auto& asset_cache = syms.Get(SemanticSymbolKey::SessionAnimatedAssetCacheType);
    out.animated_asset_cache_namespace = asset_cache.symbol_namespace;
    out.animated_asset_cache_type = asset_cache.target;
    out.animated_asset_cache_clean_definitions_method =
        syms.Get(SemanticSymbolKey::SessionAnimatedAssetCacheCleanDefinitionsMethod).target;
    out.animated_asset_cache_clean_skins_method =
        syms.Get(SemanticSymbolKey::SessionAnimatedAssetCacheCleanSkinsMethod).target;
    const auto& look_svc = syms.Get(SemanticSymbolKey::SessionEntityLookServiceType);
    out.entity_look_service_namespace = look_svc.symbol_namespace;
    out.entity_look_service_type = look_svc.target;
    out.entity_look_service_resolve_look_method =
        syms.Get(SemanticSymbolKey::SessionEntityLookServiceResolveLookMethod).target;
    out.entity_look_service_cached_look_method =
        syms.Get(SemanticSymbolKey::SessionEntityLookServiceCachedLookMethod).target;
    const auto& look_copy = syms.Get(SemanticSymbolKey::SessionEntityLookCopyMethod);
    out.entity_look_namespace = look_copy.symbol_namespace;
    out.entity_look_type = look_copy.owner_type;
    out.entity_look_copy_method = look_copy.target;
    const auto& info_id = syms.Get(SemanticSymbolKey::SessionEntityInfoIdMethod);
    out.entity_info_namespace = info_id.symbol_namespace;
    out.entity_info_type = info_id.owner_type;
    out.entity_info_id_method = info_id.target;
    out.actor_converter_service_type = syms.Get(SemanticSymbolKey::SessionActorConverterServiceType).target;
    out.actor_converter_service_registry_field = syms.Get(SemanticSymbolKey::SessionActorConverterServiceRegistryField).target;
    out.actor_converter_init_method = syms.Get(SemanticSymbolKey::SessionActorConverterInitMethod).target;
    out.actor_converter_create_typed_method = syms.Get(SemanticSymbolKey::SessionActorConverterCreateTypedMethod).target;
    out.actor_converter_convert_method = syms.Get(SemanticSymbolKey::SessionActorConverterConvertMethod).target;
    out.actor_converter_registry_type = syms.Get(SemanticSymbolKey::SessionActorConverterRegistryType).target;
    out.actor_converter_registry_field = syms.Get(SemanticSymbolKey::SessionActorConverterRegistryField).target;
    out.actor_converter_register_registry_method = syms.Get(SemanticSymbolKey::SessionActorConverterRegisterRegistryMethod).target;
    out.window_title_type = syms.Get(SemanticSymbolKey::SessionWindowTitleType).target;
    out.window_title_bus_field = syms.Get(SemanticSymbolKey::SessionWindowTitleBusField).target;
    out.window_title_apply_method = syms.Get(SemanticSymbolKey::SessionWindowTitleApplyMethod).target;
    out.window_focus_bring_to_front = field_target(SemanticSymbolKey::SessionWindowFocusBringToFrontMethod);
    out.input_type = syms.Get(SemanticSymbolKey::SessionInputType).target;
    out.input_bus_field = syms.Get(SemanticSymbolKey::SessionInputBusField).target;
    out.input_manager_field = syms.Get(SemanticSymbolKey::SessionInputManagerField).target;
    out.input_assign_method = syms.Get(SemanticSymbolKey::SessionInputAssignMethod).target;
    out.cursor_type = syms.Get(SemanticSymbolKey::SessionCursorType).target;
    out.cursor_bus_field = syms.Get(SemanticSymbolKey::SessionCursorBusField).target;
    out.cursor_update_method = syms.Get(SemanticSymbolKey::SessionCursorUpdateMethod).target;
    out.options_bus_field = syms.Get(SemanticSymbolKey::SessionOptionsBusField).target;
    out.options_save_all_method = syms.Get(SemanticSymbolKey::SessionOptionsSaveAllMethod).target;
    out.options_container_save_method = syms.Get(SemanticSymbolKey::SessionOptionsContainerSaveMethod).target;
    const auto type_name = [&](SemanticSymbolKey key) {
        const auto& symbol = syms.Get(key);
        return adapters::sessions::dofus::SecondaryCompositorTargetSymbols::TypeName{
            symbol.symbol_namespace, symbol.target};
    };
    out.minimap_view = type_name(SemanticSymbolKey::SessionMinimapViewType);
    out.minimap_window = type_name(SemanticSymbolKey::SessionMinimapWindowType);
    out.minimap_viewport = field_target(SemanticSymbolKey::SessionMinimapViewportField);
    out.minimap_loaded = field_target(SemanticSymbolKey::SessionMinimapLoadedField);
    out.minimap_fight_service = field_target(SemanticSymbolKey::SessionMinimapFightServiceField);
    out.minimap_in_fight = field_target(SemanticSymbolKey::SessionMinimapInFightField);
    out.minimap_world = type_name(SemanticSymbolKey::SessionMinimapWorldType);
    out.transition_prepare = refresh_target(SemanticSymbolKey::SessionMapTransitionPrepareMethod);
    out.transition_start = refresh_target(SemanticSymbolKey::SessionMapTransitionStartMethod);
    out.minimap_update = refresh_target(SemanticSymbolKey::SessionMinimapUpdateMethod);
    out.cartography_display = refresh_target(SemanticSymbolKey::SessionCartographyDisplayMethod);
    out.transition_camera = field_target(SemanticSymbolKey::SessionMapTransitionCameraField);
    out.transition_view = field_target(SemanticSymbolKey::SessionMapTransitionViewField);
    out.minimap_active = field_target(SemanticSymbolKey::SessionMinimapActiveField);
    out.render_features = field_target(SemanticSymbolKey::SessionMapTransitionFeaturesField);
    out.map_feature = field_target(SemanticSymbolKey::SessionMapTransitionFeatureKeyField);
    out.render_set_world_passes_method = field_target(SemanticSymbolKey::RenderingFeaturesSetWorldPassesMethod);
    out.render_pipeline_reinit_method = field_target(SemanticSymbolKey::RenderingPipelineReinitMethod);
    out.post_process_service = type_name(SemanticSymbolKey::RenderingPostProcessServiceType);
    out.post_process_volume_field = syms.Get(SemanticSymbolKey::RenderingPostProcessVolumeField).target;
    out.post_process_update_method = syms.Get(SemanticSymbolKey::RenderingPostProcessUpdateMethod).target;
    out.connection_type = syms.Get(SemanticSymbolKey::SessionConnectionType).target;
    out.connection_bus_field = syms.Get(SemanticSymbolKey::SessionConnectionBusField).target;
    out.relogin_auth_screen_event = type_name(SemanticSymbolKey::SessionReloginAuthScreenEventType);
    out.console_service = type_name(SemanticSymbolKey::SessionConsoleServiceType);
    out.audio_master = type_name(SemanticSymbolKey::SessionAudioMasterType);
    out.audio_master_start_method = syms.Get(SemanticSymbolKey::SessionAudioMasterStartMethod).target;
    out.audio_master_is_master_field = syms.Get(SemanticSymbolKey::SessionAudioMasterIsMasterField).target;
    out.action_manager = type_name(SemanticSymbolKey::SessionInputManagerType);
    out.action_manager_player_input_field = syms.Get(SemanticSymbolKey::SessionInputManagerPlayerInputField).target;
    out.action_manager_block_method = syms.Get(SemanticSymbolKey::SessionInputManagerBlockMethod).target;
    out.action_manager_unblock_method = syms.Get(SemanticSymbolKey::SessionInputManagerUnblockMethod).target;
    out.input_action_state = type_name(SemanticSymbolKey::SessionInputActionStateType);
    out.input_action_state_dispatch_method = syms.Get(SemanticSymbolKey::SessionInputActionStateDispatchMethod).target;
    out.input_action_map = type_name(SemanticSymbolKey::SessionInputActionMapType);
    out.input_action_map_asset_field = syms.Get(SemanticSymbolKey::SessionInputActionMapAssetField).target;
    out.player_input = type_name(SemanticSymbolKey::SessionInputPlayerType);
    out.player_input_actions_field = syms.Get(SemanticSymbolKey::SessionInputPlayerActionsField).target;
    out.map_controller = type_name(SemanticSymbolKey::SessionMapControllerType);
    out.map_controller_update_method = syms.Get(SemanticSymbolKey::SessionMapControllerUpdateMethod).target;
    out.floor_element = type_name(SemanticSymbolKey::SessionFloorElementType);
    out.floor_element_enable_method = syms.Get(SemanticSymbolKey::SessionFloorElementEnableMethod).target;
    out.vfx_sound = type_name(SemanticSymbolKey::SessionVfxSoundType);
    out.vfx_sound_update_method = syms.Get(SemanticSymbolKey::SessionVfxSoundUpdateMethod).target;
    out.fight_input = type_name(SemanticSymbolKey::SessionFightInputType);
    out.fight_input_update_method = syms.Get(SemanticSymbolKey::SessionFightInputUpdateMethod).target;
    out.localization = type_name(SemanticSymbolKey::SessionLocalizationType);
    out.localization_initialize_method = syms.Get(SemanticSymbolKey::SessionLocalizationInitializeMethod).target;
    out.data_center = type_name(SemanticSymbolKey::SessionDataCenterType);
    out.data_center_load_method = syms.Get(SemanticSymbolKey::SessionDataCenterLoadMethod).target;
    out.data_center_phase_method = syms.Get(SemanticSymbolKey::SessionDataCenterPhaseMethod).target;
    out.minimap_tiles = field_target(SemanticSymbolKey::SessionMinimapTilesField);
    const auto& lines = syms.Get(SemanticSymbolKey::SessionActionBarLines);
    out.action_bar = {lines.symbol_namespace, lines.owner_type};
    out.action_bar_lines_field = lines.target;
    out.stat_boost_views = {type_name(SemanticSymbolKey::SessionStatBoostType),
                            type_name(SemanticSymbolKey::SessionStatBoostMinimizedType)};
    out.stat_boost_service_field = syms.Get(SemanticSymbolKey::SessionStatBoostServiceField).target;
    out.collection_pool_type = syms.Get(SemanticSymbolKey::SessionCollectionPoolType).target;
    out.trade_hub = type_name(SemanticSymbolKey::SessionTradeHubType);
    out.auction_items = type_name(SemanticSymbolKey::SessionAuctionItemsType);
    out.static_isolation_classes.reserve(profile.StaticIsolationClasses().size());
    for (const auto& spec : profile.StaticIsolationClasses()) {
        out.static_isolation_classes.push_back(
            {spec.symbol_namespace, spec.name, spec.include_readonly_collections, spec.exclude_fields});
    }
    const auto& so = profile.SharedOptions();
    if (so.Present()) {
        out.shared_options.container_namespace = so.container_namespace;
        out.shared_options.container_type = so.container_type;
        out.shared_options.container_base_namespace = so.container_base_namespace;
        out.shared_options.container_base_type = so.container_base_type;
        out.shared_options.slider_value_namespace = so.slider_value_namespace;
        out.shared_options.slider_value_type = so.slider_value_type;
        out.shared_options.slider_mute_field = so.slider_mute_field;
        out.shared_options.slider_value_field = so.slider_value_field;
        out.shared_options.option_base_namespace = so.option_base_namespace;
        out.shared_options.option_base_type = so.option_base_type;
        out.shared_options.option_value_field = so.option_value_field;
        out.shared_options.option_scope_field = so.option_scope_field;
        out.shared_options.option_is_loaded_method = so.option_is_loaded_method;
        out.shared_options.option_set_method = so.option_set_method;
        out.shared_options.service_load_all_method = so.service_load_all_method;
        out.shared_options.service_account_loaded_method = so.service_account_loaded_method;
        out.shared_options.service_character_entry_method = so.service_character_entry_method;
        out.shared_options.service_game_stopped_method = so.service_game_stopped_method;
        out.shared_options.service_subscribe_after_load_method = so.service_subscribe_after_load_method;
        out.shared_options.entries.reserve(so.entries.size());
        for (const auto& entry : so.entries) {
            out.shared_options.entries.push_back({entry.field, entry.kind});
        }
    }
    return out;
}

adapters::presentation::dofus::DofusAccountsUiTargets BuildAccountsUiTargetSymbols(
    const adapters::compatibility::dofus::ValidatedCompatibilityProfile& profile) {
    using adapters::compatibility::dofus::SemanticSymbolKey;
    const auto& syms = profile.Symbols();
    const auto make_type = [&](SemanticSymbolKey key) {
        const auto& symbol = syms.Get(key);
        return adapters::presentation::dofus::UiTypeTarget{symbol.symbol_namespace, symbol.target};
    };
    adapters::presentation::dofus::DofusAccountsUiTargets out{};
    out.methods.adc_release = syms.Get(SemanticSymbolKey::UiAnimatedDisplayerReleaseMethod).target;
    out.methods.adc_set_auto = syms.Get(SemanticSymbolKey::UiAnimatedDisplayerSetAutoMethod).target;
    out.methods.adc_set_forced_rules = syms.Get(SemanticSymbolKey::UiAnimatedDisplayerSetForcedRulesMethod).target;
    out.methods.adc_set_pause = syms.Get(SemanticSymbolKey::UiAnimatedDisplayerSetPauseMethod).target;
    out.methods.adc_setup = syms.Get(SemanticSymbolKey::UiAnimatedDisplayerSetupMethod).target;
    out.methods.breed_from_skin = syms.Get(SemanticSymbolKey::UiBreedDataGetFromSkinMethod).target;
    out.methods.ctx_header_set_text = syms.Get(SemanticSymbolKey::UiContextualMenuHeaderSetTextMethod).target;
    out.methods.ctx_divider_set_style = syms.Get(SemanticSymbolKey::UiDividerSetStyleMethod).target;
    out.methods.btn_get_main_style = syms.Get(SemanticSymbolKey::UiDofusButtonGetMainStyleMethod).target;
    out.methods.btn_get_size = syms.Get(SemanticSymbolKey::UiDofusButtonGetSizeMethod).target;
    out.methods.btn_set_icon = syms.Get(SemanticSymbolKey::UiDofusButtonSetIconMethod).target;
    out.methods.btn_set_icon_pos = syms.Get(SemanticSymbolKey::UiDofusButtonSetIconPosMethod).target;
    out.methods.btn_set_icon_type = syms.Get(SemanticSymbolKey::UiDofusButtonSetIconTypeMethod).target;
    out.methods.btn_set_main_style = syms.Get(SemanticSymbolKey::UiDofusButtonSetMainStyleMethod).target;
    out.methods.btn_set_size = syms.Get(SemanticSymbolKey::UiDofusButtonSetSizeMethod).target;
    out.methods.btn_set_status = syms.Get(SemanticSymbolKey::UiDofusButtonSetStatusMethod).target;
    out.methods.btn_set_text = syms.Get(SemanticSymbolKey::UiDofusButtonSetTextMethod).target;
    out.methods.icon_set_color = syms.Get(SemanticSymbolKey::UiDofusIconSetColorMethod).target;
    out.methods.icon_set_icon = syms.Get(SemanticSymbolKey::UiDofusIconSetIconMethod).target;
    out.methods.dofus_label_set_text = syms.Get(SemanticSymbolKey::UiDofusLabelSetTextMethod).target;
    out.methods.sw_set_size = syms.Get(SemanticSymbolKey::UiDofusSwitchSetSizeMethod).target;
    out.methods.sw_set_value_no_notify = syms.Get(SemanticSymbolKey::UiDofusSwitchSetValueNoNotifyMethod).target;
    out.methods.tab_get_text_container = syms.Get(SemanticSymbolKey::UiDofusTabGetTextContainerMethod).target;
    out.methods.tab_set_is_on = syms.Get(SemanticSymbolKey::UiDofusTabSetIsOnMethod).target;
    out.methods.tab_set_size = syms.Get(SemanticSymbolKey::UiDofusTabSetSizeMethod).target;
    out.methods.tab_set_text = syms.Get(SemanticSymbolKey::UiDofusTabSetTextMethod).target;
    out.methods.tab_set_value_no_notify = syms.Get(SemanticSymbolKey::UiDofusTabSetValueNoNotifyMethod).target;
    out.methods.tog_get_main_color = syms.Get(SemanticSymbolKey::UiDofusToggleGetMainColorMethod).target;
    out.methods.tog_get_main_style = syms.Get(SemanticSymbolKey::UiDofusToggleGetMainStyleMethod).target;
    out.methods.tog_get_toggle_size = syms.Get(SemanticSymbolKey::UiDofusToggleGetToggleSizeMethod).target;
    out.methods.tog_set_icon_sel_val = syms.Get(SemanticSymbolKey::UiDofusToggleSetIconSelValMethod).target;
    out.methods.tog_set_icon_type = syms.Get(SemanticSymbolKey::UiDofusToggleSetIconTypeMethod).target;
    out.methods.tog_set_icon_val = syms.Get(SemanticSymbolKey::UiDofusToggleSetIconValMethod).target;
    out.methods.tog_set_main_color = syms.Get(SemanticSymbolKey::UiDofusToggleSetMainColorMethod).target;
    out.methods.tog_set_main_style = syms.Get(SemanticSymbolKey::UiDofusToggleSetMainStyleMethod).target;
    out.methods.tog_set_toggle_size = syms.Get(SemanticSymbolKey::UiDofusToggleSetToggleSizeMethod).target;
    out.methods.tog_set_value_no_notify = syms.Get(SemanticSymbolKey::UiDofusToggleSetValueNoNotifyMethod).target;
    out.methods.dragger_init = syms.Get(SemanticSymbolKey::UiElementDraggerInitMethod).target;
    out.methods.ep_release = syms.Get(SemanticSymbolKey::UiEntityPortraitReleaseMethod).target;
    out.methods.ep_set_look = syms.Get(SemanticSymbolKey::UiEntityPortraitSetLookMethod).target;
    out.methods.hw_set_icon_title = syms.Get(SemanticSymbolKey::UiHeaderWidgetSetIconTitleMethod).target;
    out.methods.hw_set_show_right_btn = syms.Get(SemanticSymbolKey::UiHeaderWidgetSetShowRightBtnMethod).target;
    out.methods.list_basic_set_icon_l = syms.Get(SemanticSymbolKey::UiListElementBasicSetIconLMethod).target;
    out.methods.list_check_set_is_on = syms.Get(SemanticSymbolKey::UiListElementCheckboxSetIsOnMethod).target;
    out.methods.list_radio_set_is_on = syms.Get(SemanticSymbolKey::UiListElementRadioSetIsOnMethod).target;
    out.methods.mag_init = syms.Get(SemanticSymbolKey::UiMagneticWindowInitMethod).target;
    out.methods.mag_set_allow_snap_preview = syms.Get(SemanticSymbolKey::UiMagneticWindowSetAllowSnapPreviewMethod).target;
    out.methods.mag_set_has_background = syms.Get(SemanticSymbolKey::UiMagneticWindowSetHasBackgroundMethod).target;
    out.methods.mag_set_has_shadow = syms.Get(SemanticSymbolKey::UiMagneticWindowSetHasShadowMethod).target;
    out.methods.mag_set_is_magnetic = syms.Get(SemanticSymbolKey::UiMagneticWindowSetIsMagneticMethod).target;
    out.methods.mag_set_is_magnetic_for_others = syms.Get(SemanticSymbolKey::UiMagneticWindowSetIsMagneticForOthersMethod).target;
    out.methods.rw_get_header_widget = syms.Get(SemanticSymbolKey::UiResizableWindowGetHeaderWidgetMethod).target;
    out.methods.rw_set_corner_resizable = syms.Get(SemanticSymbolKey::UiResizableWindowSetCornerResizableMethod).target;
    out.methods.rw_set_has_header = syms.Get(SemanticSymbolKey::UiResizableWindowSetHasHeaderMethod).target;
    out.methods.rw_set_header_show_close = syms.Get(SemanticSymbolKey::UiResizableWindowSetHeaderShowCloseMethod).target;
    out.methods.rw_set_header_title = syms.Get(SemanticSymbolKey::UiResizableWindowSetHeaderTitleMethod).target;
    out.methods.rw_set_horiz_resizable = syms.Get(SemanticSymbolKey::UiResizableWindowSetHorizResizableMethod).target;
    out.methods.rw_set_is_ui_locked = syms.Get(SemanticSymbolKey::UiResizableWindowSetIsUiLockedMethod).target;
    out.methods.rw_set_vert_resizable = syms.Get(SemanticSymbolKey::UiResizableWindowSetVertResizableMethod).target;
    out.methods.wf_get_close_button = syms.Get(SemanticSymbolKey::UiWindowFigmaGetCloseButtonMethod).target;
    out.methods.wf_set_has_shadow = syms.Get(SemanticSymbolKey::UiWindowFigmaSetHasShadowMethod).target;
    out.methods.wf_set_is_movable = syms.Get(SemanticSymbolKey::UiWindowFigmaSetIsMovableMethod).target;
    out.methods.wf_set_show_close = syms.Get(SemanticSymbolKey::UiWindowFigmaSetShowCloseMethod).target;
    out.methods.wf_set_title = syms.Get(SemanticSymbolKey::UiWindowFigmaSetTitleMethod).target;
    out.elements.party_toggle = syms.Get(SemanticSymbolKey::UiElementPartyToggle).target;
    out.elements.chat_toggle = syms.Get(SemanticSymbolKey::UiElementChatToggle).target;
    out.elements.experience_toggle = syms.Get(SemanticSymbolKey::UiElementExperienceToggle).target;
    out.elements.character_preview = syms.Get(SemanticSymbolKey::UiElementCharacterPreview).target;
    out.elements.character_pedestal = syms.Get(SemanticSymbolKey::UiElementCharacterPedestal).target;
    out.elements.character_header = syms.Get(SemanticSymbolKey::UiElementCharacterHeader).target;
    out.elements.character_name = syms.Get(SemanticSymbolKey::UiElementCharacterName).target;
    out.elements.widget_menu = syms.Get(SemanticSymbolKey::UiElementWidgetMenu).target;
    out.elements.maximize_button = syms.Get(SemanticSymbolKey::UiElementMaximizeButton).target;
    out.elements.bug_button = syms.Get(SemanticSymbolKey::UiElementBugButton).target;
    out.elements.subscription_button = syms.Get(SemanticSymbolKey::UiElementSubscriptionButton).target;
    out.elements.menu_button = syms.Get(SemanticSymbolKey::UiElementMenuButton).target;
    out.elements.options_button = syms.Get(SemanticSymbolKey::UiElementOptionsButton).target;
    out.elements.pause_menu = syms.Get(SemanticSymbolKey::UiElementPauseMenu).target;
    out.elements.pre_game_menu = syms.Get(SemanticSymbolKey::UiElementPreGameMenu).target;
    out.elements.main_menu = syms.Get(SemanticSymbolKey::UiElementMainMenu).target;
    out.elements.modal_cover = syms.Get(SemanticSymbolKey::UiElementModalCover).target;
    out.played_character_service_field = syms.Get(SemanticSymbolKey::UiEquipmentPlayedCharacterServiceField).target;
    out.player_service_field = syms.Get(SemanticSymbolKey::UiCharacterHeaderPlayerServiceField).target;
    out.right_button_field = syms.Get(SemanticSymbolKey::UiHeaderWidgetRightButtonField).target;
    out.dofus_label = make_type(SemanticSymbolKey::UiDofusLabelType);
    out.magnetic_window = make_type(SemanticSymbolKey::UiMagneticWindowType);
    out.resizable_window = make_type(SemanticSymbolKey::UiResizableWindowType);
    out.dofus_tab = make_type(SemanticSymbolKey::UiDofusTabType);
    out.dofus_tab_group = make_type(SemanticSymbolKey::UiDofusTabGroupType);
    out.header_widget = make_type(SemanticSymbolKey::UiHeaderWidgetType);
    out.element_dragger = make_type(SemanticSymbolKey::UiElementDraggerType);
    out.window_figma = make_type(SemanticSymbolKey::UiWindowFigmaType);
    out.dofus_button = make_type(SemanticSymbolKey::UiDofusButtonType);
    out.dofus_toggle = make_type(SemanticSymbolKey::UiDofusToggleType);
    out.shortcut_input = make_type(SemanticSymbolKey::UiShortcutInputType);
    out.entity_portrait = make_type(SemanticSymbolKey::UiEntityPortraitType);
    out.animated_displayer = make_type(SemanticSymbolKey::UiAnimatedDisplayerType);
    out.entity_look = make_type(SemanticSymbolKey::UiEntityLookType);
    out.dofus_icon = make_type(SemanticSymbolKey::UiDofusIconType);
    out.dofus_switch = make_type(SemanticSymbolKey::UiDofusSwitchType);
    out.contextual_menu_header = make_type(SemanticSymbolKey::UiContextualMenuHeaderType);
    out.divider = make_type(SemanticSymbolKey::UiDividerType);
    out.list_element_basic = make_type(SemanticSymbolKey::UiListElementBasicType);
    out.list_element_radio = make_type(SemanticSymbolKey::UiListElementRadioType);
    out.list_element_checkbox = make_type(SemanticSymbolKey::UiListElementCheckboxType);
    out.figma_icons = make_type(SemanticSymbolKey::UiFigmaIconsType);
    out.tooltip_manipulator = make_type(SemanticSymbolKey::UiTooltipManipulatorType);
    out.addressable_entry = make_type(SemanticSymbolKey::UiAddressableEntryType);
    out.addressable_entry_type = make_type(SemanticSymbolKey::UiAddressableEntryTypeType);
    out.character_wrapper = make_type(SemanticSymbolKey::UiCharacterWrapperType);
    out.character_header = make_type(SemanticSymbolKey::UiCharacterHeaderType);
    out.equipment_component = make_type(SemanticSymbolKey::UiEquipmentComponentType);
    out.breed_enum = make_type(SemanticSymbolKey::UiBreedEnumType);
    out.breed_data = make_type(SemanticSymbolKey::UiBreedDataType);
    const auto& in_fight_sym = syms.Get(SemanticSymbolKey::SessionMinimapInFightField);
    out.fight_service = {in_fight_sym.symbol_namespace, in_fight_sym.owner_type};
    out.fight_service_in_fight_field = in_fight_sym.target;
    return out;
}

bool SupportsNeutralSecondaryCompositor(
    const adapters::compatibility::dofus::ValidatedCompatibilityProfile& profile) {
    if (!core::diagnostics::HasCapability(
            profile.EffectiveCapabilitiesMask(),
            core::diagnostics::CapabilityId::SecondaryCompositorIsolation)) {
        return false;
    }
    return BuildSecondaryCompositorTargetSymbols(profile).Complete();
}

}  // namespace single_window::bootstrap::host
