#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "Runtime/Core/Sessions/SpriteCacheEvictionPolicy.h"

namespace single_window::adapters::sessions::dofus {

struct UiMemoryCleanupStats {
    bool bound = false;
    std::size_t visual_element_dicts = 0u;
    bool sprite_cache_ready = false;
    bool sprite_inspector_ready = false;
    bool addressables_release_ready = false;
    std::uint64_t closed_panel_ve_removed = 0u;
    std::uint64_t sprite_keys_evicted = 0u;
    std::uint64_t sprite_handles_released = 0u;
    std::uint64_t sprite_releases_blocked = 0u;
    std::int32_t last_sprite_cache_count = -1;
};

// Reclaims closed-session VisualElement keys from static UI dictionaries and safely evicts
// long-unused UI sprites from the client's sprite cache via validated Addressables handles.
// Zero hardcoded obfuscated type names: the UI tracker type name comes from the versioned profile.
class UiMemoryCleanupAdapter final {
public:
    UiMemoryCleanupAdapter() = default;
    ~UiMemoryCleanupAdapter() = default;

    UiMemoryCleanupAdapter(const UiMemoryCleanupAdapter&) = delete;
    UiMemoryCleanupAdapter& operator=(const UiMemoryCleanupAdapter&) = delete;

    bool Bind(void* game_assembly_module,
              const std::string& ui_tracker_namespace,
              const std::string& ui_tracker_type) noexcept;
    void Reset() noexcept;

    // Removes all VisualElement keys whose panel matches closed_panel from tracked static dicts.
    std::uint32_t PurgeClosedPanelVisualElements(void* closed_panel) noexcept;

    // Resolves a UIDocument GC handle and purges its panel's VisualElement keys from tracked static dicts.
    std::uint32_t PurgeClosedDocumentHandleVisualElements(std::uintptr_t ui_document_gchandle) noexcept;

    // Periodically sweeps long-unused cached sprites while preserving all sprites referenced by
    // live UIDocuments (passed as GC handles), detached cached UI subtrees, active Scene SpriteRenderers,
    // and in-flight loads.
    std::uint32_t SweepSpriteCacheIfDue(
        std::uint64_t now_ms,
        const std::vector<std::uintptr_t>& active_document_gchandles,
        const std::vector<std::int32_t>& active_scene_handles,
        std::size_t active_sessions,
        bool immediate = false) noexcept;

    const UiMemoryCleanupStats& Stats() const noexcept { return stats_; }

private:
    friend struct UiMemoryCleanupAdapterProbe;

    struct VisualElementDictInfo {
        void* field_ptr = nullptr;
        void* entries_field = nullptr;
        void* count_field = nullptr;
        std::int32_t entry_stride = 0;
        std::size_t hash_offset = 0u;
        std::size_t key_offset = 0u;
        const void* remove_method = nullptr;
    };

    struct SpriteCacheInfo {
        void* field_ptr = nullptr;
        void* entries_field = nullptr;
        void* count_field = nullptr;
        void* free_count_field = nullptr;
        void* key_class = nullptr;
        std::int32_t entry_stride = 0;
        std::int32_t key_size = 0;
        std::size_t hash_offset = 0u;
        std::size_t key_offset = 0u;
        std::size_t value_offset = 0u;
        std::size_t key_item1_offset = 0u;
        bool has_key_item1 = false;
        const void* remove_method = nullptr;
    };

    struct InFlightSpriteDictInfo {
        void* field_ptr = nullptr;
        void* entries_field = nullptr;
        void* count_field = nullptr;
        std::int32_t entry_stride = 0;
        std::size_t hash_offset = 0u;
        std::size_t key_offset = 0u;
    };

    struct SpriteInspector {
        void* ve_children_field = nullptr;
        void* ve_parent_field = nullptr;
        void* children_items_field = nullptr;
        void* children_size_field = nullptr;
        std::size_t ve_visual_data_ref_offset = 0u;
        std::size_t ref_visual_data_sprite_offset = 0u;
        bool direct_style_ready = false;
        void* ve_inline_style_field = nullptr;
        void* inline_values_managed_field = nullptr;
        void* svm_items_field = nullptr;
        void* svm_size_field = nullptr;
        std::int32_t svm_stride = 0;
        std::size_t svm_value_offset = 0u;
        bool inline_style_ready = false;
        void* ui_image_class = nullptr;
        void* ui_image_sprite_field = nullptr;
        void* sprite_renderer_type_obj = nullptr;
        void* (*sprite_renderer_get_sprite)(void*, const void*) = nullptr;
    };

    struct AddressablesInfo {
        void* instance_field = nullptr;
        void* res_to_handle_field = nullptr;
        void* entries_field = nullptr;
        void* count_field = nullptr;
        std::int32_t entry_stride = 0;
        std::size_t hash_offset = 0u;
        std::size_t key_offset = 0u;
        std::size_t value_offset = 0u;
        std::int32_t value_size = 0;
        std::size_t op_offset = 0u;
        std::size_t version_offset = 0u;
        const void* release_handle_method = nullptr;
        // Cached IAsyncOperation field metadata
        void* cached_op_class = nullptr;
        void* op_version_field = nullptr;
        void* op_ref_count_field = nullptr;
    };

    struct ResolvedSpriteHandle {
        void* owner = nullptr;
        alignas(8) std::uint8_t value[64]{};
    };

    void* ResolveAddressablesOwner(void*& out_dict) const noexcept;
    bool ValidateAndExtractSpriteHandle(void* sprite_obj, ResolvedSpriteHandle& out_handle) noexcept;
    bool ReleaseSpriteHandle(const ResolvedSpriteHandle& handle) const noexcept;
    void CollectVisualElementSprites(void* ve, std::vector<void*>& out_sprites) const;
    bool CollectUiTreeSprites(void* root, std::vector<void*>& out_sprites,
                              std::size_t& visited, std::size_t max_nodes) const;
    void CollectSceneSprites(std::int32_t scene_handle, std::vector<void*>& out_sprites) const;
    bool ReadManagedString(void* str_obj, std::wstring& out) const;

    // IL2CPP runtime exports
    void* (*domain_get_)() = nullptr;
    const void** (*domain_get_assemblies_)(const void*, std::size_t*) = nullptr;
    const void* (*assembly_get_image_)(const void*) = nullptr;
    void* (*class_from_name_)(const void*, const char*, const char*) = nullptr;
    const char* (*class_get_name_)(void*) = nullptr;
    void* (*class_get_fields_)(void*, void**) = nullptr;
    void* (*class_get_field_from_name_)(void*, const char*) = nullptr;
    const void* (*class_get_methods_)(void*, void**) = nullptr;
    const void* (*class_get_method_from_name_)(void*, const char*, int) = nullptr;
    void* (*class_from_type_)(const void*) = nullptr;
    void* (*class_get_element_class_)(void*) = nullptr;
    const void* (*class_get_type_)(void*) = nullptr;
    void* (*type_get_object_)(const void*) = nullptr;
    bool (*class_is_subclass_of_)(void*, void*, bool) = nullptr;
    bool (*class_is_valuetype_)(void*) = nullptr;
    std::int32_t (*class_value_size_)(void*, std::uint32_t*) = nullptr;
    std::int32_t (*class_array_element_size_)(const void*) = nullptr;
    int (*field_get_flags_)(const void*) = nullptr;
    const void* (*field_get_type_)(const void*) = nullptr;
    std::size_t (*field_get_offset_)(const void*) = nullptr;
    void (*field_get_value_)(void*, void*, void*) = nullptr;
    void (*field_static_get_value_)(void*, void*) = nullptr;
    const char* (*method_get_name_)(const void*) = nullptr;
    std::uint32_t (*method_get_param_count_)(const void*) = nullptr;
    const void* (*method_get_param_)(const void*, std::uint32_t) = nullptr;
    bool (*method_is_generic_)(const void*) = nullptr;
    void* (*object_get_class_)(void*) = nullptr;
    void* (*object_unbox_)(void*) = nullptr;
    void* (*runtime_invoke_)(const void*, void*, void**, void**) = nullptr;
    std::uint32_t (*array_length_)(void*) = nullptr;
    std::uint32_t (*array_header_size_)() = nullptr;
    std::int32_t (*string_length_)(void*) = nullptr;
    const wchar_t* (*string_chars_)(void*) = nullptr;
    void* (*gchandle_get_target_)(std::uintptr_t) = nullptr;
    std::uint32_t array_header_bytes_ = 0u;

    // Unity public helpers
    void* (*ve_get_panel_)(void*, const void*) = nullptr;
    void* (*doc_get_root_)(void*, const void*) = nullptr;
    bool (*object_is_alive_)(void*, const void*) = nullptr;
    void* (*get_components_in_children_)(void*, void*, bool, const void*) = nullptr;
    bool (*scene_is_valid_)(std::int32_t*, const void*) = nullptr;
    bool (*scene_is_loaded_)(std::int32_t*, const void*) = nullptr;
    void* (*scene_get_root_game_objects_)(std::int32_t*, const void*) = nullptr;

    std::vector<VisualElementDictInfo> ve_dicts_{};
    SpriteCacheInfo sprite_cache_{};
    std::vector<InFlightSpriteDictInfo> inflight_sprite_dicts_{};
    SpriteInspector inspector_{};
    AddressablesInfo addr_{};

    std::uint64_t next_sprite_sweep_ms_ = 0u;
    core::sessions::UnusedSpriteTracker unused_tracker_{};
    UiMemoryCleanupStats stats_{};
};

}  // namespace single_window::adapters::sessions::dofus
