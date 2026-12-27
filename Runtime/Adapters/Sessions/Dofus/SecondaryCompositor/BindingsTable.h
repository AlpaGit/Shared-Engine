#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "Runtime/Core/Sessions/OptionsSyncPolicy.h"

namespace single_window::adapters::sessions::dofus {

// UniTask x64 return buffer (Cysharp.Threading.Tasks.UniTask).
struct SecondaryUniTaskReturn {
    void* source = nullptr;
    std::int16_t token = 0;
};
static_assert(sizeof(SecondaryUniTaskReturn) == 16u);

// Explicit view and auth handles owned by the caller (SingleWindowLiveHost) for one secondary slot.
struct SecondarySlotViewBinding {
    std::int32_t scene_handle = 0;
    std::uintptr_t zaap_link_gchandle = 0u;
    std::uintptr_t camera_gchandle = 0u;
    std::uintptr_t ui_object_gchandle = 0u;
    std::uintptr_t ui_document_gchandle = 0u;
    std::int32_t isolated_layer = 0;
    std::int32_t culling_mask = 0;
};

struct SecondaryCompositorResolveResult {
    bool ok = false;
    std::size_t state_machine_detours_planned = 0u;
    std::size_t static_no_mutable_classes = 0u;
    std::size_t static_excluded_fields = 0u;
    std::string detail{};
};

enum class StaticIsolationClassStatus : std::uint8_t {
    NoMutableState = 0,
    FullySupported = 1,
    UnsupportedMutableState = 2,
    InvalidContract = 3,
};

struct SecondaryCompositorSlotSnapshot {
    bool spawned = false;
    bool compositor_running = false;
    bool bus_bound = false;
    bool layers_cloned = false;
    bool quit_intercepted = false;
    void* compositor_instance = nullptr;
    void* event_bus_instance = nullptr;
};

// Injectable IL2CPP + Unity managed API table (populated from GameAssembly.dll at runtime
// or by deterministic test doubles offline).
struct SecondaryCompositorBindings {
    // IL2CPP runtime primitives
    void* (*object_new)(void* klass) = nullptr;
    void* (*object_get_class)(void* obj) = nullptr;
    void* (*object_unbox)(void* obj) = nullptr;
    void* (*runtime_invoke)(const void* method, void* obj, void** params, void** exc) = nullptr;
    void (*raise_exception)(void* exc) = nullptr;
    void* (*string_new)(const char* utf8) = nullptr;
    std::int32_t (*string_length)(void* str) = nullptr;
    const wchar_t* (*string_chars)(void* str) = nullptr;
    const void* (*class_get_type)(void* klass) = nullptr;
    void* (*type_get_object)(const void* type) = nullptr;
    void (*field_get_value)(void* obj, void* field, void* out_val) = nullptr;
    void (*field_set_value)(void* obj, void* field, void* val) = nullptr;
    void (*field_set_value_object)(void* obj, void* field, void* val) = nullptr;
    void (*field_static_get_value)(void* field, void* out_val) = nullptr;
    void (*field_static_set_value)(void* field, void* val) = nullptr;
    void* (*field_get_parent)(void* field) = nullptr;
    std::size_t (*field_get_offset)(void* field) = nullptr;
    void* (*class_get_static_field_data)(void* klass) = nullptr;
    bool (*gc_has_strict_wbarriers)() = nullptr;
    void* (*class_get_field_from_name)(void* klass, const char* name) = nullptr;
    const void* (*class_get_method_from_name)(void* klass, const char* name, int args_count) = nullptr;
    const void* (*class_get_methods)(void* klass, void** iter) = nullptr;
    const char* (*method_get_name)(const void* method) = nullptr;
    std::uint32_t (*method_get_param_count)(const void* method) = nullptr;
    const void* (*method_get_param)(const void* method, std::uint32_t index) = nullptr;
    void* (*class_get_nested_types)(void* klass, void** iter) = nullptr;
    void* (*class_get_fields)(void* klass, void** iter) = nullptr;
    const char* (*field_get_name)(void* field) = nullptr;
    int (*field_get_flags)(void* field) = nullptr;
    const void* (*field_get_type)(void* field) = nullptr;
    void* (*class_from_type)(const void* type) = nullptr;
    void* (*class_get_element_class)(void* klass) = nullptr;
    void* (*class_get_parent)(void* klass) = nullptr;
    int (*class_get_flags)(void* klass) = nullptr;
    int (*class_get_rank)(void* klass) = nullptr;
    bool (*class_is_assignable_from)(void* klass, void* oklass) = nullptr;
    bool (*class_is_valuetype)(void* klass) = nullptr;
    std::int32_t (*class_value_size)(void* klass, std::uint32_t* align) = nullptr;
    const char* (*class_get_name)(void* klass) = nullptr;
    const char* (*class_get_namespace)(void* klass) = nullptr;
    std::uint32_t (*array_length)(void* array_obj) = nullptr;
    void* (*array_new)(void* element_type_info, std::uintptr_t length) = nullptr;
    std::int32_t (*class_array_element_size)(const void* element_class) = nullptr;
    void (*gc_wbarrier_set_field)(void* obj, void** target_address, void* value) = nullptr;
    std::size_t array_header_bytes = 4u * sizeof(void*);
    void (*runtime_class_init)(void* klass) = nullptr;
    std::uintptr_t (*gchandle_new)(void* obj, bool pinned) = nullptr;
    void* (*gchandle_get_target)(std::uintptr_t handle) = nullptr;
    void (*gchandle_free)(std::uintptr_t handle) = nullptr;

    // Resolved classes
    void* game_object_class = nullptr;
    struct MapRenderFeature {
        void* registry = nullptr;
        std::int32_t key = 0;
        const void* get_item = nullptr;
        bool (*is_active)(void*, const void*) = nullptr;
        void (*set_active)(void*, bool, const void*) = nullptr;
    } map_render_feature;
    struct PreLoadMapTracker {
        void* state_field = nullptr;
        void* closure_field = nullptr;
        void* closure_suspended_field = nullptr;
        bool is_valuetype = false;
        std::size_t unboxed_state_offset = 0u;
        std::size_t unboxed_closure_offset = 0u;

        bool Complete() const noexcept {
            return closure_suspended_field != nullptr &&
                   (is_valuetype || (state_field != nullptr && closure_field != nullptr));
        }
    } preload_map_tracker;
    void* transition_camera_field = nullptr;
    void* transition_view_field = nullptr;
    void* component_class = nullptr;
    void* renderer_class = nullptr;
    void* canvas_class = nullptr;
    void* camera_class = nullptr;
    void* game_compositor_class = nullptr;
    void* event_bus_class = nullptr;
    void* launcher_service_class = nullptr;
    void* ui_layer_class = nullptr;
    void* system_object_class = nullptr;
    void* system_value_type_class = nullptr;
    void* system_delegate_class = nullptr;

    // Resolved fields
    void* compositor_bus_field = nullptr;
    void* world_provider_class = nullptr;
    void* world_provider_bus_field = nullptr;
    void* compositor_running_field = nullptr;
    void* launcher_service_bus_field = nullptr;
    void* launcher_primary_link_static_field = nullptr;
    std::array<void*, 3> options_loaded_static_fields{};
    void* ui_tracker_document_static_field = nullptr;
    void* ui_tracker_root_static_field = nullptr;
    struct MinimapBindings {
        void* view_class = nullptr;
        void* window_class = nullptr;
        void* viewport = nullptr;
        void* loaded = nullptr;
        void* fight_service = nullptr;
        void* fight_class = nullptr;
        void* in_fight = nullptr;
        void* tiles = nullptr;
        void* banner_view = nullptr;
        void* world = nullptr;
        const void* display_world = nullptr;
        void* (*parent)(void*, const void*) = nullptr;
        std::int32_t (*display)(void*, const void*) = nullptr;
        float (*opacity)(void*, const void*) = nullptr;
        void* active = nullptr;
        const void* pick = nullptr;
    } minimap;
    void* cartography_bus_field = nullptr;
    void* ui_layers_bus_field = nullptr;
    void* ui_layers_list_static_field = nullptr;
    std::array<void*, 10> ui_layers_slot_static_fields{};
    void* ui_layer_order_field = nullptr;
    struct Bounds { float x, y, width, height; };
    Bounds (*element_bounds)(void*, const void*) = nullptr;
    void* layer_element_field = nullptr;
    void* widget_hub_class = nullptr;
    void* widget_manager_field = nullptr;
    void* widget_manager_class = nullptr;
    void* widget_element_field = nullptr;
    bool (*element_visible)(void*, const void*) = nullptr;
    std::int32_t (*element_child_count)(void*, const void*) = nullptr;
    void* ui_layer_name_field = nullptr;
    void* delegate_target_field = nullptr;
    void* map_service_renderer_field = nullptr;
    struct CellRenderer { void* type; void* cells_field; };
    std::vector<CellRenderer> cell_renderers;
    void* selection_renderer_field = nullptr;
    void* cells_class = nullptr;
    void* cells_bus_field = nullptr;
    void* map_service_tiles_parent_field = nullptr;
    void* map_renderer_root_object_field = nullptr;
    void* camera_service_camera_field = nullptr;
    struct OptionField {
        void* container;
        void* option;
        void* scope;
    };
    struct SharedOptionBinding {
        void* container_field = nullptr;
        void* value_field = nullptr;
        void* scope_field = nullptr;
        const void* set_method = nullptr;
        core::sessions::SharedOptionKind kind = core::sessions::SharedOptionKind::Boolean;
        bool is_fps_option = false;
    };
    std::array<void*, 2> option_container_fields{};
    std::vector<OptionField> option_fields{};
    std::vector<SharedOptionBinding> shared_options{};
    const void* options_save_all_method = nullptr;
    void* slider_value_class = nullptr;
    void* slider_mute_field = nullptr;
    void* slider_value_field = nullptr;
    bool option_tab_is_visual_element = false;
    std::uintptr_t (*new_weak_handle)(void*, bool) = nullptr;
    void* options_bus_field = nullptr;
    void* cursor_bus_field = nullptr;
    void* input_bus_field = nullptr;
    void* action_manager_field = nullptr;
    void* actions_manager_player_input_field = nullptr;
    void* player_input_actions_field = nullptr;
    void* input_action_map_asset_field = nullptr;
    void (*block_actions)(void*, void*, const void*) = nullptr;
    void (*unblock_actions)(void*, void*, const void*) = nullptr;
    void* cursor_layer_enum_class = nullptr;
    std::array<std::int32_t, 4> cursor_layer_values{0, 1, 2, 3};
    void (*dofus_cursor_set_lock_state)(bool, const void*) = nullptr;
    void (*dofus_cursor_enable_layers)(bool, void*, const void*) = nullptr;
    void* entity_manager_bus_field = nullptr;
    void* entity_population_registry_field = nullptr;
    void* entity_render_bus_field = nullptr;
    void* entity_factory_root_a_field = nullptr;
    void* entity_factory_root_b_field = nullptr;
    void* entity_factory_pool_parent_field = nullptr;
    void* animated_entity_object_field = nullptr;
    void* actor_converter_service_registry_field = nullptr;
    void* window_title_bus_field = nullptr;
    void* ui_tracker_active_element_field = nullptr;
    void* actor_converter_registry_field = nullptr;
    void* post_process_volume_field = nullptr;
    void* connection_bus_field = nullptr;
    void* console_service_console_field = nullptr;
    void* console_service_bus_field = nullptr;
    void* audio_master_is_master_field = nullptr;
    void* animated_sound_sm_this_field = nullptr;
    bool animated_sound_sm_is_valuetype = false;
    std::size_t animated_sound_sm_this_offset = 0u;
    std::size_t relogin_sm_state_offset = 0u;
    std::size_t relogin_sm_this_offset = 0u;
    std::size_t relogin_sm_elapsed_offset = 0u;
    bool relogin_sm_offsets_valid = false;
    std::uint64_t (*monotonic_ms_clock)() = nullptr;

    // Projected symbol names for dynamic UI view-hub / Addressables closure inspection.
    std::string view_hub_bus_field_name{};
    std::string view_loader_hub_field_name{};
    std::string view_loader_layer_field_name{};

    // Resolved constructors / managed helpers
    const void* game_object_ctor = nullptr;
    const void* ui_layer_ctor = nullptr;
    void* preview_task_class = nullptr;
    const void* action_invoke_mi = nullptr;
    const void* transform_get_position_mi = nullptr;
    const void* transform_set_position_mi = nullptr;
    const void* transform_get_rotation_mi = nullptr;
    const void* transform_set_rotation_mi = nullptr;
    bool (*object_is_alive)(void* obj, const void* method) = nullptr;
    void (*game_object_set_active)(void* go, bool active, const void* method) = nullptr;
    void* (*game_object_add_component)(void* go, void* system_type, const void* method) = nullptr;
    void* (*game_object_get_transform)(void* go, const void* method) = nullptr;
    void* (*transform_get_root)(void* transform, const void* method) = nullptr;
    std::int32_t (*game_object_get_scene)(void* go, const void* method) = nullptr;
    std::int32_t (*game_object_get_layer)(void* go, const void* method) = nullptr;
    void (*game_object_set_layer)(void* go, std::int32_t layer, const void* method) = nullptr;
    void* (*get_components_in_children)(void* go, void* sys_type, bool include_inactive, const void* method) = nullptr;
    void* (*component_get_game_object)(void* comp, const void* method) = nullptr;
    bool (*renderer_get_enabled)(void* renderer, const void* method) = nullptr;
    void (*renderer_set_enabled)(void* renderer, bool value, const void* method) = nullptr;
    void (*camera_copy_from)(void* dst, void* src, const void* method) = nullptr;
    void (*camera_set_target_texture)(void* cam, void* tex, const void* method) = nullptr;
    void (*camera_set_culling_mask)(void* cam, std::int32_t mask, const void* method) = nullptr;
    void (*camera_set_scene)(void* cam, std::int32_t scene_handle, const void* method) = nullptr;
    std::int32_t (*shader_property_to_id)(void* name_str, const void* method) = nullptr;
    void (*shader_set_global_float_id)(std::int32_t name_id, float value, const void* method) = nullptr;
    void (*shader_set_global_vector_id)(std::int32_t name_id, const void* vec4, const void* method) = nullptr;
    void (*shader_set_global_color_id)(std::int32_t name_id, const void* color4, const void* method) = nullptr;
    void (*shader_set_global_matrix_id)(std::int32_t name_id, const void* mat4, const void* method) = nullptr;
    void (*shader_set_global_texture_id)(std::int32_t name_id, void* texture, const void* method) = nullptr;
    void (*shader_set_keyword)(const std::uint32_t* keyword, bool value, const void* method) = nullptr;
    bool (*behaviour_get_enabled)(void* beh, const void* method) = nullptr;
    void (*behaviour_set_enabled)(void* beh, bool enabled, const void* method) = nullptr;
    void (*object_destroy)(void* obj, const void* method) = nullptr;
    void (*object_dont_destroy_on_load)(void* obj, const void* method) = nullptr;
    std::int32_t (*object_get_hide_flags)(void* obj, const void* method) = nullptr;
    void (*scene_manager_move_game_object)(void* go, std::int32_t scene_handle, const void* method) = nullptr;
    std::int32_t (*scene_manager_get_active_scene)(const void* method) = nullptr;
    bool (*scene_manager_set_active_scene)(std::int32_t scene_handle, const void* method) = nullptr;
    std::int32_t (*application_get_target_frame_rate)(const void* method) = nullptr;
    void (*application_set_target_frame_rate)(std::int32_t value, const void* method) = nullptr;
    void* (*document_get_root_element)(void* doc, const void* method) = nullptr;
    void* (*visual_element_get_panel)(void* ve, const void* method) = nullptr;
    std::int32_t (*event_base_get_categories)(void* evt, const void* method) = nullptr;
    void (*event_base_stop_immediate)(void* evt, const void* method) = nullptr;
    std::array<void*, 8> hidden_panel_allowed_event_classes{};
    void (*debug_log_exception)(void* exception, const void* method) = nullptr;
    void (*dotween_set_capacity)(std::int32_t tweeners, std::int32_t sequences, const void* method) = nullptr;
    void* operation_canceled_exception_class = nullptr;
    const void* operation_canceled_exception_ctor = nullptr;

    // Optional Skin Coalescing & Deferral bindings (public Ankama.Animations reflection + profile methods).
    struct SkinBindings {
        void* animated_class = nullptr;
        void* animator2d_class = nullptr;
        void* customisable_renderer_class = nullptr;
        const void* set_customisation_mi = nullptr;
        void (*set_customisation)(void*, void*, void*, void*, void*, const void*) = nullptr;
        void* animated_animator_field = nullptr;
        void* animated_look_field = nullptr;
        std::size_t off_customisation_slots = 0u;
        std::size_t off_rendering_method = 0u;
        std::size_t off_renderer = 0u;
        std::size_t off_intended_empty = 0u;
        std::size_t off_rule_empty = 0u;
        std::size_t off_has_modified_skin_ids = 0u;
        std::size_t off_modified_skin_ids = 0u;
        bool coalesce_ready = false;
        bool deferral_ready = false;
    } skin{};

    // Optional O(1) Localization LRUCache<int,string> and LRUCache<string,string> bindings
    // (100% public Core.Localization.Utils types; fails closed if layout changes).
    struct LruCacheBinding {
        void* cache_class = nullptr;
        void* m_cache_field = nullptr;
        const void* dict_try_get_mi = nullptr;
        void* dict_try_get_fn = nullptr;
        bool item_is_valuetype = false;
        std::size_t node_item_offset = 0u;
        std::size_t item_value_offset = 0u;
        void* item_value_field = nullptr;
        bool ready = false;
    };
    LruCacheBinding lru_int{};
    LruCacheBinding lru_str{};

    // Animated asset cache eviction guard bindings (cross-session skin/definition retention).
    struct AssetRetentionBindings {
        void* animator2d_class = nullptr;
        std::vector<void*> animator_asset_ref_fields{};
        std::vector<void*> animator_skin_list_fields{};
        void* skins_list_items_field = nullptr;
        void* skins_list_size_field = nullptr;
        bool (*scene_is_valid)(std::int32_t* scene, const void* method) = nullptr;
        bool (*scene_is_loaded)(std::int32_t* scene, const void* method) = nullptr;
        std::int32_t (*scene_get_root_count)(std::int32_t* scene, const void* method) = nullptr;
        void (*scene_get_root_game_objects)(std::int32_t* scene, void* list_obj, const void* method) = nullptr;
        void* game_object_list_class = nullptr;
        const void* game_object_list_ctor = nullptr;
        const void* game_object_list_get_count_mi = nullptr;
        const void* game_object_list_get_item_mi = nullptr;
        const void* game_object_list_clear_mi = nullptr;
        std::int32_t (*game_object_list_get_count)(void* list_obj, const void* method) = nullptr;
        void* (*game_object_list_get_item)(void* list_obj, std::int32_t index, const void* method) = nullptr;
        void (*game_object_list_clear)(void* list_obj, const void* method) = nullptr;
        std::int32_t (*time_get_frame_count)(const void* method) = nullptr;
        bool ready = false;
    } asset_retention{};

    // Resilient entity look resolution and deferred entity population bindings.
    struct EntityLookBindings {
        const void* populate_mi = nullptr;
        const void* resolve_look_mi = nullptr;
        const void* cached_look_mi = nullptr;
        const void* copy_look_mi = nullptr;
        const void* entity_id_mi = nullptr;
        void* (*cached_look)(void* service, std::int64_t entity_id, const void* method) = nullptr;
        void* (*copy_look)(void* look, const void* method) = nullptr;
        std::int64_t (*entity_id)(void* entity_info, const void* method) = nullptr;
        void* null_ref_exception_class = nullptr;
        bool ready = false;
    } entity_look{};

    bool CoreBindingsComplete() const noexcept;
};

}  // namespace single_window::adapters::sessions::dofus
