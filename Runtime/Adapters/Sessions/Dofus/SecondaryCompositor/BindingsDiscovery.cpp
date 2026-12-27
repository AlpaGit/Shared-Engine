#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/BindingsDiscoveryContext.h"

#include <cstring>

namespace single_window::adapters::sessions::dofus {

namespace {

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

}  // namespace

bool SecondaryCompositorBootstrap::ResolveOptionalFeaturesAndStateMachines(
    const BindingsDiscoveryContext& ctx,
    SecondaryCompositorResolveResult& out) {
#if defined(_WIN32) && defined(_M_X64)
    const void** assemblies = ctx.assemblies;
    const std::size_t asm_count = ctx.asm_count;
    const auto assembly_get_image = ctx.assembly_get_image;
    const auto class_from_name = ctx.class_from_name;
    const auto image_get_class_count = ctx.image_get_class_count;
    const auto image_get_class = ctx.image_get_class;
    const auto class_get_parent = ctx.class_get_parent;
    const auto class_get_field = ctx.class_get_field;
    const auto field_get_offset = ctx.field_get_offset;
    const auto class_get_methods = ctx.class_get_methods;
    const auto method_get_name = ctx.method_get_name;
    const auto method_get_param_count = ctx.method_get_param_count;
    const auto method_get_param = ctx.method_get_param;
    const auto method_is_generic = ctx.method_is_generic;
    const auto method_get_object = ctx.method_get_object;
    const auto method_get_from_reflection = ctx.method_get_from_reflection;
    const auto class_from_system_type = ctx.class_from_system_type;

    void* const animated_entity_cls = ctx.animated_entity_cls;
    void* const entity_population_cls = ctx.entity_population_cls;
    void* const unity_obj_cls = ctx.unity_obj_cls;
    void* const system_type_cls = ctx.system_type_cls;
    void* const unitask_ext_cls = ctx.unitask_ext_cls;
    void* const unitask_void_builder_cls = ctx.unitask_void_builder_cls;
    void* const unitask_builder_cls = ctx.unitask_builder_cls;
    void* const unitask_void_runner_def = ctx.unitask_void_runner_def;
    void* const unitask_runner_def = ctx.unitask_runner_def;
    void* const unitask_t_runner_def = ctx.unitask_t_runner_def;
    void* const switch_tp_awaiter_cls = ctx.switch_tp_awaiter_cls;
    void* const boolean_type = ctx.boolean_type;
    void* const preview_engine_cls = ctx.preview_engine_cls;
    void* const carto_cls = ctx.carto_cls;
    void* const map_bus_type = ctx.map_bus_type;
    void* const comp_base_cls = ctx.comp_base_cls;
    void* const map_service_cls = ctx.map_service_cls;
    void* const map_service_bus_field = ctx.map_service_bus_field;
    void* const map_renderer_cls = ctx.map_renderer_cls;
    void* const camera_service_cls = ctx.camera_service_cls;
    void* const renderer_contract = ctx.renderer_contract;
    void* const cells_contract = ctx.cells_contract;
    void* const visual_element_cls = ctx.visual_element_cls;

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
    auto field_class = [&](void* field) {
        const void* type = field ? bindings_.field_get_type(field) : nullptr;
        return type ? bindings_.class_from_type(type) : nullptr;
    };
    auto member = [&](void* owner, const auto& target) -> void* {
        return owner && !target.field.empty() ? class_get_field(owner, target.field.c_str()) : nullptr;
    };
    auto unique_element = [&](void* owner) { return FindUniqueInstanceField(owner, visual_element_cls); };
    auto resolve_fn = [&](void* cls, const char* name, int argc, void*& out_fn) -> bool {
        const void* mi = bindings_.class_get_method_from_name(cls, name, argc);
        return LoadMethodPointer(mi, out_fn);
    };

    // Optional Skin Coalescing & Deferral resolution (fails closed per-feature if layout/prologue changes).
    fn_apply_animated_skins_ = nullptr;
    fn_apply_skin_list_move_next_ = nullptr;
    fn_animator2d_add_skin_ = nullptr;
    bindings_.skin = {};
    {
        auto is_safe_prologue = [](void* fn) -> bool {
            if (fn == nullptr) return false;
            return AnalyzeSafeX64Prologue(static_cast<const std::uint8_t*>(fn), 16u).stolen_bytes >= 5u;
        };
        void* anim2d_cls = (!targets_.animator2d_type.empty())
            ? find_class(targets_.animator2d_namespace.c_str(), targets_.animator2d_type.c_str())
            : nullptr;
        void* irend_cls = (!targets_.animator2d_renderer_interface_type.empty())
            ? find_class(targets_.animator2d_renderer_interface_namespace.c_str(),
                         targets_.animator2d_renderer_interface_type.c_str())
            : nullptr;
        void* cust_rend_cls = (!targets_.animator2d_customisable_renderer_type.empty())
            ? find_class(targets_.animator2d_customisable_renderer_namespace.c_str(),
                         targets_.animator2d_customisable_renderer_type.c_str())
            : nullptr;
        if (anim2d_cls != nullptr) {
            bindings_.skin.animated_class = animated_entity_cls;
            bindings_.skin.animator2d_class = anim2d_cls;
            bindings_.skin.customisable_renderer_class = cust_rend_cls;

            // Resolve Animator2D + EntityLook fields on CoreAnimated.Animated for deferral validation.
            void* walk_cls = animated_entity_cls;
            while (walk_cls != nullptr &&
                   (bindings_.skin.animated_animator_field == nullptr ||
                    bindings_.skin.animated_look_field == nullptr)) {
                void* f_iter = nullptr;
                while (void* f = bindings_.class_get_fields(walk_cls, &f_iter)) {
                    const int flags = bindings_.field_get_flags(f);
                    if ((flags & (0x10 | 0x40)) != 0) continue;
                    void* fcls = field_class(f);
                    if (!fcls) continue;
                    if (!bindings_.skin.animated_animator_field && fcls == anim2d_cls) {
                        bindings_.skin.animated_animator_field = f;
                    } else if (!bindings_.skin.animated_look_field) {
                        const char* fn = bindings_.class_get_name(fcls);
                        if (fn && std::strcmp(fn, "EntityLook") == 0) {
                            bindings_.skin.animated_look_field = f;
                        }
                    }
                }
                walk_cls = bindings_.class_get_parent ? bindings_.class_get_parent(walk_cls) : nullptr;
            }
            if (!targets_.animated_apply_skins_method.empty() &&
                bindings_.skin.animated_animator_field != nullptr &&
                bindings_.skin.animated_look_field != nullptr) {
                void* apply_fn = nullptr;
                if (resolve_fn(animated_entity_cls, targets_.animated_apply_skins_method.c_str(), 0, apply_fn) &&
                    is_safe_prologue(apply_fn)) {
                    fn_apply_animated_skins_ = apply_fn;
                    bindings_.skin.deferral_ready = true;
                }
            }

            // Resolve Animator2DCustomisableRenderer.SetCustomisation(4) and Animator2D fields for coalescing.
            if (irend_cls != nullptr && cust_rend_cls != nullptr &&
                !targets_.animated_apply_skin_list_sm_type.empty() &&
                !targets_.animator2d_add_skin_method.empty()) {
                const void* set_cust_mi = bindings_.class_get_method_from_name(cust_rend_cls, "SetCustomisation", 4);
                void* set_cust_ptr = nullptr;
                if (set_cust_mi != nullptr) {
                    std::memcpy(&set_cust_ptr, set_cust_mi, sizeof(set_cust_ptr));
                }
                std::size_t prev_hashset_off = 0u;
                bool prev_was_hashset = false;
                std::size_t cand_intended = 0u;
                std::size_t cand_rule = 0u;
                std::size_t cand_has_mod = 0u;
                bool seen_pair_hashset = false;
                bool seen_bool_after_pair = false;
                void* f_iter = nullptr;
                while (void* f = bindings_.class_get_fields(anim2d_cls, &f_iter)) {
                    const int flags = bindings_.field_get_flags(f);
                    if ((flags & (0x10 | 0x40)) != 0) continue;
                    const char* fname = bindings_.field_get_name(f);
                    const std::size_t foff = field_get_offset(f);
                    void* fcls = field_class(f);
                    const char* fcls_name = fcls ? bindings_.class_get_name(fcls) : nullptr;
                    if (fname && std::strcmp(fname, "customisationSlots") == 0) {
                        bindings_.skin.off_customisation_slots = foff;
                    } else if (fname && std::strcmp(fname, "renderingMethod") == 0) {
                        bindings_.skin.off_rendering_method = foff;
                    } else if (!bindings_.skin.off_renderer && fcls == irend_cls) {
                        bindings_.skin.off_renderer = foff;
                    }
                    if (fcls_name && std::strncmp(fcls_name, "HashSet`1", 9) == 0) {
                        if (prev_was_hashset && foff == prev_hashset_off + sizeof(void*)) {
                            cand_intended = prev_hashset_off;
                            cand_rule = foff;
                            seen_pair_hashset = true;
                            seen_bool_after_pair = false;
                        }
                        prev_was_hashset = true;
                        prev_hashset_off = foff;
                        continue;
                    }
                    prev_was_hashset = false;
                    if (seen_pair_hashset && !seen_bool_after_pair && fcls_name &&
                        std::strcmp(fcls_name, "Boolean") == 0 && foff == cand_rule + sizeof(void*)) {
                        cand_has_mod = foff;
                        seen_bool_after_pair = true;
                        continue;
                    }
                    if (seen_bool_after_pair && !bindings_.skin.off_modified_skin_ids && fcls_name &&
                        std::strncmp(fcls_name, "List`1", 6) == 0 &&
                        foff > cand_has_mod && foff <= cand_has_mod + sizeof(void*)) {
                        bindings_.skin.off_intended_empty = cand_intended;
                        bindings_.skin.off_rule_empty = cand_rule;
                        bindings_.skin.off_has_modified_skin_ids = cand_has_mod;
                        bindings_.skin.off_modified_skin_ids = foff;
                    }
                    seen_pair_hashset = false;
                    seen_bool_after_pair = false;
                }
                void* apply_list_sm_cls = nullptr;
                void* n_iter = nullptr;
                while (void* nested = bindings_.class_get_nested_types(animated_entity_cls, &n_iter)) {
                    const char* nname = bindings_.class_get_name(nested);
                    if (nname && targets_.animated_apply_skin_list_sm_type == nname) {
                        apply_list_sm_cls = nested;
                        break;
                    }
                }
                void* apply_list_fn = nullptr;
                void* add_skin_fn = nullptr;
                const bool fields_ok = set_cust_ptr != nullptr &&
                    bindings_.skin.off_customisation_slots != 0u &&
                    bindings_.skin.off_rendering_method != 0u &&
                    bindings_.skin.off_renderer != 0u &&
                    bindings_.skin.off_intended_empty != 0u &&
                    bindings_.skin.off_rule_empty != 0u &&
                    bindings_.skin.off_has_modified_skin_ids != 0u &&
                    bindings_.skin.off_modified_skin_ids != 0u;
                if (fields_ok && apply_list_sm_cls != nullptr &&
                    resolve_fn(apply_list_sm_cls, "MoveNext", 0, apply_list_fn) &&
                    resolve_fn(anim2d_cls, targets_.animator2d_add_skin_method.c_str(), 1, add_skin_fn) &&
                    is_safe_prologue(apply_list_fn) && is_safe_prologue(add_skin_fn)) {
                    bindings_.skin.set_customisation_mi = set_cust_mi;
                    std::memcpy(&bindings_.skin.set_customisation, &set_cust_ptr, sizeof(bindings_.skin.set_customisation));
                    fn_apply_skin_list_move_next_ = apply_list_fn;
                    fn_animator2d_add_skin_ = add_skin_fn;
                    bindings_.skin.coalesce_ready = true;
                }
            }
        }
    }

    // Optional O(1) Localization LRUCache<int,string> and LRUCache<string,string> optimization.
    // All inspected types and fields are public Core.Localization.Utils / System.Collections.Generic.
    fn_lru_int_try_get_ = nullptr;
    fn_lru_str_try_get_ = nullptr;
    bindings_.lru_int = {};
    bindings_.lru_str = {};
    {
        auto resolve_lru = [&](void* accessor_cls, const char* field_name,
                               SecondaryCompositorBindings::LruCacheBinding& out_lru,
                               void*& out_try_get_fn) {
            void* cache_field = class_get_field(accessor_cls, field_name);
            void* cache_cls = field_class(cache_field);
            if (!cache_cls) return;
            void* m_cache = class_get_field(cache_cls, "m_cache");
            void* dict_cls = field_class(m_cache);
            if (!m_cache || !dict_cls) return;
            void* try_get_fn = nullptr;
            if (!resolve_fn(cache_cls, "TryGetValue", 2, try_get_fn)) return;
            if (AnalyzeSafeX64Prologue(static_cast<const std::uint8_t*>(try_get_fn), 16u).stolen_bytes < 5u) return;
            const void* dict_try_get_mi = bindings_.class_get_method_from_name(dict_cls, "TryGetValue", 2);
            void* dict_try_get_fn = nullptr;
            if (!dict_try_get_mi) return;
            std::memcpy(&dict_try_get_fn, dict_try_get_mi, sizeof(dict_try_get_fn));
            if (!dict_try_get_fn) return;
            // Resolve LinkedListNode<CacheItem> from Dictionary<K,V>._entries element type.
            void* entries_f = class_get_field(dict_cls, "_entries");
            void* entries_arr_cls = field_class(entries_f);
            void* entry_cls = (entries_arr_cls && bindings_.class_get_element_class)
                ? bindings_.class_get_element_class(entries_arr_cls)
                : nullptr;
            void* entry_val_f = entry_cls ? class_get_field(entry_cls, "value") : nullptr;
            void* node_cls = field_class(entry_val_f);
            void* node_item_f = node_cls ? class_get_field(node_cls, "item") : nullptr;
            void* cache_item_cls = field_class(node_item_f);
            void* item_val_f = cache_item_cls ? class_get_field(cache_item_cls, "value") : nullptr;
            if (!node_item_f || !cache_item_cls || !item_val_f) return;
            out_lru.cache_class = cache_cls;
            out_lru.m_cache_field = m_cache;
            out_lru.dict_try_get_mi = dict_try_get_mi;
            out_lru.dict_try_get_fn = dict_try_get_fn;
            out_lru.item_is_valuetype = bindings_.class_is_valuetype(cache_item_cls);
            out_lru.node_item_offset = field_get_offset(node_item_f);
            out_lru.item_value_offset =
                ComputeStateMachineThisOffset(field_get_offset(item_val_f), out_lru.item_is_valuetype);
            out_lru.item_value_field = item_val_f;
            out_lru.ready = true;
            out_try_get_fn = try_get_fn;
        };
        if (void* loc_accessor_cls = find_class("Core.Localization.Utils", "LocalizationAccessor")) {
            resolve_lru(loc_accessor_cls, "m_integerKeyCache", bindings_.lru_int, fn_lru_int_try_get_);
            resolve_lru(loc_accessor_cls, "m_stringKeyCache", bindings_.lru_str, fn_lru_str_try_get_);
            if (fn_lru_int_try_get_ != nullptr && fn_lru_int_try_get_ == fn_lru_str_try_get_) {
                fn_lru_str_try_get_ = nullptr;
                bindings_.lru_str = {};
            }
        }
    }

    // Combat/action-bar Slot refresh isolation at the root parent: isolate Slot.s_refreshHandler
    // per session (each session owns its own SlotRefreshHandler whose async ApplyRefresh UniTask
    // runs natively in that session's context) and guard the single parent entry Slot.Refresh()
    // so any out-of-context caller still queues into the slot's owning session handler.
    fn_slot_refresh_ = nullptr;
    bool slot_refresh_handler_isolated = false;
    if (void* ui_slot_cls = find_class("Core.UILogic.Components.Slots", "Slot")) {
        if (void* refresh_handler_field = class_get_field(ui_slot_cls, "s_refreshHandler")) {
            const int flags = bindings_.field_get_flags(refresh_handler_field);
            void* handler_cls = field_class(refresh_handler_field);
            if ((flags & 0x0010) != 0 && (flags & 0x0040) == 0 && handler_cls != nullptr &&
                !bindings_.class_is_valuetype(handler_cls) &&
                bindings_.class_get_method_from_name(handler_cls, ".ctor", 0) != nullptr) {
                slot_refresh_handler_isolated = RegisterStaticIsolationRefField(
                    ui_slot_cls, refresh_handler_field, handler_cls, true, false, false);
            }
        }
        void* candidate = nullptr;
        if (resolve_fn(ui_slot_cls, "Refresh", 0, candidate) && candidate != nullptr &&
            AnalyzeSafeX64Prologue(reinterpret_cast<const std::uint8_t*>(candidate), 16u).stolen_bytes >= 5u) {
            fn_slot_refresh_ = candidate;
        }
    }

    // Resilient entity look resolution & deferred entity population: prevents a missing look
    // for one map actor from throwing NullReferenceException and aborting all remaining spawns.
    fn_resolve_entity_look_ = nullptr;
    bindings_.entity_look = {};
    {
        void* look_svc_cls = find_class(
            targets_.entity_look_service_namespace.c_str(),
            targets_.entity_look_service_type.c_str());
        void* look_cls = find_class(
            targets_.entity_look_namespace.c_str(),
            targets_.entity_look_type.c_str());
        void* info_cls = find_class(
            targets_.entity_info_namespace.c_str(),
            targets_.entity_info_type.c_str());
        void* null_ref_cls = find_class("System", "NullReferenceException");
        const void* pop_mi = bindings_.class_get_method_from_name(
            entity_population_cls, targets_.entity_population_populate_method.c_str(), 1);
        const void* resolve_look_mi = look_svc_cls
            ? bindings_.class_get_method_from_name(
                  look_svc_cls, targets_.entity_look_service_resolve_look_method.c_str(), 1)
            : nullptr;
        const void* cached_look_mi = look_svc_cls
            ? bindings_.class_get_method_from_name(
                  look_svc_cls, targets_.entity_look_service_cached_look_method.c_str(), 1)
            : nullptr;
        const void* copy_look_mi = look_cls
            ? bindings_.class_get_method_from_name(look_cls, targets_.entity_look_copy_method.c_str(), 0)
            : nullptr;
        const void* entity_id_mi = info_cls
            ? bindings_.class_get_method_from_name(info_cls, targets_.entity_info_id_method.c_str(), 0)
            : nullptr;
        void* resolve_look_fn = nullptr;
        if (pop_mi && resolve_look_mi && cached_look_mi && copy_look_mi && entity_id_mi && null_ref_cls &&
            LoadMethodPointer(resolve_look_mi, resolve_look_fn) &&
            AnalyzeSafeX64Prologue(reinterpret_cast<const std::uint8_t*>(resolve_look_fn), 16u).stolen_bytes >= 5u &&
            LoadMethodPointer(cached_look_mi, bindings_.entity_look.cached_look) &&
            LoadMethodPointer(copy_look_mi, bindings_.entity_look.copy_look) &&
            LoadMethodPointer(entity_id_mi, bindings_.entity_look.entity_id)) {
            fn_resolve_entity_look_ = resolve_look_fn;
            bindings_.entity_look.populate_mi = pop_mi;
            bindings_.entity_look.resolve_look_mi = resolve_look_mi;
            bindings_.entity_look.cached_look_mi = cached_look_mi;
            bindings_.entity_look.copy_look_mi = copy_look_mi;
            bindings_.entity_look.entity_id_mi = entity_id_mi;
            bindings_.entity_look.null_ref_exception_class = null_ref_cls;
            bindings_.entity_look.ready = true;
        }
    }

    // Cross-session live animated asset retention: prevents global cache eviction on one
    // account's map changes from releasing SkinAssets/AnimatedObjectDefinitions still rendered
    // by another account's scene.
    fn_clean_animated_defs_ = nullptr;
    fn_clean_animated_skins_ = nullptr;
    fn_release_live_animated_asset_ = nullptr;
    bindings_.asset_retention = {};
    {
        auto is_safe_prologue = [](void* fn) -> bool {
            return fn != nullptr &&
                AnalyzeSafeX64Prologue(reinterpret_cast<const std::uint8_t*>(fn), 16u).stolen_bytes >= 5u;
        };
        void* cache_cls = find_class(
            targets_.animated_asset_cache_namespace.c_str(),
            targets_.animated_asset_cache_type.c_str());
        void* addr_util_cls = find_class("Ankama.AddressableUtilities.Runtime", "AddressableUtility");
        void* scene_cls = find_class("UnityEngine.SceneManagement", "Scene");
        void* time_cls = find_class("UnityEngine", "Time");
        void* anim2d_cls = bindings_.skin.animator2d_class != nullptr
            ? bindings_.skin.animator2d_class
            : find_class(targets_.animator2d_namespace.c_str(), targets_.animator2d_type.c_str());
        void* skin_asset_cls = find_class("Ankama.Animations.Rendering", "SkinAsset");
        if (!skin_asset_cls) {
            skin_asset_cls = find_class("Ankama.Animations", "SkinAsset");
        }
        void* clean_defs_fn = nullptr;
        void* clean_skins_fn = nullptr;
        void* release_fn = nullptr;

        if (cache_cls && addr_util_cls && scene_cls && anim2d_cls &&
            method_is_generic && method_get_object && method_get_from_reflection &&
            resolve_fn(cache_cls, targets_.animated_asset_cache_clean_definitions_method.c_str(), 0, clean_defs_fn) &&
            resolve_fn(cache_cls, targets_.animated_asset_cache_clean_skins_method.c_str(), 0, clean_skins_fn) &&
            is_safe_prologue(clean_defs_fn) && is_safe_prologue(clean_skins_fn)) {
            // Find the 1-arg generic AddressableUtility.Release<T>(T handle) overload
            // (excluding AsyncOperationHandle<T> and non-generic AsyncOperationHandle).
            const void* open_release_mi = nullptr;
            void* m_iter = nullptr;
            while (const void* m = class_get_methods(addr_util_cls, &m_iter)) {
                const char* mname = method_get_name(m);
                if (!mname || std::strcmp(mname, "Release") != 0 ||
                    method_get_param_count(m) != 1u || !method_is_generic(m)) {
                    continue;
                }
                const void* p0_type = method_get_param(m, 0u);
                void* p0_cls = p0_type ? bindings_.class_from_type(p0_type) : nullptr;
                const char* p0_name = p0_cls ? bindings_.class_get_name(p0_cls) : nullptr;
                if (p0_name && std::strncmp(p0_name, "AsyncOperationHandle", 20u) == 0) {
                    continue;
                }
                open_release_mi = m;
                break;
            }
            if (open_release_mi != nullptr) {
                void* method_obj = method_get_object(open_release_mi, addr_util_cls);
                void* close_type_cls = skin_asset_cls ? skin_asset_cls : unity_obj_cls;
                void* close_type_obj = close_type_cls
                    ? bindings_.type_get_object(bindings_.class_get_type(close_type_cls))
                    : nullptr;
                void* rt_method_cls = method_obj ? bindings_.object_get_class(method_obj) : nullptr;
                const void* make_gen_mi = rt_method_cls
                    ? bindings_.class_get_method_from_name(rt_method_cls, "MakeGenericMethod", 1)
                    : nullptr;
                void* type_arr = (make_gen_mi && close_type_obj)
                    ? bindings_.array_new(system_type_cls, 1u)
                    : nullptr;
                if (type_arr != nullptr) {
                    auto** elems = reinterpret_cast<void**>(
                        static_cast<std::uint8_t*>(type_arr) + bindings_.array_header_bytes);
                    if (bindings_.gc_wbarrier_set_field != nullptr) {
                        bindings_.gc_wbarrier_set_field(type_arr, &elems[0], close_type_obj);
                    } else {
                        elems[0] = close_type_obj;
                    }
                    void* args[1]{type_arr};
                    void* exc = nullptr;
                    void* closed_obj = bindings_.runtime_invoke(make_gen_mi, method_obj, args, &exc);
                    if (exc == nullptr && closed_obj != nullptr) {
                        const void* closed_mi = method_get_from_reflection(closed_obj);
                        LoadMethodPointer(closed_mi, release_fn);
                    }
                }
            }

            // Discover all AnimatedObjectDefinition, SkinAsset, and List<SkinAsset> fields on Animator2D by type.
            auto& ar = bindings_.asset_retention;
            ar.animator2d_class = anim2d_cls;
            for (void* cur = anim2d_cls; cur != nullptr; cur = class_get_parent(cur)) {
                void* f_iter = nullptr;
                while (void* f = bindings_.class_get_fields(cur, &f_iter)) {
                    if ((bindings_.field_get_flags(f) & (0x10 | 0x40)) != 0) continue;
                    void* fcls = field_class(f);
                    const char* fname = fcls ? bindings_.class_get_name(fcls) : nullptr;
                    if (!fname) continue;
                    if (std::strcmp(fname, "AnimatedObjectDefinition") == 0 ||
                        std::strcmp(fname, "SkinAsset") == 0) {
                        ar.animator_asset_ref_fields.push_back(f);
                    } else if (std::strncmp(fname, "List`1", 6u) == 0) {
                        void* items_f = class_get_field(fcls, "_items");
                        void* size_f = class_get_field(fcls, "_size");
                        void* items_arr_cls = field_class(items_f);
                        void* elem_cls = (items_arr_cls && bindings_.class_get_element_class)
                            ? bindings_.class_get_element_class(items_arr_cls)
                            : nullptr;
                        const char* elem_name = elem_cls ? bindings_.class_get_name(elem_cls) : nullptr;
                        if (items_f && size_f && elem_name && std::strcmp(elem_name, "SkinAsset") == 0) {
                            ar.animator_skin_list_fields.push_back(f);
                            ar.skins_list_items_field = items_f;
                            ar.skins_list_size_field = size_f;
                        }
                    }
                }
            }

            LoadMethodPointer(bindings_.class_get_method_from_name(scene_cls, "IsValid", 0), ar.scene_is_valid);
            LoadMethodPointer(bindings_.class_get_method_from_name(scene_cls, "get_isLoaded", 0), ar.scene_is_loaded);
            LoadMethodPointer(bindings_.class_get_method_from_name(scene_cls, "get_rootCount", 0), ar.scene_get_root_count);
            if (const void* get_roots_mi = bindings_.class_get_method_from_name(scene_cls, "GetRootGameObjects", 1)) {
                LoadMethodPointer(get_roots_mi, ar.scene_get_root_game_objects);
                const void* list_param = method_get_param(get_roots_mi, 0u);
                if (void* list_cls = list_param ? bindings_.class_from_type(list_param) : nullptr) {
                    ar.game_object_list_class = list_cls;
                    ar.game_object_list_ctor = bindings_.class_get_method_from_name(list_cls, ".ctor", 0);
                    ar.game_object_list_get_count_mi = bindings_.class_get_method_from_name(list_cls, "get_Count", 0);
                    ar.game_object_list_get_item_mi = bindings_.class_get_method_from_name(list_cls, "get_Item", 1);
                    ar.game_object_list_clear_mi = bindings_.class_get_method_from_name(list_cls, "Clear", 0);
                    LoadMethodPointer(ar.game_object_list_get_count_mi, ar.game_object_list_get_count);
                    LoadMethodPointer(ar.game_object_list_get_item_mi, ar.game_object_list_get_item);
                    LoadMethodPointer(ar.game_object_list_clear_mi, ar.game_object_list_clear);
                }
            }
            if (time_cls != nullptr) {
                LoadMethodPointer(bindings_.class_get_method_from_name(time_cls, "get_frameCount", 0),
                                  ar.time_get_frame_count);
            }

            const bool scene_ready =
                ar.scene_is_valid && ar.scene_is_loaded && ar.scene_get_root_count &&
                ar.scene_get_root_game_objects && ar.game_object_list_class &&
                ar.game_object_list_ctor && ar.game_object_list_get_count &&
                ar.game_object_list_get_item && ar.game_object_list_clear;
            if (is_safe_prologue(release_fn) && scene_ready &&
                !ar.animator_asset_ref_fields.empty() && !ar.animator_skin_list_fields.empty()) {
                fn_clean_animated_defs_ = clean_defs_fn;
                fn_clean_animated_skins_ = clean_skins_fn;
                fn_release_live_animated_asset_ = release_fn;
                ar.ready = true;
            } else {
                ar = {};
            }
        }
    }

    // Close UniTask's three generic runner definitions against concrete AOT state machines
    // from public Cysharp.Threading.Tasks.UniTaskExtensions to obtain the shared method pointers.
    // Note: il2cpp_runtime_invoke does not perform virtual dispatch; resolve MakeGenericType on
    // the concrete System.RuntimeType class rather than abstract System.Type (which throws).
    void* unitask_void_sm_cls = nullptr;
    void* unitask_sm_cls = nullptr;
    void* unitask_t_sm_cls = nullptr;
    void* unitask_t_result_cls = nullptr;
    {
        void* ut_iter = nullptr;
        while (void* nested = bindings_.class_get_nested_types(unitask_ext_cls, &ut_iter)) {
            const char* nname = bindings_.class_get_name(nested);
            if (!nname || std::strchr(nname, '`') != nullptr || !bindings_.class_is_valuetype(nested)) {
                continue;
            }
            void* builder_field = class_get_field(nested, "<>t__builder");
            void* builder_cls = field_class(builder_field);
            if (!builder_cls) {
                continue;
            }
            if (!unitask_void_sm_cls && builder_cls == unitask_void_builder_cls) {
                unitask_void_sm_cls = nested;
            } else if (!unitask_sm_cls && builder_cls == unitask_builder_cls) {
                unitask_sm_cls = nested;
            } else if (!unitask_t_sm_cls) {
                const char* bname = bindings_.class_get_name(builder_cls);
                if (bname && std::strcmp(bname, "AsyncUniTaskMethodBuilder`1") == 0) {
                    const void* set_res = bindings_.class_get_method_from_name(builder_cls, "SetResult", 1);
                    const void* res_type = set_res ? method_get_param(set_res, 0u) : nullptr;
                    void* res_cls = res_type ? bindings_.class_from_type(res_type) : nullptr;
                    if (res_cls) {
                        unitask_t_sm_cls = nested;
                        unitask_t_result_cls = res_cls;
                    }
                }
            }
            if (unitask_void_sm_cls && unitask_sm_cls && unitask_t_sm_cls) {
                break;
            }
        }
    }
    if (!unitask_void_sm_cls || !unitask_sm_cls || !unitask_t_sm_cls || !unitask_t_result_cls) {
        out.detail = "Failed to locate concrete UniTaskExtensions state machines.";
        return out.ok;
    }
    std::string unitask_close_err;
    auto make_closed_generic = [&](void* generic_def, void* arg0, void* arg1) -> void* {
        if (!generic_def || !arg0) {
            unitask_close_err = "null_generic_args";
            return nullptr;
        }
        const std::size_t argc = arg1 ? 2u : 1u;
        void* def_obj = bindings_.type_get_object(bindings_.class_get_type(generic_def));
        void* arg0_obj = bindings_.type_get_object(bindings_.class_get_type(arg0));
        void* arg1_obj = arg1 ? bindings_.type_get_object(bindings_.class_get_type(arg1)) : nullptr;
        if (!def_obj || !arg0_obj || (arg1 && !arg1_obj)) {
            unitask_close_err = "type_get_object_failed";
            return nullptr;
        }
        void* runtime_type_cls = bindings_.object_get_class(def_obj);
        const void* make_generic_mi = runtime_type_cls
            ? bindings_.class_get_method_from_name(runtime_type_cls, "MakeGenericType", 1)
            : nullptr;
        if (make_generic_mi == nullptr) {
            unitask_close_err = "runtime_type_make_generic_missing";
            return nullptr;
        }
        void* type_arr = bindings_.array_new(system_type_cls, argc);
        if (!type_arr) {
            unitask_close_err = "array_new_failed";
            return nullptr;
        }
        auto** elems = reinterpret_cast<void**>(
            static_cast<std::uint8_t*>(type_arr) + bindings_.array_header_bytes);
        auto set_elem = [&](std::size_t idx, void* val) {
            if (bindings_.gc_wbarrier_set_field != nullptr) {
                bindings_.gc_wbarrier_set_field(type_arr, &elems[idx], val);
            } else {
                elems[idx] = val;
            }
        };
        set_elem(0u, arg0_obj);
        if (arg1_obj) set_elem(1u, arg1_obj);
        void* invoke_args[1]{type_arr};
        void* exc = nullptr;
        void* closed_obj = bindings_.runtime_invoke(make_generic_mi, def_obj, invoke_args, &exc);
        if (exc != nullptr) {
            void* exc_cls = bindings_.object_get_class(exc);
            const char* exc_name = exc_cls ? bindings_.class_get_name(exc_cls) : "unknown";
            unitask_close_err = std::string("make_generic_exc:") + (exc_name ? exc_name : "unknown");
            return nullptr;
        }
        if (closed_obj == nullptr) {
            unitask_close_err = "make_generic_returned_null";
            return nullptr;
        }
        void* closed_cls = class_from_system_type(closed_obj);
        if (closed_cls == nullptr) {
            unitask_close_err = "class_from_system_type_failed";
        }
        return closed_cls;
    };
    const std::array<void*, kUniTaskRunnerKindCount> unitask_runners{{
        make_closed_generic(unitask_void_runner_def, unitask_void_sm_cls, nullptr),
        make_closed_generic(unitask_runner_def, unitask_sm_cls, nullptr),
        make_closed_generic(unitask_t_runner_def, unitask_t_sm_cls, unitask_t_result_cls),
    }};
    fn_unitask_set_sm_.fill(nullptr);
    fn_unitask_run_.fill(nullptr);
    fn_unitask_return_.fill(nullptr);
    fn_unitask_try_return_.fill(nullptr);
    for (std::size_t r = 0u; r < kUniTaskRunnerKindCount; ++r) {
        void* runner_cls = unitask_runners[r];
        if (!runner_cls) {
            out.detail = "Failed to close UniTask runner kind=" + std::to_string(r) +
                         " reason=" + unitask_close_err;
            return out.ok;
        }
        if (!resolve_fn(runner_cls, "SetStateMachine", 2, fn_unitask_set_sm_[r]) ||
            !resolve_fn(runner_cls, "Run", 0, fn_unitask_run_[r]) ||
            !resolve_fn(runner_cls, "Return", 0, fn_unitask_return_[r])) {
            out.detail = "Failed to resolve UniTask shared runner methods kind=" + std::to_string(r);
            return out.ok;
        }
        if (r > 0u) {
            if (!resolve_fn(runner_cls, "TryReturn", 0, fn_unitask_try_return_[r])) {
                out.detail = "Failed to resolve UniTask shared runner TryReturn kind=" + std::to_string(r);
                return out.ok;
            }
            // COMDAT folding can merge void Return() with bool TryReturn() (e.g. AsyncUniTask<T, R>).
            // Keep the bool-returning TryReturn detour so AL is preserved for TryReturn callers.
            if (fn_unitask_try_return_[r] == fn_unitask_return_[r]) {
                fn_unitask_return_[r] = nullptr;
            }
        }
    }

    for (std::size_t i = 0u; i < 4u; ++i) {
        if (!resolve_fn(bindings_.event_bus_class, targets_.event_bus_process_queue_methods[i].c_str(), 0, fn_bus_zero_arg_[i])) {
            out.detail = "Failed to resolve EventBus queue-drain method pointer.";
            return out.ok;
        }
    }

    std::size_t preload_map_tracker_matches = 0u;
    bindings_.preload_map_tracker = {};

    // Dynamically discover compiler-generated async state machines (zero hardcoded d__N suffixes).
    auto collect_state_machines = [&](void* declaring_cls, StateMachineOwnerKind kind,
                                      void* context_field = nullptr, void* captured_type = nullptr,
                                      const std::string& method_prefix = {},
                                      bool require_this_field = true) {
        void* iter = nullptr;
        std::size_t candidates = 0;
        while (void* nested = bindings_.class_get_nested_types(declaring_cls, &iter)) {
            const char* nname = bindings_.class_get_name(nested);
            if (nname == nullptr || std::strchr(nname, '`') != nullptr) {
                continue;
            }
            if (!method_prefix.empty() && std::strncmp(nname, method_prefix.c_str(), method_prefix.size()) != 0)
                continue;
            if (kind == StateMachineOwnerKind::PreviewInline &&
                !FindUniqueInstanceField(nested, switch_tp_awaiter_cls)) continue;
            void* this_field = nullptr;
            if (require_this_field) {
                this_field = captured_type ? FindUniqueInstanceField(nested, captured_type)
                                           : class_get_field(nested, "<>4__this");
                if (this_field == nullptr) {
                    continue;
                }
            }
            const void* move_next_mi = bindings_.class_get_method_from_name(nested, "MoveNext", 0);
            void* move_next_fn = nullptr;
            if (move_next_mi) ++candidates;
            if (state_machine_hook_count_ >= kMaxStateMachineDetours || !LoadMethodPointer(move_next_mi, move_next_fn)) {
                continue;
            }
            const auto plan = AnalyzeSafeX64Prologue(
                reinterpret_cast<const std::uint8_t*>(move_next_fn), 16u);
            if (plan.stolen_bytes < 5u) {
                continue;
            }
            const bool is_vt = bindings_.class_is_valuetype(nested);
            const std::size_t raw_off = this_field ? field_get_offset(this_field) : 0u;
            const std::size_t unboxed_off = this_field ? ComputeStateMachineThisOffset(raw_off, is_vt) : 0u;
            if (kind == StateMachineOwnerKind::PreviewInline) bindings_.preview_task_class = nested;
            auto& slot = state_machine_hooks_[state_machine_hook_count_++];
            slot.owner_kind = kind;
            slot.owner_class = declaring_cls;
            slot.this_field = this_field;
            slot.context_field = context_field;
            slot.is_valuetype = is_vt;
            slot.tracks_map_load_operation = false;
            slot.unboxed_this_offset = unboxed_off;
            slot.target_fn = move_next_fn;
            // Identify MapService.PreLoadMap structurally via its compiler-generated state machine
            // and closure holding a unique bool (transition-completed flag) and unique MapService ref.
            if (kind == StateMachineOwnerKind::MapService &&
                std::strncmp(nname, "<PreLoadMap>d__", 15) == 0) {
                void* state_f = class_get_field(nested, "<>1__state");
                void* closure_f = class_get_field(nested, "<>8__1");
                void* closure_cls = field_class(closure_f);
                if (state_f && closure_f && closure_cls && !bindings_.class_is_valuetype(closure_cls)) {
                    void* suspended_f = FindUniqueInstanceField(closure_cls, boolean_type);
                    void* owner_f = FindUniqueInstanceField(closure_cls, map_service_cls);
                    if (suspended_f && owner_f) {
                        bindings_.preload_map_tracker.state_field = state_f;
                        bindings_.preload_map_tracker.closure_field = closure_f;
                        bindings_.preload_map_tracker.closure_suspended_field = suspended_f;
                        bindings_.preload_map_tracker.is_valuetype = is_vt;
                        bindings_.preload_map_tracker.unboxed_state_offset =
                            ComputeStateMachineThisOffset(field_get_offset(state_f), is_vt);
                        bindings_.preload_map_tracker.unboxed_closure_offset =
                            ComputeStateMachineThisOffset(field_get_offset(closure_f), is_vt);
                        slot.tracks_map_load_operation = true;
                        ++preload_map_tracker_matches;
                    }
                }
            }
        }
        return candidates;
    };

    // Pure UniTask async continuations (EntityPopulation, FightPreview, PanelView, TooltipOwner,
    // Placement, LauncherService, GameStart, FightTurn/Resume/Entities/Marks, WorldMask, MapFrustum,
    // CameraController, EntityManager, EntityAggro, ScreenService, Viewport, Options, and UI view
    // hubs) are propagated centrally by UniTask/Addressables/DOTween. Only session entry boundaries
    // (EventBus worker threads, CartographyView UI callbacks) and hooks with custom post-step logic
    // (Compositor, MapService, MapRenderer, CameraService, MinimapFilter, PreviewInline) remain.

    // Keep fight preview ThreadPool switches inline on the main thread inside secondary sessions.
    {
        const auto start = state_machine_hook_count_;
        const auto count = collect_state_machines(
            preview_engine_cls, StateMachineOwnerKind::PreviewInline, nullptr, nullptr, {}, false);
        if (count != 1 || state_machine_hook_count_ != start + count) {
            out.detail = "Missing or ambiguous fight preview worker continuation.";
            return out.ok;
        }
    }

    // Cartography view continuations resolve session ownership via their event bus.
    bindings_.cartography_bus_field = member(carto_cls, targets_.cartography_view_bus_field);
    {
        const auto start = state_machine_hook_count_;
        const bool valid = carto_cls && bindings_.cartography_bus_field &&
            !(bindings_.field_get_flags(bindings_.cartography_bus_field) & 0x0010) &&
            field_class(bindings_.cartography_bus_field) == map_bus_type;
        const auto count = valid
            ? collect_state_machines(carto_cls, StateMachineOwnerKind::ViewHub, bindings_.cartography_bus_field)
            : 0u;
        if (!valid || !count || state_machine_hook_count_ != start + count) {
            out.detail = "Incomplete session bus continuations for " + targets_.cartography_view_bus_field.owner;
            return out.ok;
        }
    }

    // Nested types are declared on their concrete class. The base view scan
    // cannot see the banner's filter tasks, which resume after NextFrame.
    const auto filter_start = state_machine_hook_count_;
    const auto filters = collect_state_machines(
        ctx.minimap_view_cls, StateMachineOwnerKind::MinimapFilter, nullptr, ctx.minimap_view_cls);
    if (!filters || state_machine_hook_count_ != filter_start + filters) {
        out.detail = "Incomplete minimap filter continuations.";
        return out.ok;
    }

    collect_state_machines(comp_base_cls, StateMachineOwnerKind::Compositor);
    collect_state_machines(bindings_.game_compositor_class, StateMachineOwnerKind::Compositor);
    collect_state_machines(bindings_.event_bus_class, StateMachineOwnerKind::EventBus);
    collect_state_machines(map_service_cls, StateMachineOwnerKind::MapService, map_service_bus_field);
    if (preload_map_tracker_matches != 1u || !bindings_.preload_map_tracker.Complete()) {
        out.detail = "Missing or ambiguous MapService PreLoadMap closure contract.";
        return out.ok;
    }
    collect_state_machines(map_renderer_cls, StateMachineOwnerKind::MapRenderer);
    collect_state_machines(camera_service_cls, StateMachineOwnerKind::CameraService);

    // Discover concrete UI view hub subclasses to resolve the single shared default-layer
    // getter and widget hub layout (their async continuations are routed centrally by UniTask).
    bindings_.cell_renderers.clear();
    fn_view_hub_default_layer_ = nullptr;
    for (std::size_t i = 0u; i < asm_count; ++i) {
        const void* img = assembly_get_image(assemblies[i]);
        if (img == nullptr) {
            continue;
        }
        const std::size_t cls_count = image_get_class_count(img);
        for (std::size_t j = 0u; j < cls_count; ++j) {
            void* cls = image_get_class(img, j);
            if (cls == nullptr) {
                continue;
            }
            void* parent = class_get_parent(cls);
            if (parent == nullptr) {
                continue;
            }
            // Derived renderers inherit their cell service. Cache the declaring type once at startup.
            const char* ns = bindings_.class_get_namespace(cls);
            if (ns && !*ns && bindings_.class_is_assignable_from(renderer_contract, cls)) {
                void* iter = nullptr;
                void* cells = nullptr;
                while (void* field = bindings_.class_get_fields(cls, &iter)) {
                    if ((bindings_.field_get_flags(field) & 0x0010) || field_class(field) != cells_contract) continue;
                    if (cells) {
                        out.detail = "Ambiguous cell renderer service.";
                        return out.ok;
                    }
                    cells = field;
                }
                if (cells) bindings_.cell_renderers.push_back({cls, cells});
            }
            const char* name = bindings_.class_get_name(cls);
            if (name && std::strcmp(name, "WidgetManager") == 0) {
                if (void* element = unique_element(parent)) {
                    bindings_.widget_manager_class = cls;
                    bindings_.widget_element_field = element;
                }
            }
            const char* parent_name = bindings_.class_get_name(parent);
            if (parent_name == nullptr ||
                std::strcmp(parent_name, targets_.view_hub_base_type.c_str()) != 0) {
                continue;
            }
            // The generic view loader inserts the widget tree directly into its default layer.
            void* hub_iter = nullptr;
            while (void* field = bindings_.class_get_fields(cls, &hub_iter)) {
                if (bindings_.field_get_flags(field) & 0x0010) continue;
                void* type = field_class(field);
                const char* type_name = type ? bindings_.class_get_name(type) : nullptr;
                if (type_name && std::strcmp(type_name, "WidgetManager") == 0) {
                    bindings_.widget_hub_class = cls;
                    bindings_.widget_manager_field = field;
                }
            }
            if (fn_view_hub_default_layer_ == nullptr) {
                bindings_.runtime_class_init(parent);
                resolve_fn(parent, targets_.view_hub_default_layer_method.c_str(), 0, fn_view_hub_default_layer_);
            }
        }
    }
    if (fn_view_hub_default_layer_ == nullptr) {
        out.detail = "Failed to resolve UI view hub default-layer method pointer.";
        return out.ok;
    }

    if (bindings_.cell_renderers.empty()) {
        out.detail = "No cell renderer service found.";
        return out.ok;
    }
    // Verify every direct detour target prologue is safely relocatable before claiming resolved.
    struct NamedDetourTarget {
        const char* name;
        void* fn;
    };
    const NamedDetourTarget direct_targets[]{
        {"relogin_token_wait", fn_relogin_token_wait_},
        {"auth_screen_ctor", fn_auth_screen_ctor_},
        {"console_service_reset", fn_console_service_reset_},
        {"audio_master_start", fn_audio_master_start_},
        {"animated_sound_trigger", fn_animated_sound_trigger_},
        {"vfx_sound_update", fn_vfx_sound_update_},
        {"fight_input_checker_update", fn_fight_input_checker_update_},
        {"render_set_world_passes", fn_render_set_world_passes_},
        {"render_pipeline_reinit", fn_render_pipeline_reinit_},
        {"post_process_update", fn_post_process_update_},
        {"transition_prepare", fn_transition_prepare_},
        {"transition_start", fn_transition_start_},
        {"minimap_update", fn_minimap_update_},
        {"cartography_draw", fn_cartography_draw_},
        {"input_action_call_listeners", fn_input_action_call_listeners_},
        {"account_options", fn_account_options_},
        {"option_loaded", fn_option_loaded_},
        {"cell_update", fn_cell_update_},
        {"cell_remove", fn_cell_remove_},
        {"character_entry", fn_character_entry_},
        {"actions_assigned", fn_actions_assigned_},
        {"cursor_update", fn_cursor_update_},
        {"compositor_awake", fn_compositor_awake_},
        {"bus_network_dispatch", fn_bus_network_dispatch_},
        {"bus_zero_0", fn_bus_zero_arg_[0]},
        {"bus_zero_1", fn_bus_zero_arg_[1]},
        {"bus_zero_2", fn_bus_zero_arg_[2]},
        {"bus_zero_3", fn_bus_zero_arg_[3]},
        {"loc_init", fn_loc_init_},
        {"dc_load_data", fn_dc_load_data_},
        {"dc_load_phase", fn_dc_load_phase_},
        {"launcher_connect", fn_launcher_connect_},
        {"launcher_disconnect", fn_launcher_disconnect_},
        {"app_quit", fn_app_quit_},
        {"camera_main", fn_camera_main_},
        {"find_with_tag", fn_find_with_tag_},
        {"active_scene", fn_active_scene_},
        {"create_game_object", fn_create_game_object_},
        {"clone_single", fn_clone_single_},
        {"instantiate_single", fn_instantiate_single_},
        {"dont_destroy", fn_dont_destroy_},
        {"ui_layers_add_view", fn_ui_layers_add_view_},
        {"ui_layers_init", fn_ui_layers_init_},
        {"hud_visibility", fn_hud_visibility_},
        {"ui_layers_clear", fn_ui_layers_clear_},
        {"view_hub_default_layer", fn_view_hub_default_layer_},
        {"delegate_list_add", fn_delegate_list_add_},
        {"delegate_list_remove", fn_delegate_list_remove_},
        {"delegate_list_clear", fn_delegate_list_clear_},
        {"async_op_invoke_completion", fn_async_op_invoke_completion_},
        {"tween_add_active", fn_tween_add_active_},
        {"tween_despawn", fn_tween_despawn_},
        {"tween_on_callback", fn_tween_on_callback_},
        {"event_dispatcher_process", fn_event_dispatcher_process_},
        {"options_load_all", fn_options_load_all_},
        {"options_save_all", fn_options_save_all_},
        {"options_game_stopped", fn_options_game_stopped_},
        {"options_container_save", fn_options_container_save_},
        {"options_subscribe_after_load", fn_options_subscribe_after_load_},
        {"camera_service_ctor", fn_camera_service_ctor_},
        {"map_renderer_load_camera", fn_map_renderer_load_camera_},
        {"entity_manager_init", fn_entity_manager_init_},
        {"entity_populate", fn_entity_populate_},
        {"entity_build", fn_entity_build_},
        {"entity_build_look", fn_entity_build_look_},
        {"entity_recycle", fn_entity_recycle_},
        {"entity_visibility", fn_entity_visibility_},
        {"entity_move", fn_entity_move_},
        {"actor_converter_init", fn_actor_converter_init_},
        {"actor_converter_create_typed", fn_actor_converter_create_typed_},
        {"actor_converter_convert", fn_actor_converter_convert_},
        {"actor_converter_register_registry", fn_actor_converter_register_registry_},
        {"window_title_apply", fn_window_title_apply_},
        {"map_controller_update", fn_map_controller_update_},
        {"floor_element_on_enable", fn_floor_element_on_enable_},
        {"switch_threadpool_unsafe", fn_switch_threadpool_unsafe_},
    };
    auto format_bad_target = [&](const char* name, void* fn) -> std::string {
        const auto base_addr = reinterpret_cast<std::uintptr_t>(game_assembly_module_);
        const auto fn_addr = reinterpret_cast<std::uintptr_t>(fn);
        const auto rva = (fn_addr >= base_addr) ? (fn_addr - base_addr) : fn_addr;
        static constexpr char kHex[] = "0123456789abcdef";
        std::string s = std::string(name) + "@0x";
        for (int shift = 28; shift >= 0; shift -= 4) {
            s.push_back(kHex[(rva >> shift) & 0xFu]);
        }
        s.push_back('[');
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(fn);
        for (std::size_t b = 0u; b < 12u; ++b) {
            if (b > 0u) s.push_back(' ');
            s.push_back(kHex[(bytes[b] >> 4u) & 0xFu]);
            s.push_back(kHex[bytes[b] & 0xFu]);
        }
        s.push_back(']');
        return s;
    };
    auto check_prologue = [](void* fn) -> bool {
        if (fn == nullptr) return true;
        const auto plan = AnalyzeSafeX64Prologue(reinterpret_cast<const std::uint8_t*>(fn), 16u);
        return plan.stolen_bytes >= 5u;
    };
    std::string bad_targets;
    auto check_named = [&](const char* name, void* fn) {
        if (!check_prologue(fn)) {
            if (!bad_targets.empty()) bad_targets += ", ";
            bad_targets += format_bad_target(name, fn);
        }
    };
    for (const auto& target : direct_targets) {
        check_named(target.name, target.fn);
    }
    const char* kUtNames[kUniTaskRunnerKindCount][4] = {
        {"ut_void_setsm", "ut_void_run", "ut_void_return", "ut_void_tryreturn"},
        {"ut_task_setsm", "ut_task_run", "ut_task_return", "ut_task_tryreturn"},
        {"ut_taskr_setsm", "ut_taskr_run", "ut_taskr_return", "ut_taskr_tryreturn"},
    };
    for (std::size_t r = 0u; r < kUniTaskRunnerKindCount; ++r) {
        check_named(kUtNames[r][0], fn_unitask_set_sm_[r]);
        check_named(kUtNames[r][1], fn_unitask_run_[r]);
        check_named(kUtNames[r][2], fn_unitask_return_[r]);
        check_named(kUtNames[r][3], fn_unitask_try_return_[r]);
    }
    if (!bad_targets.empty()) {
        out.detail = "Unsafely detourable target prologues: " + bad_targets;
        return out.ok;
    }

    owner_thread_id_ = CurrentOsThreadId();
    resolved_ = true;
    out.ok = true;
    out.state_machine_detours_planned = state_machine_hook_count_;
    out.detail = "SecondaryCompositorBootstrap resolved cleanly (slot_refresh_parent=" +
                 std::string(fn_slot_refresh_ != nullptr ? "1" : "0") +
                 " slot_handler_iso=" + std::string(slot_refresh_handler_isolated ? "1" : "0") +
                 " entity_look=" + (bindings_.entity_look.ready ? "1" : "0") +
                 " asset_retention=" + (bindings_.asset_retention.ready ? "1" : "0") + ").";
    return out.ok;
#else
    (void)ctx;
    out.detail = "SecondaryCompositorBootstrap native resolution requires Windows x64.";
    return false;
#endif
}

}  // namespace single_window::adapters::sessions::dofus
