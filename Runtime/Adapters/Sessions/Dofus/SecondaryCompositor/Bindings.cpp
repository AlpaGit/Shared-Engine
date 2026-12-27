#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/BindingsDiscoveryContext.h"

#include <algorithm>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace single_window::adapters::sessions::dofus {

namespace {

#ifdef _WIN32
template <typename Fn>
bool LoadExport(HMODULE mod, const char* name, Fn& out) noexcept {
    FARPROC proc = GetProcAddress(mod, name);
    if (proc == nullptr) {
        out = nullptr;
        return false;
    }
    std::memcpy(&out, &proc, sizeof(out));
    return true;
}

template <typename Fn>
bool LoadMethodPointer(const void* method_info, Fn& out) noexcept {
    if (method_info == nullptr) {
        out = nullptr;
        return false;
    }
    void* raw = *reinterpret_cast<void* const*>(method_info);
    if (raw == nullptr) {
        out = nullptr;
        return false;
    }
    std::memcpy(&out, &raw, sizeof(out));
    return true;
}
#endif

}  // namespace

std::uint32_t SecondaryCompositorBootstrap::CurrentOsThreadId() noexcept {
#ifdef _WIN32
    return static_cast<std::uint32_t>(GetCurrentThreadId());
#else
    return 1u;
#endif
}

void* SecondaryCompositorBootstrap::FindUniqueNestedType(void* owner, const std::string& name) const noexcept {
    if (!owner || name.empty() || !bindings_.class_get_nested_types || !bindings_.class_get_name) return nullptr;
    void* match = nullptr;
    void* iter = nullptr;
    while (void* nested = bindings_.class_get_nested_types(owner, &iter)) {
        const char* candidate = bindings_.class_get_name(nested);
        if (!candidate || name != candidate) continue;
        if (match) return nullptr;
        match = nested;
    }
    return match;
}

void* SecondaryCompositorBootstrap::FindUniqueInstanceField(
    void* type, void* member_type, bool inherited) const noexcept {
    if (!type || !member_type || !bindings_.class_get_fields || !bindings_.field_get_flags ||
        !bindings_.field_get_type || !bindings_.class_from_type) return nullptr;
    void* result = nullptr;
    for (void* current = type; current; current = bindings_.class_get_parent(current)) {
        void* iter = nullptr;
        while (void* field = bindings_.class_get_fields(current, &iter)) {
            if (bindings_.field_get_flags(field) & 0x0010) continue;
            const void* field_type = bindings_.field_get_type(field);
            if (!field_type || bindings_.class_from_type(field_type) != member_type) continue;
            if (result) return nullptr;
            result = field;
        }
        if (!inherited || !bindings_.class_get_parent) break;
    }
    return result;
}

bool SecondaryCompositorTargetSymbols::Complete() const noexcept {
    if (compositor_base_type.empty() || compositor_awake_method.empty() ||
        compositor_running_field.empty() || game_compositor_type.empty() ||
        compositor_bus_field.empty() || world_provider_type.empty() || world_provider_bus_field.empty() ||
        launcher_service_type.empty() ||
        launcher_service_bus_field.empty() || event_bus_type.empty() ||
        event_bus_network_dispatch_method.empty() || ui_layers_type.empty() ||
        ui_layers_bus_field.empty() || ui_layers_add_view_method.empty() ||
        preview_engine_type.empty() ||
        cartography_view_bus_field.owner.empty() || cartography_view_bus_field.field.empty() ||
        cartography_view_textures_field.owner.empty() || cartography_view_textures_field.field.empty() ||
        cartography_draw_method.empty() || cartography_view_bus_field.owner != cartography_view_textures_field.owner ||
        minimap_view.name.empty() || minimap_window.name.empty() || minimap_tiles.field.empty() ||
        minimap_world.name.empty() ||
        render_features.owner.empty() || render_features.field.empty() ||
        map_feature.owner.empty() || map_feature.field.empty() ||
        render_set_world_passes_method.owner != render_features.owner ||
        render_set_world_passes_method.field.empty() ||
        render_pipeline_reinit_method.owner != render_features.owner ||
        render_pipeline_reinit_method.field.empty() ||
        post_process_service.name.empty() ||
        post_process_volume_field.empty() ||
        post_process_update_method.empty() ||
        connection_type.empty() ||
        connection_bus_field.empty() ||
        relogin_auth_screen_event.name.empty() ||
        console_service.name.empty() ||
        audio_master.name.empty() ||
        audio_master_start_method.empty() ||
        audio_master_is_master_field.empty() ||
        action_manager.name.empty() ||
        action_manager_player_input_field.empty() ||
        action_manager_block_method.empty() ||
        action_manager_unblock_method.empty() ||
        input_action_state.name.empty() ||
        input_action_state_dispatch_method.empty() ||
        input_action_map.name.empty() ||
        input_action_map_asset_field.empty() ||
        player_input.name.empty() ||
        player_input_actions_field.empty() ||
        map_controller.name.empty() ||
        map_controller_update_method.empty() ||
        floor_element.name.empty() ||
        floor_element_enable_method.empty() ||
        vfx_sound.name.empty() ||
        vfx_sound_update_method.empty() ||
        fight_input.name.empty() ||
        fight_input_update_method.empty() ||
        localization.name.empty() ||
        localization_initialize_method.empty() ||
        data_center.name.empty() ||
        data_center_load_method.empty() ||
        data_center_phase_method.empty() ||
        transition_camera.field.empty() || transition_view.field.empty() || transition_view.owner.empty() ||
        transition_camera.owner != transition_view.owner || transition_prepare.method.empty() ||
        transition_start.method.empty() || transition_prepare.view.name != transition_view.owner ||
        transition_start.view.name != transition_view.owner ||
        minimap_update.view.name.empty() || minimap_update.method.empty() ||
        cartography_display.view.name != cartography_view_bus_field.owner ||
        !cartography_display.view.symbol_namespace.empty() || cartography_display.method.empty() ||
        minimap_tiles.owner != cartography_view_bus_field.owner ||
        minimap_viewport.owner != cartography_view_bus_field.owner ||
        minimap_active.field.empty() || minimap_active.owner != cartography_view_bus_field.owner ||
        minimap_loaded.owner != cartography_view_bus_field.owner ||
        minimap_fight_service.owner != cartography_view_bus_field.owner ||
        minimap_in_fight.owner.empty() || minimap_in_fight.field.empty() ||
        minimap_viewport.field.empty() || minimap_loaded.field.empty() || minimap_fight_service.field.empty() ||
        ui_layers_hud_visibility_method.empty() ||
        ui_layers_init_layers_method.empty() || ui_layers_clear_layers_method.empty() ||
        ui_layers_list_field.empty() || ui_layer_type.empty() ||
        ui_layer_order_field.empty() || ui_layer_name_field.empty() ||
        ui_tracker_type.empty() || ui_tracker_document_field.empty() ||
        ui_tracker_root_field.empty() || ui_tracker_active_element_field.empty() ||
        options_type.empty() ||
        view_hub_base_type.empty() || view_hub_bus_field.empty() ||
        view_hub_default_layer_method.empty() || view_loader_closure_type.empty() ||
        view_loader_hub_field.empty() || view_loader_layer_field.empty() ||
        map_service_type.empty() || map_service_bus_field.empty() ||
        map_service_renderer_field.empty() || map_service_tiles_parent_field.empty() ||
        map_renderer_type.empty() || map_renderer_load_camera_method.empty() ||
        map_renderer_apply_environment_method.empty() ||
        map_renderer_root_object_field.empty() || camera_service_type.empty() ||
        camera_service_camera_field.empty() || entity_manager_type.empty() ||
        entity_manager_bus_field.empty() || entity_manager_init_method.empty() ||
        entity_population_type.empty() || entity_population_registry_field.empty() ||
        entity_population_populate_method.empty() || entity_render_type.empty() ||
        entity_render_bus_field.empty() || entity_render_build_entity_method.empty() ||
        entity_render_build_look_method.empty() || entity_factory_type.empty() ||
        entity_factory_recycle_method.empty() || entity_factory_root_a_field.empty() ||
        entity_factory_root_b_field.empty() || entity_factory_pool_parent_field.empty() ||
        entity_visibility_type.empty() || entity_visibility_check_method.empty() ||
        entity_move_type.empty() || entity_move_method.empty() ||
        animated_entity_type.empty() || animated_entity_object_field.empty() ||
        animated_sound_state_machine_type.empty() ||
        animated_asset_cache_type.empty() ||
        animated_asset_cache_clean_definitions_method.empty() ||
        animated_asset_cache_clean_skins_method.empty() ||
        entity_look_service_type.empty() ||
        entity_look_service_resolve_look_method.empty() ||
        entity_look_service_cached_look_method.empty() ||
        entity_look_type.empty() ||
        entity_look_copy_method.empty() ||
        entity_info_type.empty() ||
        entity_info_id_method.empty() ||
        actor_converter_service_type.empty() || actor_converter_service_registry_field.empty() ||
        actor_converter_init_method.empty() || actor_converter_create_typed_method.empty() ||
        actor_converter_convert_method.empty() || actor_converter_registry_type.empty() ||
        actor_converter_registry_field.empty() || actor_converter_register_registry_method.empty() ||
        window_title_type.empty() || window_title_bus_field.empty() ||
        input_type.empty() || input_bus_field.empty() || input_manager_field.empty() ||
        input_assign_method.empty() || cursor_type.empty() || cursor_bus_field.empty() ||
        cursor_update_method.empty() ||
        window_title_apply_method.empty() || options_bus_field.empty() ||
        options_save_all_method.empty() || options_container_save_method.empty() ||
        !shared_options.Present() ||
        static_isolation_classes.empty() || action_bar.name.empty() || action_bar_lines_field.empty() ||
        stat_boost_views[0].name.empty() || stat_boost_views[1].name.empty() || stat_boost_service_field.empty() ||
        collection_pool_type.empty() || trade_hub.name.empty() || auction_items.name.empty()) {
        return false;
    }
    for (const auto& m : event_bus_process_queue_methods) {
        if (m.empty()) return false;
    }
    for (const auto& f : ui_layers_slot_fields) {
        if (f.empty()) return false;
    }
    return true;
}

bool SecondaryCompositorBindings::CoreBindingsComplete() const noexcept {
    if (!object_new || !object_get_class || !runtime_invoke || !string_new ||
        !string_length || !string_chars || !class_get_type || !type_get_object ||
        !field_get_value || !field_static_get_value || !field_static_set_value ||
        !gchandle_new || !gchandle_get_target || !gchandle_free ||
        !game_object_class || !game_compositor_class || !event_bus_class ||
        !launcher_service_class || !compositor_bus_field || !compositor_running_field ||
        !launcher_service_bus_field || !launcher_primary_link_static_field ||
        !game_object_ctor || !game_object_set_active || !game_object_add_component ||
        !object_destroy || !object_dont_destroy_on_load || !scene_manager_move_game_object) {
        return false;
    }
    for (void* f : options_loaded_static_fields) {
        if (f == nullptr) return false;
    }
    return true;
}

SecondaryCompositorResolveResult SecondaryCompositorBootstrap::ResolveSymbols() {
    SecondaryCompositorResolveResult out{};
    if (resolved_ && game_assembly_module_ == nullptr) {
        out.ok = true;
        out.detail = "Using injected bindings.";
        return out;
    }
    resolved_ = false;
    state_machine_hook_count_ = 0u;

    if (game_assembly_module_ == nullptr || !targets_.Complete()) {
        out.detail = "GameAssembly module or SecondaryCompositorTargetSymbols incomplete.";
        return out;
    }

#if defined(_WIN32) && defined(_M_X64)
    auto mod = reinterpret_cast<HMODULE>(game_assembly_module_);
    void* (*domain_get)() = nullptr;
    const void** (*domain_get_assemblies)(const void*, std::size_t*) = nullptr;
    const void* (*assembly_get_image)(const void*) = nullptr;
    void* (*class_from_name)(const void*, const char*, const char*) = nullptr;
    std::size_t (*image_get_class_count)(const void*) = nullptr;
    void* (*image_get_class)(const void*, std::size_t) = nullptr;
    void* (*class_get_parent)(void*) = nullptr;
    void* (*class_get_field)(void*, const char*) = nullptr;
    std::size_t (*field_get_offset)(void*) = nullptr;
    const void* (*class_get_methods)(void*, void**) = nullptr;
    const char* (*method_get_name)(const void*) = nullptr;
    std::uint32_t (*method_get_param_count)(const void*) = nullptr;
    const void* (*method_get_return_type)(const void*) = nullptr;
    std::uint32_t (*method_get_flags)(const void*, std::uint32_t*) = nullptr;
    const void* (*method_get_param)(const void*, std::uint32_t) = nullptr;
    bool (*method_is_generic)(const void*) = nullptr;
    void* (*method_get_object)(const void*, void*) = nullptr;
    const void* (*method_get_from_reflection)(void*) = nullptr;
    std::uint32_t (*array_header_size)() = nullptr;
    void* (*class_from_system_type)(void*) = nullptr;

    if (!LoadExport(mod, "il2cpp_domain_get", domain_get) ||
        !LoadExport(mod, "il2cpp_domain_get_assemblies", domain_get_assemblies) ||
        !LoadExport(mod, "il2cpp_assembly_get_image", assembly_get_image) ||
        !LoadExport(mod, "il2cpp_class_from_name", class_from_name) ||
        !LoadExport(mod, "il2cpp_image_get_class_count", image_get_class_count) ||
        !LoadExport(mod, "il2cpp_image_get_class", image_get_class) ||
        !LoadExport(mod, "il2cpp_class_get_parent", class_get_parent) ||
        !LoadExport(mod, "il2cpp_runtime_class_init", bindings_.runtime_class_init) ||
        !LoadExport(mod, "il2cpp_class_get_field_from_name", class_get_field) ||
        !LoadExport(mod, "il2cpp_class_get_fields", bindings_.class_get_fields) ||
        !LoadExport(mod, "il2cpp_field_get_name", bindings_.field_get_name) ||
        !LoadExport(mod, "il2cpp_field_get_flags", bindings_.field_get_flags) ||
        !LoadExport(mod, "il2cpp_field_get_type", bindings_.field_get_type) ||
        !LoadExport(mod, "il2cpp_class_from_type", bindings_.class_from_type) ||
        !LoadExport(mod, "il2cpp_class_get_nested_types", bindings_.class_get_nested_types) ||
        !LoadExport(mod, "il2cpp_class_get_name", bindings_.class_get_name) ||
        !LoadExport(mod, "il2cpp_class_get_namespace", bindings_.class_get_namespace) ||
        !LoadExport(mod, "il2cpp_class_get_element_class", bindings_.class_get_element_class) ||
        !LoadExport(mod, "il2cpp_class_get_flags", bindings_.class_get_flags) ||
        !LoadExport(mod, "il2cpp_class_get_rank", bindings_.class_get_rank) ||
        !LoadExport(mod, "il2cpp_class_is_assignable_from", bindings_.class_is_assignable_from) ||
        !LoadExport(mod, "il2cpp_class_is_valuetype", bindings_.class_is_valuetype) ||
        !LoadExport(mod, "il2cpp_class_value_size", bindings_.class_value_size) ||
        !LoadExport(mod, "il2cpp_array_length", bindings_.array_length) ||
        !LoadExport(mod, "il2cpp_array_new", bindings_.array_new) ||
        !LoadExport(mod, "il2cpp_class_array_element_size", bindings_.class_array_element_size) ||
        !LoadExport(mod, "il2cpp_gc_wbarrier_set_field", bindings_.gc_wbarrier_set_field) ||
        !LoadExport(mod, "il2cpp_field_get_offset", field_get_offset) ||
        !LoadExport(mod, "il2cpp_class_get_method_from_name", bindings_.class_get_method_from_name) ||
        !LoadExport(mod, "il2cpp_object_new", bindings_.object_new) ||
        !LoadExport(mod, "il2cpp_object_get_class", bindings_.object_get_class) ||
        !LoadExport(mod, "il2cpp_object_unbox", bindings_.object_unbox) ||
        !LoadExport(mod, "il2cpp_class_get_methods", class_get_methods) ||
        !LoadExport(mod, "il2cpp_method_get_name", method_get_name) ||
        !LoadExport(mod, "il2cpp_method_get_param_count", method_get_param_count) ||
        !LoadExport(mod, "il2cpp_method_get_return_type", method_get_return_type) ||
        !LoadExport(mod, "il2cpp_method_get_flags", method_get_flags) ||
        !LoadExport(mod, "il2cpp_method_get_param", method_get_param) ||
        !LoadExport(mod, "il2cpp_array_object_header_size", array_header_size) ||
        !LoadExport(mod, "il2cpp_runtime_invoke", bindings_.runtime_invoke) ||
        !LoadExport(mod, "il2cpp_raise_exception", bindings_.raise_exception) ||
        !LoadExport(mod, "il2cpp_string_new", bindings_.string_new) ||
        !LoadExport(mod, "il2cpp_string_length", bindings_.string_length) ||
        !LoadExport(mod, "il2cpp_string_chars", bindings_.string_chars) ||
        !LoadExport(mod, "il2cpp_class_get_type", bindings_.class_get_type) ||
        !LoadExport(mod, "il2cpp_type_get_object", bindings_.type_get_object) ||
        !LoadExport(mod, "il2cpp_field_get_value", bindings_.field_get_value) ||
        !LoadExport(mod, "il2cpp_field_set_value", bindings_.field_set_value) ||
        !LoadExport(mod, "il2cpp_field_set_value_object", bindings_.field_set_value_object) ||
        !LoadExport(mod, "il2cpp_field_static_get_value", bindings_.field_static_get_value) ||
        !LoadExport(mod, "il2cpp_field_static_set_value", bindings_.field_static_set_value) ||
        !LoadExport(mod, "il2cpp_gchandle_new_weakref", bindings_.new_weak_handle) ||
        !LoadExport(mod, "il2cpp_gchandle_new", bindings_.gchandle_new) ||
        !LoadExport(mod, "il2cpp_gchandle_get_target", bindings_.gchandle_get_target) ||
        !LoadExport(mod, "il2cpp_gchandle_free", bindings_.gchandle_free) ||
        !LoadExport(mod, "il2cpp_class_from_system_type", class_from_system_type)) {
        out.detail = "Missing required IL2CPP exports for SecondaryCompositorBootstrap.";
        return out;
    }
    bindings_.class_get_field_from_name = class_get_field;
    bindings_.field_get_offset = field_get_offset;
    (void)LoadExport(mod, "il2cpp_field_get_parent", bindings_.field_get_parent);
    (void)LoadExport(mod, "il2cpp_class_get_static_field_data", bindings_.class_get_static_field_data);
    (void)LoadExport(mod, "il2cpp_gc_has_strict_wbarriers", bindings_.gc_has_strict_wbarriers);
    LoadExport(mod, "il2cpp_method_is_generic", method_is_generic);
    LoadExport(mod, "il2cpp_method_get_object", method_get_object);
    LoadExport(mod, "il2cpp_method_get_from_reflection", method_get_from_reflection);
    bindings_.class_get_parent = class_get_parent;
    bindings_.class_get_methods = class_get_methods;
    bindings_.method_get_name = method_get_name;
    bindings_.method_get_param_count = method_get_param_count;
    bindings_.method_get_param = method_get_param;
    bindings_.array_header_bytes = array_header_size ? array_header_size() : (4u * sizeof(void*));
    bindings_.view_hub_bus_field_name = targets_.view_hub_bus_field;
    bindings_.view_loader_hub_field_name = targets_.view_loader_hub_field;
    bindings_.view_loader_layer_field_name = targets_.view_loader_layer_field;

    void* domain = domain_get();
    if (domain == nullptr) {
        out.detail = "IL2CPP domain unavailable.";
        return out;
    }
    std::size_t asm_count = 0u;
    const void** assemblies = domain_get_assemblies(domain, &asm_count);
    if (assemblies == nullptr || asm_count == 0u) {
        out.detail = "Zero IL2CPP assemblies.";
        return out;
    }

    auto find_class = [&](const char* ns, const char* name) -> void* {
        void* found = nullptr;
        for (std::size_t i = 0u; i < asm_count; ++i) {
            const void* img = assembly_get_image(assemblies[i]);
            void* candidate = img ? class_from_name(img, ns, name) : nullptr;
            if (candidate && found && candidate != found) return nullptr;
            if (candidate) found = candidate;
        }
        return found;
    };

    void* comp_base_cls = find_class(targets_.compositor_base_namespace.c_str(), targets_.compositor_base_type.c_str());
    bindings_.game_compositor_class =
        find_class(targets_.game_compositor_namespace.c_str(), targets_.game_compositor_type.c_str());
    bindings_.launcher_service_class =
        find_class(targets_.launcher_service_namespace.c_str(), targets_.launcher_service_type.c_str());
    bindings_.event_bus_class =
        find_class(targets_.event_bus_namespace.c_str(), targets_.event_bus_type.c_str());
    void* ui_layers_cls = find_class(targets_.ui_layers_namespace.c_str(), targets_.ui_layers_type.c_str());
    bindings_.ui_layer_class = find_class(targets_.ui_layer_namespace.c_str(), targets_.ui_layer_type.c_str());
    void* ui_tracker_cls = find_class(targets_.ui_tracker_namespace.c_str(), targets_.ui_tracker_type.c_str());
    void* options_cls = find_class(targets_.options_namespace.c_str(), targets_.options_type.c_str());
    void* map_service_cls = find_class("", targets_.map_service_type.c_str());
    void* map_renderer_cls = find_class("", targets_.map_renderer_type.c_str());
    void* camera_service_cls = find_class("", targets_.camera_service_type.c_str());
    void* entity_manager_cls = find_class("", targets_.entity_manager_type.c_str());
    bindings_.world_provider_class = find_class("", targets_.world_provider_type.c_str());
    void* entity_population_cls = find_class("", targets_.entity_population_type.c_str());
    void* entity_render_cls = find_class("", targets_.entity_render_type.c_str());
    void* entity_factory_cls = find_class("", targets_.entity_factory_type.c_str());
    void* entity_visibility_cls = find_class("", targets_.entity_visibility_type.c_str());
    void* entity_move_cls = find_class("", targets_.entity_move_type.c_str());
    void* animated_entity_cls = find_class(
        targets_.animated_entity_namespace.c_str(), targets_.animated_entity_type.c_str());
    void* actor_conv_svc_cls = find_class("", targets_.actor_converter_service_type.c_str());
    void* actor_conv_reg_cls = find_class("", targets_.actor_converter_registry_type.c_str());
    void* preview_engine_cls = find_class("", targets_.preview_engine_type.c_str());
    void* window_title_cls = find_class("", targets_.window_title_type.c_str());
    void* input_cls = find_class("", targets_.input_type.c_str());
    void* cursor_cls = find_class("", targets_.cursor_type.c_str());
    void* manager_cls = find_class(targets_.action_manager.symbol_namespace.c_str(), targets_.action_manager.name.c_str());
    void* map_controller_cls = find_class(targets_.map_controller.symbol_namespace.c_str(), targets_.map_controller.name.c_str());
    void* floor_element_cls = find_class(targets_.floor_element.symbol_namespace.c_str(), targets_.floor_element.name.c_str());
    void* vfx_sound_events_cls = find_class(targets_.vfx_sound.symbol_namespace.c_str(), targets_.vfx_sound.name.c_str());
    void* fight_input_checker_cls = find_class(targets_.fight_input.symbol_namespace.c_str(), targets_.fight_input.name.c_str());
    void* post_process_cls = find_class(
        targets_.post_process_service.symbol_namespace.c_str(),
        targets_.post_process_service.name.c_str());
    void* connection_cls = find_class("", targets_.connection_type.c_str());
    void* auth_screen_event_cls = find_class(
        targets_.relogin_auth_screen_event.symbol_namespace.c_str(),
        targets_.relogin_auth_screen_event.name.c_str());
    void* console_service_cls = find_class(
        targets_.console_service.symbol_namespace.c_str(),
        targets_.console_service.name.c_str());
    void* audio_master_cls = find_class(
        targets_.audio_master.symbol_namespace.c_str(),
        targets_.audio_master.name.c_str());
    void* quantum_console_cls = find_class("QFSW.QC", "QuantumConsole");

    void* launcher_conn_cls = find_class("Ankama.Launcher", "LauncherConnection");
    void* loc_util_cls = find_class(targets_.localization.symbol_namespace.c_str(), targets_.localization.name.c_str());
    void* dc_module_cls = find_class(targets_.data_center.symbol_namespace.c_str(), targets_.data_center.name.c_str());
    void* app_cls = find_class("UnityEngine", "Application");
    void* cam_cls = find_class("UnityEngine", "Camera");
    bindings_.camera_class = cam_cls;
    bindings_.game_object_class = find_class("UnityEngine", "GameObject");
    bindings_.component_class = find_class("UnityEngine", "Component");
    bindings_.renderer_class = find_class("UnityEngine", "Renderer");
    bindings_.canvas_class = find_class("UnityEngine", "Canvas");
    void* behaviour_cls = find_class("UnityEngine", "Behaviour");
    void* transform_cls = find_class("UnityEngine", "Transform");
    void* system_type_cls = find_class("System", "Type");
    void* unity_obj_cls = find_class("UnityEngine", "Object");
    void* scene_mgr_cls = find_class("UnityEngine.SceneManagement", "SceneManager");
    void* ui_doc_cls = find_class("UnityEngine.UIElements", "UIDocument");
    void* visual_element_cls = find_class("UnityEngine.UIElements", "VisualElement");
    void* event_dispatcher_cls = find_class("UnityEngine.UIElements", "EventDispatcher");
    void* input_action_state_cls = find_class(targets_.input_action_state.symbol_namespace.c_str(), targets_.input_action_state.name.c_str());
    void* input_action_map_cls = find_class(targets_.input_action_map.symbol_namespace.c_str(), targets_.input_action_map.name.c_str());
    void* player_input_cls = find_class(targets_.player_input.symbol_namespace.c_str(), targets_.player_input.name.c_str());
    void* delegate_cls = find_class("System", "Delegate");
    void* action_cls = find_class("System", "Action");
    void* switch_tp_cls = find_class("Cysharp.Threading.Tasks", "SwitchToThreadPoolAwaitable");
    void* switch_tp_awaiter_cls = nullptr;
    if (switch_tp_cls != nullptr) {
        void* stp_iter = nullptr;
        while (void* nested = bindings_.class_get_nested_types(switch_tp_cls, &stp_iter)) {
            const char* nname = bindings_.class_get_name(nested);
            if (nname != nullptr && std::strcmp(nname, "Awaiter") == 0) {
                switch_tp_awaiter_cls = nested;
                break;
            }
        }
    }
    bindings_.system_object_class = find_class("System", "Object");
    bindings_.system_value_type_class = find_class("System", "ValueType");
    bindings_.system_delegate_class = delegate_cls;
    void* group_op_cls = find_class("UnityEngine.ResourceManagement.AsyncOperations", "GroupOperation");
    void* async_op_ref_base_cls = group_op_cls ? class_get_parent(group_op_cls) : nullptr;
    void* completed_action_field = async_op_ref_base_cls
        ? class_get_field(async_op_ref_base_cls, "m_CompletedActionT")
        : nullptr;
    const void* completed_action_type = completed_action_field
        ? bindings_.field_get_type(completed_action_field)
        : nullptr;
    void* delegate_list_cls = completed_action_type
        ? bindings_.class_from_type(completed_action_type)
        : nullptr;
    void* unity_debug_cls = find_class("UnityEngine", "Debug");
    void* system_exception_cls = find_class("System", "Exception");
    void* dotween_cls = find_class("DG.Tweening", "DOTween");
    void* tween_cls = find_class("DG.Tweening", "Tween");
    void* tween_mgr_cls = find_class("DG.Tweening.Core", "TweenManager");
    void* unitask_ext_cls = find_class("Cysharp.Threading.Tasks", "UniTaskExtensions");
    void* unitask_void_builder_cls =
        find_class("Cysharp.Threading.Tasks.CompilerServices", "AsyncUniTaskVoidMethodBuilder");
    void* unitask_builder_cls =
        find_class("Cysharp.Threading.Tasks.CompilerServices", "AsyncUniTaskMethodBuilder");
    void* unitask_void_runner_def =
        find_class("Cysharp.Threading.Tasks.CompilerServices", "AsyncUniTaskVoid`1");
    void* unitask_runner_def =
        find_class("Cysharp.Threading.Tasks.CompilerServices", "AsyncUniTask`1");
    void* unitask_t_runner_def =
        find_class("Cysharp.Threading.Tasks.CompilerServices", "AsyncUniTask`2");

    if (!comp_base_cls || !bindings_.game_compositor_class || !bindings_.launcher_service_class ||
        !bindings_.event_bus_class || !ui_layers_cls || !bindings_.ui_layer_class ||
        !ui_tracker_cls || !options_cls || !launcher_conn_cls ||
        !loc_util_cls || !dc_module_cls || !app_cls || !cam_cls ||
        !bindings_.game_object_class || !bindings_.component_class || !bindings_.renderer_class ||
        !behaviour_cls || !transform_cls || !system_type_cls ||
        !unity_obj_cls || !scene_mgr_cls || !ui_doc_cls || !visual_element_cls || !event_dispatcher_cls ||
        !delegate_cls || !bindings_.system_object_class || !bindings_.system_value_type_class ||
        !async_op_ref_base_cls || !delegate_list_cls || !unity_debug_cls || !system_exception_cls ||
        !tween_cls || !tween_mgr_cls ||
        !unitask_ext_cls || !unitask_void_builder_cls || !unitask_builder_cls ||
        !unitask_void_runner_def || !unitask_runner_def || !unitask_t_runner_def ||
        !map_service_cls || !map_renderer_cls || !camera_service_cls ||
        !entity_manager_cls ||
        !bindings_.world_provider_class || !entity_population_cls || !entity_render_cls || !entity_factory_cls || !entity_visibility_cls ||
        !entity_move_cls || !animated_entity_cls || !actor_conv_svc_cls ||
        !actor_conv_reg_cls || !window_title_cls ||
        !preview_engine_cls || !action_cls || !switch_tp_awaiter_cls ||
        !input_cls || !cursor_cls || !manager_cls || !map_controller_cls || !floor_element_cls ||
        !vfx_sound_events_cls || !fight_input_checker_cls ||
        !post_process_cls || !console_service_cls || !audio_master_cls || !quantum_console_cls) {
        out.detail = "One or more managed classes for SecondaryCompositorBootstrap were not found.";
        return out;
    }

    bindings_.delegate_target_field = class_get_field(delegate_cls, "m_target");
    if (bindings_.delegate_target_field == nullptr) {
        out.detail = "Failed to resolve System.Delegate.m_target field.";
        return out;
    }

    bindings_.compositor_bus_field =
        class_get_field(bindings_.game_compositor_class, targets_.compositor_bus_field.c_str());
    bindings_.world_provider_bus_field =
        class_get_field(bindings_.world_provider_class, targets_.world_provider_bus_field.c_str());
    bindings_.compositor_running_field =
        class_get_field(comp_base_cls, targets_.compositor_running_field.c_str());
    bindings_.launcher_service_bus_field =
        class_get_field(bindings_.launcher_service_class, targets_.launcher_service_bus_field.c_str());
    bindings_.launcher_primary_link_static_field =
        class_get_field(launcher_conn_cls, "s_zaapLink");
    bindings_.options_loaded_static_fields[0] =
        class_get_field(options_cls, "<computerOptionsLoaded>k__BackingField");
    bindings_.options_loaded_static_fields[1] =
        class_get_field(options_cls, "<accountOptionsLoaded>k__BackingField");
    bindings_.options_loaded_static_fields[2] =
        class_get_field(options_cls, "<characterOptionsLoaded>k__BackingField");
    bindings_.ui_tracker_document_static_field =
        class_get_field(ui_tracker_cls, targets_.ui_tracker_document_field.c_str());
    bindings_.ui_tracker_root_static_field =
        class_get_field(ui_tracker_cls, targets_.ui_tracker_root_field.c_str());
    bindings_.ui_layers_bus_field =
        class_get_field(ui_layers_cls, targets_.ui_layers_bus_field.c_str());
    bindings_.ui_layers_list_static_field =
        class_get_field(ui_layers_cls, targets_.ui_layers_list_field.c_str());
    for (std::size_t i = 0u; i < kLayerCount; ++i) {
        bindings_.ui_layers_slot_static_fields[i] =
            class_get_field(ui_layers_cls, targets_.ui_layers_slot_fields[i].c_str());
    }
    bindings_.ui_layer_order_field =
        class_get_field(bindings_.ui_layer_class, targets_.ui_layer_order_field.c_str());
    bindings_.ui_layer_name_field =
        class_get_field(bindings_.ui_layer_class, targets_.ui_layer_name_field.c_str());
    void* map_service_bus_field =
        class_get_field(map_service_cls, targets_.map_service_bus_field.c_str());
    bindings_.map_service_renderer_field =
        class_get_field(map_service_cls, targets_.map_service_renderer_field.c_str());
    bindings_.map_service_tiles_parent_field =
        class_get_field(map_service_cls, targets_.map_service_tiles_parent_field.c_str());
    bindings_.map_renderer_root_object_field =
        class_get_field(map_renderer_cls, targets_.map_renderer_root_object_field.c_str());
    bindings_.camera_service_camera_field =
        class_get_field(camera_service_cls, targets_.camera_service_camera_field.c_str());
    bindings_.options_bus_field =
        class_get_field(options_cls, targets_.options_bus_field.c_str());
    bindings_.input_bus_field = class_get_field(input_cls, targets_.input_bus_field.c_str());
    bindings_.cursor_bus_field = class_get_field(cursor_cls, targets_.cursor_bus_field.c_str());
    bindings_.action_manager_field = class_get_field(input_cls, targets_.input_manager_field.c_str());
    bindings_.actions_manager_player_input_field =
        manager_cls ? class_get_field(manager_cls, targets_.action_manager_player_input_field.c_str()) : nullptr;
    bindings_.player_input_actions_field =
        player_input_cls ? class_get_field(player_input_cls, targets_.player_input_actions_field.c_str()) : nullptr;
    bindings_.input_action_map_asset_field =
        input_action_map_cls ? class_get_field(input_action_map_cls, targets_.input_action_map_asset_field.c_str()) : nullptr;
    bindings_.entity_manager_bus_field =
        class_get_field(entity_manager_cls, targets_.entity_manager_bus_field.c_str());
    bindings_.entity_population_registry_field =
        class_get_field(entity_population_cls, targets_.entity_population_registry_field.c_str());
    bindings_.entity_render_bus_field =
        class_get_field(entity_render_cls, targets_.entity_render_bus_field.c_str());
    bindings_.entity_factory_root_a_field =
        class_get_field(entity_factory_cls, targets_.entity_factory_root_a_field.c_str());
    bindings_.entity_factory_root_b_field =
        class_get_field(entity_factory_cls, targets_.entity_factory_root_b_field.c_str());
    bindings_.entity_factory_pool_parent_field =
        class_get_field(entity_factory_cls, targets_.entity_factory_pool_parent_field.c_str());
    bindings_.animated_entity_object_field =
        class_get_field(animated_entity_cls, targets_.animated_entity_object_field.c_str());
    bindings_.actor_converter_service_registry_field =
        class_get_field(actor_conv_svc_cls, targets_.actor_converter_service_registry_field.c_str());
    bindings_.action_invoke_mi = bindings_.class_get_method_from_name(action_cls, "Invoke", 0);
    bindings_.window_title_bus_field =
        class_get_field(window_title_cls, targets_.window_title_bus_field.c_str());
    bindings_.ui_tracker_active_element_field =
        class_get_field(ui_tracker_cls, targets_.ui_tracker_active_element_field.c_str());
    bindings_.actor_converter_registry_field =
        class_get_field(actor_conv_reg_cls, targets_.actor_converter_registry_field.c_str());
    bindings_.post_process_volume_field =
        class_get_field(post_process_cls, targets_.post_process_volume_field.c_str());
    if (!bindings_.ui_layers_bus_field || !bindings_.world_provider_bus_field || !map_service_bus_field ||
        !bindings_.map_service_renderer_field || !bindings_.map_service_tiles_parent_field ||
        !bindings_.map_renderer_root_object_field || !bindings_.camera_service_camera_field ||
        !bindings_.options_bus_field ||
        !bindings_.input_bus_field || !bindings_.cursor_bus_field || !bindings_.action_manager_field ||
        !bindings_.entity_manager_bus_field ||
        !bindings_.entity_population_registry_field || !bindings_.entity_render_bus_field ||
        !bindings_.entity_factory_root_a_field || !bindings_.entity_factory_root_b_field ||
        !bindings_.entity_factory_pool_parent_field || !bindings_.animated_entity_object_field ||
        !bindings_.actor_converter_service_registry_field ||
        !bindings_.window_title_bus_field || !bindings_.post_process_volume_field ||
        !bindings_.ui_tracker_active_element_field || !bindings_.actor_converter_registry_field) {
        out.detail = "Failed to resolve world/entity/camera/ui structural fields.";
        return out;
    }

    // Both entry points must expose the same provider contract and the compositor's event bus type.
    auto field_class = [&](void* field) {
        const void* type = field ? bindings_.field_get_type(field) : nullptr;
        return type ? bindings_.class_from_type(type) : nullptr;
    };
    auto owner_class = [&](const auto& target) -> void* {
        return target.owner.empty() ? nullptr : find_class("", target.owner.c_str());
    };
    auto member = [&](void* owner, const auto& target) -> void* {
        return owner && !target.field.empty() ? class_get_field(owner, target.field.c_str()) : nullptr;
    };
    // The layer and the widget view base each hold one VisualElement on this client.
    // Ambiguous layouts disable observation only.
    auto unique_element = [&](void* owner) { return FindUniqueInstanceField(owner, visual_element_cls); };
    LoadMethodPointer(bindings_.class_get_method_from_name(visual_element_cls, "get_worldBound", 0),
                      bindings_.element_bounds);
    bindings_.layer_element_field = unique_element(bindings_.ui_layer_class);
    LoadMethodPointer(bindings_.class_get_method_from_name(visual_element_cls, "get_visible", 0),
                      bindings_.element_visible);
    LoadMethodPointer(bindings_.class_get_method_from_name(visual_element_cls, "get_childCount", 0),
                      bindings_.element_child_count);

    // Resolve the shared generic check, container save, and shared global options from closed types.
    // Only the container descriptors survive startup; option instances belong to a session.
    bindings_.option_container_fields.fill(nullptr);
    bindings_.option_fields.clear();
    bindings_.shared_options.clear();
    bindings_.options_save_all_method = bindings_.class_get_method_from_name(
        options_cls, targets_.options_save_all_method.c_str(), 1);
    fn_option_loaded_ = nullptr;
    fn_options_container_save_ = nullptr;
    fn_option_write_.fill(nullptr);
    option_write_hook_count_ = 0u;
    if (!targets_.shared_options.Present()) {
        out.detail = "Missing catalog shared_options metadata required for option container resolution.";
        return out;
    }
    const auto& so = targets_.shared_options;
    for (std::size_t container_idx = 0u; container_idx < targets_.option_containers.size(); ++container_idx) {
        const auto& name = targets_.option_containers[container_idx];
        void* container = class_get_field(options_cls, name.c_str());
        void* type = field_class(container);
        if (!type || (bindings_.field_get_flags(container) & 0x0010)) {
            out.detail = "Invalid option container.";
            return out;
        }
        bindings_.option_container_fields[container_idx] = container;
        // Resolve OptionsContainerJson<T>.<save_method>() from the catalog-declared base type.
        for (void* base = type; base; base = class_get_parent(base)) {
            const char* cls = bindings_.class_get_name(base);
            const char* ns = bindings_.class_get_namespace(base);
            if (!cls || !ns || so.container_base_type != cls ||
                so.container_base_namespace != ns) continue;
            void* save_fn = nullptr;
            if (!LoadMethodPointer(
                    bindings_.class_get_method_from_name(base, targets_.options_container_save_method.c_str(), 0),
                    save_fn) ||
                (fn_options_container_save_ && fn_options_container_save_ != save_fn)) {
                out.detail = "Incompatible option container save method.";
                return out;
            }
            fn_options_container_save_ = save_fn;
            break;
        }
        const auto start = bindings_.option_fields.size();
        void* iter = nullptr;
        while (void* field = bindings_.class_get_fields(type, &iter)) {
            if (bindings_.field_get_flags(field) & 0x0010) continue;
            for (void* base = field_class(field); base; base = class_get_parent(base)) {
                const char* cls = bindings_.class_get_name(base);
                const char* ns = bindings_.class_get_namespace(base);
                if (!cls || !ns || so.option_base_type != cls ||
                    so.option_base_namespace != ns) continue;
                void* scope = class_get_field(base, so.option_scope_field.c_str());
                void* check = nullptr;
                void* scope_type = field_class(scope);
                std::uint32_t alignment = 0;
                if (!scope_type || (bindings_.field_get_flags(scope) & 0x0010) ||
                    !bindings_.class_is_valuetype(scope_type) ||
                    bindings_.class_value_size(scope_type, &alignment) != sizeof(std::int32_t) ||
                    !LoadMethodPointer(
                        bindings_.class_get_method_from_name(base, so.option_is_loaded_method.c_str(), 0),
                        check) ||
                    (fn_option_loaded_ && fn_option_loaded_ != check)) {
                    out.detail = "Incompatible option scope or shared load check.";
                    return out;
                }
                fn_option_loaded_ = check;
                bindings_.option_fields.push_back({container, field, scope});
                break;
            }
        }
        if (start == bindings_.option_fields.size()) {
            out.detail = "No option fields in configured container.";
            return out;
        }
    }
    if (fn_options_container_save_ == nullptr) {
        out.detail = "Failed to resolve catalog option container save method.";
        return out;
    }

    // Bind catalog-declared computer-wide global preferences on the primary game options
    // container so live edits propagate immediately to sibling sessions while account and
    // character options remain strictly independent. Missing declared fields fail closed.
    {
        bindings_.slider_value_class =
            find_class(so.slider_value_namespace.c_str(), so.slider_value_type.c_str());
        bindings_.slider_mute_field = bindings_.slider_value_class
            ? class_get_field(bindings_.slider_value_class, so.slider_mute_field.c_str())
            : nullptr;
        bindings_.slider_value_field = bindings_.slider_value_class
            ? class_get_field(bindings_.slider_value_class, so.slider_value_field.c_str())
            : nullptr;
        if (!bindings_.slider_value_class || !bindings_.slider_mute_field ||
            !bindings_.slider_value_field) {
            out.detail = "Failed to resolve catalog shared-options slider type or fields.";
            return out;
        }
        void* game_container_cls = field_class(bindings_.option_container_fields[0]);
        if (!game_container_cls) {
            out.detail = "Failed to resolve game options container class for shared options.";
            return out;
        }
        for (const auto& desc : so.entries) {
            void* field = class_get_field(game_container_cls, desc.field.c_str());
            if (!field) {
                out.detail = "Failed to resolve catalog shared option field: " + desc.field;
                return out;
            }
            void* opt_base = field_class(field);
            while (opt_base) {
                const char* cls = bindings_.class_get_name(opt_base);
                const char* ns = bindings_.class_get_namespace(opt_base);
                if (cls && ns &&
                    so.option_base_type == cls &&
                    so.option_base_namespace == ns) {
                    break;
                }
                opt_base = class_get_parent(opt_base);
            }
            if (!opt_base) {
                out.detail = "Failed to resolve catalog option base type for field: " + desc.field;
                return out;
            }
            void* value_field = class_get_field(opt_base, so.option_value_field.c_str());
            void* scope_field = class_get_field(opt_base, so.option_scope_field.c_str());
            const void* set_mi = bindings_.class_get_method_from_name(
                opt_base, so.option_set_method.c_str(), 1);
            void* set_fn = nullptr;
            if (!value_field || !scope_field || !LoadMethodPointer(set_mi, set_fn)) {
                out.detail = "Failed to resolve catalog option accessors for field: " + desc.field;
                return out;
            }
            const bool is_fps_opt =
                (desc.kind == core::sessions::SharedOptionKind::Integer && desc.field == "fps");
            bindings_.shared_options.push_back({field, value_field, scope_field, set_mi, desc.kind, is_fps_opt});
            bool seen = false;
            for (std::size_t k = 0u; k < option_write_hook_count_; ++k) {
                if (fn_option_write_[k] == set_fn) {
                    seen = true;
                    break;
                }
            }
            if (!seen && option_write_hook_count_ < kMaxOptionWriteDetours &&
                AnalyzeSafeX64Prologue(reinterpret_cast<const std::uint8_t*>(set_fn), 16u).stolen_bytes >= 5u) {
                fn_option_write_[option_write_hook_count_++] = set_fn;
            }
        }
    }

    void* selection = owner_class(targets_.selection_renderer_field);
    bindings_.selection_renderer_field = member(selection, targets_.selection_renderer_field);
    void* renderer_contract = field_class(bindings_.selection_renderer_field);
    void* cells_contract = field_class(member(owner_class(targets_.map_service_cells_field), targets_.map_service_cells_field));
    bindings_.cells_class = owner_class(targets_.cells_bus_field);
    bindings_.cells_bus_field = member(bindings_.cells_class, targets_.cells_bus_field);
    void* map_bus_type = field_class(map_service_bus_field);
    if (!renderer_contract || !cells_contract || !bindings_.cells_class || !map_bus_type ||
        !bindings_.class_is_assignable_from(cells_contract, bindings_.cells_class) ||
        field_class(bindings_.cells_bus_field) != map_bus_type) {
        out.detail = "Incompatible cell selection services.";
        return out;
    }
    void* provider_contract = field_class(bindings_.entity_population_registry_field);
    void* bus_contract = field_class(bindings_.world_provider_bus_field);
    if (!provider_contract || !bus_contract ||
        provider_contract != field_class(bindings_.actor_converter_service_registry_field) ||
        provider_contract != field_class(bindings_.actor_converter_registry_field) ||
        !bindings_.class_is_assignable_from(provider_contract, bindings_.world_provider_class) ||
        bus_contract != field_class(bindings_.compositor_bus_field)) {
        out.detail = "Incompatible world provider or event bus type.";
        return out;
    }

    // Build generic declarative static-field isolation table from validated profile catalog.
    static_isolation_classes_.clear();
    static_ref_descs_.clear();
    static_val_descs_.clear();
    post_process_volume_ref_index_ = static_cast<std::size_t>(-1);
    auto resolve_type = [&](const SecondaryCompositorTargetSymbols::TypeName& type) {
        return find_class(type.symbol_namespace.c_str(), type.name.c_str());
    };
    void* bar = resolve_type(targets_.action_bar);
    void* lines = bar ? class_get_field(bar, targets_.action_bar_lines_field.c_str()) : nullptr;
    if (!lines || !RegisterStaticIsolationRefField(
            ui_tracker_cls, bindings_.ui_tracker_active_element_field, nullptr, false, false, false) ||
        !RegisterStaticIsolationRefField(
            actor_conv_reg_cls, bindings_.actor_converter_registry_field, nullptr, false, false, false)) {
        out.detail = "Required static UI or actor state is unavailable.";
        return out;
    }
    void* trade = resolve_type(targets_.trade_hub);
    if (!RegisterAuctionCollection(trade, resolve_type(targets_.auction_items))) {
        out.detail = "Missing or ambiguous auction collection.";
        return out;
    }
    void* carto_cls = owner_class(targets_.cartography_view_textures_field);
    auto& map = bindings_.minimap;
    map.view_class = resolve_type(targets_.minimap_view);
    map.window_class = resolve_type(targets_.minimap_window);
    map.fight_class = owner_class(targets_.minimap_in_fight);
    map.viewport = member(carto_cls, targets_.minimap_viewport);
    map.tiles = member(carto_cls, targets_.minimap_tiles);
    map.active = member(carto_cls, targets_.minimap_active);
    map.loaded = member(carto_cls, targets_.minimap_loaded);
    map.fight_service = member(carto_cls, targets_.minimap_fight_service);
    map.in_fight = member(map.fight_class, targets_.minimap_in_fight);
    auto instance_type = [&](void* field) -> void* {
        return field && !(bindings_.field_get_flags(field) & 0x0010) ? field_class(field) : nullptr;
    };
    void* boolean_type = find_class("System", "Boolean");
    void* panel_base = find_class("UnityEngine.UIElements", "BaseVisualElementPanel");
    void* fight_contract = instance_type(map.fight_service);
    if (!carto_cls || !map.view_class || !map.window_class || !map.fight_class || !boolean_type ||
        !bindings_.class_is_assignable_from(carto_cls, map.view_class) ||
        !bindings_.class_is_assignable_from(visual_element_cls, map.window_class) ||
        !fight_contract || !bindings_.class_is_assignable_from(fight_contract, map.fight_class) ||
        instance_type(map.active) != boolean_type ||
        instance_type(map.viewport) != visual_element_cls || instance_type(map.loaded) != boolean_type ||
        instance_type(map.tiles) != visual_element_cls || !bindings_.element_child_count ||
        instance_type(map.in_fight) != boolean_type || !bindings_.element_bounds || !bindings_.element_visible ||
        !LoadMethodPointer(bindings_.class_get_method_from_name(visual_element_cls, "get_parent", 0), map.parent) ||
        !LoadMethodPointer(bindings_.class_get_method_from_name(visual_element_cls,
            "UnityEngine.UIElements.IResolvedStyle.get_display", 0), map.display) ||
        !LoadMethodPointer(bindings_.class_get_method_from_name(visual_element_cls,
            "UnityEngine.UIElements.IResolvedStyle.get_opacity", 0), map.opacity)) {
        out.detail = "Incompatible minimap view, fight state or UI style.";
        return out;
    }
    void* carto_tex_field = member(carto_cls, targets_.cartography_view_textures_field);
    void* carto_tex_cls = field_class(carto_tex_field);
    if (!carto_cls || !carto_tex_field ||
        !(bindings_.field_get_flags(carto_tex_field) & 0x0010) ||
        (bindings_.field_get_flags(carto_tex_field) & 0x0040) ||
        !IsConstructibleCollectionClass(carto_tex_cls) ||
        !RegisterStaticIsolationRefField(carto_cls, carto_tex_field, carto_tex_cls, true, false, false)) {
        out.detail = "Missing or incompatible cartography texture cache.";
        return out;
    }
    std::size_t no_mutable_classes = 0u;
    std::size_t excluded_fields_total = 0u;
    for (const auto& spec : targets_.static_isolation_classes) {
        void* klass = find_class(spec.symbol_namespace.c_str(), spec.name.c_str());
        if (!klass || klass == trade) {
            out.detail = "Unresolved or conflicting isolation class: " + spec.symbol_namespace + "." + spec.name;
            return out;
        }
        const auto status = RegisterStaticIsolationClass(
            klass, spec.include_readonly_collections, lines, spec.exclude_fields);
        if (status == StaticIsolationClassStatus::NoMutableState) {
            ++no_mutable_classes;
        } else if (status != StaticIsolationClassStatus::FullySupported) {
            out.detail = "Unsupported mutable static state in class: " + spec.symbol_namespace + "." + spec.name;
            return out;
        }
        excluded_fields_total += spec.exclude_fields.size();
    }
    out.static_no_mutable_classes = no_mutable_classes;
    out.static_excluded_fields = excluded_fields_total;
    if (std::none_of(static_ref_descs_.begin(), static_ref_descs_.end(),
                     [](const auto& field) { return field.seed_action_bar_lines; })) {
        out.detail = "Action bar collection is not isolated.";
        return out;
    }
    for (const auto& view : targets_.stat_boost_views) {
        void* derived = resolve_type(view);
        void* base = derived ? class_get_parent(derived) : nullptr;
        void* field = base ? class_get_field(base, targets_.stat_boost_service_field.c_str()) : nullptr;
        const void* type = field ? bindings_.field_get_type(field) : nullptr;
        void* cls = type ? bindings_.class_from_type(type) : nullptr;
        if (!cls || bindings_.class_is_valuetype(cls) ||
            !RegisterStaticIsolationRefField(base, field, cls, false, false, false)) {
            out.detail = "Missing or ambiguous character service: " + view.name;
            return out;
        }
    }

    bindings_.game_object_ctor =
        bindings_.class_get_method_from_name(bindings_.game_object_class, ".ctor", 1);
    bindings_.ui_layer_ctor =
        bindings_.class_get_method_from_name(bindings_.ui_layer_class, ".ctor", 2);
    bindings_.transform_get_position_mi =
        bindings_.class_get_method_from_name(transform_cls, "get_position", 0);
    bindings_.transform_set_position_mi =
        bindings_.class_get_method_from_name(transform_cls, "set_position", 1);
    bindings_.transform_get_rotation_mi =
        bindings_.class_get_method_from_name(transform_cls, "get_rotation", 0);
    bindings_.transform_set_rotation_mi =
        bindings_.class_get_method_from_name(transform_cls, "set_rotation", 1);

    auto find_method_with_first_param = [&](void* klass, const char* name, std::uint32_t argc, void* p0_class) -> const void* {
        if (!klass || !p0_class) return nullptr;
        void* iter = nullptr;
        while (const void* m = class_get_methods(klass, &iter)) {
            if (std::strcmp(method_get_name(m), name) == 0 &&
                method_get_param_count(m) == argc &&
                bindings_.class_from_type(method_get_param(m, 0u)) == p0_class) {
                return m;
            }
        }
        return nullptr;
    };

    const auto* pick = find_method_with_first_param(panel_base, "Pick", 1, find_class("UnityEngine", "Vector2"));
    if (pick && bindings_.class_from_type(method_get_return_type(pick)) == visual_element_cls)
        map.pick = pick;
    void* banner_ui = resolve_type(targets_.minimap_update.view);
    map.banner_view = FindUniqueInstanceField(banner_ui, map.view_class);
    // Only the world model is a readiness signal. Other reference properties
    // are already populated by the cartography constructor.
    void* world_class = resolve_type(targets_.minimap_world);
    map.world = FindUniqueInstanceField(carto_cls, world_class);
    const auto* update = find_method_with_first_param(
        banner_ui, targets_.minimap_update.method.c_str(), 1, find_class("System", "Int32"));
    map.display_world = find_method_with_first_param(
        carto_cls, targets_.cartography_display.method.c_str(), 1, find_class("System", "Action"));
    void* void_type = find_class("System", "Void");
    const auto instance_command = [&](const void* method) {
        std::uint32_t impl_flags = 0;
        return method && void_type && !(method_get_flags(method, &impl_flags) & 0x0010) &&
            bindings_.class_from_type(method_get_return_type(method)) == void_type;
    };
    void* transition = owner_class(targets_.transition_view);
    bindings_.transition_camera_field = member(transition, targets_.transition_camera);
    bindings_.transition_view_field = member(transition, targets_.transition_view);
    void* camera_contract = instance_type(bindings_.transition_camera_field);
    void* fade = instance_type(bindings_.transition_view_field);
    if (!transition || resolve_type(targets_.transition_prepare.view) != transition ||
        resolve_type(targets_.transition_start.view) != transition || !camera_contract || !fade ||
        !bindings_.class_is_assignable_from(camera_contract, camera_service_cls) ||
        !bindings_.class_is_assignable_from(bindings_.component_class, fade)) {
        out.detail = "Incompatible map transition service.";
        return out;
    }
    const auto* prepare = bindings_.class_get_method_from_name(
        transition, targets_.transition_prepare.method.c_str(), 0);
    const auto* start_fade = find_method_with_first_param(
        transition, targets_.transition_start.method.c_str(), 1, find_class("DG.Tweening", "TweenCallback"));
    if (!instance_command(prepare) || !instance_command(start_fade) ||
        !LoadMethodPointer(prepare, fn_transition_prepare_) ||
        !LoadMethodPointer(start_fade, fn_transition_start_)) {
        out.detail = "Incompatible map transition commands.";
        return out;
    }

    auto& feature = bindings_.map_render_feature;
    void* registry_class = owner_class(targets_.render_features);
    feature.registry = member(registry_class, targets_.render_features);
    if (!feature.registry || !(bindings_.field_get_flags(feature.registry) & 0x0010)) {
        out.detail = "Missing static map render feature registry.";
        return out;
    }
    // The dictionary key is declared inside the registry, outside the image's top-level types.
    void* feature_key = FindUniqueNestedType(registry_class, targets_.map_feature.owner);
    if (!feature_key) {
        out.detail = "Missing or ambiguous nested map render feature key.";
        return out;
    }
    void* constant = member(feature_key, targets_.map_feature);
    void* feature_class = find_class("UnityEngine.Rendering.Universal", "ScriptableRendererFeature");
    std::uint32_t key_alignment = 0;
    if (!constant || (bindings_.field_get_flags(constant) & 0x0050) != 0x0050 ||
        field_class(constant) != feature_key || !bindings_.class_is_valuetype(feature_key) ||
        bindings_.class_value_size(feature_key, &key_alignment) != sizeof(feature.key)) {
        out.detail = "Invalid map render feature key constant.";
        return out;
    }
    bindings_.field_static_get_value(constant, &feature.key);
    feature.get_item = find_method_with_first_param(field_class(feature.registry), "get_Item", 1, feature_key);
    const auto* is_active = feature_class ? bindings_.class_get_method_from_name(feature_class, "get_isActive", 0) : nullptr;
    const auto* set_active = find_method_with_first_param(feature_class, "SetActive", 1, boolean_type);
    if (!feature_class || !feature.get_item ||
        bindings_.class_from_type(method_get_return_type(feature.get_item)) != feature_class) {
        out.detail = "Incompatible map render feature dictionary.";
        return out;
    }
    if (!is_active || bindings_.class_from_type(method_get_return_type(is_active)) != boolean_type ||
        !instance_command(set_active) || !LoadMethodPointer(is_active, feature.is_active) ||
        !LoadMethodPointer(set_active, feature.set_active)) {
        out.detail = "Incompatible map render feature accessors.";
        return out;
    }

    auto static_void_command = [&](const void* method) {
        std::uint32_t impl_flags = 0;
        return method && void_type && (method_get_flags(method, &impl_flags) & 0x0010) != 0 &&
            bindings_.class_from_type(method_get_return_type(method)) == void_type;
    };
    const auto* set_world_passes_mi = find_method_with_first_param(
        registry_class, targets_.render_set_world_passes_method.field.c_str(), 1, boolean_type);
    const auto* pipeline_reinit_mi = find_method_with_first_param(
        registry_class, targets_.render_pipeline_reinit_method.field.c_str(), 1, boolean_type);
    const auto* post_process_update_mi = bindings_.class_get_method_from_name(
        post_process_cls, targets_.post_process_update_method.c_str(), 1);
    if (!static_void_command(set_world_passes_mi) || !static_void_command(pipeline_reinit_mi) ||
        !static_void_command(post_process_update_mi) ||
        !LoadMethodPointer(set_world_passes_mi, fn_render_set_world_passes_) ||
        !LoadMethodPointer(pipeline_reinit_mi, fn_render_pipeline_reinit_) ||
        !LoadMethodPointer(post_process_update_mi, fn_post_process_update_)) {
        out.detail = "Incompatible global rendering arbiter hooks.";
        return out;
    }

    if (!map.banner_view || !map.world || bindings_.class_is_valuetype(world_class) ||
        !instance_command(update) || !instance_command(map.display_world) ||
        !LoadMethodPointer(update, fn_minimap_update_)) {
        out.detail = "Incompatible minimap world or area update.";
        return out;
    }

    const void* is_alive_mi = bindings_.class_get_method_from_name(unity_obj_cls, "op_Implicit", 1);
    const void* set_active_mi = bindings_.class_get_method_from_name(bindings_.game_object_class, "SetActive", 1);
    const void* add_comp_mi = find_method_with_first_param(bindings_.game_object_class, "AddComponent", 1u, system_type_cls);
    const void* get_tr_mi = bindings_.class_get_method_from_name(bindings_.game_object_class, "get_transform", 0);
    const void* get_scene_mi = bindings_.class_get_method_from_name(bindings_.game_object_class, "get_scene", 0);
    const void* get_layer_mi = bindings_.class_get_method_from_name(bindings_.game_object_class, "get_layer", 0);
    const void* set_layer_mi = bindings_.class_get_method_from_name(bindings_.game_object_class, "set_layer", 1);
    const void* get_comps_mi = find_method_with_first_param(
        bindings_.game_object_class, "GetComponentsInChildren", 2u, system_type_cls);
    const void* comp_go_mi = bindings_.class_get_method_from_name(bindings_.component_class, "get_gameObject", 0);
    const void* cam_copy_mi = bindings_.class_get_method_from_name(cam_cls, "CopyFrom", 1);
    const void* cam_tt_mi = bindings_.class_get_method_from_name(cam_cls, "set_targetTexture", 1);
    const void* cam_mask_mi = bindings_.class_get_method_from_name(cam_cls, "set_cullingMask", 1);
    const void* cam_scene_mi = bindings_.class_get_method_from_name(cam_cls, "set_scene", 1);
    void* unity_shader_cls = find_class("UnityEngine", "Shader");
    void* shader_int32_cls = find_class("System", "Int32");
    void* shader_string_cls = find_class("System", "String");
    const void* shader_prop_id_mi = (unity_shader_cls && shader_string_cls)
        ? find_method_with_first_param(unity_shader_cls, "PropertyToID", 1u, shader_string_cls)
        : nullptr;
    const void* shader_float_id_mi = (unity_shader_cls && shader_int32_cls)
        ? find_method_with_first_param(unity_shader_cls, "SetGlobalFloat", 2u, shader_int32_cls)
        : nullptr;
    const void* shader_float_name_mi = (unity_shader_cls && shader_string_cls)
        ? find_method_with_first_param(unity_shader_cls, "SetGlobalFloat", 2u, shader_string_cls)
        : nullptr;
    const void* shader_vec_id_mi = (unity_shader_cls && shader_int32_cls)
        ? find_method_with_first_param(unity_shader_cls, "SetGlobalVector", 2u, shader_int32_cls)
        : nullptr;
    const void* shader_color_id_mi = (unity_shader_cls && shader_int32_cls)
        ? find_method_with_first_param(unity_shader_cls, "SetGlobalColor", 2u, shader_int32_cls)
        : nullptr;
    const void* shader_mat_id_mi = (unity_shader_cls && shader_int32_cls)
        ? find_method_with_first_param(unity_shader_cls, "SetGlobalMatrix", 2u, shader_int32_cls)
        : nullptr;
    const void* shader_tex_id_mi = (unity_shader_cls && shader_int32_cls)
        ? find_method_with_first_param(unity_shader_cls, "SetGlobalTexture", 2u, shader_int32_cls)
        : nullptr;
    const void* shader_keyword_mi = unity_shader_cls
        ? bindings_.class_get_method_from_name(unity_shader_cls, "SetKeyword", 2)
        : nullptr;
    void* shader_freq_mgr_cls = find_class("AleCore.Services", "ShaderFrequencyManager");
    const void* shader_freq_sync_mi = shader_freq_mgr_cls
        ? bindings_.class_get_method_from_name(shader_freq_mgr_cls, "Synchronize", 0)
        : nullptr;
    const void* beh_get_en_mi = bindings_.class_get_method_from_name(behaviour_cls, "get_enabled", 0);
    const void* beh_en_mi = bindings_.class_get_method_from_name(behaviour_cls, "set_enabled", 1);
    const void* destroy_mi = bindings_.class_get_method_from_name(unity_obj_cls, "Destroy", 1);
    const void* ddol_mi = bindings_.class_get_method_from_name(unity_obj_cls, "DontDestroyOnLoad", 1);
    const void* move_go_mi = bindings_.class_get_method_from_name(scene_mgr_cls, "MoveGameObjectToScene", 2);
    const void* get_active_scene_mi = bindings_.class_get_method_from_name(scene_mgr_cls, "GetActiveScene", 0);
    const void* set_active_scene_mi = bindings_.class_get_method_from_name(scene_mgr_cls, "SetActiveScene", 1);
    const void* doc_root_mi = bindings_.class_get_method_from_name(ui_doc_cls, "get_rootVisualElement", 0);
    const void* ve_panel_mi = bindings_.class_get_method_from_name(visual_element_cls, "get_panel", 0);
    if (void* event_base_cls = find_class("UnityEngine.UIElements", "EventBase")) {
        LoadMethodPointer(bindings_.class_get_method_from_name(event_base_cls, "get_eventCategories", 0),
                          bindings_.event_base_get_categories);
        LoadMethodPointer(bindings_.class_get_method_from_name(event_base_cls, "StopImmediatePropagation", 0),
                          bindings_.event_base_stop_immediate);
    }
    bindings_.hidden_panel_allowed_event_classes = {{
        find_class("UnityEngine.UIElements", "BlurEvent"),
        find_class("UnityEngine.UIElements", "FocusOutEvent"),
        find_class("UnityEngine.UIElements", "PointerLeaveEvent"),
        find_class("UnityEngine.UIElements", "MouseLeaveEvent"),
        find_class("UnityEngine.UIElements", "PointerCancelEvent"),
        find_class("UnityEngine.UIElements", "PointerCaptureOutEvent"),
        find_class("UnityEngine.UIElements", "MouseCaptureOutEvent"),
        find_class("UnityEngine.UIElements", "DragLeaveEvent"),
    }};
    const void* debug_log_exc_mi = find_method_with_first_param(unity_debug_cls, "LogException", 1u, system_exception_cls);
    const void* dotween_cap_mi = dotween_cls
        ? bindings_.class_get_method_from_name(dotween_cls, "SetTweensCapacity", 2)
        : nullptr;
    bindings_.operation_canceled_exception_class = find_class("System", "OperationCanceledException");
    bindings_.operation_canceled_exception_ctor = bindings_.operation_canceled_exception_class
        ? bindings_.class_get_method_from_name(bindings_.operation_canceled_exception_class, ".ctor", 0)
        : nullptr;

    LoadMethodPointer(is_alive_mi, bindings_.object_is_alive);
    LoadMethodPointer(set_active_mi, bindings_.game_object_set_active);
    LoadMethodPointer(add_comp_mi, bindings_.game_object_add_component);
    LoadMethodPointer(get_tr_mi, bindings_.game_object_get_transform);
    LoadMethodPointer(
        bindings_.class_get_method_from_name(transform_cls, "get_root", 0),
        bindings_.transform_get_root);
    LoadMethodPointer(get_scene_mi, bindings_.game_object_get_scene);
    LoadMethodPointer(get_layer_mi, bindings_.game_object_get_layer);
    LoadMethodPointer(set_layer_mi, bindings_.game_object_set_layer);
    LoadMethodPointer(get_comps_mi, bindings_.get_components_in_children);
    LoadMethodPointer(comp_go_mi, bindings_.component_get_game_object);
    LoadMethodPointer(
        bindings_.class_get_method_from_name(bindings_.renderer_class, "get_enabled", 0),
        bindings_.renderer_get_enabled);
    LoadMethodPointer(
        bindings_.class_get_method_from_name(bindings_.renderer_class, "set_enabled", 1),
        bindings_.renderer_set_enabled);
    LoadMethodPointer(cam_copy_mi, bindings_.camera_copy_from);
    LoadMethodPointer(cam_tt_mi, bindings_.camera_set_target_texture);
    LoadMethodPointer(cam_mask_mi, bindings_.camera_set_culling_mask);
    LoadMethodPointer(cam_scene_mi, bindings_.camera_set_scene);
    LoadMethodPointer(shader_prop_id_mi, bindings_.shader_property_to_id);
    LoadMethodPointer(shader_float_id_mi, fn_shader_set_global_float_id_);
    LoadMethodPointer(shader_float_name_mi, fn_shader_set_global_float_name_);
    LoadMethodPointer(shader_vec_id_mi, fn_shader_set_global_vector_id_);
    LoadMethodPointer(shader_color_id_mi, fn_shader_set_global_color_id_);
    LoadMethodPointer(shader_mat_id_mi, fn_shader_set_global_matrix_id_);
    LoadMethodPointer(shader_tex_id_mi, fn_shader_set_global_texture_id_);
    LoadMethodPointer(shader_keyword_mi, fn_shader_set_keyword_);
    LoadMethodPointer(shader_freq_sync_mi, fn_shader_frequency_synchronize_);
    LoadMethodPointer(beh_get_en_mi, bindings_.behaviour_get_enabled);
    LoadMethodPointer(beh_en_mi, bindings_.behaviour_set_enabled);
    LoadMethodPointer(destroy_mi, bindings_.object_destroy);
    LoadMethodPointer(ddol_mi, bindings_.object_dont_destroy_on_load);
    LoadMethodPointer(
        bindings_.class_get_method_from_name(unity_obj_cls, "get_hideFlags", 0),
        bindings_.object_get_hide_flags);
    LoadMethodPointer(move_go_mi, bindings_.scene_manager_move_game_object);
    LoadMethodPointer(get_active_scene_mi, bindings_.scene_manager_get_active_scene);
    LoadMethodPointer(set_active_scene_mi, bindings_.scene_manager_set_active_scene);
    fn_app_set_target_frame_rate_ = nullptr;
    if (app_cls != nullptr) {
        LoadMethodPointer(
            bindings_.class_get_method_from_name(app_cls, "get_targetFrameRate", 0),
            bindings_.application_get_target_frame_rate);
        void* set_fps_fn = nullptr;
        if (LoadMethodPointer(
                bindings_.class_get_method_from_name(app_cls, "set_targetFrameRate", 1),
                set_fps_fn) &&
            set_fps_fn != nullptr) {
            std::memcpy(&bindings_.application_set_target_frame_rate, &set_fps_fn,
                        sizeof(bindings_.application_set_target_frame_rate));
            if (AnalyzeSafeX64Prologue(reinterpret_cast<const std::uint8_t*>(set_fps_fn), 16u).stolen_bytes >= 5u) {
                fn_app_set_target_frame_rate_ = set_fps_fn;
            }
        }
    }
    LoadMethodPointer(doc_root_mi, bindings_.document_get_root_element);
    LoadMethodPointer(ve_panel_mi, bindings_.visual_element_get_panel);
    LoadMethodPointer(debug_log_exc_mi, bindings_.debug_log_exception);
    LoadMethodPointer(dotween_cap_mi, bindings_.dotween_set_capacity);

    if (!bindings_.CoreBindingsComplete()) {
        out.detail = "Incomplete core bindings in SecondaryCompositorBootstrap.";
        return out;
    }

    auto resolve_fn = [&](void* cls, const char* name, int argc, void*& out_fn) -> bool {
        const void* mi = bindings_.class_get_method_from_name(cls, name, argc);
        return LoadMethodPointer(mi, out_fn);
    };

    if (!resolve_fn(comp_base_cls, targets_.compositor_awake_method.c_str(), 0, fn_compositor_awake_) ||
        !resolve_fn(bindings_.event_bus_class, targets_.event_bus_network_dispatch_method.c_str(), 4, fn_bus_network_dispatch_) ||
        !resolve_fn(loc_util_cls, targets_.localization_initialize_method.c_str(), 0, fn_loc_init_) ||
        !resolve_fn(dc_module_cls, targets_.data_center_load_method.c_str(), 0, fn_dc_load_data_) ||
        !resolve_fn(dc_module_cls, targets_.data_center_phase_method.c_str(), 1, fn_dc_load_phase_) ||
        !resolve_fn(launcher_conn_cls, "Connect", 0, fn_launcher_connect_) ||
        !resolve_fn(launcher_conn_cls, "Disconnect", 0, fn_launcher_disconnect_) ||
        !resolve_fn(app_cls, "Quit", 0, fn_app_quit_) ||
        !resolve_fn(cam_cls, "get_main", 0, fn_camera_main_) ||
        !resolve_fn(bindings_.game_object_class, "FindGameObjectWithTag", 1, fn_find_with_tag_) ||
        !resolve_fn(scene_mgr_cls, "GetActiveScene", 0, fn_active_scene_) ||
        !resolve_fn(bindings_.game_object_class, "Internal_CreateGameObject", 2, fn_create_game_object_) ||
        !resolve_fn(unity_obj_cls, "Internal_CloneSingle", 1, fn_clone_single_) ||
        !resolve_fn(unity_obj_cls, "Internal_InstantiateSingle", 3, fn_instantiate_single_) ||
        !resolve_fn(unity_obj_cls, "DontDestroyOnLoad", 1, fn_dont_destroy_) ||
        !resolve_fn(ui_layers_cls, targets_.ui_layers_add_view_method.c_str(), 2, fn_ui_layers_add_view_) ||
        !resolve_fn(ui_layers_cls, targets_.ui_layers_init_layers_method.c_str(), 0, fn_ui_layers_init_) ||
        !resolve_fn(carto_cls, targets_.cartography_draw_method.c_str(), 1, fn_cartography_draw_) ||
        !resolve_fn(ui_layers_cls, targets_.ui_layers_hud_visibility_method.c_str(), 1, fn_hud_visibility_) ||
        !resolve_fn(ui_layers_cls, targets_.ui_layers_clear_layers_method.c_str(), 0, fn_ui_layers_clear_) ||
        !resolve_fn(delegate_list_cls, "Add", 1, fn_delegate_list_add_) ||
        !resolve_fn(delegate_list_cls, "Remove", 1, fn_delegate_list_remove_) ||
        !resolve_fn(delegate_list_cls, "Clear", 0, fn_delegate_list_clear_) ||
        !resolve_fn(async_op_ref_base_cls, "InvokeCompletionEvent", 0, fn_async_op_invoke_completion_) ||
        !resolve_fn(tween_mgr_cls, "AddActiveTween", 1, fn_tween_add_active_) ||
        !resolve_fn(tween_mgr_cls, "Despawn", 2, fn_tween_despawn_) ||
        !resolve_fn(tween_cls, "OnTweenCallback", 2, fn_tween_on_callback_) ||
        !resolve_fn(event_dispatcher_cls, "ProcessEvent", 2, fn_event_dispatcher_process_) ||
        !resolve_fn(input_action_state_cls, targets_.input_action_state_dispatch_method.c_str(), 5, fn_input_action_call_listeners_) ||
        !bindings_.actions_manager_player_input_field ||
        !bindings_.player_input_actions_field ||
        !bindings_.input_action_map_asset_field ||
        !resolve_fn(options_cls, targets_.shared_options.service_load_all_method.c_str(), 1, fn_options_load_all_) ||
        !resolve_fn(options_cls, targets_.shared_options.service_account_loaded_method.c_str(), 0, fn_account_options_) ||
        !resolve_fn(options_cls, targets_.shared_options.service_character_entry_method.c_str(), 0, fn_character_entry_) ||
        !resolve_fn(input_cls, targets_.input_assign_method.c_str(), 1, fn_actions_assigned_) ||
        !resolve_fn(selection, "Update", 0, fn_cell_update_) ||
        !resolve_fn(selection, "Remove", 1, fn_cell_remove_) ||
        !resolve_fn(cursor_cls, targets_.cursor_update_method.c_str(), 0, fn_cursor_update_) ||
        !LoadMethodPointer(bindings_.class_get_method_from_name(manager_cls, targets_.action_manager_block_method.c_str(), 1),
                           bindings_.block_actions) ||
        !LoadMethodPointer(bindings_.class_get_method_from_name(manager_cls, targets_.action_manager_unblock_method.c_str(), 1),
                           bindings_.unblock_actions) ||
        !resolve_fn(options_cls, targets_.options_save_all_method.c_str(), 1, fn_options_save_all_) ||
        !resolve_fn(options_cls, targets_.shared_options.service_game_stopped_method.c_str(), 1, fn_options_game_stopped_) ||
        !resolve_fn(options_cls, targets_.shared_options.service_subscribe_after_load_method.c_str(), 2, fn_options_subscribe_after_load_) ||
        !resolve_fn(camera_service_cls, ".ctor", 0, fn_camera_service_ctor_) ||
        !resolve_fn(map_renderer_cls, targets_.map_renderer_load_camera_method.c_str(), 1, fn_map_renderer_load_camera_) ||
        !resolve_fn(map_renderer_cls, targets_.map_renderer_apply_environment_method.c_str(), 0, fn_map_renderer_apply_environment_) ||
        !resolve_fn(entity_manager_cls, targets_.entity_manager_init_method.c_str(), 0, fn_entity_manager_init_) ||
        !resolve_fn(entity_population_cls, targets_.entity_population_populate_method.c_str(), 1, fn_entity_populate_) ||
        !resolve_fn(entity_render_cls, targets_.entity_render_build_entity_method.c_str(), 4, fn_entity_build_) ||
        !resolve_fn(entity_render_cls, targets_.entity_render_build_look_method.c_str(), 3, fn_entity_build_look_) ||
        !resolve_fn(entity_factory_cls, targets_.entity_factory_recycle_method.c_str(), 1, fn_entity_recycle_) ||
        !resolve_fn(entity_visibility_cls, targets_.entity_visibility_check_method.c_str(), 1, fn_entity_visibility_) ||
        !resolve_fn(entity_move_cls, targets_.entity_move_method.c_str(), 2, fn_entity_move_) ||
        !resolve_fn(actor_conv_svc_cls, targets_.actor_converter_init_method.c_str(), 0, fn_actor_converter_init_) ||
        !resolve_fn(actor_conv_svc_cls, targets_.actor_converter_create_typed_method.c_str(), 2, fn_actor_converter_create_typed_) ||
        !resolve_fn(actor_conv_svc_cls, targets_.actor_converter_convert_method.c_str(), 1, fn_actor_converter_convert_) ||
        !resolve_fn(actor_conv_reg_cls, targets_.actor_converter_register_registry_method.c_str(), 1, fn_actor_converter_register_registry_) ||
        !resolve_fn(window_title_cls, targets_.window_title_apply_method.c_str(), 1, fn_window_title_apply_) ||
        !resolve_fn(map_controller_cls, targets_.map_controller_update_method.c_str(), 0, fn_map_controller_update_) ||
        !resolve_fn(floor_element_cls, targets_.floor_element_enable_method.c_str(), 0, fn_floor_element_on_enable_) ||
        !resolve_fn(switch_tp_awaiter_cls, "UnsafeOnCompleted", 1, fn_switch_threadpool_unsafe_) ||
        !resolve_fn(auth_screen_event_cls, ".ctor", 2, fn_auth_screen_ctor_) ||
        !resolve_fn(console_service_cls, "Reset", 0, fn_console_service_reset_) ||
        !resolve_fn(audio_master_cls, targets_.audio_master_start_method.c_str(), 0, fn_audio_master_start_) ||
        !resolve_fn(vfx_sound_events_cls, targets_.vfx_sound_update_method.c_str(), 0, fn_vfx_sound_update_) ||
        !resolve_fn(fight_input_checker_cls, targets_.fight_input_update_method.c_str(), 0, fn_fight_input_checker_update_) ||
        bindings_.action_invoke_mi == nullptr) {
        out.detail = "Failed to resolve one or more target detour method pointers.";
        return out;
    }

    fn_window_focus_bring_to_front_ = nullptr;
    if (!targets_.window_focus_bring_to_front.owner.empty() &&
        !targets_.window_focus_bring_to_front.field.empty()) {
        if (void* focus_cls = owner_class(targets_.window_focus_bring_to_front)) {
            void* candidate = nullptr;
            if (resolve_fn(focus_cls, targets_.window_focus_bring_to_front.field.c_str(), 0, candidate) &&
                candidate != nullptr &&
                AnalyzeSafeX64Prologue(reinterpret_cast<const std::uint8_t*>(candidate), 16u).stolen_bytes >= 5u) {
                fn_window_focus_bring_to_front_ = candidate;
            }
        }
    }

    fn_options_tab_init_ = nullptr;
    bindings_.option_tab_is_visual_element = false;
    if (void* option_tab_cls = find_class("Core.UILogic.Config", "OptionTabUi")) {
        bindings_.option_tab_is_visual_element =
            bindings_.class_is_assignable_from(visual_element_cls, option_tab_cls);
        void* candidate = nullptr;
        if (resolve_fn(option_tab_cls, "Init", 3, candidate) && candidate != nullptr &&
            AnalyzeSafeX64Prologue(reinterpret_cast<const std::uint8_t*>(candidate), 16u).stolen_bytes >= 5u) {
            fn_options_tab_init_ = candidate;
        }
    }

    // Resolve public DofusCursor controls so tab switches clear stale cursor layers cleanly
    // and background accounts cannot mutate the shared OS cursor.
    bindings_.cursor_layer_enum_class = find_class("Core.UILogic", "CursorLayerEnum");
    bindings_.dofus_cursor_set_lock_state = nullptr;
    bindings_.dofus_cursor_enable_layers = nullptr;
    fn_dofus_cursor_set_ = nullptr;
    fn_dofus_cursor_remove_ = nullptr;
    if (void* dofus_cursor_cls = find_class("Core.UILogic", "DofusCursor")) {
        LoadMethodPointer(bindings_.class_get_method_from_name(dofus_cursor_cls, "SetLockState", 1),
                          bindings_.dofus_cursor_set_lock_state);
        LoadMethodPointer(bindings_.class_get_method_from_name(dofus_cursor_cls, "EnableLayers", 2),
                          bindings_.dofus_cursor_enable_layers);
        if (bindings_.cursor_layer_enum_class != nullptr) {
            constexpr const char* kLayerNames[4] = {"Map", "Interactive", "Frustum", "UI"};
            for (std::size_t i = 0u; i < 4u; ++i) {
                if (void* f = class_get_field(bindings_.cursor_layer_enum_class, kLayerNames[i])) {
                    std::int32_t val = static_cast<std::int32_t>(i);
                    bindings_.field_static_get_value(f, &val);
                    bindings_.cursor_layer_values[i] = val;
                }
            }
        }
        auto resolve_safe_cursor_fn = [&](const char* name, int argc, void*& out_fn) {
            void* candidate = nullptr;
            if (resolve_fn(dofus_cursor_cls, name, argc, candidate) && candidate != nullptr &&
                AnalyzeSafeX64Prologue(reinterpret_cast<const std::uint8_t*>(candidate), 16u).stolen_bytes >= 5u) {
                out_fn = candidate;
            }
        };
        resolve_safe_cursor_fn("SetCursor", 4, fn_dofus_cursor_set_);
        resolve_safe_cursor_fn("RemoveCursor", 2, fn_dofus_cursor_remove_);
    }

    fn_panel_tick_scheduling_ = nullptr;
    fn_panel_update_for_repaint_ = nullptr;
    fn_panel_repaint_ = nullptr;
    if (void* ui_panel_cls = find_class("UnityEngine.UIElements", "Panel")) {
        auto resolve_safe_panel_fn = [&](const char* name, int argc, void*& out_fn) {
            void* candidate = nullptr;
            if (resolve_fn(ui_panel_cls, name, argc, candidate) && candidate != nullptr &&
                AnalyzeSafeX64Prologue(reinterpret_cast<const std::uint8_t*>(candidate), 16u).stolen_bytes >= 5u) {
                out_fn = candidate;
            }
        };
        resolve_safe_panel_fn("TickSchedulingUpdaters", 0, fn_panel_tick_scheduling_);
        resolve_safe_panel_fn("UpdateForRepaint", 0, fn_panel_update_for_repaint_);
        resolve_safe_panel_fn("Repaint", 1, fn_panel_repaint_);
    }

    // Resolve WaitForReloginToken state machine on the connection frame (zero hardcoded d__N or offsets).
    bindings_.connection_bus_field = connection_cls
        ? class_get_field(connection_cls, targets_.connection_bus_field.c_str())
        : nullptr;
    fn_relogin_token_wait_ = nullptr;
    bindings_.relogin_sm_offsets_valid = false;
    if (connection_cls && bindings_.connection_bus_field) {
        void* relogin_sm_cls = nullptr;
        void* relogin_iter = nullptr;
        bool ambiguous = false;
        constexpr char kReloginPrefix[] = "<WaitForReloginToken>d__";
        while (void* nested = bindings_.class_get_nested_types(connection_cls, &relogin_iter)) {
            const char* nname = bindings_.class_get_name(nested);
            if (!nname || std::strncmp(nname, kReloginPrefix, sizeof(kReloginPrefix) - 1u) != 0) {
                continue;
            }
            if (relogin_sm_cls != nullptr) {
                ambiguous = true;
                break;
            }
            relogin_sm_cls = nested;
        }
        if (relogin_sm_cls != nullptr && !ambiguous) {
            void* state_f = class_get_field(relogin_sm_cls, "<>1__state");
            void* this_f = class_get_field(relogin_sm_cls, "<>4__this");
            void* elapsed_f = nullptr;
            void* f_iter = nullptr;
            while (void* f = bindings_.class_get_fields(relogin_sm_cls, &f_iter)) {
                const char* fname = bindings_.field_get_name(f);
                if (fname && std::strncmp(fname, "<elapsed>5__", 12u) == 0) {
                    if (elapsed_f != nullptr) {
                        elapsed_f = nullptr;
                        break;
                    }
                    elapsed_f = f;
                }
            }
            if (state_f && this_f && elapsed_f &&
                resolve_fn(relogin_sm_cls, "MoveNext", 0, fn_relogin_token_wait_)) {
                const bool is_vt = bindings_.class_is_valuetype(relogin_sm_cls);
                bindings_.relogin_sm_state_offset =
                    ComputeStateMachineThisOffset(field_get_offset(state_f), is_vt);
                bindings_.relogin_sm_this_offset =
                    ComputeStateMachineThisOffset(field_get_offset(this_f), is_vt);
                bindings_.relogin_sm_elapsed_offset =
                    ComputeStateMachineThisOffset(field_get_offset(elapsed_f), is_vt);
                bindings_.relogin_sm_offsets_valid = true;
            }
        }
    }
    if (!bindings_.relogin_sm_offsets_valid || fn_relogin_token_wait_ == nullptr) {
        out.detail = "Failed to resolve WaitForReloginToken state machine layout.";
        return out;
    }

    // Resolve ConsoleService's QuantumConsole and EventBus fields by type (zero hardcoded offsets).
    bindings_.console_service_console_field = FindUniqueInstanceField(console_service_cls, quantum_console_cls);
    if (bindings_.console_service_console_field == nullptr) {
        out.detail = "Failed to resolve ConsoleService QuantumConsole field.";
        return out;
    }
    bindings_.console_service_bus_field = nullptr;
    {
        void* bus_field_match = nullptr;
        void* iter = nullptr;
        bool ambiguous = false;
        while (void* field = bindings_.class_get_fields(console_service_cls, &iter)) {
            if (bindings_.field_get_flags(field) & 0x0010) continue;
            const void* ftype = bindings_.field_get_type(field);
            void* fcls = ftype ? bindings_.class_from_type(ftype) : nullptr;
            if (!fcls || fcls == bindings_.system_object_class) continue;
            if (!bindings_.class_is_assignable_from(fcls, bindings_.event_bus_class)) continue;
            if (bus_field_match != nullptr) {
                ambiguous = true;
                break;
            }
            bus_field_match = field;
        }
        if (!ambiguous) {
            bindings_.console_service_bus_field = bus_field_match;
        }
    }

    bindings_.audio_master_is_master_field =
        class_get_field(audio_master_cls, targets_.audio_master_is_master_field.c_str());
    if (bindings_.audio_master_is_master_field == nullptr) {
        out.detail = "Failed to resolve AudioMaster isMaster field.";
        return out;
    }

    // The catalog identifies the generated type. Verify its enclosing owner here.
    fn_animated_sound_trigger_ = nullptr;
    bindings_.animated_sound_sm_this_field = nullptr;
    bindings_.animated_sound_sm_is_valuetype = false;
    bindings_.animated_sound_sm_this_offset = 0u;
    {
        void* anim_sound_sm_cls = nullptr;
        void* anim_iter = nullptr;
        bool ambiguous = false;
        while (void* nested = bindings_.class_get_nested_types(animated_entity_cls, &anim_iter)) {
            const char* nname = bindings_.class_get_name(nested);
            if (!nname || targets_.animated_sound_state_machine_type != nname) {
                continue;
            }
            if (anim_sound_sm_cls != nullptr) {
                ambiguous = true;
                break;
            }
            anim_sound_sm_cls = nested;
        }
        if (anim_sound_sm_cls != nullptr && !ambiguous) {
            void* this_f = class_get_field(anim_sound_sm_cls, "<>4__this");
            if (this_f != nullptr &&
                resolve_fn(anim_sound_sm_cls, "MoveNext", 0, fn_animated_sound_trigger_)) {
                const bool is_vt = bindings_.class_is_valuetype(anim_sound_sm_cls);
                bindings_.animated_sound_sm_this_field = this_f;
                bindings_.animated_sound_sm_is_valuetype = is_vt;
                bindings_.animated_sound_sm_this_offset =
                    ComputeStateMachineThisOffset(field_get_offset(this_f), is_vt);
            }
        }
    }
    if (fn_animated_sound_trigger_ == nullptr) {
        out.detail = "Failed to resolve Animated DoTriggerAnimationSoundEvent state machine.";
        return out;
    }

    BindingsDiscoveryContext discovery_ctx{};
    discovery_ctx.assemblies = assemblies;
    discovery_ctx.asm_count = asm_count;
    discovery_ctx.assembly_get_image = assembly_get_image;
    discovery_ctx.class_from_name = class_from_name;
    discovery_ctx.image_get_class_count = image_get_class_count;
    discovery_ctx.image_get_class = image_get_class;
    discovery_ctx.class_get_parent = class_get_parent;
    discovery_ctx.class_get_field = class_get_field;
    discovery_ctx.field_get_offset = field_get_offset;
    discovery_ctx.class_get_methods = class_get_methods;
    discovery_ctx.method_get_name = method_get_name;
    discovery_ctx.method_get_param_count = method_get_param_count;
    discovery_ctx.method_get_param = method_get_param;
    discovery_ctx.method_is_generic = method_is_generic;
    discovery_ctx.method_get_object = method_get_object;
    discovery_ctx.method_get_from_reflection = method_get_from_reflection;
    discovery_ctx.class_from_system_type = class_from_system_type;
    discovery_ctx.animated_entity_cls = animated_entity_cls;
    discovery_ctx.entity_population_cls = entity_population_cls;
    discovery_ctx.unity_obj_cls = unity_obj_cls;
    discovery_ctx.system_type_cls = system_type_cls;
    discovery_ctx.unitask_ext_cls = unitask_ext_cls;
    discovery_ctx.unitask_void_builder_cls = unitask_void_builder_cls;
    discovery_ctx.unitask_builder_cls = unitask_builder_cls;
    discovery_ctx.unitask_void_runner_def = unitask_void_runner_def;
    discovery_ctx.unitask_runner_def = unitask_runner_def;
    discovery_ctx.unitask_t_runner_def = unitask_t_runner_def;
    discovery_ctx.switch_tp_awaiter_cls = switch_tp_awaiter_cls;
    discovery_ctx.boolean_type = boolean_type;
    discovery_ctx.preview_engine_cls = preview_engine_cls;
    discovery_ctx.carto_cls = carto_cls;
    discovery_ctx.map_bus_type = map_bus_type;
    discovery_ctx.minimap_view_cls = map.view_class;
    discovery_ctx.comp_base_cls = comp_base_cls;
    discovery_ctx.map_service_cls = map_service_cls;
    discovery_ctx.map_service_bus_field = map_service_bus_field;
    discovery_ctx.map_renderer_cls = map_renderer_cls;
    discovery_ctx.camera_service_cls = camera_service_cls;
    discovery_ctx.renderer_contract = renderer_contract;
    discovery_ctx.cells_contract = cells_contract;
    discovery_ctx.visual_element_cls = visual_element_cls;
    (void)ResolveOptionalFeaturesAndStateMachines(discovery_ctx, out);
    return out;
#else
    out.detail = "SecondaryCompositorBootstrap native resolution requires Windows x64.";
    return out;
#endif
}

}  // namespace single_window::adapters::sessions::dofus
