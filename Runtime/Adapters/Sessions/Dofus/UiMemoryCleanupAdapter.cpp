#include "Runtime/Adapters/Sessions/Dofus/UiMemoryCleanupAdapter.h"

#include <algorithm>
#include <cstring>
#include <unordered_set>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace single_window::adapters::sessions::dofus {

namespace {

constexpr int kFieldAttrStatic = 0x10;
constexpr int kFieldAttrConst = 0x40;

template <typename Fn>
void ResolveExport(void* module_handle, const char* name, Fn& out) noexcept {
    out = nullptr;
#ifdef _WIN32
    if (!module_handle || !name) return;
    if (FARPROC p = GetProcAddress(static_cast<HMODULE>(module_handle), name)) {
        std::memcpy(&out, &p, sizeof(out));
    }
#else
    (void)module_handle;
    (void)name;
#endif
}

template <typename Fn>
bool LoadMethodPtr(const void* mi, Fn& out) noexcept {
    out = nullptr;
    if (!mi) return false;
    void* raw = nullptr;
    std::memcpy(&raw, mi, sizeof(raw));
    if (!raw) return false;
    std::memcpy(&out, &raw, sizeof(out));
    return true;
}

}  // namespace

void UiMemoryCleanupAdapter::Reset() noexcept {
    ve_dicts_.clear();
    sprite_cache_ = {};
    inflight_sprite_dicts_.clear();
    inspector_ = {};
    addr_ = {};
    next_sprite_sweep_ms_ = 0u;
    unused_tracker_.Reset();
    stats_ = {};
}

bool UiMemoryCleanupAdapter::Bind(
    void* game_assembly_module,
    const std::string& ui_tracker_namespace,
    const std::string& ui_tracker_type) noexcept {
    Reset();
#if defined(_WIN32) && defined(_M_X64)
    if (!game_assembly_module) return false;

    ResolveExport(game_assembly_module, "il2cpp_domain_get", domain_get_);
    ResolveExport(game_assembly_module, "il2cpp_domain_get_assemblies", domain_get_assemblies_);
    ResolveExport(game_assembly_module, "il2cpp_assembly_get_image", assembly_get_image_);
    ResolveExport(game_assembly_module, "il2cpp_class_from_name", class_from_name_);
    ResolveExport(game_assembly_module, "il2cpp_class_get_name", class_get_name_);
    ResolveExport(game_assembly_module, "il2cpp_class_get_fields", class_get_fields_);
    ResolveExport(game_assembly_module, "il2cpp_class_get_field_from_name", class_get_field_from_name_);
    ResolveExport(game_assembly_module, "il2cpp_class_get_methods", class_get_methods_);
    ResolveExport(game_assembly_module, "il2cpp_class_get_method_from_name", class_get_method_from_name_);
    ResolveExport(game_assembly_module, "il2cpp_class_from_type", class_from_type_);
    ResolveExport(game_assembly_module, "il2cpp_class_get_element_class", class_get_element_class_);
    ResolveExport(game_assembly_module, "il2cpp_class_get_type", class_get_type_);
    ResolveExport(game_assembly_module, "il2cpp_type_get_object", type_get_object_);
    ResolveExport(game_assembly_module, "il2cpp_class_is_subclass_of", class_is_subclass_of_);
    ResolveExport(game_assembly_module, "il2cpp_class_is_valuetype", class_is_valuetype_);
    ResolveExport(game_assembly_module, "il2cpp_class_value_size", class_value_size_);
    ResolveExport(game_assembly_module, "il2cpp_class_array_element_size", class_array_element_size_);
    ResolveExport(game_assembly_module, "il2cpp_field_get_flags", field_get_flags_);
    ResolveExport(game_assembly_module, "il2cpp_field_get_type", field_get_type_);
    ResolveExport(game_assembly_module, "il2cpp_field_get_offset", field_get_offset_);
    ResolveExport(game_assembly_module, "il2cpp_field_get_value", field_get_value_);
    ResolveExport(game_assembly_module, "il2cpp_field_static_get_value", field_static_get_value_);
    ResolveExport(game_assembly_module, "il2cpp_method_get_name", method_get_name_);
    ResolveExport(game_assembly_module, "il2cpp_method_get_param_count", method_get_param_count_);
    ResolveExport(game_assembly_module, "il2cpp_method_get_param", method_get_param_);
    ResolveExport(game_assembly_module, "il2cpp_method_is_generic", method_is_generic_);
    ResolveExport(game_assembly_module, "il2cpp_object_get_class", object_get_class_);
    ResolveExport(game_assembly_module, "il2cpp_object_unbox", object_unbox_);
    ResolveExport(game_assembly_module, "il2cpp_runtime_invoke", runtime_invoke_);
    ResolveExport(game_assembly_module, "il2cpp_array_length", array_length_);
    ResolveExport(game_assembly_module, "il2cpp_array_object_header_size", array_header_size_);
    ResolveExport(game_assembly_module, "il2cpp_string_length", string_length_);
    ResolveExport(game_assembly_module, "il2cpp_string_chars", string_chars_);
    ResolveExport(game_assembly_module, "il2cpp_gchandle_get_target", gchandle_get_target_);

    if (!domain_get_ || !domain_get_assemblies_ || !assembly_get_image_ || !class_from_name_ ||
        !class_get_name_ || !class_get_fields_ || !class_get_field_from_name_ || !class_get_methods_ ||
        !class_get_method_from_name_ || !class_from_type_ || !class_get_element_class_ ||
        !class_get_type_ || !type_get_object_ || !class_is_subclass_of_ || !class_is_valuetype_ ||
        !class_value_size_ || !class_array_element_size_ || !field_get_flags_ || !field_get_type_ ||
        !field_get_offset_ || !field_get_value_ || !field_static_get_value_ || !method_get_name_ ||
        !method_get_param_count_ || !method_get_param_ || !object_get_class_ || !object_unbox_ ||
        !runtime_invoke_ || !array_length_ || !array_header_size_ || !string_length_ || !string_chars_) {
        return false;
    }
    array_header_bytes_ = array_header_size_();
    if (array_header_bytes_ < 16u) return false;

    void* domain = domain_get_();
    std::size_t asm_count = 0u;
    const void** asms = domain ? domain_get_assemblies_(domain, &asm_count) : nullptr;
    if (!asms || asm_count == 0u) return false;

    auto find_class = [&](const char* ns, const char* name) -> void* {
        if (!name || !name[0]) return nullptr;
        const char* safe_ns = ns ? ns : "";
        for (std::size_t i = 0u; i < asm_count; ++i) {
            const void* img = assembly_get_image_(asms[i]);
            if (img) {
                if (void* cls = class_from_name_(img, safe_ns, name)) return cls;
            }
        }
        return nullptr;
    };

    void* ve_cls = find_class("UnityEngine.UIElements", "VisualElement");
    void* doc_cls = find_class("UnityEngine.UIElements", "UIDocument");
    void* obj_cls = find_class("UnityEngine", "Object");
    void* go_cls = find_class("UnityEngine", "GameObject");
    void* scene_cls = find_class("UnityEngine.SceneManagement", "Scene");
    void* sprite_cls = find_class("UnityEngine", "Sprite");
    if (!ve_cls || !doc_cls || !obj_cls) return false;

    LoadMethodPtr(class_get_method_from_name_(ve_cls, "get_panel", 0), ve_get_panel_);
    LoadMethodPtr(class_get_method_from_name_(doc_cls, "get_rootVisualElement", 0), doc_get_root_);
    LoadMethodPtr(class_get_method_from_name_(obj_cls, "IsNativeObjectAlive", 1), object_is_alive_);
    if (go_cls) {
        LoadMethodPtr(class_get_method_from_name_(go_cls, "GetComponentsInChildren", 2), get_components_in_children_);
    }
    if (scene_cls) {
        LoadMethodPtr(class_get_method_from_name_(scene_cls, "IsValid", 0), scene_is_valid_);
        LoadMethodPtr(class_get_method_from_name_(scene_cls, "get_isLoaded", 0), scene_is_loaded_);
        LoadMethodPtr(class_get_method_from_name_(scene_cls, "GetRootGameObjects", 0), scene_get_root_game_objects_);
    }

    auto scan_ve_dicts = [&](void* cls) {
        if (!cls) return;
        void* iter = nullptr;
        while (void* f = class_get_fields_(cls, &iter)) {
            const int flags = field_get_flags_(f);
            if (!(flags & kFieldAttrStatic) || (flags & kFieldAttrConst)) continue;
            const void* ft = field_get_type_(f);
            void* fcls = ft ? class_from_type_(ft) : nullptr;
            if (!fcls) continue;
            void* f_entries = class_get_field_from_name_(fcls, "_entries");
            void* f_count = class_get_field_from_name_(fcls, "_count");
            const void* m_remove = class_get_method_from_name_(fcls, "Remove", 1);
            void* tab_cls = f_entries ? class_from_type_(field_get_type_(f_entries)) : nullptr;
            void* ent_cls = tab_cls ? class_get_element_class_(tab_cls) : nullptr;
            void* f_hash = ent_cls ? class_get_field_from_name_(ent_cls, "hashCode") : nullptr;
            void* f_key = ent_cls ? class_get_field_from_name_(ent_cls, "key") : nullptr;
            void* key_cls = f_key ? class_from_type_(field_get_type_(f_key)) : nullptr;
            if (!f_entries || !f_count || !m_remove || !ent_cls || !f_hash || !f_key || key_cls != ve_cls) {
                continue;
            }
            const std::size_t off_h = field_get_offset_(f_hash);
            const std::size_t off_k = field_get_offset_(f_key);
            const std::int32_t stride = class_array_element_size_(ent_cls);
            if (off_h >= 16u && off_k >= 16u && stride > 0) {
                ve_dicts_.push_back({f, f_entries, f_count, stride, off_h - 16u, off_k - 16u, m_remove});
            }
        }
    };

    void* tracker_cls = find_class(ui_tracker_namespace.c_str(), ui_tracker_type.c_str());
    scan_ve_dicts(tracker_cls);
    scan_ve_dicts(find_class("Core.UILogic", "DofusCursor"));
    scan_ve_dicts(find_class("Core.UILogic.TradeCenter", "ItemDetails"));
    scan_ve_dicts(find_class("Core.UILogic.InfiniteDream", "MapRoomData"));
    scan_ve_dicts(find_class("Core.UILogic.Grimoire.AchievementItems", "AchievementItem"));

    // Resolve static sprite cache and in-flight sprite load dicts on the profile-supplied tracker class.
    if (tracker_cls && sprite_cls) {
        void* iter = nullptr;
        while (void* f = class_get_fields_(tracker_cls, &iter)) {
            const int flags = field_get_flags_(f);
            if (!(flags & kFieldAttrStatic) || (flags & kFieldAttrConst)) continue;
            const void* ft = field_get_type_(f);
            void* fcls = ft ? class_from_type_(ft) : nullptr;
            if (!fcls) continue;
            void* f_entries = class_get_field_from_name_(fcls, "_entries");
            void* f_count = class_get_field_from_name_(fcls, "_count");
            void* f_free = class_get_field_from_name_(fcls, "_freeCount");
            const void* m_remove = class_get_method_from_name_(fcls, "Remove", 1);
            void* tab_cls = f_entries ? class_from_type_(field_get_type_(f_entries)) : nullptr;
            void* ent_cls = tab_cls ? class_get_element_class_(tab_cls) : nullptr;
            void* f_hash = ent_cls ? class_get_field_from_name_(ent_cls, "hashCode") : nullptr;
            void* f_key = ent_cls ? class_get_field_from_name_(ent_cls, "key") : nullptr;
            void* f_val = ent_cls ? class_get_field_from_name_(ent_cls, "value") : nullptr;
            void* key_cls = f_key ? class_from_type_(field_get_type_(f_key)) : nullptr;
            void* val_cls = f_val ? class_from_type_(field_get_type_(f_val)) : nullptr;
            if (!f_entries || !f_count || !m_remove || !ent_cls || !f_hash || !f_key || !f_val ||
                !key_cls || val_cls != sprite_cls || !class_is_valuetype_(key_cls)) {
                continue;
            }
            const std::size_t off_h = field_get_offset_(f_hash);
            const std::size_t off_k = field_get_offset_(f_key);
            const std::size_t off_v = field_get_offset_(f_val);
            const std::int32_t stride = class_array_element_size_(ent_cls);
            std::uint32_t align = 0u;
            const std::int32_t key_sz = class_value_size_(key_cls, &align);
            if (off_h >= 16u && off_k >= 16u && off_v >= 16u && stride > 0 && key_sz > 0 && key_sz <= 32 &&
                static_cast<std::int32_t>((off_k - 16u) + static_cast<std::size_t>(key_sz)) <= stride &&
                static_cast<std::int32_t>((off_v - 16u) + sizeof(void*)) <= stride) {
                sprite_cache_ = {
                    f, f_entries, f_count, f_free, key_cls, stride, key_sz,
                    off_h - 16u, off_k - 16u, off_v - 16u, 0u, false, m_remove
                };
                if (void* f_i1 = class_get_field_from_name_(key_cls, "Item1")) {
                    const std::size_t off_i1 = field_get_offset_(f_i1);
                    if (off_i1 >= 16u && (off_i1 - 16u) + sizeof(void*) <= static_cast<std::size_t>(key_sz)) {
                        sprite_cache_.key_item1_offset = off_i1 - 16u;
                        sprite_cache_.has_key_item1 = true;
                    }
                }
                break;
            }
        }
        if (sprite_cache_.field_ptr && sprite_cache_.key_class) {
            void* iter2 = nullptr;
            while (void* f = class_get_fields_(tracker_cls, &iter2)) {
                if (f == sprite_cache_.field_ptr) continue;
                const int flags = field_get_flags_(f);
                if (!(flags & kFieldAttrStatic) || (flags & kFieldAttrConst)) continue;
                const void* ft = field_get_type_(f);
                void* fcls = ft ? class_from_type_(ft) : nullptr;
                if (!fcls) continue;
                void* f_entries = class_get_field_from_name_(fcls, "_entries");
                void* f_count = class_get_field_from_name_(fcls, "_count");
                void* tab_cls = f_entries ? class_from_type_(field_get_type_(f_entries)) : nullptr;
                void* ent_cls = tab_cls ? class_get_element_class_(tab_cls) : nullptr;
                void* f_hash = ent_cls ? class_get_field_from_name_(ent_cls, "hashCode") : nullptr;
                void* f_key = ent_cls ? class_get_field_from_name_(ent_cls, "key") : nullptr;
                void* key_cls = f_key ? class_from_type_(field_get_type_(f_key)) : nullptr;
                if (!f_entries || !f_count || !ent_cls || !f_hash || !f_key || key_cls != sprite_cache_.key_class) {
                    continue;
                }
                const std::size_t off_h = field_get_offset_(f_hash);
                const std::size_t off_k = field_get_offset_(f_key);
                const std::int32_t stride = class_array_element_size_(ent_cls);
                if (off_h >= 16u && off_k >= 16u && stride > 0 &&
                    static_cast<std::int32_t>((off_k - 16u) + static_cast<std::size_t>(sprite_cache_.key_size)) <= stride) {
                    inflight_sprite_dicts_.push_back({f, f_entries, f_count, stride, off_h - 16u, off_k - 16u});
                }
            }
        }
    }

    // Resolve UIElements / SpriteRenderer sprite inspection fields (100% public Unity types).
    inspector_.ve_parent_field = class_get_field_from_name_(ve_cls, "m_PhysicalParent");
    if (void* f_children = class_get_field_from_name_(ve_cls, "m_Children")) {
        void* cls_ch = class_from_type_(field_get_type_(f_children));
        void* f_items = cls_ch ? class_get_field_from_name_(cls_ch, "_items") : nullptr;
        void* f_size = cls_ch ? class_get_field_from_name_(cls_ch, "_size") : nullptr;
        if (f_items && f_size) {
            inspector_.ve_children_field = f_children;
            inspector_.children_items_field = f_items;
            inspector_.children_size_field = f_size;
        }
    }
    if (void* f_style = class_get_field_from_name_(ve_cls, "m_Style")) {
        void* cls_comp = class_from_type_(field_get_type_(f_style));
        void* f_vd = cls_comp ? class_get_field_from_name_(cls_comp, "visualData") : nullptr;
        void* cls_dref = f_vd ? class_from_type_(field_get_type_(f_vd)) : nullptr;
        void* f_mref = cls_dref ? class_get_field_from_name_(cls_dref, "m_Ref") : nullptr;
        void* cls_rc = f_mref ? class_from_type_(field_get_type_(f_mref)) : nullptr;
        void* f_rval = cls_rc ? class_get_field_from_name_(cls_rc, "value") : nullptr;
        void* cls_vd = f_rval ? class_from_type_(field_get_type_(f_rval)) : nullptr;
        void* f_bg = cls_vd ? class_get_field_from_name_(cls_vd, "backgroundImage") : nullptr;
        void* cls_bg = f_bg ? class_from_type_(field_get_type_(f_bg)) : nullptr;
        void* f_sp = cls_bg ? class_get_field_from_name_(cls_bg, "m_Sprite") : nullptr;
        if (f_vd && f_mref && f_rval && f_bg && f_sp) {
            const std::size_t o1 = field_get_offset_(f_style);
            const std::size_t o2 = field_get_offset_(f_vd);
            const std::size_t o3 = field_get_offset_(f_mref);
            const std::size_t o4 = field_get_offset_(f_rval);
            const std::size_t o5 = field_get_offset_(f_bg);
            const std::size_t o6 = field_get_offset_(f_sp);
            if (o1 >= 16u && o2 >= 16u && o3 >= 16u && o4 >= 16u && o5 >= 16u && o6 >= 16u) {
                inspector_.ve_visual_data_ref_offset = o1 + (o2 - 16u) + (o3 - 16u);
                inspector_.ref_visual_data_sprite_offset = o4 + (o5 - 16u) + (o6 - 16u);
                inspector_.direct_style_ready = true;
            }
        }
    }
    if (void* f_inline = class_get_field_from_name_(ve_cls, "inlineStyleAccess")) {
        void* cls_in = class_from_type_(field_get_type_(f_inline));
        void* f_mgr = cls_in ? class_get_field_from_name_(cls_in, "m_ValuesManaged") : nullptr;
        void* cls_list = f_mgr ? class_from_type_(field_get_type_(f_mgr)) : nullptr;
        void* f_items = cls_list ? class_get_field_from_name_(cls_list, "_items") : nullptr;
        void* f_size = cls_list ? class_get_field_from_name_(cls_list, "_size") : nullptr;
        void* cls_arr = f_items ? class_from_type_(field_get_type_(f_items)) : nullptr;
        void* cls_el = cls_arr ? class_get_element_class_(cls_arr) : nullptr;
        void* f_val = cls_el ? class_get_field_from_name_(cls_el, "value") : nullptr;
        if (f_items && f_size && cls_el && f_val) {
            const std::size_t off_v = field_get_offset_(f_val);
            const std::int32_t stride = class_array_element_size_(cls_el);
            if (off_v >= 16u && stride > 0 &&
                static_cast<std::int32_t>((off_v - 16u) + sizeof(void*)) <= stride) {
                inspector_.ve_inline_style_field = f_inline;
                inspector_.inline_values_managed_field = f_mgr;
                inspector_.svm_items_field = f_items;
                inspector_.svm_size_field = f_size;
                inspector_.svm_stride = stride;
                inspector_.svm_value_offset = off_v - 16u;
                inspector_.inline_style_ready = true;
            }
        }
    }
    if (void* img_cls = find_class("UnityEngine.UIElements", "Image")) {
        if (void* f_img = class_get_field_from_name_(img_cls, "m_Image")) {
            inspector_.ui_image_class = img_cls;
            inspector_.ui_image_sprite_field = f_img;
        }
    }
    if (void* sr_cls = find_class("UnityEngine", "SpriteRenderer")) {
        const void* sr_type = class_get_type_(sr_cls);
        inspector_.sprite_renderer_type_obj = sr_type ? type_get_object_(sr_type) : nullptr;
        LoadMethodPtr(class_get_method_from_name_(sr_cls, "get_sprite", 0), inspector_.sprite_renderer_get_sprite);
    }

    // Resolve public UnityEngine.AddressableAssets.Addressables handle table and Release(AsyncOperationHandle).
    if (void* addr_cls = find_class("UnityEngine.AddressableAssets", "Addressables")) {
        addr_.instance_field = class_get_field_from_name_(addr_cls, "m_AddressablesInstance");
        void* impl_cls = addr_.instance_field ? class_from_type_(field_get_type_(addr_.instance_field)) : nullptr;
        if (impl_cls) {
            addr_.res_to_handle_field = class_get_field_from_name_(impl_cls, "m_resultToHandle");
            void* r2h_cls = addr_.res_to_handle_field
                ? class_from_type_(field_get_type_(addr_.res_to_handle_field)) : nullptr;
            if (r2h_cls) {
                addr_.entries_field = class_get_field_from_name_(r2h_cls, "_entries");
                addr_.count_field = class_get_field_from_name_(r2h_cls, "_count");
                void* tab_cls = addr_.entries_field ? class_from_type_(field_get_type_(addr_.entries_field)) : nullptr;
                void* ent_cls = tab_cls ? class_get_element_class_(tab_cls) : nullptr;
                void* f_hash = ent_cls ? class_get_field_from_name_(ent_cls, "hashCode") : nullptr;
                void* f_key = ent_cls ? class_get_field_from_name_(ent_cls, "key") : nullptr;
                void* f_val = ent_cls ? class_get_field_from_name_(ent_cls, "value") : nullptr;
                if (ent_cls && f_hash && f_key && f_val) {
                    const std::size_t off_h = field_get_offset_(f_hash);
                    const std::size_t off_k = field_get_offset_(f_key);
                    const std::size_t off_v = field_get_offset_(f_val);
                    const std::int32_t stride = class_array_element_size_(ent_cls);
                    void* val_cls = class_from_type_(field_get_type_(f_val));
                    std::uint32_t align = 0u;
                    const std::int32_t val_sz = val_cls ? class_value_size_(val_cls, &align) : 0;
                    if (off_h >= 16u && off_k >= 16u && off_v >= 16u && stride > 0 &&
                        val_sz > 0 && val_sz <= 64 &&
                        static_cast<std::int32_t>((off_v - 16u) + static_cast<std::size_t>(val_sz)) <= stride) {
                        addr_.entry_stride = stride;
                        addr_.hash_offset = off_h - 16u;
                        addr_.key_offset = off_k - 16u;
                        addr_.value_offset = off_v - 16u;
                        addr_.value_size = val_sz;
                        void* f_op = class_get_field_from_name_(val_cls, "m_InternalOp");
                        void* f_ver = class_get_field_from_name_(val_cls, "m_Version");
                        void* op_cls = f_op ? class_from_type_(field_get_type_(f_op)) : nullptr;
                        void* ver_cls = f_ver ? class_from_type_(field_get_type_(f_ver)) : nullptr;
                        if (op_cls && ver_cls &&
                            std::strcmp(class_get_name_(op_cls), "IAsyncOperation") == 0 &&
                            std::strcmp(class_get_name_(ver_cls), "Int32") == 0) {
                            const std::size_t op_off = field_get_offset_(f_op);
                            const std::size_t ver_off = field_get_offset_(f_ver);
                            const std::size_t end = 16u + static_cast<std::size_t>(val_sz);
                            if (op_off >= 16u && op_off + sizeof(void*) <= end &&
                                ver_off >= 16u && ver_off + sizeof(std::int32_t) <= end) {
                                addr_.op_offset = (off_v - 16u) + (op_off - 16u);
                                addr_.version_offset = (off_v - 16u) + (ver_off - 16u);
                            }
                        }
                    }
                }
            }
            void* miter = nullptr;
            while (const void* m = class_get_methods_(impl_cls, &miter)) {
                const char* nm = method_get_name_(m);
                if (!nm || std::strcmp(nm, "Release") != 0 || method_get_param_count_(m) != 1u) continue;
                if (method_is_generic_ && method_is_generic_(m)) continue;
                const void* pt = method_get_param_(m, 0u);
                void* pcls = pt ? class_from_type_(pt) : nullptr;
                if (pcls && std::strcmp(class_get_name_(pcls), "AsyncOperationHandle") == 0) {
                    addr_.release_handle_method = m;
                    break;
                }
            }
        }
    }

    stats_.visual_element_dicts = ve_dicts_.size();
    stats_.sprite_cache_ready = (sprite_cache_.field_ptr != nullptr && sprite_cache_.remove_method != nullptr);
    stats_.sprite_inspector_ready = (inspector_.ve_children_field != nullptr && inspector_.direct_style_ready);
    stats_.addressables_release_ready =
        (addr_.instance_field != nullptr && addr_.res_to_handle_field != nullptr &&
         addr_.entries_field != nullptr && addr_.count_field != nullptr &&
         addr_.release_handle_method != nullptr && addr_.op_offset != 0u && addr_.version_offset != 0u);
    stats_.bound = !ve_dicts_.empty() || stats_.sprite_cache_ready;
    return stats_.bound;
#else
    (void)game_assembly_module;
    (void)ui_tracker_namespace;
    (void)ui_tracker_type;
    return false;
#endif
}

bool UiMemoryCleanupAdapter::ReadManagedString(void* str_obj, std::wstring& out) const {
    out.clear();
    if (!str_obj || !string_length_ || !string_chars_) return false;
    const std::int32_t len = string_length_(str_obj);
    if (len <= 0 || len > 1024) return false;
    const wchar_t* ch = string_chars_(str_obj);
    if (!ch) return false;
    out.assign(ch, static_cast<std::size_t>(len));
    return true;
}

void* UiMemoryCleanupAdapter::ResolveAddressablesOwner(void*& out_dict) const noexcept {
    out_dict = nullptr;
    if (!stats_.addressables_release_ready) return nullptr;
    void* impl = nullptr;
    field_static_get_value_(addr_.instance_field, &impl);
    if (!impl) return nullptr;
    field_get_value_(impl, addr_.res_to_handle_field, &out_dict);
    return out_dict ? impl : nullptr;
}

bool UiMemoryCleanupAdapter::ValidateAndExtractSpriteHandle(
    void* sprite_obj, ResolvedSpriteHandle& out_handle) noexcept {
    void* dict = nullptr;
    out_handle.owner = ResolveAddressablesOwner(dict);
    if (!sprite_obj || !out_handle.owner || !dict) return false;
    void* entries = nullptr;
    std::int32_t count = 0;
    field_get_value_(dict, addr_.entries_field, &entries);
    field_get_value_(dict, addr_.count_field, &count);
    if (!entries || count <= 0) return false;
    const std::uint32_t cap = array_length_(entries);
    const std::uint32_t n = static_cast<std::uint32_t>(count);
    if (n > cap) return false;
    const char* base = static_cast<const char*>(entries) + array_header_bytes_;
    const std::size_t stride = static_cast<std::size_t>(addr_.entry_stride);
    const std::size_t bytes = static_cast<std::size_t>(addr_.value_size);

    for (std::uint32_t i = 0u; i < n; ++i) {
        const char* elem = base + static_cast<std::size_t>(i) * stride;
        std::int32_t hash = -1;
        std::memcpy(&hash, elem + addr_.hash_offset, sizeof(hash));
        if (hash < 0) continue;
        void* key = nullptr;
        std::memcpy(&key, elem + addr_.key_offset, sizeof(key));
        if (key != sprite_obj) continue;

        // Verify the handle still points to a live, referenced IAsyncOperation matching m_Version.
        void* op = nullptr;
        std::int32_t expected_ver = 0;
        std::memcpy(&op, elem + addr_.op_offset, sizeof(op));
        std::memcpy(&expected_ver, elem + addr_.version_offset, sizeof(expected_ver));
        if (!op) return false;
        void* op_cls = object_get_class_(op);
        if (op_cls != addr_.cached_op_class) {
            addr_.cached_op_class = op_cls;
            addr_.op_version_field = op_cls ? class_get_field_from_name_(op_cls, "m_Version") : nullptr;
            addr_.op_ref_count_field = op_cls ? class_get_field_from_name_(op_cls, "m_referenceCount") : nullptr;
        }
        if (!addr_.op_version_field || !addr_.op_ref_count_field) return false;
        std::int32_t cur_ver = 0;
        std::int32_t ref_count = 0;
        field_get_value_(op, addr_.op_version_field, &cur_ver);
        field_get_value_(op, addr_.op_ref_count_field, &ref_count);
        if (cur_ver != expected_ver || ref_count <= 0) return false;

        std::memcpy(out_handle.value, elem + addr_.value_offset, bytes);
        return true;
    }
    return false;
}

bool UiMemoryCleanupAdapter::ReleaseSpriteHandle(const ResolvedSpriteHandle& handle) const noexcept {
    if (!handle.owner || !addr_.release_handle_method) return false;
    void* args[1] = {const_cast<std::uint8_t*>(handle.value)};
    void* exc = nullptr;
    runtime_invoke_(addr_.release_handle_method, handle.owner, args, &exc);
    return exc == nullptr;
}

void UiMemoryCleanupAdapter::CollectVisualElementSprites(void* ve, std::vector<void*>& out_sprites) const {
    if (!ve) return;
    const auto* base_ve = static_cast<const char*>(ve);
    if (inspector_.direct_style_ready) {
        void* ref_vd = nullptr;
        std::memcpy(&ref_vd, base_ve + inspector_.ve_visual_data_ref_offset, sizeof(ref_vd));
        if (ref_vd) {
            void* sp = nullptr;
            std::memcpy(&sp, static_cast<const char*>(ref_vd) + inspector_.ref_visual_data_sprite_offset, sizeof(sp));
            if (sp) out_sprites.push_back(sp);
        }
    }
    if (inspector_.inline_style_ready) {
        void* inline_st = nullptr;
        field_get_value_(ve, inspector_.ve_inline_style_field, &inline_st);
        if (inline_st) {
            void* list = nullptr;
            field_get_value_(inline_st, inspector_.inline_values_managed_field, &list);
            if (list) {
                void* items = nullptr;
                std::int32_t size = 0;
                field_get_value_(list, inspector_.svm_items_field, &items);
                field_get_value_(list, inspector_.svm_size_field, &size);
                if (items && size > 0) {
                    const std::uint32_t cap = array_length_(items);
                    const std::uint32_t n = std::min(static_cast<std::uint32_t>(size), cap);
                    const char* arr_base = static_cast<const char*>(items) + array_header_bytes_;
                    const std::size_t stride = static_cast<std::size_t>(inspector_.svm_stride);
                    for (std::uint32_t i = 0u; i < n; ++i) {
                        void* val = nullptr;
                        std::memcpy(&val, arr_base + static_cast<std::size_t>(i) * stride + inspector_.svm_value_offset,
                                    sizeof(val));
                        if (val) out_sprites.push_back(val);
                    }
                }
            }
        }
    }
    if (inspector_.ui_image_class && inspector_.ui_image_sprite_field) {
        void* cls = object_get_class_(ve);
        if (cls && (cls == inspector_.ui_image_class ||
                    class_is_subclass_of_(cls, inspector_.ui_image_class, false))) {
            void* img = nullptr;
            field_get_value_(ve, inspector_.ui_image_sprite_field, &img);
            if (img) out_sprites.push_back(img);
        }
    }
}

bool UiMemoryCleanupAdapter::CollectUiTreeSprites(
    void* root, std::vector<void*>& out_sprites, std::size_t& visited, std::size_t max_nodes) const {
    if (!root) return true;
    std::vector<void*> stack;
    stack.reserve(256u);
    stack.push_back(root);
    while (!stack.empty()) {
        void* ve = stack.back();
        stack.pop_back();
        if (!ve) continue;
        if (++visited > max_nodes) return false;
        CollectVisualElementSprites(ve, out_sprites);
        void* children = nullptr;
        field_get_value_(ve, inspector_.ve_children_field, &children);
        if (!children) continue;
        void* items = nullptr;
        std::int32_t size = 0;
        field_get_value_(children, inspector_.children_items_field, &items);
        field_get_value_(children, inspector_.children_size_field, &size);
        if (!items || size <= 0) continue;
        const std::uint32_t cap = array_length_(items);
        const std::uint32_t n = std::min(static_cast<std::uint32_t>(size), cap);
        auto* elems = reinterpret_cast<void* const*>(
            static_cast<const char*>(items) + array_header_bytes_);
        for (std::uint32_t i = 0u; i < n; ++i) {
            if (elems[i]) stack.push_back(elems[i]);
        }
    }
    return true;
}

void UiMemoryCleanupAdapter::CollectSceneSprites(
    std::int32_t scene_handle, std::vector<void*>& out_sprites) const {
    if (scene_handle == 0 || !inspector_.sprite_renderer_type_obj || !inspector_.sprite_renderer_get_sprite ||
        !scene_is_valid_ || !scene_is_loaded_ || !scene_get_root_game_objects_ ||
        !get_components_in_children_ || !object_is_alive_) {
        return;
    }
    std::int32_t sc = scene_handle;
    if (!scene_is_valid_(&sc, nullptr) || !scene_is_loaded_(&sc, nullptr)) return;
    void* roots_arr = scene_get_root_game_objects_(&sc, nullptr);
    if (!roots_arr) return;
    const std::uint32_t root_count = array_length_(roots_arr);
    auto* roots = reinterpret_cast<void* const*>(
        static_cast<const char*>(roots_arr) + array_header_bytes_);
    for (std::uint32_t i = 0u; i < root_count; ++i) {
        void* root_go = roots[i];
        if (!root_go || !object_is_alive_(root_go, nullptr)) continue;
        void* srs_arr = get_components_in_children_(root_go, inspector_.sprite_renderer_type_obj, true, nullptr);
        if (!srs_arr) continue;
        const std::uint32_t sr_count = array_length_(srs_arr);
        auto* srs = reinterpret_cast<void* const*>(
            static_cast<const char*>(srs_arr) + array_header_bytes_);
        for (std::uint32_t j = 0u; j < sr_count; ++j) {
            void* sr = srs[j];
            if (!sr || !object_is_alive_(sr, nullptr)) continue;
            if (void* sp = inspector_.sprite_renderer_get_sprite(sr, nullptr)) {
                out_sprites.push_back(sp);
            }
        }
    }
}

std::uint32_t UiMemoryCleanupAdapter::PurgeClosedPanelVisualElements(void* closed_panel) noexcept {
    if (!stats_.bound || !closed_panel || !ve_get_panel_ || ve_dicts_.empty()) return 0u;
    std::uint32_t total_removed = 0u;
    std::vector<void*> to_remove;
    to_remove.reserve(64u);
    for (const auto& d : ve_dicts_) {
        void* dict = nullptr;
        field_static_get_value_(d.field_ptr, &dict);
        if (!dict) continue;
        void* entries = nullptr;
        std::int32_t count = 0;
        field_get_value_(dict, d.entries_field, &entries);
        field_get_value_(dict, d.count_field, &count);
        if (!entries || count <= 0) continue;
        const std::uint32_t cap = array_length_(entries);
        const std::uint32_t n = std::min(static_cast<std::uint32_t>(count), cap);
        const char* base = static_cast<const char*>(entries) + array_header_bytes_;
        const std::size_t stride = static_cast<std::size_t>(d.entry_stride);
        to_remove.clear();
        for (std::uint32_t i = 0u; i < n; ++i) {
            const char* elem = base + static_cast<std::size_t>(i) * stride;
            std::int32_t hash = -1;
            std::memcpy(&hash, elem + d.hash_offset, sizeof(hash));
            if (hash < 0) continue;
            void* key = nullptr;
            std::memcpy(&key, elem + d.key_offset, sizeof(key));
            if (key && ve_get_panel_(key, nullptr) == closed_panel) {
                to_remove.push_back(key);
            }
        }
        for (void* key : to_remove) {
            void* args[1] = {key};
            void* exc = nullptr;
            void* res = runtime_invoke_(d.remove_method, dict, args, &exc);
            if (!exc && res) {
                if (const void* unboxed = object_unbox_(res)) {
                    if (*static_cast<const std::uint8_t*>(unboxed) != 0u) {
                        ++total_removed;
                    }
                }
            }
        }
    }
    stats_.closed_panel_ve_removed += total_removed;
    return total_removed;
}

std::uint32_t UiMemoryCleanupAdapter::PurgeClosedDocumentHandleVisualElements(
    std::uintptr_t ui_document_gchandle) noexcept {
    if (!stats_.bound || ui_document_gchandle == 0u || !gchandle_get_target_ ||
        !doc_get_root_ || !ve_get_panel_) {
        return 0u;
    }
    // Unity 6000.3 x64 Il2CppGCHandle is a full pointer-sized handle; never truncate to 32 bits.
    void* doc = gchandle_get_target_(ui_document_gchandle);
    if (!doc || (object_is_alive_ && !object_is_alive_(doc, nullptr))) return 0u;
    void* root = doc_get_root_(doc, nullptr);
    if (!root) return 0u;
    void* panel = ve_get_panel_(root, nullptr);
    return PurgeClosedPanelVisualElements(panel);
}

std::uint32_t UiMemoryCleanupAdapter::SweepSpriteCacheIfDue(
    std::uint64_t now_ms,
    const std::vector<std::uintptr_t>& active_document_gchandles,
    const std::vector<std::int32_t>& active_scene_handles,
    std::size_t active_sessions,
    bool immediate) noexcept {
    if (!stats_.sprite_cache_ready || !stats_.sprite_inspector_ready || !doc_get_root_ || !gchandle_get_target_) {
        return 0u;
    }
    if (!immediate) {
        if (next_sprite_sweep_ms_ == 0u) {
            next_sprite_sweep_ms_ = now_ms + core::sessions::kSpriteSweepIntervalMs;
            return 0u;
        }
        if (now_ms < next_sprite_sweep_ms_) {
            return 0u;
        }
    }
    next_sprite_sweep_ms_ = now_ms + core::sessions::kSpriteSweepIntervalMs;

    // Never evict the last cache key if Addressables handle release is unavailable.
    void* handle_dict = nullptr;
    if (!ResolveAddressablesOwner(handle_dict)) {
        ++stats_.sprite_releases_blocked;
        return 0u;
    }

    void* dict = nullptr;
    field_static_get_value_(sprite_cache_.field_ptr, &dict);
    if (!dict) return 0u;
    void* entries = nullptr;
    std::int32_t count = 0;
    std::int32_t free_count = 0;
    field_get_value_(dict, sprite_cache_.entries_field, &entries);
    field_get_value_(dict, sprite_cache_.count_field, &count);
    if (sprite_cache_.free_count_field) {
        field_get_value_(dict, sprite_cache_.free_count_field, &free_count);
    }
    const std::int32_t total_active = count - free_count;
    stats_.last_sprite_cache_count = total_active;
    const std::size_t warm_floor = core::sessions::ComputeSpriteCacheWarmFloor(active_sessions);
    if (!entries || count <= 0 || total_active <= static_cast<std::int32_t>(warm_floor)) {
        unused_tracker_.Reset();
        return 0u;
    }
    if (active_document_gchandles.empty()) return 0u;

    constexpr std::size_t kMaxUiNodes = 131'072u;
    std::vector<void*> used_sprites;
    used_sprites.reserve(512u);
    std::size_t visited = 0u;
    std::unordered_set<void*> visited_roots;
    visited_roots.reserve(active_document_gchandles.size() + 32u);

    for (std::uintptr_t gch : active_document_gchandles) {
        if (gch == 0u) continue;
        void* doc = gchandle_get_target_(gch);
        if (!doc || (object_is_alive_ && !object_is_alive_(doc, nullptr))) continue;
        void* root = doc_get_root_(doc, nullptr);
        if (!root || !visited_roots.insert(root).second) continue;
        if (!CollectUiTreeSprites(root, used_sprites, visited, kMaxUiNodes)) {
            return 0u;
        }
    }

    // Preserve sprites on detached cached UI subtrees (Bank/Inventory/HDV windows removed from hierarchy).
    auto detached_root_of = [&](void* node) -> void* {
        void* cur = node;
        if (!inspector_.ve_parent_field) return cur;
        for (int depth = 0; depth < 64; ++depth) {
            void* parent = nullptr;
            field_get_value_(cur, inspector_.ve_parent_field, &parent);
            if (!parent || parent == cur) break;
            if (ve_get_panel_ && ve_get_panel_(parent, nullptr) != nullptr) break;
            cur = parent;
        }
        return cur;
    };
    for (const auto& d : ve_dicts_) {
        void* ve_dict = nullptr;
        field_static_get_value_(d.field_ptr, &ve_dict);
        if (!ve_dict) continue;
        void* ve_entries = nullptr;
        std::int32_t ve_count = 0;
        field_get_value_(ve_dict, d.entries_field, &ve_entries);
        field_get_value_(ve_dict, d.count_field, &ve_count);
        if (!ve_entries || ve_count <= 0) continue;
        const std::uint32_t cap = array_length_(ve_entries);
        const std::uint32_t n = std::min(static_cast<std::uint32_t>(ve_count), cap);
        const char* base = static_cast<const char*>(ve_entries) + array_header_bytes_;
        const std::size_t stride = static_cast<std::size_t>(d.entry_stride);
        for (std::uint32_t i = 0u; i < n; ++i) {
            const char* elem = base + static_cast<std::size_t>(i) * stride;
            std::int32_t hash = -1;
            std::memcpy(&hash, elem + d.hash_offset, sizeof(hash));
            if (hash < 0) continue;
            void* ve = nullptr;
            std::memcpy(&ve, elem + d.key_offset, sizeof(ve));
            if (!ve) continue;
            if (ve_get_panel_ && ve_get_panel_(ve, nullptr) != nullptr) {
                CollectVisualElementSprites(ve, used_sprites);
                continue;
            }
            void* droot = detached_root_of(ve);
            if (visited_roots.insert(droot).second) {
                if (!CollectUiTreeSprites(droot, used_sprites, visited, kMaxUiNodes)) {
                    return 0u;
                }
            }
        }
    }
    for (std::int32_t sc : active_scene_handles) {
        CollectSceneSprites(sc, used_sprites);
    }
    if (used_sprites.empty()) return 0u;
    std::sort(used_sprites.begin(), used_sprites.end());
    used_sprites.erase(std::unique(used_sprites.begin(), used_sprites.end()), used_sprites.end());

    // Protect any keys currently in-flight in pending sprite load dictionaries.
    std::vector<std::wstring> inflight_keys;
    if (sprite_cache_.has_key_item1) {
        std::wstring tmp;
        for (const auto& inf : inflight_sprite_dicts_) {
            void* inf_dict = nullptr;
            field_static_get_value_(inf.field_ptr, &inf_dict);
            if (!inf_dict) continue;
            void* inf_entries = nullptr;
            std::int32_t inf_count = 0;
            field_get_value_(inf_dict, inf.entries_field, &inf_entries);
            field_get_value_(inf_dict, inf.count_field, &inf_count);
            if (!inf_entries || inf_count <= 0) continue;
            const std::uint32_t cap = array_length_(inf_entries);
            const std::uint32_t n = std::min(static_cast<std::uint32_t>(inf_count), cap);
            const char* base = static_cast<const char*>(inf_entries) + array_header_bytes_;
            const std::size_t stride = static_cast<std::size_t>(inf.entry_stride);
            for (std::uint32_t i = 0u; i < n; ++i) {
                const char* elem = base + static_cast<std::size_t>(i) * stride;
                std::int32_t hash = -1;
                std::memcpy(&hash, elem + inf.hash_offset, sizeof(hash));
                if (hash < 0) continue;
                void* str_ptr = nullptr;
                std::memcpy(&str_ptr, elem + inf.key_offset + sprite_cache_.key_item1_offset, sizeof(str_ptr));
                if (ReadManagedString(str_ptr, tmp)) inflight_keys.push_back(tmp);
            }
        }
        std::sort(inflight_keys.begin(), inflight_keys.end());
        inflight_keys.erase(std::unique(inflight_keys.begin(), inflight_keys.end()), inflight_keys.end());
    }

    struct Candidate {
        alignas(8) std::uint8_t key_val[32]{};
        void* sprite = nullptr;
    };
    const std::uint32_t cap = array_length_(entries);
    const std::uint32_t n = std::min(static_cast<std::uint32_t>(count), cap);
    const char* base = static_cast<const char*>(entries) + array_header_bytes_;
    const std::size_t stride = static_cast<std::size_t>(sprite_cache_.entry_stride);

    std::vector<void*> all_cached_sprites;
    all_cached_sprites.reserve(n);
    std::vector<Candidate> candidates;
    std::vector<std::uintptr_t> unused_ids;
    std::wstring tmp_key;
    for (std::uint32_t i = 0u; i < n; ++i) {
        const char* elem = base + static_cast<std::size_t>(i) * stride;
        std::int32_t hash = -1;
        std::memcpy(&hash, elem + sprite_cache_.hash_offset, sizeof(hash));
        if (hash < 0) continue;
        void* sp = nullptr;
        std::memcpy(&sp, elem + sprite_cache_.value_offset, sizeof(sp));
        if (!sp) continue;
        all_cached_sprites.push_back(sp);
        if (std::binary_search(used_sprites.begin(), used_sprites.end(), sp)) continue;
        if (!inflight_keys.empty() && sprite_cache_.has_key_item1) {
            void* str_ptr = nullptr;
            std::memcpy(&str_ptr, elem + sprite_cache_.key_offset + sprite_cache_.key_item1_offset, sizeof(str_ptr));
            if (ReadManagedString(str_ptr, tmp_key) &&
                std::binary_search(inflight_keys.begin(), inflight_keys.end(), tmp_key)) {
                continue;
            }
        }
        Candidate cand{};
        std::memcpy(cand.key_val, elem + sprite_cache_.key_offset, static_cast<std::size_t>(sprite_cache_.key_size));
        cand.sprite = sp;
        candidates.push_back(cand);
        unused_ids.push_back(reinterpret_cast<std::uintptr_t>(sp));
    }

    std::vector<std::uintptr_t> to_evict;
    unused_tracker_.ObserveAndSelectExpired(
        unused_ids,
        static_cast<std::size_t>(total_active),
        warm_floor,
        now_ms,
        immediate ? 0ull : core::sessions::kSpriteGraceMs,
        immediate ? core::sessions::kSpriteMaxImmediateEvictions : core::sessions::kSpriteMaxPeriodicEvictions,
        to_evict);
    if (to_evict.empty()) return 0u;

    std::sort(all_cached_sprites.begin(), all_cached_sprites.end());
    std::vector<std::pair<void*, std::uint32_t>> ref_counts;
    for (void* sp : all_cached_sprites) {
        if (!ref_counts.empty() && ref_counts.back().first == sp) {
            ++ref_counts.back().second;
        } else {
            ref_counts.emplace_back(sp, 1u);
        }
    }

    std::uint32_t removed = 0u;
    std::uint32_t released = 0u;
    for (auto& cand : candidates) {
        const auto sp_id = reinterpret_cast<std::uintptr_t>(cand.sprite);
        if (!std::binary_search(to_evict.begin(), to_evict.end(), sp_id)) continue;
        auto it = std::lower_bound(ref_counts.begin(), ref_counts.end(), cand.sprite,
            [](const auto& pair, void* target) { return pair.first < target; });
        if (it == ref_counts.end() || it->first != cand.sprite || it->second == 0u) continue;
        ResolvedSpriteHandle handle{};
        if (it->second == 1u && !ValidateAndExtractSpriteHandle(cand.sprite, handle)) {
            ++stats_.sprite_releases_blocked;
            continue;
        }
        void* args[1] = {cand.key_val};
        void* exc = nullptr;
        void* res = runtime_invoke_(sprite_cache_.remove_method, dict, args, &exc);
        bool deleted = false;
        if (!exc && res) {
            if (const void* unboxed = object_unbox_(res)) {
                deleted = (*static_cast<const std::uint8_t*>(unboxed) != 0u);
            }
        }
        if (!deleted) continue;
        ++removed;
        if (--it->second == 0u) {
            if (ReleaseSpriteHandle(handle)) {
                ++released;
            } else {
                ++stats_.sprite_releases_blocked;
            }
        }
    }
    stats_.sprite_keys_evicted += removed;
    stats_.sprite_handles_released += released;
    stats_.last_sprite_cache_count = total_active - static_cast<std::int32_t>(removed);
    return removed;
}

}  // namespace single_window::adapters::sessions::dofus
