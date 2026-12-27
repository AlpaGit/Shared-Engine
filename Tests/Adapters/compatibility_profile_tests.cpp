#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <new>
#include <sstream>
#include <string>
#include <vector>

#include "Runtime/Adapters/Compatibility/Dofus/CompatibilityProfile.h"
#include "Runtime/Adapters/Compatibility/Dofus/ProfileLoader.h"
#include "Runtime/Adapters/Compatibility/Dofus/SemanticSymbolKey.h"
#include "Runtime/Adapters/Lifecycle/Dofus/HostBoundary.h"
#include "Runtime/Adapters/Sessions/Dofus/SessionEndpoint.h"
#include "Runtime/Bootstrap/Host/CompatibilityHostBuilder.h"
#include "Runtime/Bootstrap/Host/HostComposition.h"
#include "Runtime/Bootstrap/Host/HostLifetime.h"
#include "Runtime/Core/Diagnostics/CapabilityContract.h"
#include "Runtime/Core/Sessions/SessionKey.h"

namespace {

std::atomic<bool> g_count_allocations{false};
std::atomic<std::uint64_t> g_allocation_count{0};

}  // namespace

void* operator new(std::size_t size) {
    if (g_count_allocations.load(std::memory_order_relaxed)) {
        g_allocation_count.fetch_add(1u, std::memory_order_relaxed);
    }
    void* ptr = std::malloc(size == 0u ? 1u : size);
    if (ptr == nullptr) {
        throw std::bad_alloc();
    }
    return ptr;
}

void operator delete(void* ptr) noexcept {
    std::free(ptr);
}

void operator delete(void* ptr, std::size_t) noexcept {
    std::free(ptr);
}

namespace {

using namespace single_window::adapters::compatibility::dofus;
using namespace single_window::adapters::lifecycle::dofus;
using namespace single_window::adapters::sessions::dofus;
using namespace single_window::bootstrap::host;
using namespace single_window::core::diagnostics;
using namespace single_window::core::sessions;

int g_failures = 0;

void Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "[FAIL] " << message << "\n";
        ++g_failures;
    }
}

struct TempDirGuard {
    std::filesystem::path path;

    explicit TempDirGuard(const std::string& label) {
        const auto stamp = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        static std::uint64_t counter = 0;
        ++counter;
        path = std::filesystem::temp_directory_path() /
               ("sw_compat_test_" + label + "_" + std::to_string(stamp) + "_" + std::to_string(counter));
        std::filesystem::create_directories(path);
    }

    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void WriteTextFile(const std::filesystem::path& path, const std::string& content) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.close();
}

const std::string kAssemblySha =
    "1111111111111111111111111111111111111111111111111111111111111111";
const std::string kMetadataSha =
    "2222222222222222222222222222222222222222222222222222222222222222";
const std::string kPlayerSha =
    "3333333333333333333333333333333333333333333333333333333333333333";

struct FixtureSpec {
    std::string client_version = "9.1.2.3";
    std::string engine_version = "6001.2.3f4";
    std::string assembly_sha = kAssemblySha;
    std::string metadata_sha = kMetadataSha;
    std::string player_sha = kPlayerSha;
    std::string provenance = "fixture-local-alpha";
    std::string revision = "rev-001";
    std::string symbols_file = "symbols.json";
    std::string bus_type_target = "sym_bus_v1";
    bool include_optional_profiler = true;
    bool include_optional_profiler_symbols = true;
    bool include_session_factory_cap = true;
    bool include_session_connection_symbol = true;
    bool claim_runtime_playability = false;
    std::string symbols_header_revision_override{};
    std::string symbols_sha_override{};
    bool require_isolation = false;
    std::string static_isolation_json{};
    std::string shared_options_json{};
};

std::string BuildSymbolsJson(const FixtureSpec& spec) {
    const std::string rev = spec.symbols_header_revision_override.empty()
        ? spec.revision
        : spec.symbols_header_revision_override;
    std::ostringstream os;
    os << "{\n"
       << "  \"schema_version\": 1,\n"
       << "  \"client_version\": \"" << spec.client_version << "\",\n"
       << "  \"provenance\": \"" << spec.provenance << "\",\n"
       << "  \"catalog_revision\": \"" << rev << "\",\n"
       << "  \"metadata_sha256\": \"" << spec.metadata_sha << "\",\n"
       << "  \"symbols\": {\n"
       << "    \"lifecycle.compositor.type\": {\"target\": \"FixCompositor\", \"kind\": \"type\"},\n"
       << "    \"lifecycle.compositor.base_type\": {\"target\": \"FixBaseCompositor\", \"kind\": \"type\"},\n"
       << "    \"lifecycle.compositor.update_method\": {\"target\": \"FixUpdate\", \"kind\": \"method\"},\n"
       << "    \"lifecycle.compositor.quit_method\": {\"target\": \"FixQuit\", \"kind\": \"method\"},\n"
       << "    \"lifecycle.time.frame_count_method\": {\"target\": \"get_frameCount\", \"kind\": \"method\"},\n"
       << "    \"lifecycle.application.quitting_add_method\": {\"target\": \"add_quitting\", \"kind\": \"method\"},\n"
       << "    \"lifecycle.application.quitting_remove_method\": {\"target\": \"remove_quitting\", \"kind\": \"method\"},\n"
       << "    \"lifecycle.sync_context.type\": {\"target\": \"FixSyncCtx\", \"kind\": \"type\"},\n"
       << "    \"lifecycle.sync_context.get_current_method\": {\"target\": \"get_Current\", \"kind\": \"method\"},\n"
       << "    \"lifecycle.unity_sync_context.type\": {\"target\": \"FixHostSyncCtx\", \"kind\": \"type\"},\n"
       << "    \"lifecycle.unity_sync_context.main_thread_id_method\": {\"target\": \"get_MainThreadId\", \"kind\": \"method\"},\n"
       << "    \"lifecycle.thread.type\": {\"target\": \"FixThread\", \"kind\": \"type\"},\n"
       << "    \"lifecycle.thread.get_current_method\": {\"target\": \"get_CurrentThread\", \"kind\": \"method\"},\n"
       << "    \"lifecycle.thread.managed_id_method\": {\"target\": \"get_ManagedThreadId\", \"kind\": \"method\"},\n"
       << "    \"session.compositor.bus_field\": {\"target\": \"fld_bus\", \"kind\": \"field\"},\n"
       << "    \"session.compositor.registry_field\": {\"target\": \"fld_reg\", \"kind\": \"field\"},\n"
       << "    \"session.compositor.running_field\": {\"target\": \"fld_running\", \"kind\": \"field\"},\n"
       << "    \"session.transport.type\": {\"target\": \"test_session_transport_type\", \"kind\": \"type\"},\n"
       << "    \"session.transport.bus_field\": {\"target\": \"test_session_transport_bus_field\", \"kind\": \"field\"},\n"
       << "    \"session.transport.channel_field\": {\"target\": \"test_session_transport_channel_field\", \"kind\": \"field\"},\n"
       << "    \"session.transport.is_connected_method\": {\"target\": \"test_is_connected\", \"kind\": \"method\"},\n"
       << "    \"session.transport.disconnect_method\": {\"target\": \"test_disconnect\", \"kind\": \"method\"},\n"
       << "    \"session.channel.type\": {\"target\": \"test_session_channel_type\", \"kind\": \"type\"},\n"
       << "    \"session.options.bus_field\": {\"target\": \"test_session_options_bus_field\", \"kind\": \"field\"},\n"
       << "    \"session.options.game_field\": {\"target\": \"test_session_options_game_field\", \"kind\": \"field\"},\n"
       << "    \"session.options.presets_field\": {\"target\": \"test_session_options_presets_field\", \"kind\": \"field\"},\n"
       << "    \"session.options.save_all_method\": {\"target\": \"test_save_all_options\", \"kind\": \"method\"},\n"
       << "    \"session.options.container_save_method\": {\"target\": \"test_save_container_options\", \"kind\": \"method\"},\n"
       << "    \"session.event_bus.type\": {\"target\": \"" << spec.bus_type_target << "\", \"kind\": \"type\"},\n";
    if (spec.include_session_connection_symbol) {
        os << "    \"session.connection.type\": {\"target\": \"sym_conn\", \"kind\": \"type\"},\n";
    }
    os << "    \"session.connection.bus_field\": {\"target\": \"fld_conn_bus\", \"kind\": \"field\"},\n"
       << "    \"session.connection.network_manager_field\": {\"target\": \"fld_conn_net\", \"kind\": \"field\"},\n"
       << "    \"session.network_manager.type\": {\"target\": \"sym_net_mgr\", \"kind\": \"type\"},\n"
       << "    \"session.network_manager.game_transport_field\": {\"target\": \"fld_game_trans\", \"kind\": \"field\"},\n"
       << "    \"session.object.type\": {\"target\": \"Object\", \"kind\": \"type\"},\n"
       << "    \"session.dictionary.type\": {\"target\": \"IDictionary\", \"kind\": \"type\"},\n"
       << "    \"session.dictionary.get_values_method\": {\"target\": \"get_Values\", \"kind\": \"method\"},\n"
       << "    \"session.collection.type\": {\"target\": \"ICollection\", \"kind\": \"type\"},\n"
       << "    \"session.collection.get_count_method\": {\"target\": \"get_Count\", \"kind\": \"method\"},\n"
       << "    \"session.collection.copy_to_method\": {\"target\": \"CopyTo\", \"kind\": \"method\"},\n"
       << "    \"lifecycle.compositor.awake_method\": {\"target\": \"FixAwake\", \"kind\": \"method\"},\n"
       << "    \"session.launcher_service.type\": {\"target\": \"sym_launcher_svc\", \"kind\": \"type\"},\n"
       << "    \"session.launcher_service.bus_field\": {\"target\": \"fld_launcher_bus\", \"kind\": \"field\"},\n"
       << "    \"session.event_bus.network_dispatch_method\": {\"target\": \"m_net_dispatch\", \"kind\": \"method\"},\n"
       << "    \"session.event_bus.process_queue_method\": {\"target\": \"m_proc_q0\", \"kind\": \"method\"},\n"
       << "    \"session.event_bus.process_queue_alt1_method\": {\"target\": \"m_proc_q1\", \"kind\": \"method\"},\n"
       << "    \"session.event_bus.process_queue_alt2_method\": {\"target\": \"m_proc_q2\", \"kind\": \"method\"},\n"
       << "    \"session.event_bus.process_queue_alt3_method\": {\"target\": \"m_proc_q3\", \"kind\": \"method\"},\n"
       << "    \"session.ui_layers.type\": {\"target\": \"sym_ui_layers\", \"kind\": \"type\"},\n"
       << "    \"session.ui_layers.list_field\": {\"target\": \"fld_layers_list\", \"kind\": \"field\"},\n"
       << "    \"session.ui_layers.layer_0_field\": {\"target\": \"fld_layer_0\", \"kind\": \"field\"},\n"
       << "    \"session.ui_layers.layer_1_field\": {\"target\": \"fld_layer_1\", \"kind\": \"field\"},\n"
       << "    \"session.ui_layers.layer_2_field\": {\"target\": \"fld_layer_2\", \"kind\": \"field\"},\n"
       << "    \"session.ui_layers.layer_3_field\": {\"target\": \"fld_layer_3\", \"kind\": \"field\"},\n"
       << "    \"session.ui_layers.layer_4_field\": {\"target\": \"fld_layer_4\", \"kind\": \"field\"},\n"
       << "    \"session.ui_layers.layer_5_field\": {\"target\": \"fld_layer_5\", \"kind\": \"field\"},\n"
       << "    \"session.ui_layers.layer_6_field\": {\"target\": \"fld_layer_6\", \"kind\": \"field\"},\n"
       << "    \"session.ui_layers.layer_7_field\": {\"target\": \"fld_layer_7\", \"kind\": \"field\"},\n"
       << "    \"session.ui_layers.layer_8_field\": {\"target\": \"fld_layer_8\", \"kind\": \"field\"},\n"
       << "    \"session.ui_layers.layer_9_field\": {\"target\": \"fld_layer_9\", \"kind\": \"field\"},\n"
       << "    \"session.ui_layer.type\": {\"target\": \"sym_ui_layer\", \"kind\": \"type\"},\n"
       << "    \"session.ui_layer.order_field\": {\"target\": \"fld_layer_order\", \"kind\": \"field\"},\n"
       << "    \"session.ui_layer.name_field\": {\"target\": \"fld_layer_name\", \"kind\": \"field\"},\n"
       << "    \"session.ui_tracker.type\": {\"target\": \"sym_ui_tracker\", \"kind\": \"type\"},\n"
       << "    \"session.ui_tracker.document_field\": {\"target\": \"fld_tracker_doc\", \"kind\": \"field\"},\n"
       << "    \"session.ui_tracker.root_field\": {\"target\": \"fld_tracker_root\", \"kind\": \"field\"},\n"
       << "    \"session.ui_layers.bus_field\": {\"target\": \"fld_ui_layers_bus\", \"kind\": \"field\"},\n"
       << "    \"session.ui_layers.add_view_method\": {\"target\": \"m_ui_add_view\", \"kind\": \"method\"},\n"
       << "    \"session.ui_layers.init_layers_method\": {\"target\": \"m_ui_init_layers\", \"kind\": \"method\"},\n"
       << "    \"session.ui_layers.hud_visibility_method\": {\"target\": \"m_ui_hud_visibility\", \"kind\": \"method\"},\n"
       << "    \"session.ui_layers.clear_layers_method\": {\"target\": \"m_ui_clear_layers\", \"kind\": \"method\"},\n"
       << "    \"session.view_hub.base_type\": {\"target\": \"sym_view_hub\", \"kind\": \"type\"},\n"
       << "    \"session.view_hub.bus_field\": {\"target\": \"fld_view_hub_bus\", \"kind\": \"field\"},\n"
       << "    \"session.view_hub.default_layer_method\": {\"target\": \"m_view_hub_default_layer\", \"kind\": \"method\"},\n"
       << "    \"session.view_loader.closure_type\": {\"target\": \"sym_view_loader\", \"kind\": \"type\"},\n"
       << "    \"session.view_loader.hub_field\": {\"target\": \"fld_view_loader_hub\", \"kind\": \"field\"},\n"
       << "    \"session.view_loader.layer_field\": {\"target\": \"fld_view_loader_layer\", \"kind\": \"field\"},\n"
       << "    \"session.map_service.type\": {\"target\": \"sym_map_svc\", \"kind\": \"type\"},\n"
       << "    \"session.map_service.bus_field\": {\"target\": \"fld_map_bus\", \"kind\": \"field\"},\n"
       << "    \"session.map_service.renderer_field\": {\"target\": \"fld_map_renderer\", \"kind\": \"field\"},\n"
       << "    \"session.map_renderer.type\": {\"target\": \"sym_map_renderer\", \"kind\": \"type\"},\n"
       << "    \"session.ui_tracker.active_element_field\": {\"target\": \"fld_tracker_active\", \"kind\": \"field\"},\n"
       << "    \"session.actor_converter.registry_type\": {\"target\": \"sym_actor_conv_reg\", \"kind\": \"type\"},\n"
       << "    \"session.actor_converter.registry_field\": {\"target\": \"fld_actor_conv_reg\", \"kind\": \"field\"},\n"
       << "    \"session.action_bar.lines_field\": {\"target\": \"fixture_SessionActionBarLines\", \"kind\": \"field\"},\n"
       << "    \"session.stat_boost.type\": {\"target\": \"fixture_SessionStatBoostType\", \"kind\": \"type\"},\n"
       << "    \"session.stat_boost.minimized_type\": {\"target\": \"fixture_SessionStatBoostMinimizedType\", \"kind\": \"type\"},\n"
       << "    \"session.stat_boost.service_field\": {\"target\": \"fixture_SessionStatBoostServiceField\", \"kind\": \"field\"},\n"
       << "    \"session.collection.pool_type\": {\"target\": \"fixture_SessionCollectionPoolType\", \"kind\": \"type\"},\n"
       << "    \"session.trade_hub.type\": {\"target\": \"fixture_SessionTradeHubType\", \"kind\": \"type\"},\n"
       << "    \"session.trade_hub.auction_items_type\": {\"target\": \"fixture_SessionAuctionItemsType\", \"kind\": \"type\"},\n"
       << "    \"session.camera_service.type\": {\"target\": \"fixture_CameraSvc\", \"kind\": \"type\"},\n"
       << "    \"session.camera_service.camera_field\": {\"target\": \"fixture_CameraField\", \"kind\": \"field\"},\n"
       << "    \"session.map_service.tiles_parent_field\": {\"target\": \"fixture_TilesParent\", \"kind\": \"field\"},\n"
       << "    \"session.map_renderer.load_camera_method\": {\"target\": \"fixture_LoadCam\", \"kind\": \"method\"},\n"
       << "    \"session.map_renderer.apply_environment_method\": {\"target\": \"fixture_ApplyMapEnv\", \"kind\": \"method\"},\n"
       << "    \"session.map_renderer.root_object_field\": {\"target\": \"fixture_MapRootObj\", \"kind\": \"field\"},\n"
       << "    \"session.entity_manager.type\": {\"target\": \"fixture_EntMgr\", \"kind\": \"type\"},\n"
       << "    \"session.entity_manager.bus_field\": {\"target\": \"fixture_EntMgrBus\", \"kind\": \"field\"},\n"
       << "    \"session.entity_manager.init_method\": {\"target\": \"fixture_EntMgrInit\", \"kind\": \"method\"},\n"
       << "    \"session.entity_population.type\": {\"target\": \"fixture_EntPop\", \"kind\": \"type\"},\n"
       << "    \"session.entity_population.registry_field\": {\"target\": \"fixture_EntPopReg\", \"kind\": \"field\"},\n"
       << "    \"session.entity_population.populate_method\": {\"target\": \"fixture_EntPopMethod\", \"kind\": \"method\"},\n"
       << "    \"session.entity_render.type\": {\"target\": \"fixture_EntRender\", \"kind\": \"type\"},\n"
       << "    \"session.entity_render.bus_field\": {\"target\": \"fixture_EntRenderBus\", \"kind\": \"field\"},\n"
       << "    \"session.entity_render.build_entity_method\": {\"target\": \"fixture_BuildEnt\", \"kind\": \"method\"},\n"
       << "    \"session.entity_render.build_look_method\": {\"target\": \"fixture_BuildLook\", \"kind\": \"method\"},\n"
       << "    \"session.entity_factory.type\": {\"target\": \"fixture_EntFactory\", \"kind\": \"type\"},\n"
       << "    \"session.entity_factory.recycle_method\": {\"target\": \"fixture_EntRecycle\", \"kind\": \"method\"},\n"
       << "    \"session.entity_factory.root_a_field\": {\"target\": \"fixture_EntRootA\", \"kind\": \"field\"},\n"
       << "    \"session.entity_factory.root_b_field\": {\"target\": \"fixture_EntRootB\", \"kind\": \"field\"},\n"
       << "    \"session.entity_factory.pool_parent_field\": {\"target\": \"fixture_EntPoolParent\", \"kind\": \"field\"},\n"
       << "    \"session.entity_visibility.type\": {\"target\": \"fixture_EntVis\", \"kind\": \"type\"},\n"
       << "    \"session.entity_visibility.check_method\": {\"target\": \"fixture_EntVisCheck\", \"kind\": \"method\"},\n"
       << "    \"session.entity_move.type\": {\"target\": \"fixture_EntMove\", \"kind\": \"type\"},\n"
       << "    \"session.entity_move.move_method\": {\"target\": \"fixture_EntMoveMethod\", \"kind\": \"method\"},\n"
       << "    \"session.animated_entity.object_field\": {\"target\": \"fixture_AnimObj\", \"kind\": \"field\"},\n"
       << "    \"session.actor_converter.service_type\": {\"target\": \"fixture_ActorConvSvc\", \"kind\": \"type\"},\n"
       << "    \"session.actor_converter.service_registry_field\": {\"target\": \"fixture_ActorConvSvcReg\", \"kind\": \"field\"},\n"
       << "    \"session.actor_converter.init_method\": {\"target\": \"fixture_ActorConvInit\", \"kind\": \"method\"},\n"
       << "    \"session.actor_converter.create_typed_method\": {\"target\": \"fixture_ActorConvCreate\", \"kind\": \"method\"},\n"
       << "    \"session.actor_converter.convert_method\": {\"target\": \"fixture_ActorConvConvert\", \"kind\": \"method\"},\n"
       << "    \"session.actor_converter.register_registry_method\": {\"target\": \"fixture_ActorConvRegFn\", \"kind\": \"method\"},\n"
       << "    \"session.window_title.type\": {\"target\": \"fixture_WinTitle\", \"kind\": \"type\"},\n"
       << "    \"session.window_title.bus_field\": {\"target\": \"fixture_WinTitleBus\", \"kind\": \"field\"},\n"
       << "    \"session.window_title.apply_method\": {\"target\": \"fixture_WinTitleApply\", \"kind\": \"method\"},\n"
       << "    \"session.window_focus.bring_to_front_method\": {\"target\": \"fixture_WinFocusBringToFront\", \"kind\": \"method\"},\n"
       << "    \"session.world_provider.type\": {\"target\": \"fixture_SessionWorldProviderType\", \"kind\": \"type\"},\n"
       << "    \"session.input.type\": {\"target\": \"fixture_SessionInputType\", \"kind\": \"type\"},\n"
       << "    \"session.world_provider.bus_field\": {\"target\": \"fixture_SessionWorldProviderBusField\", \"kind\": \"field\"},\n"
       << "    \"session.input.bus_field\": {\"target\": \"fixture_SessionInputBusField\", \"kind\": \"field\"},\n"
       << "    \"session.input.manager_field\": {\"target\": \"fixture_SessionInputManagerField\", \"kind\": \"field\"},\n"
       << "    \"session.selection.renderer_field\": {\"target\": \"fixture_SessionSelectionRendererField\", \"kind\": \"field\"},\n"
       << "    \"session.cells.bus_field\": {\"target\": \"fixture_SessionCellsBusField\", \"kind\": \"field\"},\n"
       << "    \"session.map_service.cells_field\": {\"target\": \"fixture_SessionMapServiceCellsField\", \"kind\": \"field\"},\n"
       << "    \"session.preview_engine.type\": {\"target\": \"fixture_SessionPreviewEngineType\", \"kind\": \"type\"},\n"
       << "    \"session.cartography_view.bus_field\": {\"target\": \"fixture_SessionCartographyViewBusField\", \"kind\": \"field\"},\n"
       << "    \"session.cartography_view.textures_field\": {\"target\": \"fixture_SessionCartographyViewTexturesField\", \"kind\": \"field\"},\n"
       << "    \"session.cartography_view.draw_method\": {\"target\": \"fixture_SessionCartographyDrawMethod\", \"kind\": \"method\"},\n"
       << "    \"session.minimap.world_type\": {\"target\": \"fixture_SessionMinimapWorldType\", \"kind\": \"type\"},\n"
       << "    \"session.map_transition.prepare_method\": {\"target\": \"fixture_SessionMapTransitionPrepareMethod\", \"kind\": \"method\"},\n"
       << "    \"session.map_transition.start_method\": {\"target\": \"fixture_SessionMapTransitionStartMethod\", \"kind\": \"method\"},\n"
       << "    \"session.map_transition.completion_method\": {\"target\": \"fixture_SessionMapTransitionCompletionMethod\", \"kind\": \"method\"},\n"
       << "    \"session.minimap.update_method\": {\"target\": \"fixture_SessionMinimapUpdateMethod\", \"kind\": \"method\"},\n"
       << "    \"session.cartography_view.display_method\": {\"target\": \"fixture_SessionCartographyDisplayMethod\", \"kind\": \"method\"},\n"
       << "    \"session.map_transition.camera_field\": {\"target\": \"fixture_SessionMapTransitionCameraField\", \"kind\": \"field\"},\n"
       << "    \"session.map_transition.view_field\": {\"target\": \"fixture_SessionMapTransitionViewField\", \"kind\": \"field\"},\n"
       << "    \"session.minimap.active_field\": {\"target\": \"fixture_SessionMinimapActiveField\", \"kind\": \"field\"},\n"
       << "    \"session.map_transition.features_field\": {\"target\": \"fixture_SessionMapTransitionFeaturesField\", \"kind\": \"field\"},\n"
       << "    \"session.map_transition.feature_key_field\": {\"target\": \"fixture_SessionMapTransitionFeatureKeyField\", \"kind\": \"field\"},\n"
       << "    \"rendering.features.set_world_passes_method\": {\"target\": \"fixture_RenderSetWorldPasses\", \"kind\": \"method\"},\n"
       << "    \"rendering.pipeline.reinit_method\": {\"target\": \"fixture_RenderPipelineReinit\", \"kind\": \"method\"},\n"
       << "    \"rendering.post_process.service_type\": {\"target\": \"fixture_PostProcessService\", \"kind\": \"type\"},\n"
       << "    \"rendering.post_process.volume_field\": {\"target\": \"fixture_PostProcessVolume\", \"kind\": \"field\"},\n"
       << "    \"rendering.post_process.update_method\": {\"target\": \"fixture_PostProcessUpdate\", \"kind\": \"method\"},\n"
       << "    \"session.relogin.auth_screen_event_type\": {\"target\": \"fixture_AuthScreenEvent\", \"kind\": \"type\"},\n"
       << "    \"session.console_service.type\": {\"target\": \"fixture_ConsoleService\", \"kind\": \"type\"},\n"
       << "    \"session.audio_master.type\": {\"target\": \"fixture_AudioMaster\", \"kind\": \"type\"},\n"
       << "    \"session.audio_master.start_method\": {\"target\": \"fixture_AudioMasterStart\", \"kind\": \"method\"},\n"
       << "    \"session.audio_master.is_master_field\": {\"target\": \"fixture_AudioMasterIsMaster\", \"kind\": \"field\"},\n"
       << "    \"session.input.manager.type\": {\"target\": \"fixture_SessionInputManagerType\", \"kind\": \"type\"},\n"
       << "    \"session.input.manager.player_input_field\": {\"target\": \"fixture_SessionInputManagerPlayerInputField\", \"kind\": \"field\"},\n"
       << "    \"session.input.manager.block_method\": {\"target\": \"fixture_SessionInputManagerBlockMethod\", \"kind\": \"method\"},\n"
       << "    \"session.input.manager.unblock_method\": {\"target\": \"fixture_SessionInputManagerUnblockMethod\", \"kind\": \"method\"},\n"
       << "    \"session.input.action_state.type\": {\"target\": \"fixture_SessionInputActionStateType\", \"kind\": \"type\"},\n"
       << "    \"session.input.action_state.dispatch_method\": {\"target\": \"fixture_SessionInputActionStateDispatchMethod\", \"kind\": \"method\"},\n"
       << "    \"session.input.action_map.type\": {\"target\": \"fixture_SessionInputActionMapType\", \"kind\": \"type\"},\n"
       << "    \"session.input.action_map.asset_field\": {\"target\": \"fixture_SessionInputActionMapAssetField\", \"kind\": \"field\"},\n"
       << "    \"session.input.player.type\": {\"target\": \"fixture_SessionInputPlayerType\", \"kind\": \"type\"},\n"
       << "    \"session.input.player.actions_field\": {\"target\": \"fixture_SessionInputPlayerActionsField\", \"kind\": \"field\"},\n"
       << "    \"session.map_controller.type\": {\"target\": \"fixture_SessionMapControllerType\", \"kind\": \"type\"},\n"
       << "    \"session.map_controller.update_method\": {\"target\": \"fixture_SessionMapControllerUpdateMethod\", \"kind\": \"method\"},\n"
       << "    \"session.floor_element.type\": {\"target\": \"fixture_SessionFloorElementType\", \"kind\": \"type\"},\n"
       << "    \"session.floor_element.enable_method\": {\"target\": \"fixture_SessionFloorElementEnableMethod\", \"kind\": \"method\"},\n"
       << "    \"session.vfx_sound.type\": {\"target\": \"fixture_SessionVfxSoundType\", \"kind\": \"type\"},\n"
       << "    \"session.vfx_sound.update_method\": {\"target\": \"fixture_SessionVfxSoundUpdateMethod\", \"kind\": \"method\"},\n"
       << "    \"session.fight_input.type\": {\"target\": \"fixture_SessionFightInputType\", \"kind\": \"type\"},\n"
       << "    \"session.fight_input.update_method\": {\"target\": \"fixture_SessionFightInputUpdateMethod\", \"kind\": \"method\"},\n"
       << "    \"session.localization.type\": {\"target\": \"fixture_SessionLocalizationType\", \"kind\": \"type\"},\n"
       << "    \"session.localization.initialize_method\": {\"target\": \"fixture_SessionLocalizationInitializeMethod\", \"kind\": \"method\"},\n"
       << "    \"session.data_center.type\": {\"target\": \"fixture_SessionDataCenterType\", \"kind\": \"type\"},\n"
       << "    \"session.data_center.load_method\": {\"target\": \"fixture_SessionDataCenterLoadMethod\", \"kind\": \"method\"},\n"
       << "    \"session.data_center.phase_method\": {\"target\": \"fixture_SessionDataCenterPhaseMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.event_reference.type\": {\"target\": \"fixture_AudioEventReferenceType\", \"kind\": \"type\"},\n"
       << "    \"audio.music_flags.type\": {\"target\": \"fixture_AudioMusicFlagsType\", \"kind\": \"type\"},\n"
       << "    \"audio.music_flags.automatic_field\": {\"target\": \"fixture_AudioMusicFlagsAutomaticField\", \"kind\": \"field\"},\n"
       << "    \"audio.listener.type\": {\"target\": \"fixture_AudioListenerType\", \"kind\": \"type\"},\n"
       << "    \"audio.manager.type\": {\"target\": \"fixture_AudioManagerType\", \"kind\": \"type\"},\n"
       << "    \"audio.manager.tracks_field\": {\"target\": \"fixture_AudioManagerTracksField\", \"kind\": \"field\"},\n"
       << "    \"audio.manager.mute_state_field\": {\"target\": \"fixture_AudioManagerMuteStateField\", \"kind\": \"field\"},\n"
       << "    \"audio.manager.get_status_method\": {\"target\": \"fixture_AudioManagerGetStatusMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.initialize_method\": {\"target\": \"fixture_AudioManagerInitializeMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.release_method\": {\"target\": \"fixture_AudioManagerReleaseMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.mute_method\": {\"target\": \"fixture_AudioManagerMuteMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.set_volume_method\": {\"target\": \"fixture_AudioManagerSetVolumeMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.request_music_instance_start_method\": {\"target\": \"fixture_AudioManagerRequestMusicInstanceStartMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.release_music_instance_method\": {\"target\": \"fixture_AudioManagerReleaseMusicInstanceMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.release_all_musics_method\": {\"target\": \"fixture_AudioManagerReleaseAllMusicsMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.update_music_track_method\": {\"target\": \"fixture_AudioManagerUpdateMusicTrackMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.try_create_music_instance_method\": {\"target\": \"fixture_AudioManagerTryCreateMusicInstanceMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.pause_method\": {\"target\": \"fixture_AudioManagerPauseMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.try_get_mute_method\": {\"target\": \"fixture_AudioManagerTryGetMuteMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.try_get_volume_method\": {\"target\": \"fixture_AudioManagerTryGetVolumeMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.get_output_device_count_method\": {\"target\": \"fixture_AudioManagerGetOutputDeviceCountMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.get_selected_output_device_index_method\": {\"target\": \"fixture_AudioManagerGetSelectedOutputDeviceIndexMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.release_event_instance_method\": {\"target\": \"fixture_AudioManagerReleaseEventInstanceMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.update_listener_position_provider_method\": {\"target\": \"fixture_AudioManagerUpdateListenerPositionProviderMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.get_current_listener_position_provider_method\": {\"target\": \"fixture_AudioManagerGetCurrentListenerPositionProviderMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.get_listener_position_method\": {\"target\": \"fixture_AudioManagerGetListenerPositionMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.try_create_event_instance_method\": {\"target\": \"fixture_AudioManagerTryCreateEventInstanceMethod\", \"kind\": \"method\"},\n"
       << "    \"audio.manager.create_music_internal_method\": {\"target\": \"fixture_AudioManagerCreateMusicInternalMethod\", \"kind\": \"method\"},\n"
       << "    \"session.animated_entity.sound_state_machine_type\": {\"target\": \"fixture_SessionAnimatedEntitySoundStateMachineType\", \"kind\": \"type\"},\n"
       << "    \"session.minimap.tiles_field\": {\"target\": \"fixture_SessionMinimapTilesField\", \"kind\": \"field\"},\n"
       << "    \"session.minimap.in_fight_field\": {\"target\": \"fixture_SessionMinimapInFightField\", \"kind\": \"field\"},\n"
       << "    \"session.minimap.fight_service_field\": {\"target\": \"fixture_SessionMinimapFightServiceField\", \"kind\": \"field\"},\n"
       << "    \"session.minimap.loaded_field\": {\"target\": \"fixture_SessionMinimapLoadedField\", \"kind\": \"field\"},\n"
       << "    \"session.minimap.viewport_field\": {\"target\": \"fixture_SessionMinimapViewportField\", \"kind\": \"field\"},\n"
       << "    \"session.minimap.window_type\": {\"target\": \"fixture_SessionMinimapWindowType\", \"kind\": \"type\"},\n"
       << "    \"session.minimap.view_type\": {\"target\": \"fixture_SessionMinimapViewType\", \"kind\": \"type\"},\n"
       << "    \"session.input.assign_method\": {\"target\": \"fixture_SessionInputAssignMethod\", \"kind\": \"method\"},\n"
       << "    \"session.cursor.type\": {\"target\": \"fixture_SessionCursorType\", \"kind\": \"type\"},\n"
       << "    \"session.cursor.bus_field\": {\"target\": \"fixture_SessionCursorBusField\", \"kind\": \"field\"},\n"
       << "    \"session.cursor.update_method\": {\"target\": \"fixture_SessionCursorUpdateMethod\", \"kind\": \"method\"},\n"
       << "    \"session.animated_entity.apply_skins_method\": {\"target\": \"fixture_ApplySkinsMethod\", \"kind\": \"method\"},\n"
       << "    \"session.animated_entity.apply_skin_list_sm_type\": {\"target\": \"fixture_ApplySkinListSmType\", \"kind\": \"type\"},\n"
       << "    \"session.animator2d.add_skin_method\": {\"target\": \"fixture_Animator2DAddSkinMethod\", \"kind\": \"method\"},\n"
       << "    \"session.animator2d.renderer_interface_type\": {\"target\": \"fixture_Animator2DRendererInterfaceType\", \"kind\": \"type\"},\n"
       << "    \"session.animator2d.customisable_renderer_type\": {\"target\": \"fixture_Animator2DCustomisableRendererType\", \"kind\": \"type\"},\n"
       << "    \"session.animated_asset_cache.type\": {\"target\": \"fixture_AnimatedAssetCacheType\", \"kind\": \"type\"},\n"
       << "    \"session.animated_asset_cache.clean_definitions_method\": {\"target\": \"fixture_CleanDefinitionsMethod\", \"kind\": \"method\"},\n"
       << "    \"session.animated_asset_cache.clean_skins_method\": {\"target\": \"fixture_CleanSkinsMethod\", \"kind\": \"method\"},\n"
       << "    \"session.entity_look_service.type\": {\"target\": \"fixture_EntityLookServiceType\", \"kind\": \"type\"},\n"
       << "    \"session.entity_look_service.resolve_look_method\": {\"target\": \"fixture_ResolveLookMethod\", \"kind\": \"method\"},\n"
       << "    \"session.entity_look_service.cached_look_method\": {\"target\": \"fixture_CachedLookMethod\", \"kind\": \"method\"},\n"
       << "    \"session.entity_look.copy_method\": {\"target\": \"fixture_EntityLookCopyMethod\", \"kind\": \"method\"},\n"
       << "    \"session.entity_info.id_method\": {\"target\": \"fixture_EntityInfoIdMethod\", \"kind\": \"method\"},\n"
       << "    \"session.options.type\": {\"target\": \"sym_opts\", \"kind\": \"type\"}";
    for (const auto& ui : kSemanticSymbolSpecs) {
        const auto key = ui.canonical_name;
        if (key.substr(0, 3) != "ui.") continue;
        const auto parent = key.substr(0, key.rfind('.'));
        const char* kind = ui.expected_kind == SymbolKind::Method ? "method" :
                           ui.expected_kind == SymbolKind::Field ? "field" :
                           ui.expected_kind == SymbolKind::Element ? "element" : "type";
        os << ",\n    \"" << key << "\": {\"target\": \"fixture_" << key << "\", \"kind\": \"" << kind << "\"";
        if (ui.expected_kind == SymbolKind::Method || ui.expected_kind == SymbolKind::Field) {
            os << ", \"owner_type\": \"fixture_" << parent << ".type\"";
        }
        os << "}";
    }
    if (spec.include_optional_profiler_symbols) {
        os << ",\n"
           << "    \"diagnostics.profiler_recorder.create_method\": {\"target\": \"Create\", \"kind\": \"method\"},\n"
           << "    \"diagnostics.profiler_recorder.control_method\": {\"target\": \"Control\", \"kind\": \"method\"},\n"
           << "    \"diagnostics.profiler_recorder.dispose_method\": {\"target\": \"Dispose\", \"kind\": \"method\"}\n";
    } else {
        os << "\n";
    }
    os << "  }";
    if (!spec.static_isolation_json.empty()) {
        os << ",\n  \"static_isolation\": " << spec.static_isolation_json;
    }
    if (!spec.shared_options_json.empty()) {
        os << ",\n  \"shared_options\": " << spec.shared_options_json;
    }
    os << "\n}\n";
    return os.str();
}

std::string BuildProfileJson(const FixtureSpec& spec, const std::string& computed_symbols_sha) {
    const std::string sym_sha = spec.symbols_sha_override.empty()
        ? computed_symbols_sha
        : spec.symbols_sha_override;
    std::ostringstream os;
    os << "{\n"
       << "  \"schema_version\": 1,\n"
       << "  \"client_version\": \"" << spec.client_version << "\",\n"
       << "  \"engine_version\": \"" << spec.engine_version << "\",\n"
       << "  \"assembly_sha256\": \"" << spec.assembly_sha << "\",\n"
       << "  \"metadata_sha256\": \"" << spec.metadata_sha << "\",\n"
       << "  \"unity_player_sha256\": \"" << spec.player_sha << "\",\n"
       << "  \"provenance\": \"" << spec.provenance << "\",\n"
       << "  \"catalog_revision\": \"" << spec.revision << "\",\n"
       << "  \"symbols_file\": \"" << spec.symbols_file << "\",\n"
       << "  \"symbols_sha256\": \"" << sym_sha << "\",\n"
       << "  \"capabilities\": {\n"
       << "    \"mandatory\": [\n"
       << "      \"MainThreadIdentity\",\n"
       << "      \"StableFrameBoundary\",\n"
       << "      \"HostShutdownHook\",\n";
    if (spec.include_session_factory_cap) {
        os << "      \"SessionFactory\",\n";
    }
    if (spec.require_isolation) {
        os << "      \"SecondaryCompositorIsolation\",\n";
    }
    os << "      \"SessionTeardown\",\n"
       << "      \"ExclusiveOwnerBinding\"\n"
       << "    ],\n"
       << "    \"optional_counters\": [";
    if (spec.include_optional_profiler) {
        os << "\"ProfilerRecorderCounters\", \"ProcessMemoryCounters\"";
    } else {
        os << "\"ProcessMemoryCounters\"";
    }
    os << "]\n"
       << "  },\n"
       << "  \"verification\": {\n"
       << "    \"static_only\": true,\n"
       << "    \"runtime_playability_verified\": "
       << (spec.claim_runtime_playability ? "true" : "false") << "\n"
       << "  }\n"
       << "}\n";
    return os.str();
}

void WriteProfileBundle(
    const std::filesystem::path& bundle_dir,
    const FixtureSpec& spec,
    bool write_symbols_file = true) {
    const std::string sym_json = BuildSymbolsJson(spec);
    const std::string sym_sha = ComputeSha256Hex(sym_json);
    if (write_symbols_file) {
        WriteTextFile(bundle_dir / spec.symbols_file, sym_json);
    }
    WriteTextFile(bundle_dir / "profile.json", BuildProfileJson(spec, sym_sha));
}

ClientFingerprint MakeObservedFromSpec(const FixtureSpec& spec) {
    ClientFingerprint fp{};
    fp.client_version = spec.client_version;
    fp.engine_version = spec.engine_version;
    fp.assembly_sha256 = spec.assembly_sha;
    fp.metadata_sha256 = spec.metadata_sha;
    fp.player_sha256 = spec.player_sha;
    fp.profile_provenance = spec.provenance;
    fp.catalog_revision = spec.revision;
    return fp;
}

DofusLifecycleHooks MakeTestLifecycleHooks() {
    DofusLifecycleHooks hooks{};
    hooks.install_hooks = []() { return true; };
    hooks.uninstall_hooks = []() {};
    return hooks;
}

DofusSessionHooks MakeTestSessionHooks() {
    DofusSessionHooks hooks{};
    hooks.open_session = [](SessionKey, ObligationId, const SessionEndpointOpenRequest& request) {
        return request.handles;
    };
    hooks.confirm_ready = [](SessionKey, const SessionServiceHandles&) { return true; };
    hooks.close_session = [](SessionKey, bool) { return ReleaseOutcome::Completed; };
    hooks.acquire_connection = [](SessionKey, ObligationId, std::uint64_t) { return true; };
    hooks.acquire_options = [](SessionKey, ObligationId, std::uint64_t) { return true; };
    hooks.release_options = [](SessionKey, std::uint64_t, bool) { return ReleaseOutcome::Completed; };
    hooks.release_connection = [](SessionKey, std::uint64_t) { return ReleaseOutcome::Completed; };
    hooks.attach_mutable_registry = [](SessionKey, ObligationId, std::uint64_t) { return true; };
    hooks.detach_mutable_registry = [](SessionKey, std::uint64_t) { return ReleaseOutcome::Completed; };
    hooks.subscribe_event_bus = [](SessionKey, ObligationId, std::uint64_t) { return true; };
    hooks.unsubscribe_event_bus = [](SessionKey, std::uint64_t) { return ReleaseOutcome::Completed; };
    hooks.acquire_immutable_resource = [](SessionKey, ObligationId, std::uint64_t) { return true; };
    hooks.release_immutable_resource = [](SessionKey, std::uint64_t) { return ReleaseOutcome::Completed; };
    return hooks;
}

// Pure C++17 SHA-256 NIST test vectors + file hashing.
void TestSha256Vectors() {
    Expect(
        ComputeSha256Hex("") ==
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
        "SHA-256 empty string vector");
    Expect(
        ComputeSha256Hex("abc") ==
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
        "SHA-256 'abc' vector");
    Expect(
        ComputeSha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
        "SHA-256 multi-block vector");

    TempDirGuard dir("sha_file");
    const auto p = dir.path / "sample.bin";
    WriteTextFile(p, "abc");
    const auto file_sha = ComputeFileSha256Hex(p);
    Expect(
        file_sha.has_value() &&
            *file_sha == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
        "ComputeFileSha256Hex matches expected digest");
}

// Valid profile loads once, wires cleanly through Bootstrap -> HostLifetime without hardcoding.
void TestValidProfileAndBootstrapIntegration() {
    TempDirGuard dir("valid");
    FixtureSpec spec{};
    WriteProfileBundle(dir.path / spec.client_version, spec);

    ProfileLoader loader;
    ProfileLoadRequest req{};
    req.profiles_root = dir.path;
    req.observed = MakeObservedFromSpec(spec);

    const ProfileLoadResult loaded = loader.LoadOnce(req);
    Expect(loaded.Succeeded() && loaded.profile, "Valid profile loads cleanly");
    if (!loaded.profile) return;
    Expect(loaded.profile->Symbols().Get(SemanticSymbolKey::SessionMinimapWorldType).TargetView() ==
               "fixture_SessionMinimapWorldType",
           "Minimap model type resolves from the profile");
    Expect(!loaded.runtime_playability_verified && !loaded.profile->RuntimePlayabilityVerified(),
           "Valid static profile never claims runtime playability");
    Expect(loaded.missing_mandatory_mask == 0u, "Zero missing mandatory capabilities");
    Expect(HasCapability(loaded.available_mask, CapabilityId::ProfilerRecorderCounters),
           "Declared + backed optional ProfilerRecorderCounters admitted");
    Expect(loaded.profile->Symbols().BoundCount() == kSemanticSymbolCount,
           "All semantic keys bound in immutable catalog");
    const auto ui = BuildAccountsUiTargetSymbols(*loaded.profile);
    Expect(ui.elements.party_toggle == "fixture_ui.element.party_toggle" &&
               ui.right_button_field == "fixture_ui.header_widget.right_button_field" &&
               ui.methods.tab_set_text == "fixture_ui.dofus_tab.set_text_method" &&
               ui.methods.btn_set_size == "fixture_ui.dofus_button.set_size_method",
           "Document selectors and owner-qualified setters use the same validated catalog");
    Expect(loaded.profile->Symbols().Get(SemanticSymbolKey::SessionEventBusType).TargetView() ==
               "sym_bus_v1",
           "Semantic key lookup resolves expected external target");

    // Wire into HostBoundary + SessionEndpoint + HostLifetime purely via Bootstrap helper.
    HostBoundary lifecycle(BuildLifecycleConfig(loaded, MakeTestLifecycleHooks()));
    SessionEndpoint sessions(BuildSessionConfig(loaded, MakeTestSessionHooks()));
    Expect(lifecycle.ProviderRevision() == "dofus-lifecycle@fixture-local-alpha:rev-001",
           "Lifecycle provider revision derived from validated profile");
    Expect(sessions.ProviderRevision() == "dofus-sessions@fixture-local-alpha:rev-001",
           "Sessions provider revision derived from validated profile");

    HostIncarnationSequence hosts;
    HostComposition comp(*hosts.Next(), &lifecycle, &sessions, nullptr);
    HostLifetime lifetime(comp);

    const auto start = lifetime.Start();
    Expect(start.precheck_admitted && !start.runtime_playability_verified,
           "HostLifetime::Start succeeds using profile-wired adapters");

    SessionEndpointOpenRequest open_req{};
    open_req.owner = OwnerTag{1};
    open_req.handles.connection_handle = 101;
    open_req.handles.event_bus_handle = 102;
    open_req.handles.mutable_registry_handle = 103;
    open_req.handles.options_store_handle = 104;
    const auto opened = lifetime.OpenSession(open_req, 100);
    Expect(opened.Published(), "Session opens cleanly under profile-wired host");

    const auto closed = lifetime.CloseSession(opened.key, 200);
    Expect(closed == CloseStatus::ClosedPhysically, "Session closes physically");
    lifetime.BeginShutdown(300);
    Expect(lifetime.CanCompleteShutdown(), "Host shuts down cleanly");
}

// Missing directory, empty directory, missing required field, invalid JSON, duplicate keys, playability claim.
void TestMissingMalformedAndDuplicateKeys() {
    FixtureSpec spec{};

    // Missing root directory.
    {
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = std::filesystem::temp_directory_path() / "sw_nonexistent_dir_xyz_999";
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::ProfileDirectoryNotFound,
               "Missing profiles root rejected with ProfileDirectoryNotFound");
    }

    // Empty root directory.
    {
        TempDirGuard dir("empty");
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::ProfileMissing,
               "Empty profiles root rejected with ProfileMissing");
    }

    // Invalid JSON in profile.json.
    {
        TempDirGuard dir("bad_json");
        WriteTextFile(dir.path / "9.1.2.3/profile.json", "{ \"schema_version\": 1, broken }");
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::InvalidJson,
               "Malformed profile.json rejected with InvalidJson");
    }

    // Duplicate key in profile.json.
    {
        TempDirGuard dir("dup_profile_key");
        WriteTextFile(
            dir.path / "9.1.2.3/profile.json",
            "{\"schema_version\":1,\"client_version\":\"9.1.2.3\",\"client_version\":\"9.1.2.4\"}");
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::DuplicateJsonKey,
               "Duplicate key in profile.json rejected with DuplicateJsonKey");
    }

    // Duplicate key in symbols.json (with matching SHA-256 so hash check passes and parser catches dup).
    {
        TempDirGuard dir("dup_sym_key");
        const std::string dup_syms =
            "{\n"
            "  \"schema_version\": 1,\n"
            "  \"client_version\": \"9.1.2.3\",\n"
            "  \"provenance\": \"fixture-local-alpha\",\n"
            "  \"catalog_revision\": \"rev-001\",\n"
            "  \"metadata_sha256\": \"" + kMetadataSha + "\",\n"
            "  \"symbols\": {\n"
            "    \"lifecycle.compositor.type\": {\"target\": \"A\", \"kind\": \"type\"},\n"
            "    \"lifecycle.compositor.type\": {\"target\": \"B\", \"kind\": \"type\"}\n"
            "  }\n"
            "}\n";
        WriteTextFile(dir.path / "9.1.2.3/symbols.json", dup_syms);
        WriteTextFile(dir.path / "9.1.2.3/profile.json", BuildProfileJson(spec, ComputeSha256Hex(dup_syms)));
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::DuplicateJsonKey,
               "Duplicate key in symbols.json rejected with DuplicateJsonKey");
    }

    // Static profile falsely claiming runtime_playability_verified=true.
    {
        TempDirGuard dir("playability_claim");
        FixtureSpec bad = spec;
        bad.claim_runtime_playability = true;
        WriteProfileBundle(dir.path / bad.client_version, bad);
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::RuntimePlayabilityClaimRejected,
               "Profile claiming runtime_playability_verified=true is rejected");
    }

    // Unsafe path traversal in symbols_file.
    {
        TempDirGuard dir("unsafe_symbols_file");
        FixtureSpec bad = spec;
        bad.symbols_file = "../escape.json";
        WriteProfileBundle(dir.path / bad.client_version, bad, /*write_symbols_file=*/false);
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::InvalidProfileField,
               "Path traversal in symbols_file rejected");
    }
}

// Unknown version and incompatible fingerprints (no fallback to nearby versions).
void TestVersionAndFingerprintMismatches() {
    TempDirGuard dir("mismatches");
    FixtureSpec spec{};
    WriteProfileBundle(dir.path / spec.client_version, spec);

    // Unknown version.
    {
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        req.observed.client_version = "9.1.2.4";
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::UnknownClientVersion,
               "Unknown client version rejected without fallback");
    }

    // Assembly hash mismatch.
    {
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        req.observed.assembly_sha256 =
            "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::AssemblyHashMismatch,
               "GameAssembly.dll SHA-256 mismatch rejected");
    }

    // Metadata hash mismatch.
    {
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        req.observed.metadata_sha256 =
            "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::MetadataHashMismatch,
               "global-metadata.dat SHA-256 mismatch rejected");
    }

    // Engine version mismatch.
    {
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        req.observed.engine_version = "6001.2.9f1";
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::EngineVersionMismatch,
               "Unity engine version mismatch rejected");
    }

    // UnityPlayer SHA-256 mismatch.
    {
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        req.observed.player_sha256 =
            "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc";
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::PlayerHashMismatch,
               "UnityPlayer.dll SHA-256 mismatch rejected");
    }
}

// Missing, tampered, metadata-mismatched, and ambiguous catalogs (no merge/fallback).
void TestCatalogIntegrityAndAmbiguity() {
    FixtureSpec spec{};

    for (const auto* invalid : {"fixture_ui.dofus_tab.type", "fixture_ui.element.party_toggle"}) {
        TempDirGuard dir("invalid_ui");
        const auto root = dir.path / spec.client_version;
        auto symbols = BuildSymbolsJson(spec);
        const auto pos = symbols.find(invalid);
        Expect(pos != std::string::npos, "Fixture has the targeted UI binding");
        if (pos == std::string::npos) continue;
        symbols.replace(pos, std::string_view(invalid).size(), "wrong value");
        WriteTextFile(root / spec.symbols_file, symbols);
        WriteTextFile(root / "profile.json", BuildProfileJson(spec, ComputeSha256Hex(symbols)));
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        Expect(loader.LoadOnce(req).status == ProfileLoadStatus::InvalidSymbolCatalog,
               "Wrong declaring type or malformed document selector rejected despite valid digest");
    }

    // Missing symbols.json.
    {
        TempDirGuard dir("missing_catalog");
        WriteProfileBundle(dir.path / spec.client_version, spec, /*write_symbols_file=*/false);
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::CatalogMissing,
               "Missing symbols.json rejected with CatalogMissing");
    }

    // Tampered symbols.json (1 byte altered after profile.json hash was recorded).
    {
        TempDirGuard dir("tampered_catalog");
        WriteProfileBundle(dir.path / spec.client_version, spec);
        const auto sym_path = dir.path / spec.client_version / "symbols.json";
        std::ofstream append(sym_path, std::ios::binary | std::ios::app);
        append << " ";
        append.close();

        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::CatalogHashMismatch,
               "Altered symbols.json rejected with CatalogHashMismatch");
    }

    // symbols.json header revision disagrees with profile.json.
    {
        TempDirGuard dir("meta_mismatch");
        FixtureSpec bad = spec;
        bad.symbols_header_revision_override = "rev-stale-999";
        WriteProfileBundle(dir.path / bad.client_version, bad);
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::CatalogMetadataMismatch,
               "symbols.json header revision mismatch rejected");
    }

    // Ambiguous catalogs (two distinct provenances for same version/hashes, no selector).
    {
        TempDirGuard dir("ambiguous");
        FixtureSpec alpha = spec;
        alpha.provenance = "prov-alpha";
        FixtureSpec beta = spec;
        beta.provenance = "prov-beta";
        beta.bus_type_target = "sym_bus_beta";
        WriteProfileBundle(dir.path / "9.1.2.3-alpha", alpha);
        WriteProfileBundle(dir.path / "9.1.2.3-beta", beta);

        ProfileLoader loader_ambig;
        ProfileLoadRequest req_no_prov{};
        req_no_prov.profiles_root = dir.path;
        req_no_prov.observed = MakeObservedFromSpec(alpha);
        req_no_prov.observed.profile_provenance.clear();
        const auto res_ambig = loader_ambig.LoadOnce(req_no_prov);
        Expect(!res_ambig.Succeeded() && res_ambig.status == ProfileLoadStatus::AmbiguousProfile,
               "Ambiguous dual-provenance profiles rejected without selection");

        // Explicit provenance selection chooses uniquely without merging.
        ProfileLoader loader_beta;
        ProfileLoadRequest req_beta{};
        req_beta.profiles_root = dir.path;
        req_beta.observed = MakeObservedFromSpec(beta);
        const auto res_beta = loader_beta.LoadOnce(req_beta);
        Expect(res_beta.Succeeded() &&
                   res_beta.profile->Symbols().Get(SemanticSymbolKey::SessionEventBusType).TargetView() ==
                       "sym_bus_beta",
               "Explicit provenance uniquely selects matching catalog");
    }
}

// Missing mandatory capability (declared or unbacked by symbols) vs unavailable optional counter.
void TestMandatoryVsOptionalCapabilities() {
    FixtureSpec spec{};

    // Mandatory capability omitted from profile.json.
    {
        TempDirGuard dir("missing_mand_decl");
        FixtureSpec bad = spec;
        bad.include_session_factory_cap = false;
        WriteProfileBundle(dir.path / bad.client_version, bad);
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(bad);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() &&
                   res.status == ProfileLoadStatus::MissingMandatoryCapability &&
                   HasCapability(res.missing_mandatory_mask, CapabilityId::SessionFactory),
               "Missing declared mandatory capability blocks startup");
    }

    // Mandatory capability declared, but its required symbol is missing from symbols.json.
    {
        TempDirGuard dir("missing_mand_sym");
        FixtureSpec bad = spec;
        bad.include_session_connection_symbol = false;
        WriteProfileBundle(dir.path / bad.client_version, bad);
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(bad);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() &&
                   res.status == ProfileLoadStatus::MissingMandatoryCapability &&
                   HasCapability(res.missing_mandatory_mask, CapabilityId::SessionFactory),
               "Mandatory capability missing required symbol in catalog blocks startup");
    }

    // Optional ProfilerRecorderCounters missing symbols -> startup STILL succeeds with Unavailable mask.
    {
        TempDirGuard dir("missing_opt_counter");
        FixtureSpec opt_missing = spec;
        opt_missing.include_optional_profiler = true;
        opt_missing.include_optional_profiler_symbols = false;
        WriteProfileBundle(dir.path / opt_missing.client_version, opt_missing);

        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(opt_missing);
        const auto res = loader.LoadOnce(req);
        Expect(res.Succeeded(), "Missing optional counter symbols must NOT block startup");
        Expect(!HasCapability(res.available_mask, CapabilityId::ProfilerRecorderCounters) &&
                   HasCapability(res.unavailable_optional_mask, CapabilityId::ProfilerRecorderCounters),
               "Missing optional counter explicitly marked unavailable");
    }
}

// Symbol rename handled purely in external JSON without recompilation.
void TestRenameWithoutRecompilation() {
    TempDirGuard dir("rename_no_recompile");
    FixtureSpec spec{};
    spec.bus_type_target = "obf_bus_before";
    spec.revision = "rev-before";
    WriteProfileBundle(dir.path / spec.client_version, spec);

    {
        ProfileLoader loader1;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto r1 = loader1.LoadOnce(req);
        Expect(r1.Succeeded() &&
                   r1.profile->Symbols().Get(SemanticSymbolKey::SessionEventBusType).TargetView() ==
                       "obf_bus_before",
               "Initial symbol target loaded from external JSON");
    }

    // Update ONLY external JSON files on disk (same binary, zero recompilation).
    spec.bus_type_target = "obf_bus_renamed_after";
    spec.revision = "rev-after";
    WriteProfileBundle(dir.path / spec.client_version, spec);

    {
        ProfileLoader loader2;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto r2 = loader2.LoadOnce(req);
        Expect(r2.Succeeded() &&
                   r2.profile->Symbols().Get(SemanticSymbolKey::SessionEventBusType).TargetView() ==
                       "obf_bus_renamed_after" &&
                   r2.profile->CatalogRevision() == "rev-after",
               "Renamed symbol resolved from external JSON without recompilation");
    }
}

// Zero repeated disk reads, zero JSON parses, and zero heap allocations after startup init.
void TestSingleLoadAndZeroAllocHotLookup() {
    TempDirGuard dir("single_load");
    FixtureSpec spec{};
    WriteProfileBundle(dir.path / spec.client_version, spec);

    ProfileLoader loader;
    ProfileLoadRequest req{};
    req.profiles_root = dir.path;
    req.observed = MakeObservedFromSpec(spec);

    const auto first = loader.LoadOnce(req);
    Expect(first.Succeeded(), "First LoadOnce succeeds");
    Expect(loader.FileReadCount() == 2u && loader.JsonParseCount() == 2u,
           "Startup reads and parses profile.json + symbols.json exactly once");

    // Remove the files from disk completely to prove subsequent access never touches disk.
    std::error_code ec;
    std::filesystem::remove_all(dir.path, ec);

    const auto second = loader.LoadOnce(req);
    Expect(second.Succeeded() && second.profile.get() == first.profile.get(),
           "Second LoadOnce returns same immutable cached profile even after disk removal");
    Expect(loader.FileReadCount() == 2u && loader.JsonParseCount() == 2u,
           "Zero additional file reads or JSON parses after startup");

    // Different client fingerprint or profiles_root on already-loaded host loader must be refused.
    ProfileLoadRequest diff_req = req;
    diff_req.observed.client_version = "9.9.9.9";
    const auto diff = loader.LoadOnce(diff_req);
    Expect(!diff.Succeeded() && diff.status == ProfileLoadStatus::AlreadyLoadedDifferentClient,
           "Already-initialized loader refuses a different client fingerprint");
    ProfileLoadRequest diff_root = req;
    diff_root.profiles_root = dir.path / "other";
    const auto diff_root_res = loader.LoadOnce(diff_root);
    Expect(!diff_root_res.Succeeded() &&
               diff_root_res.status == ProfileLoadStatus::AlreadyLoadedDifferentClient,
           "Already-initialized loader refuses a different profiles_root");
    Expect(loader.FileReadCount() == 2u && loader.JsonParseCount() == 2u,
           "Rejected second client/root requests perform zero disk reads");

    // Hot-path O(1) lookup loop: assert ZERO heap allocations across 14,000 lookups.
    const ValidatedSymbolCatalog& catalog = first.profile->Symbols();
    std::size_t total_len = 0u;
    g_allocation_count.store(0u, std::memory_order_relaxed);
    g_count_allocations.store(true, std::memory_order_relaxed);
    for (int iter = 0; iter < 1000; ++iter) {
        for (std::size_t k = 0; k < kSemanticSymbolCount; ++k) {
            const auto& binding = catalog.Get(static_cast<SemanticSymbolKey>(k));
            total_len += binding.TargetView().size();
        }
    }
    g_count_allocations.store(false, std::memory_order_relaxed);
    const std::uint64_t allocs = g_allocation_count.load(std::memory_order_relaxed);
    Expect(total_len > 0u && allocs == 0u,
           "14,000 hot-path semantic symbol lookups perform zero heap allocations");
}

// Regression P1: Host startup must fail closed when external compatibility
//    validation fails (missing catalog, default unvalidated config, mismatched
//    catalog) and only admit when ProfileLoader validates profile + catalog.
void TestRegressionHostRejectsMissingCatalog() {
    TempDirGuard dir("reg_missing_catalog");
    FixtureSpec spec{};
    WriteProfileBundle(dir.path / spec.client_version, spec, /*write_symbols_file=*/false);

    // Missing catalog fails in ProfileLoader and propagates rejection through Bootstrap -> HostLifetime.
    ProfileLoader loader_missing;
    ProfileLoadRequest req{};
    req.profiles_root = dir.path;
    req.observed = MakeObservedFromSpec(spec);
    const auto missing_res = loader_missing.LoadOnce(req);
    Expect(!missing_res.Succeeded() && missing_res.status == ProfileLoadStatus::CatalogMissing,
           "RegP1: ProfileLoader rejects missing catalog");

    HostIncarnationSequence hosts;
    {
        HostBoundary lifecycle(BuildLifecycleConfig(missing_res, MakeTestLifecycleHooks()));
        SessionEndpoint sessions(BuildSessionConfig(missing_res, MakeTestSessionHooks()));
        HostComposition comp(*hosts.Next(), &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);

        const auto start = lifetime.Start();
        Expect(!start.precheck_admitted &&
                   start.reason == ReadinessReason::InvalidConfiguration &&
                   !lifetime.IsStarted() &&
                   !lifecycle.IsRegistered(),
               "RegP1: HostLifetime::Start rejects missing catalog without registering hooks");
    }

    // Default-constructed HostBoundaryConfig (no readiness admitted) must fail closed.
    {
        HostBoundaryConfig unvalidated{};
        unvalidated.available_capabilities_mask =
            static_cast<std::uint32_t>(CapabilityId::MainThreadIdentity) |
            static_cast<std::uint32_t>(CapabilityId::StableFrameBoundary) |
            static_cast<std::uint32_t>(CapabilityId::HostShutdownHook);
        unvalidated.hooks = MakeTestLifecycleHooks();
        HostBoundary lifecycle(unvalidated);
        SessionEndpointConfig sess_cfg{};
        sess_cfg.available_capabilities_mask =
            static_cast<std::uint32_t>(CapabilityId::SessionFactory) |
            static_cast<std::uint32_t>(CapabilityId::SessionTeardown) |
            static_cast<std::uint32_t>(CapabilityId::ExclusiveOwnerBinding);
        sess_cfg.hooks = MakeTestSessionHooks();
        SessionEndpoint sessions(sess_cfg);
        HostComposition comp(*hosts.Next(), &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);

        const auto start = lifetime.Start();
        Expect(!start.precheck_admitted && !lifetime.IsStarted() && !lifecycle.IsRegistered(),
               "RegP1: unvalidated default HostBoundaryConfig fails closed");
    }

    // Valid matching profile + catalog succeeds cleanly through the same single path.
    TempDirGuard dir_ok("reg_valid_catalog");
    WriteProfileBundle(dir_ok.path / spec.client_version, spec);
    ProfileLoader loader_ok;
    req.profiles_root = dir_ok.path;
    const auto loaded_ok = loader_ok.LoadOnce(req);
    Expect(loaded_ok.Succeeded(), "RegP1: valid profile + catalog loaded");

    HostBoundary lifecycle_ok(BuildLifecycleConfig(loaded_ok, MakeTestLifecycleHooks()));
    SessionEndpoint sessions_ok(BuildSessionConfig(loaded_ok, MakeTestSessionHooks()));
    HostComposition comp_ok(*hosts.Next(), &lifecycle_ok, &sessions_ok, nullptr);
    HostLifetime lifetime_ok(comp_ok);

    const auto ok_res = lifetime_ok.Start();
    Expect(ok_res.precheck_admitted && lifetime_ok.IsStarted(),
           "RegP1: HostLifetime::Start admits when validated profile + catalog are present");
    lifetime_ok.BeginShutdown(100);
}

class FakeProfilerCounterProvider final : public ICounterProvider {
public:
    explicit FakeProfilerCounterProvider(std::uint32_t caps) : caps_(caps) {}

    std::uint32_t SupportedCounterCapabilitiesMask() const noexcept override { return caps_; }
    std::vector<CounterSample> Sample(
        std::uint64_t timestamp_ns,
        std::uint32_t enabled_counter_mask) override {
        ++sample_calls;
        last_enabled_mask = enabled_counter_mask;
        std::vector<CounterSample> out;
        if (HasCapability(enabled_counter_mask, CapabilityId::ProfilerRecorderCounters)) {
            ++profiler_samples;
            CounterSample s{};
            s.name = "profiler.frame_cpu";
            s.timestamp_ns = timestamp_ns;
            s.availability = CounterAvailability::Available;
            s.unit = CounterUnit::Nanoseconds;
            s.value = 500000.0;
            out.push_back(std::move(s));
        }
        if (HasCapability(enabled_counter_mask, CapabilityId::ProcessMemoryCounters)) {
            ++process_samples;
            CounterSample s{};
            s.name = "process.private_bytes";
            s.timestamp_ns = timestamp_ns;
            s.availability = CounterAvailability::Available;
            s.unit = CounterUnit::Bytes;
            s.value = 1048576.0;
            out.push_back(std::move(s));
        }
        return out;
    }
    void Release() override { released_ = true; }
    bool IsReleased() const noexcept override { return released_; }

    int sample_calls = 0;
    int profiler_samples = 0;
    int process_samples = 0;
    std::uint32_t last_enabled_mask = 0u;

private:
    std::uint32_t caps_ = 0;
    bool released_ = false;
};

// Regression P2: Distinguish declared, static-compatible, and runtime-operational
//     capabilities; optional counters must NEVER be operational without a live ICounterProvider.
void TestRegressionOptionalCountersRequireLiveProvider() {
    TempDirGuard dir("reg_counter_provider");
    FixtureSpec spec{};
    spec.include_optional_profiler = true;
    spec.include_optional_profiler_symbols = true;
    WriteProfileBundle(dir.path / spec.client_version, spec);

    ProfileLoader loader;
    ProfileLoadRequest req{};
    req.profiles_root = dir.path;
    req.observed = MakeObservedFromSpec(spec);
    const auto loaded = loader.LoadOnce(req);
    Expect(loaded.Succeeded(), "RegP2: valid profile with ProfilerRecorder symbols loaded");
    Expect(HasCapability(loaded.profile->EffectiveCapabilitiesMask(), CapabilityId::ProfilerRecorderCounters),
           "RegP2: static profile confirms ProfilerRecorder symbols exist");

    // Case A: Profile declares + symbols exist, NO ICounterProvider -> declared=1, static=1, available=0.
    {
        HostBoundary lifecycle(BuildLifecycleConfig(loaded, MakeTestLifecycleHooks()));
        SessionEndpoint sessions(BuildSessionConfig(loaded, MakeTestSessionHooks()));
        HostIncarnationSequence hosts;
        HostComposition comp(*hosts.Next(), &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);

        const auto start = lifetime.Start();
        Expect(start.precheck_admitted, "RegP2-A: host starts without optional counter provider");
        Expect(HasCapability(start.declared_mask, CapabilityId::ProfilerRecorderCounters),
               "RegP2-A: declared_mask reflects profile declaration");
        Expect(HasCapability(start.static_compatible_mask, CapabilityId::ProfilerRecorderCounters),
               "RegP2-A: static_compatible_mask reflects verified static symbols");
        Expect(!HasCapability(start.available_mask, CapabilityId::ProfilerRecorderCounters),
               "RegP2-A: ProfilerRecorderCounters must NOT be available without ICounterProvider");
        Expect(start.unavailable_optional_mask == kOptionalCountersMask,
               "RegP2-A: all optional counters reported unavailable when no counter provider is attached");
        lifetime.BeginShutdown(100);
    }

    // Case B: Profile declares + symbols exist + live ICounterProvider -> declared=1, static=1, available=1.
    {
        FakeProfilerCounterProvider live_counters(
            static_cast<std::uint32_t>(CapabilityId::ProfilerRecorderCounters));
        HostBoundary lifecycle(BuildLifecycleConfig(loaded, MakeTestLifecycleHooks()));
        SessionEndpoint sessions(BuildSessionConfig(loaded, MakeTestSessionHooks()));
        HostIncarnationSequence hosts;
        HostComposition comp(*hosts.Next(), &lifecycle, &sessions, &live_counters);
        HostLifetime lifetime(comp);

        const auto start = lifetime.Start();
        Expect(start.precheck_admitted, "RegP2-B: host starts with live counter provider");
        Expect(HasCapability(start.available_mask, CapabilityId::ProfilerRecorderCounters),
               "RegP2-B: ProfilerRecorderCounters operationally available when both static symbols and live provider exist");
        Expect(!HasCapability(start.unavailable_optional_mask, CapabilityId::ProfilerRecorderCounters),
               "RegP2-B: ProfilerRecorderCounters removed from unavailable_optional_mask");
        lifetime.BeginShutdown(100);
    }

    // Case C: Profile declares ProfilerRecorder, symbols MISSING, live ICounterProvider present
    //         -> declared=1, static=0, available=0 (live provider cannot bypass missing static symbols).
    {
        TempDirGuard dir_no_sym("reg_counter_nosym");
        FixtureSpec no_sym = spec;
        no_sym.include_optional_profiler = true;
        no_sym.include_optional_profiler_symbols = false;
        WriteProfileBundle(dir_no_sym.path / no_sym.client_version, no_sym);

        ProfileLoader loader_ns;
        ProfileLoadRequest req_ns{};
        req_ns.profiles_root = dir_no_sym.path;
        req_ns.observed = MakeObservedFromSpec(no_sym);
        const auto loaded_ns = loader_ns.LoadOnce(req_ns);
        Expect(loaded_ns.Succeeded(), "RegP2-C: profile without optional symbols still loads");

        FakeProfilerCounterProvider live_counters(
            static_cast<std::uint32_t>(CapabilityId::ProfilerRecorderCounters));
        HostBoundary lifecycle(BuildLifecycleConfig(loaded_ns, MakeTestLifecycleHooks()));
        SessionEndpoint sessions(BuildSessionConfig(loaded_ns, MakeTestSessionHooks()));
        HostIncarnationSequence hosts;
        HostComposition comp(*hosts.Next(), &lifecycle, &sessions, &live_counters);
        HostLifetime lifetime(comp);

        const auto start = lifetime.Start();
        Expect(start.precheck_admitted, "RegP2-C: host starts cleanly");
        Expect(HasCapability(start.declared_mask, CapabilityId::ProfilerRecorderCounters),
               "RegP2-C: declared_mask shows ProfilerRecorder declared in profile");
        Expect(!HasCapability(start.static_compatible_mask, CapabilityId::ProfilerRecorderCounters),
               "RegP2-C: static_compatible_mask strips ProfilerRecorder when symbols are absent");
        Expect(!HasCapability(start.available_mask, CapabilityId::ProfilerRecorderCounters),
               "RegP2-C: available_mask does NOT admit ProfilerRecorder without static symbol compatibility");
        Expect(HasCapability(start.unavailable_optional_mask, CapabilityId::ProfilerRecorderCounters),
               "RegP2-C: ProfilerRecorder remains unavailable");

        // Regression: FrameCoordinator must NEVER invoke a counter provider whose
        // only supported capability was marked operationally unavailable.
        FrameObservationInput frame{};
        frame.engine_frame_token = 1;
        frame.timestamp_ns = 1000;
        frame.visible_view_count = 1;
        frame.scheduled_render_count = 1;
        const auto tick = comp.FrameCoordinator().OnCompositorPass(frame);
        Expect(live_counters.sample_calls == 0 && tick.counters_sampled == 0,
               "RegP2-C: unavailable counter provider must not be sampled on compositor pass");
        const auto& last_samples = comp.FrameCoordinator().LastCounterSamples();
        Expect(!last_samples.empty() &&
                   last_samples[0].availability == CounterAvailability::Unavailable &&
                   !last_samples[0].value.has_value(),
               "RegP2-C: FrameCoordinator records Unavailable instead of sampling blocked counter");
        lifetime.BeginShutdown(100);
    }

    // Case D: Multi-counter provider supports BOTH ProfilerRecorderCounters (statically blocked)
    //         and ProcessMemoryCounters (operational) -> FrameCoordinator passes ONLY
    //         ProcessMemoryCounters to Sample(), never invoking ProfilerRecorder collection.
    {
        TempDirGuard dir_multi("reg_counter_multi");
        FixtureSpec multi = spec;
        multi.include_optional_profiler = true;
        multi.include_optional_profiler_symbols = false;
        WriteProfileBundle(dir_multi.path / multi.client_version, multi);

        ProfileLoader loader_m;
        ProfileLoadRequest req_m{};
        req_m.profiles_root = dir_multi.path;
        req_m.observed = MakeObservedFromSpec(multi);
        const auto loaded_m = loader_m.LoadOnce(req_m);
        Expect(loaded_m.Succeeded(), "RegP2-D: profile loaded for multi-counter test");

        const std::uint32_t both_caps =
            static_cast<std::uint32_t>(CapabilityId::ProfilerRecorderCounters) |
            static_cast<std::uint32_t>(CapabilityId::ProcessMemoryCounters);
        FakeProfilerCounterProvider multi_counters(both_caps);

        HostBoundary lifecycle(BuildLifecycleConfig(loaded_m, MakeTestLifecycleHooks()));
        SessionEndpoint sessions(BuildSessionConfig(loaded_m, MakeTestSessionHooks()));
        HostIncarnationSequence hosts;
        HostComposition comp(*hosts.Next(), &lifecycle, &sessions, &multi_counters);
        HostLifetime lifetime(comp);

        const auto start = lifetime.Start();
        Expect(start.precheck_admitted, "RegP2-D: host started");
        Expect(!HasCapability(start.available_mask, CapabilityId::ProfilerRecorderCounters) &&
                   HasCapability(start.available_mask, CapabilityId::ProcessMemoryCounters),
               "RegP2-D: only ProcessMemoryCounters is operationally available");
        Expect(comp.FrameCoordinator().EnabledCounterCapabilitiesMask() ==
                   static_cast<std::uint32_t>(CapabilityId::ProcessMemoryCounters),
               "RegP2-D: FrameCoordinator receives exact validated operational counter subset");

        FrameObservationInput frame{};
        frame.engine_frame_token = 1;
        frame.timestamp_ns = 2000;
        frame.visible_view_count = 1;
        frame.scheduled_render_count = 1;
        const auto tick = comp.FrameCoordinator().OnCompositorPass(frame);
        Expect(multi_counters.sample_calls == 1 &&
                   multi_counters.last_enabled_mask ==
                       static_cast<std::uint32_t>(CapabilityId::ProcessMemoryCounters) &&
                   multi_counters.profiler_samples == 0 &&
                   multi_counters.process_samples == 1 &&
                   tick.counters_sampled == 1,
               "RegP2-D: multi-counter provider samples ONLY the operational subset");

        lifetime.BeginShutdown(200);
        Expect(comp.FrameCoordinator().EnabledCounterCapabilitiesMask() == 0u,
               "RegP2-D: shutdown clears enabled counter mask");
    }
}

void TestStaticIsolationCatalogParsingAndRejection() {
    {
        TempDirGuard dir("static_iso_missing");
        FixtureSpec spec{};
        spec.require_isolation = true;
        WriteProfileBundle(dir.path / spec.client_version, spec);
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(res.status == ProfileLoadStatus::InvalidSymbolCatalog,
               "Secondary isolation cannot be declared without an isolation table");
    }
    {
        TempDirGuard dir("static_iso_valid");
        FixtureSpec spec{};
        spec.static_isolation_json =
            "[{\"namespace\":\"\",\"name\":\"Foo\",\"mode\":\"mutable\",\"exclude_fields\":[\"s_cache\"]},"
            "{\"namespace\":\"Core.UI\",\"name\":\"Bar\",\"mode\":\"mutable_and_readonly_collections\"}]";
        WriteProfileBundle(dir.path / spec.client_version, spec);

        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(res.Succeeded() && res.profile != nullptr, "Valid static_isolation array accepted");
        if (res.profile != nullptr) {
            const auto& iso = res.profile->StaticIsolationClasses();
            Expect(iso.size() == 2u &&
                       iso[0].symbol_namespace.empty() && iso[0].name == "Foo" && !iso[0].include_readonly_collections &&
                       iso[0].exclude_fields.size() == 1u && iso[0].exclude_fields[0] == "s_cache" &&
                       iso[1].symbol_namespace == "Core.UI" && iso[1].name == "Bar" && iso[1].include_readonly_collections &&
                       iso[1].exclude_fields.empty(),
                   "Parsed static_isolation specs preserve namespace, name, mode, and exclude_fields");
        }
    }
    {
        TempDirGuard dir("static_iso_dup_excl");
        FixtureSpec spec{};
        spec.static_isolation_json =
            "[{\"namespace\":\"\",\"name\":\"Foo\",\"mode\":\"mutable\",\"exclude_fields\":[\"s_cache\",\"s_cache\"]}]";
        WriteProfileBundle(dir.path / spec.client_version, spec);
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::InvalidSymbolCatalog,
               "Duplicate exclude_fields entry rejected");
    }
    {
        TempDirGuard dir("static_iso_bad_mode");
        FixtureSpec spec{};
        spec.static_isolation_json = "[{\"namespace\":\"\",\"name\":\"Foo\",\"mode\":\"invalid_mode\"}]";
        WriteProfileBundle(dir.path / spec.client_version, spec);

        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::InvalidSymbolCatalog,
               "Invalid static_isolation mode rejected");
    }
    {
        TempDirGuard dir("static_iso_dup");
        FixtureSpec spec{};
        spec.static_isolation_json =
            "[{\"namespace\":\"Core\",\"name\":\"Dup\",\"mode\":\"mutable\"},"
            "{\"namespace\":\"Core\",\"name\":\"Dup\",\"mode\":\"mutable_and_readonly_collections\"}]";
        WriteProfileBundle(dir.path / spec.client_version, spec);

        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::InvalidSymbolCatalog,
               "Duplicate static_isolation class entry rejected");
    }
}

void TestInstalledClientSingleLoadAndCache() {
    TempDirGuard root("installed_client_single_load");
    const auto client_dir = root.path / "client";
    const auto profiles_dir = root.path / "profiles";
    const std::string asm_bytes = "fake-game-assembly-binary-payload";
    const std::string meta_bytes = "fake-il2cpp-global-metadata-payload";
    const std::string player_bytes = "fake-unity-player-binary-payload";

    WriteTextFile(client_dir / "GameAssembly.dll", asm_bytes);
    WriteTextFile(client_dir / "UnityPlayer.dll", player_bytes);
    WriteTextFile(client_dir / "Fixture_Data" / "il2cpp_data" / "Metadata" / "global-metadata.dat",
                  meta_bytes);

    FixtureSpec spec{};
    spec.assembly_sha = ComputeSha256Hex(asm_bytes);
    spec.metadata_sha = ComputeSha256Hex(meta_bytes);
    spec.player_sha = ComputeSha256Hex(player_bytes);
    WriteProfileBundle(profiles_dir / spec.client_version, spec);

    // Without observable release.json / globalgamemanagers, LoadInstalledClientOnce MUST fail
    // closed instead of copying client_version/engine_version from the candidate profile.
    {
        ProfileLoader missing_obs_loader;
        InstalledClientLoadRequest missing_req{};
        missing_req.client_root = client_dir;
        missing_req.profiles_root = profiles_dir;
        const auto missing_res = missing_obs_loader.LoadInstalledClientOnce(missing_req);
        Expect(!missing_res.Succeeded() &&
                   missing_res.status == ProfileLoadStatus::MissingRequiredObservation,
               "LoadInstalledClientOnce refuses fallback to candidate profile versions when client metadata is absent");
    }

    // Provide observable installed client_version and engine_version matching the profile.
    WriteTextFile(client_dir / "release.json", "{\"version\":\"" + spec.client_version + "\"}");
    {
        std::string ggm(48u, '\0');
        ggm[11] = static_cast<char>(22);
        ggm.append(spec.engine_version);
        ggm.push_back('\0');
        ggm.resize(128u, '\0');
        WriteTextFile(client_dir / "Fixture_Data" / "globalgamemanagers", ggm);
    }

    ProfileLoader loader;
    InstalledClientLoadRequest req{};
    req.client_root = client_dir;
    req.profiles_root = profiles_dir;
    const auto first = loader.LoadInstalledClientOnce(req);
    Expect(first.Succeeded(), "LoadInstalledClientOnce validates matching installed client");
    const auto reads_after_first = loader.FileReadCount();
    const auto parses_after_first = loader.JsonParseCount();
    const auto fps_after_first = loader.ClientFingerprintCount();
    Expect(reads_after_first == 2u && parses_after_first == 2u,
           "Installed client selection and validation share a single read of each JSON");
    Expect(fps_after_first == 1u, "Client binaries hashed exactly once");

    const auto second = loader.LoadInstalledClientOnce(req);
    Expect(second.Succeeded() && second.profile.get() == first.profile.get(),
           "Second LoadInstalledClientOnce reuses identical cached immutable profile");
    Expect(loader.FileReadCount() == reads_after_first &&
               loader.JsonParseCount() == parses_after_first &&
               loader.ClientFingerprintCount() == fps_after_first,
           "Second LoadInstalledClientOnce performs zero extra disk reads, parses, or hashing");

    InstalledClientLoadRequest other_req = req;
    other_req.client_root = root.path / "other_client";
    const auto mismatch = loader.LoadInstalledClientOnce(other_req);
    Expect(!mismatch.Succeeded() &&
               mismatch.status == ProfileLoadStatus::AlreadyLoadedDifferentClient,
           "Different client_root after initial load is rejected fail-closed");

    FixtureSpec other = spec;
    other.provenance = "fixture-other";
    other.assembly_sha = kAssemblySha;
    WriteProfileBundle(profiles_dir / "other", other);
    Expect(ProfileLoader{}.LoadInstalledClientOnce(req).status == ProfileLoadStatus::AmbiguousProfile,
           "A profile cannot select its own provenance when the observed version is ambiguous");
    other.assembly_sha = spec.assembly_sha;
    other.client_version = "9.1.2.4";
    WriteProfileBundle(profiles_dir / "other", other);
    Expect(ProfileLoader{}.LoadInstalledClientOnce(req).status == ProfileLoadStatus::AmbiguousProfile,
           "Conflicting versions cannot claim the same installed binaries");
}

void TestInstalledClientRejectsConflictingObservedVersions() {
    auto write_globalgamemanagers = [](const std::filesystem::path& path, const std::string& engine_ver) {
        std::string blob(48u, '\0');
        // Big-endian format version 22 at offset 8 -> Unity version string starts at offset 48.
        blob[11] = static_cast<char>(22);
        blob.append(engine_ver);
        blob.push_back('\0');
        blob.resize(128u, '\0');
        WriteTextFile(path, blob);
    };

    const std::string asm_bytes = "fake-game-assembly-version-check";
    const std::string meta_bytes = "fake-il2cpp-metadata-version-check";
    const std::string player_bytes = "fake-unity-player-version-check";

    // release.json reports 9.1.2.4 while matching-hash profile declares 9.1.2.3.
    {
        TempDirGuard root("installed_client_ver_conflict");
        const auto client_dir = root.path / "client";
        const auto profiles_dir = root.path / "profiles";
        WriteTextFile(client_dir / "GameAssembly.dll", asm_bytes);
        WriteTextFile(client_dir / "UnityPlayer.dll", player_bytes);
        WriteTextFile(client_dir / "Fixture_Data" / "il2cpp_data" / "Metadata" / "global-metadata.dat",
                      meta_bytes);
        write_globalgamemanagers(client_dir / "Fixture_Data" / "globalgamemanagers", "6001.2.3f1");
        WriteTextFile(client_dir / "release.json", "{\"version\":\"9.1.2.4\"}");

        FixtureSpec spec{};
        spec.client_version = "9.1.2.3";
        spec.engine_version = "6001.2.3f1";
        spec.assembly_sha = ComputeSha256Hex(asm_bytes);
        spec.metadata_sha = ComputeSha256Hex(meta_bytes);
        spec.player_sha = ComputeSha256Hex(player_bytes);
        WriteProfileBundle(profiles_dir / spec.client_version, spec);

        ProfileLoader loader;
        InstalledClientLoadRequest req{};
        req.client_root = client_dir;
        req.profiles_root = profiles_dir;
        const auto res = loader.LoadInstalledClientOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::UnknownClientVersion,
               "LoadInstalledClientOnce rejects profile when observed release.json version conflicts");
    }

    // globalgamemanagers reports 6001.2.3f1 while matching-hash profile declares 6001.2.4f1.
    {
        TempDirGuard root("installed_engine_ver_conflict");
        const auto client_dir = root.path / "client";
        const auto profiles_dir = root.path / "profiles";
        WriteTextFile(client_dir / "GameAssembly.dll", asm_bytes);
        WriteTextFile(client_dir / "UnityPlayer.dll", player_bytes);
        WriteTextFile(client_dir / "Fixture_Data" / "il2cpp_data" / "Metadata" / "global-metadata.dat",
                      meta_bytes);
        write_globalgamemanagers(client_dir / "Fixture_Data" / "globalgamemanagers", "6001.2.3f1");
        WriteTextFile(client_dir / "release.json", "{\"version\":\"9.1.2.3\"}");

        FixtureSpec spec{};
        spec.client_version = "9.1.2.3";
        spec.engine_version = "6001.2.4f1";
        spec.assembly_sha = ComputeSha256Hex(asm_bytes);
        spec.metadata_sha = ComputeSha256Hex(meta_bytes);
        spec.player_sha = ComputeSha256Hex(player_bytes);
        WriteProfileBundle(profiles_dir / spec.client_version, spec);

        ProfileLoader loader;
        InstalledClientLoadRequest req{};
        req.client_root = client_dir;
        req.profiles_root = profiles_dir;
        const auto res = loader.LoadInstalledClientOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::EngineVersionMismatch,
               "LoadInstalledClientOnce rejects profile when observed globalgamemanagers engine version conflicts");
    }
}

void TestSharedOptionsCatalogParsingAndRejection() {
    const std::string valid_so_prefix =
        "{\"container_namespace\":\"Ns.Opt\",\"container_type\":\"GameOpts\","
        "\"container_base_namespace\":\"Ns.Base\",\"container_base_type\":\"OptsCont`1\","
        "\"slider_value_namespace\":\"Ns.Ui\",\"slider_value_type\":\"SliderVal\","
        "\"slider_mute_field\":\"isMute\",\"slider_value_field\":\"value\","
        "\"option_base_namespace\":\"Ns.Base\",\"option_base_type\":\"Opt`1\","
        "\"option_value_field\":\"m_value\",\"option_scope_field\":\"m_scope\","
        "\"option_is_loaded_method\":\"IsLoaded\",\"option_set_method\":\"set_val\","
        "\"service_load_all_method\":\"LoadAll\",\"service_account_loaded_method\":\"OnAcc\","
        "\"service_character_entry_method\":\"OnChar\",\"service_game_stopped_method\":\"OnStop\","
        "\"service_subscribe_after_load_method\":\"SubAfter\",";
    {
        TempDirGuard dir("shared_opts_ok");
        FixtureSpec spec{};
        spec.require_isolation = true;
        spec.static_isolation_json = "[{\"namespace\":\"\",\"name\":\"Foo\",\"mode\":\"mutable\"}]";
        spec.shared_options_json = valid_so_prefix +
            "\"entries\":[{\"field\":\"fps\",\"kind\":\"integer\"},"
            "{\"field\":\"vsync\",\"kind\":\"boolean\"},"
            "{\"field\":\"volumeGlobal\",\"kind\":\"slider\"}]}";
        WriteProfileBundle(dir.path / spec.client_version, spec);
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(res.Succeeded() && res.profile != nullptr, "Valid shared_options section accepted");
        const auto& so = res.profile->SharedOptions();
        Expect(so.Present() && so.entries.size() == 3u &&
                   so.entries[0].field == "fps" &&
                   so.entries[0].kind == single_window::core::sessions::SharedOptionKind::Integer &&
                   so.entries[2].kind == single_window::core::sessions::SharedOptionKind::Slider,
               "Parsed shared_options preserve types, fields, and kinds");
    }
    {
        TempDirGuard dir("shared_opts_missing_for_iso");
        FixtureSpec spec{};
        spec.require_isolation = true;
        spec.static_isolation_json = "[{\"namespace\":\"\",\"name\":\"Foo\",\"mode\":\"mutable\"}]";
        WriteProfileBundle(dir.path / spec.client_version, spec);
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::InvalidSymbolCatalog,
               "Missing shared_options rejected when SecondaryCompositorIsolation is mandatory");
    }
    {
        TempDirGuard dir("shared_opts_empty_entries");
        FixtureSpec spec{};
        spec.shared_options_json = valid_so_prefix + "\"entries\":[]}";
        WriteProfileBundle(dir.path / spec.client_version, spec);
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::InvalidSymbolCatalog,
               "Empty shared_options.entries rejected");
    }
    {
        TempDirGuard dir("shared_opts_bad_kind");
        FixtureSpec spec{};
        spec.shared_options_json = valid_so_prefix +
            "\"entries\":[{\"field\":\"fps\",\"kind\":\"string\"}]}";
        WriteProfileBundle(dir.path / spec.client_version, spec);
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::InvalidSymbolCatalog,
               "Invalid shared_options kind rejected");
    }
    {
        TempDirGuard dir("shared_opts_dup");
        FixtureSpec spec{};
        spec.shared_options_json = valid_so_prefix +
            "\"entries\":[{\"field\":\"fps\",\"kind\":\"integer\"},"
            "{\"field\":\"fps\",\"kind\":\"integer\"}]}";
        WriteProfileBundle(dir.path / spec.client_version, spec);
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeObservedFromSpec(spec);
        const auto res = loader.LoadOnce(req);
        Expect(!res.Succeeded() && res.status == ProfileLoadStatus::InvalidSymbolCatalog,
               "Duplicate shared_options field rejected");
    }
}

void TestRejectsOversizedProfileFile() {
    TempDirGuard dir("oversized_profile");
    const std::string huge_payload(4u * 1024u * 1024u + 1024u, ' ');
    WriteTextFile(dir.path / "9.1.2.3" / "profile.json", huge_payload);
    ProfileLoader loader;
    ProfileLoadRequest req{};
    req.profiles_root = dir.path;
    FixtureSpec spec{};
    req.observed = MakeObservedFromSpec(spec);
    const auto res = loader.LoadOnce(req);
    Expect(!res.Succeeded() && res.status == ProfileLoadStatus::ProfileMissing,
           "Oversized profile.json (>4 MiB) is rejected without unbounded memory allocation");
}

void TestPrivateProfileDiagnostics() {
    TempDirGuard root("private_profile");
    const FixtureSpec spec{};
    ProfileLoadRequest req{};
    req.profiles_root = root.path;
    req.observed = MakeObservedFromSpec(spec);
    WriteTextFile(root.path / "profile.json", R"({"private-label":1,"private-label":2})");
    const auto duplicate = ProfileLoader{}.LoadOnce(req);
    Expect(duplicate.status == ProfileLoadStatus::DuplicateJsonKey &&
               duplicate.ToReadinessResult().detail.find("private-label") == std::string::npos,
           "A rejected JSON key must stay out of readiness diagnostics");
    for (const char* invalid : {"rev\\nmore", "rev\\u001bmore", "rev\xFF", "\xC0\x80",
                                "\xED\xA0\x80", "\xE0\x80\x80", "\xF4\x90\x80\x80", "\xE2\x82"}) {
        FixtureSpec changed = spec;
        changed.revision = invalid;
        WriteProfileBundle(root.path, changed);
        req.observed.catalog_revision.clear();
        const auto result = ProfileLoader{}.LoadOnce(req);
        Expect(result.status == ProfileLoadStatus::InvalidJson ||
                   result.status == ProfileLoadStatus::InvalidProfileField,
               "Profile labels must be valid single-line UTF-8");
    }
    FixtureSpec valid = spec;
    valid.revision = "rev-\xC3\xA9-\xE2\x82\xAC-\xF0\x9F\x94\x92";
    WriteProfileBundle(root.path, valid);
    Expect(ProfileLoader{}.LoadOnce(req).Succeeded(), "Valid multibyte labels remain supported");

    for (const auto* name : {"profile.json", "symbols.json"}) {
        TempDirGuard linked("linked_input");
        req.profiles_root = linked.path;
        WriteProfileBundle(linked.path, spec);
        std::filesystem::create_hard_link(linked.path / name, linked.path / "alias");
        Expect(!ProfileLoader{}.LoadOnce(req).Succeeded(),
               "A profile and its catalog must each have an independent file");
    }
    WriteTextFile(root.path / "other" / "profile.json" / "unexpected", "fixture");
    req.profiles_root = root.path;
    Expect(!ProfileLoader{}.LoadOnce(req).Succeeded(), "An invalid candidate cannot be silently skipped");
}

void TestEmbeddedProfileValidationAndDiskPrecedence() {
    TempDirGuard root("embedded_profile");
    const FixtureSpec spec{};
    // Build a valid pair in a scratch directory, read its raw JSON bytes, then test loading
    // against a non-existent profiles_root so only the embedded payload is available.
    const auto scratch = root.path / "source";
    WriteProfileBundle(scratch, spec);
    auto read_all = [](const std::filesystem::path& p) {
        std::ifstream f(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    const std::string profile_json = read_all(scratch / "profile.json");
    const std::string symbols_json = read_all(scratch / "symbols.json");

    ProfileLoader loader{};
    ProfileLoadRequest req{};
    req.profiles_root = root.path / "missing_on_disk_profiles";
    req.observed = MakeObservedFromSpec(spec);
    req.embedded_profile = EmbeddedProfilePayload{profile_json, symbols_json};

    const auto loaded = loader.LoadOnce(req);
    Expect(loaded.Succeeded() && loaded.loaded_from_embedded && loaded.profile != nullptr,
           "Valid embedded profile loads when profiles_root does not exist on disk");
    Expect(loader.FileReadCount() == 0u && loader.JsonParseCount() == 2u,
           "Embedded profile load performs zero disk reads and parses both JSONs once");
    const auto cached = loader.LoadOnce(req);
    Expect(cached.Succeeded() && cached.loaded_from_embedded && loader.JsonParseCount() == 2u,
           "Repeated LoadOnce returns cached embedded profile without re-parsing");

    // Hash mismatch on embedded profile must still be strictly rejected.
    ProfileLoadRequest bad_asm = req;
    bad_asm.observed.assembly_sha256 =
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    const auto bad_asm_res = ProfileLoader{}.LoadOnce(bad_asm);
    Expect(bad_asm_res.status == ProfileLoadStatus::AssemblyHashMismatch,
           "Embedded profile rejects mismatched GameAssembly.dll SHA-256");

    // Tampered embedded symbols payload must fail symbols_sha256 integrity check.
    const std::string tampered_symbols = symbols_json + " ";
    ProfileLoadRequest bad_sym = req;
    bad_sym.embedded_profile = EmbeddedProfilePayload{profile_json, tampered_symbols};
    const auto bad_sym_res = ProfileLoader{}.LoadOnce(bad_sym);
    Expect(bad_sym_res.status == ProfileLoadStatus::CatalogHashMismatch,
           "Embedded profile rejects altered symbols.json digest");

    // On-disk profiles directory takes strict precedence and NEVER silently falls back to embedded
    // when the on-disk directory is corrupt or incompatible.
    const auto corrupt_disk = root.path / "corrupt_disk";
    WriteTextFile(corrupt_disk / "profile.json", "{ invalid json");
    ProfileLoadRequest disk_req = req;
    disk_req.profiles_root = corrupt_disk;
    const auto disk_fail = ProfileLoader{}.LoadOnce(disk_req);
    Expect(!disk_fail.Succeeded() && disk_fail.status == ProfileLoadStatus::InvalidJson,
           "Corrupt on-disk profiles directory fails strictly without falling back to embedded");

    // Valid on-disk profiles directory wins over embedded (loaded_from_embedded == false).
    ProfileLoadRequest valid_disk_req = req;
    valid_disk_req.profiles_root = scratch;
    const auto disk_ok = ProfileLoader{}.LoadOnce(valid_disk_req);
    Expect(disk_ok.Succeeded() && !disk_ok.loaded_from_embedded,
           "Valid on-disk profile takes precedence over embedded profile");
}

}  // namespace

int main() {
    TestSha256Vectors();
    TestValidProfileAndBootstrapIntegration();
    TestMissingMalformedAndDuplicateKeys();
    TestVersionAndFingerprintMismatches();
    TestCatalogIntegrityAndAmbiguity();
    TestMandatoryVsOptionalCapabilities();
    TestRenameWithoutRecompilation();
    TestSingleLoadAndZeroAllocHotLookup();
    TestRegressionHostRejectsMissingCatalog();
    TestRegressionOptionalCountersRequireLiveProvider();
    TestStaticIsolationCatalogParsingAndRejection();
    TestInstalledClientSingleLoadAndCache();
    TestInstalledClientRejectsConflictingObservedVersions();
    TestSharedOptionsCatalogParsingAndRejection();
    TestRejectsOversizedProfileFile();
    TestPrivateProfileDiagnostics();
    TestEmbeddedProfileValidationAndDiskPrecedence();

    if (g_failures > 0) {
        std::cerr << "Compatibility profile tests FAILED with " << g_failures << " failure(s).\n";
        return 1;
    }
    std::cout << "PASS: Versioned compatibility profile tests passed (17 suites).\n";
    return 0;
}
