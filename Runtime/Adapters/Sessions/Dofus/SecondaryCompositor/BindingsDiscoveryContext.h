#pragma once

#include <cstddef>
#include <cstdint>

namespace single_window::adapters::sessions::dofus {

struct BindingsDiscoveryContext {
    const void** assemblies = nullptr;
    std::size_t asm_count = 0u;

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
    const void* (*method_get_param)(const void*, std::uint32_t) = nullptr;
    bool (*method_is_generic)(const void*) = nullptr;
    void* (*method_get_object)(const void*, void*) = nullptr;
    const void* (*method_get_from_reflection)(void*) = nullptr;
    void* (*class_from_system_type)(void*) = nullptr;

    void* animated_entity_cls = nullptr;
    void* entity_population_cls = nullptr;
    void* unity_obj_cls = nullptr;
    void* system_type_cls = nullptr;
    void* unitask_ext_cls = nullptr;
    void* unitask_void_builder_cls = nullptr;
    void* unitask_builder_cls = nullptr;
    void* unitask_void_runner_def = nullptr;
    void* unitask_runner_def = nullptr;
    void* unitask_t_runner_def = nullptr;
    void* switch_tp_awaiter_cls = nullptr;
    void* boolean_type = nullptr;
    void* preview_engine_cls = nullptr;
    void* carto_cls = nullptr;
    void* map_bus_type = nullptr;
    void* minimap_view_cls = nullptr;
    void* comp_base_cls = nullptr;
    void* map_service_cls = nullptr;
    void* map_service_bus_field = nullptr;
    void* map_renderer_cls = nullptr;
    void* camera_service_cls = nullptr;
    void* renderer_contract = nullptr;
    void* cells_contract = nullptr;
    void* visual_element_cls = nullptr;
};

}  // namespace single_window::adapters::sessions::dofus
