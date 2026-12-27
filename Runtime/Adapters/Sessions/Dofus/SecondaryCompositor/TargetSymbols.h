#pragma once

#include <array>
#include <string>
#include <vector>

#include "Runtime/Core/Sessions/OptionsSyncPolicy.h"

namespace single_window::adapters::sessions::dofus {

struct StaticIsolationTargetClass {
    std::string symbol_namespace{};
    std::string name{};
    bool include_readonly_collections = false;
    std::vector<std::string> exclude_fields{};
};

// Concrete obfuscated symbol names projected from the startup-validated profile.
// Zero client version literals, RVAs, or obfuscated names live in runtime code.
struct SecondaryCompositorTargetSymbols {
    std::string compositor_base_namespace{};
    std::string compositor_base_type{};
    std::string compositor_awake_method{};
    std::string compositor_running_field{};

    std::string game_compositor_namespace{};
    std::string game_compositor_type{};
    std::string compositor_bus_field{};
    std::string world_provider_type{};
    std::string world_provider_bus_field{};

    std::string launcher_service_namespace{};
    std::string launcher_service_type{};
    std::string launcher_service_bus_field{};

    std::string event_bus_namespace{};
    std::string event_bus_type{};
    std::string event_bus_network_dispatch_method{};
    std::array<std::string, 4> event_bus_process_queue_methods{};

    std::string ui_layers_namespace{};
    std::string ui_layers_type{};
    std::string ui_layers_bus_field{};
    std::string ui_layers_add_view_method{};
    std::string ui_layers_init_layers_method{};
    std::string ui_layers_hud_visibility_method{};
    std::string ui_layers_clear_layers_method{};
    std::string ui_layers_list_field{};
    std::array<std::string, 10> ui_layers_slot_fields{};

    std::string ui_layer_namespace{};
    std::string ui_layer_type{};
    std::string ui_layer_order_field{};
    std::string ui_layer_name_field{};

    std::string ui_tracker_namespace{};
    std::string ui_tracker_type{};
    std::string ui_tracker_document_field{};
    std::string ui_tracker_root_field{};
    std::string ui_tracker_active_element_field{};

    std::string options_namespace{};
    std::string options_type{};

    std::string view_hub_base_type{};
    std::string view_hub_bus_field{};
    std::string view_hub_default_layer_method{};
    std::string view_loader_closure_type{};
    std::string view_loader_hub_field{};
    std::string view_loader_layer_field{};

    struct FieldTarget { std::string owner; std::string field; };
    FieldTarget selection_renderer_field{};
    FieldTarget cells_bus_field{};
    FieldTarget map_service_cells_field{};
    std::string preview_engine_type{};
    std::string cartography_draw_method{};
    FieldTarget cartography_view_bus_field{};
    FieldTarget cartography_view_textures_field{};
    std::string map_service_type{};
    std::string map_service_bus_field{};
    std::string map_service_renderer_field{};
    std::string map_service_tiles_parent_field{};
    std::string map_renderer_type{};
    std::string map_renderer_load_camera_method{};
    std::string map_renderer_apply_environment_method{};
    std::string map_renderer_root_object_field{};
    std::string camera_service_type{};
    std::string camera_service_camera_field{};
    std::string entity_manager_type{};
    std::string entity_manager_bus_field{};
    std::string entity_manager_init_method{};
    std::string entity_population_type{};
    std::string entity_population_registry_field{};
    std::string entity_population_populate_method{};
    std::string entity_render_type{};
    std::string entity_render_bus_field{};
    std::string entity_render_build_entity_method{};
    std::string entity_render_build_look_method{};
    std::string entity_factory_type{};
    std::string entity_factory_recycle_method{};
    std::string entity_factory_root_a_field{};
    std::string entity_factory_root_b_field{};
    std::string entity_factory_pool_parent_field{};
    std::string entity_visibility_type{};
    std::string entity_visibility_check_method{};
    std::string entity_move_type{};
    std::string entity_move_method{};
    std::string animated_entity_namespace{};
    std::string animated_entity_type{};
    std::string animated_entity_object_field{};
    std::string animated_sound_state_machine_type{};
    std::string animated_apply_skins_method{};
    std::string animated_apply_skin_list_sm_type{};
    std::string animator2d_namespace{};
    std::string animator2d_type{};
    std::string animator2d_add_skin_method{};
    std::string animator2d_renderer_interface_namespace{};
    std::string animator2d_renderer_interface_type{};
    std::string animator2d_customisable_renderer_namespace{};
    std::string animator2d_customisable_renderer_type{};
    std::string animated_asset_cache_namespace{};
    std::string animated_asset_cache_type{};
    std::string animated_asset_cache_clean_definitions_method{};
    std::string animated_asset_cache_clean_skins_method{};
    std::string entity_look_service_namespace{};
    std::string entity_look_service_type{};
    std::string entity_look_service_resolve_look_method{};
    std::string entity_look_service_cached_look_method{};
    std::string entity_look_namespace{};
    std::string entity_look_type{};
    std::string entity_look_copy_method{};
    std::string entity_info_namespace{};
    std::string entity_info_type{};
    std::string entity_info_id_method{};
    std::string actor_converter_service_type{};
    std::string actor_converter_service_registry_field{};
    std::string actor_converter_init_method{};
    std::string actor_converter_create_typed_method{};
    std::string actor_converter_convert_method{};
    std::string actor_converter_registry_type{};
    std::string actor_converter_registry_field{};
    std::string actor_converter_register_registry_method{};
    std::string window_title_type{};
    std::string window_title_bus_field{};
    std::string window_title_apply_method{};
    FieldTarget window_focus_bring_to_front{};
    std::string input_type{};
    std::string input_bus_field{};
    std::string input_manager_field{};
    std::string input_assign_method{};
    std::string cursor_type{};
    std::string cursor_bus_field{};
    std::string cursor_update_method{};
    std::array<std::string, 2> option_containers{};
    std::string options_bus_field{};
    std::string options_save_all_method{};
    std::string options_container_save_method{};

    struct TypeName {
        std::string symbol_namespace;
        std::string name;
    };
    struct ViewRefresh { TypeName view; std::string method; };
    TypeName minimap_view{}, minimap_window{};
    FieldTarget minimap_viewport{}, minimap_loaded{}, minimap_fight_service{}, minimap_in_fight{};
    TypeName minimap_world{};
    ViewRefresh minimap_update{}, cartography_display{};
    FieldTarget render_features{}, map_feature{};
    FieldTarget render_set_world_passes_method{}, render_pipeline_reinit_method{};
    TypeName post_process_service{};
    std::string post_process_volume_field{};
    std::string post_process_update_method{};
    std::string connection_type{};
    std::string connection_bus_field{};
    TypeName relogin_auth_screen_event{};
    TypeName console_service{};
    TypeName audio_master{};
    std::string audio_master_start_method{};
    std::string audio_master_is_master_field{};
    TypeName action_manager{};
    std::string action_manager_player_input_field{};
    std::string action_manager_block_method{};
    std::string action_manager_unblock_method{};
    TypeName input_action_state{};
    std::string input_action_state_dispatch_method{};
    TypeName input_action_map{};
    std::string input_action_map_asset_field{};
    TypeName player_input{};
    std::string player_input_actions_field{};
    TypeName map_controller{};
    std::string map_controller_update_method{};
    TypeName floor_element{};
    std::string floor_element_enable_method{};
    TypeName vfx_sound{};
    std::string vfx_sound_update_method{};
    TypeName fight_input{};
    std::string fight_input_update_method{};
    TypeName localization{};
    std::string localization_initialize_method{};
    TypeName data_center{};
    std::string data_center_load_method{};
    std::string data_center_phase_method{};
    FieldTarget transition_camera{}, transition_view{};
    ViewRefresh transition_prepare{}, transition_start{};
    FieldTarget minimap_active{};
    FieldTarget minimap_tiles{};
    TypeName action_bar{};
    std::string action_bar_lines_field;
    std::array<TypeName, 2> stat_boost_views{};
    std::string stat_boost_service_field;
    std::string collection_pool_type;
    TypeName trade_hub{};
    TypeName auction_items{};
    struct SharedOptionTarget {
        std::string field{};
        core::sessions::SharedOptionKind kind = core::sessions::SharedOptionKind::Boolean;
    };
    struct SharedOptionsTargets {
        std::string container_namespace{};
        std::string container_type{};
        std::string container_base_namespace{};
        std::string container_base_type{};
        std::string slider_value_namespace{};
        std::string slider_value_type{};
        std::string slider_mute_field{};
        std::string slider_value_field{};
        std::string option_base_namespace{};
        std::string option_base_type{};
        std::string option_value_field{};
        std::string option_scope_field{};
        std::string option_is_loaded_method{};
        std::string option_set_method{};
        std::string service_load_all_method{};
        std::string service_account_loaded_method{};
        std::string service_character_entry_method{};
        std::string service_game_stopped_method{};
        std::string service_subscribe_after_load_method{};
        std::vector<SharedOptionTarget> entries{};

        bool Present() const noexcept {
            return !container_base_type.empty() && !slider_value_type.empty() &&
                   !slider_mute_field.empty() && !slider_value_field.empty() &&
                   !option_base_type.empty() && !option_value_field.empty() &&
                   !option_scope_field.empty() && !option_is_loaded_method.empty() &&
                   !option_set_method.empty() && !service_load_all_method.empty() &&
                   !service_account_loaded_method.empty() && !service_character_entry_method.empty() &&
                   !service_game_stopped_method.empty() && !service_subscribe_after_load_method.empty() &&
                   !entries.empty();
        }
    };
    std::vector<StaticIsolationTargetClass> static_isolation_classes{};
    SharedOptionsTargets shared_options{};

    bool Complete() const noexcept;
};

}  // namespace single_window::adapters::sessions::dofus
