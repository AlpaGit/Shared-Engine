#include "Runtime/Adapters/Presentation/Dofus/DofusUiBindings.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <cstring>

namespace single_window::adapters::presentation::dofus {

namespace {

#ifdef _WIN32
template <typename T>
bool LoadSym(HMODULE mod, const char* name, T& out) noexcept {
    out = reinterpret_cast<T>(GetProcAddress(mod, name));
    return out != nullptr;
}
#endif

std::int32_t ReadEnumInt(const DofusUiBindings& b, void* enum_cls, const char* field_name) noexcept {
    if (!enum_cls || !b.class_get_field || !b.field_static_get_value) return -1;
    const void* f = b.class_get_field(enum_cls, field_name);
    if (!f) return -1;
    std::int32_t v = -1;
    b.field_static_get_value(f, &v);
    return v;
}

const void* FindUniqueMethod(const DofusUiBindings& b, void* cls, const char* name,
                             int nargs, bool inherited) noexcept {
    if (!name || !*name || !b.class_get_methods || !b.method_get_name || !b.method_get_param_count) return nullptr;
    for (void* c = cls; c; c = inherited && b.class_get_parent ? b.class_get_parent(c) : nullptr) {
        const void* matched = nullptr;
        void* iter = nullptr;
        while (const auto* method = b.class_get_methods(c, &iter)) {
            const char* candidate = b.method_get_name(method);
            if (!candidate || std::strcmp(name, candidate) != 0 ||
                b.method_get_param_count(method) != static_cast<std::uint32_t>(nargs)) continue;
            // Same-arity overloads require a stronger contract, even if a base has a single match.
            if (matched) return nullptr;
            matched = method;
        }
        if (matched) return matched;
    }
    return nullptr;
}

}  // namespace

const void* FindMethodInHierarchy(
    const DofusUiBindings& b, void* cls, const char* name, int nargs) noexcept {
    return FindUniqueMethod(b, cls, name, nargs, true);
}

bool ResolveDofusUiBindings(
    void* game_assembly_module,
    const DofusAccountsUiTargets& targets,
    DofusUiBindings& b) noexcept {
#ifdef _WIN32
    HMODULE ga = reinterpret_cast<HMODULE>(game_assembly_module);
    if (!ga || !targets.CoreComplete()) return false;
    if (!LoadSym(ga, "il2cpp_domain_get", b.domain_get) ||
        !LoadSym(ga, "il2cpp_domain_get_assemblies", b.domain_get_assemblies) ||
        !LoadSym(ga, "il2cpp_assembly_get_image", b.assembly_get_image) ||
        !LoadSym(ga, "il2cpp_class_from_name", b.class_from_name) ||
        !LoadSym(ga, "il2cpp_class_get_method_from_name", b.class_get_method) ||
        !LoadSym(ga, "il2cpp_class_get_methods", b.class_get_methods) ||
        !LoadSym(ga, "il2cpp_method_get_name", b.method_get_name) ||
        !LoadSym(ga, "il2cpp_method_get_param_count", b.method_get_param_count) ||
        !LoadSym(ga, "il2cpp_class_get_fields", b.class_get_fields) ||
        !LoadSym(ga, "il2cpp_class_get_field_from_name", b.class_get_field) ||
        !LoadSym(ga, "il2cpp_field_get_type", b.field_get_type) ||
        !LoadSym(ga, "il2cpp_field_get_flags", b.field_get_flags) ||
        !LoadSym(ga, "il2cpp_field_get_name", b.field_get_name) ||
        !LoadSym(ga, "il2cpp_field_get_value", b.field_get_value) ||
        !LoadSym(ga, "il2cpp_field_set_value", b.field_set_value) ||
        !LoadSym(ga, "il2cpp_field_set_value_object", b.field_set_value_object) ||
        !LoadSym(ga, "il2cpp_field_static_get_value", b.field_static_get_value) ||
        !LoadSym(ga, "il2cpp_class_is_valuetype", b.class_is_valuetype) ||
        !LoadSym(ga, "il2cpp_class_get_name", b.class_get_name) ||
        !LoadSym(ga, "il2cpp_class_get_namespace", b.class_get_namespace) ||
        !LoadSym(ga, "il2cpp_method_get_param", b.method_get_param) ||
        !LoadSym(ga, "il2cpp_class_get_type", b.class_get_type) ||
        !LoadSym(ga, "il2cpp_type_get_object", b.type_get_object) ||
        !LoadSym(ga, "il2cpp_class_from_type", b.class_from_type) ||
        !LoadSym(ga, "il2cpp_class_get_parent", b.class_get_parent) ||
        !LoadSym(ga, "il2cpp_object_get_class", b.object_get_class) ||
        !LoadSym(ga, "il2cpp_object_new", b.object_new) ||
        !LoadSym(ga, "il2cpp_object_unbox", b.object_unbox) ||
        !LoadSym(ga, "il2cpp_array_new", b.array_new) ||
        !LoadSym(ga, "il2cpp_array_length", b.array_length) ||
        !LoadSym(ga, "il2cpp_runtime_invoke", b.runtime_invoke) ||
        !LoadSym(ga, "il2cpp_string_new", b.string_new) ||
        !LoadSym(ga, "il2cpp_string_chars", b.string_chars) ||
        !LoadSym(ga, "il2cpp_string_length", b.string_length) ||
        !LoadSym(ga, "il2cpp_gchandle_new", b.gchandle_new) ||
        !LoadSym(ga, "il2cpp_gchandle_get_target", b.gchandle_get_target) ||
        !LoadSym(ga, "il2cpp_gchandle_free", b.gchandle_free) ||
        !LoadSym(ga, "il2cpp_class_is_assignable_from", b.is_assignable)) {
        return false;
    }

    LoadSym(ga, "il2cpp_image_get_class_count", b.image_get_class_count);
    LoadSym(ga, "il2cpp_image_get_class", b.image_get_class);
    LoadSym(ga, "il2cpp_image_get_name", b.image_get_name);
    LoadSym(ga, "il2cpp_runtime_class_init", b.runtime_class_init);
    LoadSym(ga, "il2cpp_method_get_flags", b.method_get_flags);
    LoadSym(ga, "il2cpp_method_get_return_type", b.method_get_return_type);
    LoadSym(ga, "il2cpp_object_get_virtual_method", b.object_get_virtual_method);

    void* domain = b.domain_get();
    if (!domain) return false;
    std::size_t asm_count = 0;
    const void** asms = b.domain_get_assemblies(domain, &asm_count);
    if (!asms || asm_count == 0) return false;

    auto find_cls = [&](const char* ns, const char* name) -> void* {
        if (!name || name[0] == '\0') return nullptr;
        const char* safe_ns = ns ? ns : "";
        for (std::size_t i = 0; i < asm_count; ++i) {
            const void* img = b.assembly_get_image(asms[i]);
            if (!img) continue;
            if (void* cls = b.class_from_name(img, safe_ns, name)) {
                return cls;
            }
        }
        return nullptr;
    };
    bool complete = true;
    auto find_target = [&](const UiTypeTarget& t) -> void* {
        void* type = t.Present() ? find_cls(t.symbol_namespace.c_str(), t.type_name.c_str()) : nullptr;
        if (!type) complete = false;
        return type;
    };

    // Client declarations are qualified by owner. An inherited match cannot repair a catalog mismatch.
    auto declared = [&](void* cls, const std::string& method, int arity) {
        const auto* match = FindUniqueMethod(b, cls, method.c_str(), arity, false);
        if (!match) complete = false;
        return match;
    };
    auto field = [&](void* cls, const std::string& name) {
        const auto* match = b.class_get_field(cls, name.c_str());
        if (!match) complete = false;
        return match;
    };
    // Public Unity / .NET runtime classes
    void* obj_cls = find_cls("UnityEngine", "Object");
    b.ui_document_cls = find_cls("UnityEngine.UIElements", "UIDocument");
    b.ve_cls = find_cls("UnityEngine.UIElements", "VisualElement");
    b.ipanel_cls = find_cls("UnityEngine.UIElements", "IPanel");
    b.focus_ctrl_cls = find_cls("UnityEngine.UIElements", "FocusController");
    b.text_input_base_cls = find_cls("UnityEngine.UIElements", "TextElement");
    b.label_cls = find_cls("UnityEngine.UIElements", "Label");
    void* style_cls = find_cls("UnityEngine.UIElements", "InlineStyleAccess");
    b.ve_ext_cls = find_cls("UnityEngine.UIElements", "VisualElementExtensions");
    b.object_cls = find_cls("System", "Object");
    b.idict_cls = find_cls("System.Collections", "IDictionary");
    b.icoll_cls = find_cls("System.Collections", "ICollection");
    b.tex2d_cls = find_cls("UnityEngine", "Texture2D");
    b.sprite_cls = find_cls("UnityEngine", "Sprite");
    b.style_bg_cls = find_cls("UnityEngine.UIElements", "StyleBackground");
    b.resources_cls = find_cls("UnityEngine", "Resources");
    b.asset_bundle_cls = find_cls("UnityEngine", "AssetBundle");

    // Catalog-projected Dofus client classes (zero hardcoded client type names)
    b.dofus_label_cls = find_target(targets.dofus_label);
    b.magnetic_window_cls = find_target(targets.magnetic_window);
    b.resizable_window_cls = find_target(targets.resizable_window);
    b.dofus_tab_cls = find_target(targets.dofus_tab);
    b.dofus_tab_group_cls = find_target(targets.dofus_tab_group);
    b.header_widget_cls = find_target(targets.header_widget);
    b.dragger_cls = find_target(targets.element_dragger);
    b.window_figma_cls = find_target(targets.window_figma);
    b.dofus_button_cls = find_target(targets.dofus_button);
    b.dofus_toggle_cls = find_target(targets.dofus_toggle);
    b.shortcut_input_cls = find_target(targets.shortcut_input);
    b.entity_portrait_cls = find_target(targets.entity_portrait);
    b.anim_displayer_cls = find_target(targets.animated_displayer);
    b.entity_look_cls = find_target(targets.entity_look);
    b.dofus_icon_cls = find_target(targets.dofus_icon);
    b.dofus_switch_cls = find_target(targets.dofus_switch);
    b.ctx_header_cls = find_target(targets.contextual_menu_header);
    b.ctx_divider_cls = find_target(targets.divider);
    b.list_el_basic_cls = find_target(targets.list_element_basic);
    b.list_el_radio_cls = find_target(targets.list_element_radio);
    b.list_el_check_cls = find_target(targets.list_element_checkbox);
    b.figma_icons_enum_cls = find_target(targets.figma_icons);
    b.tooltip_manip_cls = find_target(targets.tooltip_manipulator);
    b.addr_entry_cls = find_target(targets.addressable_entry);
    b.addr_entry_type_cls = find_target(targets.addressable_entry_type);
    b.char_wrapper_cls = find_target(targets.character_wrapper);
    b.char_header_cls = find_target(targets.character_header);
    b.equip_comp_cls = find_target(targets.equipment_component);
    b.breed_enum_cls = find_target(targets.breed_enum);
    b.breed_data_cls = find_target(targets.breed_data);
    b.fight_svc_cls = find_target(targets.fight_service);
    if (b.fight_svc_cls && !targets.fight_service_in_fight_field.empty()) {
        b.fight_svc_in_fight_field = b.class_get_field(
            b.fight_svc_cls, targets.fight_service_in_fight_field.c_str());
    }

    if (!obj_cls || !b.ui_document_cls || !b.ve_cls || !b.label_cls || !style_cls ||
        !b.magnetic_window_cls || !b.resizable_window_cls || !b.dofus_tab_cls) {
        return false;
    }

    b.obj_op_implicit = b.class_get_method(obj_cls, "op_Implicit", 1);
    b.obj_get_name = b.class_get_method(obj_cls, "get_name", 0);
    b.doc_get_root = b.class_get_method(b.ui_document_cls, "get_rootVisualElement", 0);
    if (b.resources_cls) b.resources_find_all = b.class_get_method(b.resources_cls, "FindObjectsOfTypeAll", 1);
    if (b.asset_bundle_cls) {
        b.ab_get_all_loaded = b.class_get_method(b.asset_bundle_cls, "GetAllLoadedAssetBundles", 0);
        b.ab_load_asset_2 = b.class_get_method(b.asset_bundle_cls, "LoadAsset", 2);
    }
    if (b.breed_data_cls) b.breed_from_skin = declared(b.breed_data_cls, targets.methods.breed_from_skin, 1);
    if (b.equip_comp_cls && b.class_get_field && b.field_get_type) {
        if (const void* f = field(b.equip_comp_cls, targets.played_character_service_field)) {
            b.played_char_svc_cls = b.class_from_type(b.field_get_type(f));
        }
    }
    if (b.char_header_cls && b.class_get_field && b.field_get_type) {
        if (const void* f = field(b.char_header_cls, targets.player_service_field)) {
            b.player_svc_cls = b.class_from_type(b.field_get_type(f));
        }
    }
    if (b.player_svc_cls && b.method_get_return_type) {
        void* miter = nullptr;
        while (const void* m = b.class_get_methods(b.player_svc_cls, &miter)) {
            if (b.method_get_param_count(m) != 0u) continue;
            const void* rt = b.method_get_return_type(m);
            void* rcls = rt ? b.class_from_type(rt) : nullptr;
            const char* rn = rcls ? b.class_get_name(rcls) : "";
            if (rn && std::strcmp(rn, "String") == 0) {
                b.player_svc_get_nickname = m;
                break;
            }
        }
    }

    b.ve_ctor = b.class_get_method(b.ve_cls, ".ctor", 0);
    b.ve_add = b.class_get_method(b.ve_cls, "Add", 1);
    b.ve_insert = b.class_get_method(b.ve_cls, "Insert", 2);
    b.ve_clear = b.class_get_method(b.ve_cls, "Clear", 0);
    b.ve_remove_from_hierarchy = b.class_get_method(b.ve_cls, "RemoveFromHierarchy", 0);
    b.ve_get_parent = b.class_get_method(b.ve_cls, "get_parent", 0);
    b.ve_get_panel = b.class_get_method(b.ve_cls, "get_panel", 0);
    if (b.ipanel_cls) {
        b.ipanel_get_visual_tree = b.class_get_method(b.ipanel_cls, "get_visualTree", 0);
        b.ipanel_get_focus_ctrl = b.class_get_method(b.ipanel_cls, "get_focusController", 0);
    }
    if (b.focus_ctrl_cls) {
        b.focus_ctrl_get_focused = b.class_get_method(b.focus_ctrl_cls, "get_focusedElement", 0);
    }
    b.ve_get_child_count = b.class_get_method(b.ve_cls, "get_childCount", 0);
    b.ve_element_at = b.class_get_method(b.ve_cls, "ElementAt", 1);
    b.ve_index_of = b.class_get_method(b.ve_cls, "IndexOf", 1);
    b.ve_get_style = b.class_get_method(b.ve_cls, "get_style", 0);
    b.ve_get_world_bound = b.class_get_method(b.ve_cls, "get_worldBound", 0);
    b.ve_get_name = b.class_get_method(b.ve_cls, "get_name", 0);
    b.ve_set_name = b.class_get_method(b.ve_cls, "set_name", 1);
    b.ve_bring_to_front = b.class_get_method(b.ve_cls, "BringToFront", 0);
    b.ve_place_behind = b.class_get_method(b.ve_cls, "PlaceBehind", 1);
    b.ve_set_picking_mode = b.class_get_method(b.ve_cls, "set_pickingMode", 1);
    b.ve_add_class = b.class_get_method(b.ve_cls, "AddToClassList", 1);
    b.ve_class_list_contains = b.class_get_method(b.ve_cls, "ClassListContains", 1);
    b.ve_get_classes = b.class_get_method(b.ve_cls, "GetClasses", 0);
    b.ve_set_tooltip = b.class_get_method(b.ve_cls, "set_tooltip", 1);
    if (b.tooltip_manip_cls) {
        void* miter = nullptr;
        while (const void* m = b.class_get_methods(b.tooltip_manip_cls, &miter)) {
            const char* nm = b.method_get_name(m);
            if (!nm || std::strcmp(nm, ".ctor") != 0 || b.method_get_param_count(m) != 3u) continue;
            void* p1 = b.class_from_type(b.method_get_param(m, 1));
            const char* n1 = p1 ? b.class_get_name(p1) : "";
            if (n1 && std::strcmp(n1, "String") == 0) {
                b.tooltip_manip_ctor = m;
                b.tooltip_svc_cls = b.class_from_type(b.method_get_param(m, 0));
                break;
            }
        }
    }
    if (b.ve_ext_cls) b.ve_add_manipulator = b.class_get_method(b.ve_ext_cls, "AddManipulator", 2);
    b.label_ctor = b.class_get_method(b.label_cls, ".ctor", 0);
    b.label_get_text = FindMethodInHierarchy(b, b.label_cls, "get_text", 0);
    b.label_set_text = FindMethodInHierarchy(b, b.label_cls, "set_text", 1);
    if (b.dofus_label_cls) {
        b.dofus_label_ctor = b.class_get_method(b.dofus_label_cls, ".ctor", 0);
        b.dofus_label_set_text = declared(b.dofus_label_cls, targets.methods.dofus_label_set_text, 1);
    }

    b.mag_ctor = b.class_get_method(b.magnetic_window_cls, ".ctor", 0);
    b.mag_init = declared(b.magnetic_window_cls, targets.methods.mag_init, 1);
    b.mag_set_is_magnetic = declared(b.magnetic_window_cls, targets.methods.mag_set_is_magnetic, 1);
    b.mag_set_is_magnetic_for_others = declared(b.magnetic_window_cls, targets.methods.mag_set_is_magnetic_for_others, 1);
    b.mag_set_allow_snap_preview = declared(b.magnetic_window_cls, targets.methods.mag_set_allow_snap_preview, 1);
    b.mag_set_has_background = declared(b.magnetic_window_cls, targets.methods.mag_set_has_background, 1);
    b.mag_set_has_shadow = declared(b.magnetic_window_cls, targets.methods.mag_set_has_shadow, 1);
    b.rw_set_has_header = declared(b.resizable_window_cls, targets.methods.rw_set_has_header, 1);
    b.rw_set_header_title = declared(b.resizable_window_cls, targets.methods.rw_set_header_title, 1);
    b.rw_set_header_show_close = declared(b.resizable_window_cls, targets.methods.rw_set_header_show_close, 1);
    b.rw_get_header_widget = declared(b.resizable_window_cls, targets.methods.rw_get_header_widget, 0);
    b.rw_set_horiz_resizable = declared(b.resizable_window_cls, targets.methods.rw_set_horiz_resizable, 1);
    b.rw_set_vert_resizable = declared(b.resizable_window_cls, targets.methods.rw_set_vert_resizable, 1);
    b.rw_set_corner_resizable = declared(b.resizable_window_cls, targets.methods.rw_set_corner_resizable, 1);
    b.rw_set_is_ui_locked = declared(b.resizable_window_cls, targets.methods.rw_set_is_ui_locked, 1);
    if (b.header_widget_cls) {
        b.hw_set_show_right_btn = declared(b.header_widget_cls, targets.methods.hw_set_show_right_btn, 1);
        b.hw_set_icon_title = declared(b.header_widget_cls, targets.methods.hw_set_icon_title, 1);
        b.hw_right_button_field = field(b.header_widget_cls, targets.right_button_field);
    }
    if (b.dragger_cls) b.dragger_init = declared(b.dragger_cls, targets.methods.dragger_init, 2);

    b.tab_ctor = b.class_get_method(b.dofus_tab_cls, ".ctor", 0);
    b.tab_set_text = declared(b.dofus_tab_cls, targets.methods.tab_set_text, 1);
    b.tab_set_size = declared(b.dofus_tab_cls, targets.methods.tab_set_size, 1);
    b.tab_set_value_no_notify = declared(b.dofus_tab_cls, targets.methods.tab_set_value_no_notify, 1);
    b.tab_set_is_on = declared(b.dofus_tab_cls, targets.methods.tab_set_is_on, 1);
    b.tab_get_text_container = declared(b.dofus_tab_cls, targets.methods.tab_get_text_container, 0);
    if (b.dofus_tab_group_cls) b.tab_group_ctor = b.class_get_method(b.dofus_tab_group_cls, ".ctor", 0);

    if (b.window_figma_cls) {
        b.wf_ctor = b.class_get_method(b.window_figma_cls, ".ctor", 0);
        b.wf_set_title = declared(b.window_figma_cls, targets.methods.wf_set_title, 1);
        b.wf_set_show_close = declared(b.window_figma_cls, targets.methods.wf_set_show_close, 1);
        b.wf_set_is_movable = declared(b.window_figma_cls, targets.methods.wf_set_is_movable, 1);
        b.wf_set_has_shadow = declared(b.window_figma_cls, targets.methods.wf_set_has_shadow, 1);
        b.wf_get_close_button = declared(b.window_figma_cls, targets.methods.wf_get_close_button, 0);
    }

    if (b.dofus_button_cls) {
        b.btn_ctor = b.class_get_method(b.dofus_button_cls, ".ctor", 0);
        b.btn_set_text = declared(b.dofus_button_cls, targets.methods.btn_set_text, 1);
        b.btn_set_icon = declared(b.dofus_button_cls, targets.methods.btn_set_icon, 1);
        b.btn_set_icon_type = declared(b.dofus_button_cls, targets.methods.btn_set_icon_type, 1);
        b.btn_set_icon_pos = declared(b.dofus_button_cls, targets.methods.btn_set_icon_pos, 1);
        b.btn_set_size = declared(b.dofus_button_cls, targets.methods.btn_set_size, 1);
        b.btn_get_size = declared(b.dofus_button_cls, targets.methods.btn_get_size, 0);
        b.btn_set_main_style = declared(b.dofus_button_cls, targets.methods.btn_set_main_style, 1);
        b.btn_get_main_style = declared(b.dofus_button_cls, targets.methods.btn_get_main_style, 0);
        b.btn_set_status = declared(b.dofus_button_cls, targets.methods.btn_set_status, 1);
    }
    if (b.style_bg_cls && b.tex2d_cls) {
        void* iter = nullptr;
        while (const void* m = b.class_get_methods(b.style_bg_cls, &iter)) {
            const char* nm = b.method_get_name(m);
            if (!nm || std::strcmp(nm, ".ctor") != 0 || b.method_get_param_count(m) != 1u) continue;
            if (b.class_from_type(b.method_get_param(m, 0)) == b.tex2d_cls) {
                b.style_bg_ctor_tex = m;
                break;
            }
        }
    }
    if (b.addr_entry_cls && b.addr_entry_type_cls) {
        void* iter = nullptr;
        while (const void* m = b.class_get_methods(b.addr_entry_cls, &iter)) {
            const char* nm = b.method_get_name(m);
            if (!nm || std::strcmp(nm, ".ctor") != 0 || b.method_get_param_count(m) != 2u) continue;
            void* p0 = b.class_from_type(b.method_get_param(m, 0));
            void* p1 = b.class_from_type(b.method_get_param(m, 1));
            const char* n1 = p1 ? b.class_get_name(p1) : "";
            if (p0 == b.addr_entry_type_cls && n1 && std::strcmp(n1, "Int32") == 0) {
                b.addr_entry_ctor_int = m;
                break;
            }
        }
    }
    if (b.dofus_toggle_cls) {
        b.tog_ctor = b.class_get_method(b.dofus_toggle_cls, ".ctor", 0);
        b.tog_set_icon_val = declared(b.dofus_toggle_cls, targets.methods.tog_set_icon_val, 1);
        b.tog_set_icon_sel_val = declared(b.dofus_toggle_cls, targets.methods.tog_set_icon_sel_val, 1);
        b.tog_set_icon_type = declared(b.dofus_toggle_cls, targets.methods.tog_set_icon_type, 1);
        b.tog_get_main_style = declared(b.dofus_toggle_cls, targets.methods.tog_get_main_style, 0);
        b.tog_set_main_style = declared(b.dofus_toggle_cls, targets.methods.tog_set_main_style, 1);
        b.tog_get_main_color = declared(b.dofus_toggle_cls, targets.methods.tog_get_main_color, 0);
        b.tog_set_main_color = declared(b.dofus_toggle_cls, targets.methods.tog_set_main_color, 1);
        b.tog_get_toggle_size = declared(b.dofus_toggle_cls, targets.methods.tog_get_toggle_size, 0);
        b.tog_set_toggle_size = declared(b.dofus_toggle_cls, targets.methods.tog_set_toggle_size, 1);
        b.tog_set_value_no_notify = declared(b.dofus_toggle_cls, targets.methods.tog_set_value_no_notify, 1);
    }
    if (b.dofus_icon_cls) {
        b.icon_ctor = b.class_get_method(b.dofus_icon_cls, ".ctor", 0);
        b.icon_set_icon = declared(b.dofus_icon_cls, targets.methods.icon_set_icon, 1);
        b.icon_set_color = declared(b.dofus_icon_cls, targets.methods.icon_set_color, 1);
    }
    if (b.dofus_switch_cls) {
        b.sw_ctor = b.class_get_method(b.dofus_switch_cls, ".ctor", 0);
        b.sw_set_value_no_notify = declared(b.dofus_switch_cls, targets.methods.sw_set_value_no_notify, 1);
        b.sw_set_size = declared(b.dofus_switch_cls, targets.methods.sw_set_size, 1);
    }
    if (b.ctx_header_cls) {
        b.ctx_header_ctor = b.class_get_method(b.ctx_header_cls, ".ctor", 0);
        b.ctx_header_set_text = declared(b.ctx_header_cls, targets.methods.ctx_header_set_text, 1);
    }
    if (b.ctx_divider_cls) {
        b.ctx_divider_ctor = b.class_get_method(b.ctx_divider_cls, ".ctor", 0);
        b.ctx_divider_set_style = declared(b.ctx_divider_cls, targets.methods.ctx_divider_set_style, 1);
    }
    if (b.list_el_basic_cls) {
        b.list_basic_ctor = b.class_get_method(b.list_el_basic_cls, ".ctor", 0);
        b.list_basic_set_text = FindMethodInHierarchy(b, b.list_el_basic_cls, "set_text", 1);
        b.list_basic_set_icon_l = declared(b.list_el_basic_cls, targets.methods.list_basic_set_icon_l, 1);
    }
    if (b.list_el_radio_cls) {
        b.list_radio_ctor = b.class_get_method(b.list_el_radio_cls, ".ctor", 0);
        b.list_radio_set_text = FindMethodInHierarchy(b, b.list_el_radio_cls, "set_text", 1);
        b.list_radio_set_is_on = declared(b.list_el_radio_cls, targets.methods.list_radio_set_is_on, 1);
    }
    if (b.list_el_check_cls) {
        b.list_check_ctor = b.class_get_method(b.list_el_check_cls, ".ctor", 0);
        b.list_check_set_text = FindMethodInHierarchy(b, b.list_el_check_cls, "set_text", 1);
        b.list_check_set_is_on = declared(b.list_el_check_cls, targets.methods.list_check_set_is_on, 1);
    }
    if (b.idict_cls) b.idict_get_values = b.class_get_method(b.idict_cls, "get_Values", 0);
    if (b.icoll_cls) {
        b.icoll_get_count = b.class_get_method(b.icoll_cls, "get_Count", 0);
        b.icoll_copy_to = b.class_get_method(b.icoll_cls, "CopyTo", 2);
    }
    if (b.entity_portrait_cls) {
        b.ep_release = declared(b.entity_portrait_cls, targets.methods.ep_release, 0);
        if (const void* set_look = declared(b.entity_portrait_cls, targets.methods.ep_set_look, 5)) {
            if (const void* pt0 = b.method_get_param(set_look, 0)) {
                b.ep_look_cls = b.class_from_type(pt0);
            }
        }
    }
    if (b.anim_displayer_cls) {
        b.adc_ctor = b.class_get_method(b.anim_displayer_cls, ".ctor", 0);
        b.adc_set_auto = declared(b.anim_displayer_cls, targets.methods.adc_set_auto, 1);
        b.adc_set_forced_rules = declared(b.anim_displayer_cls, targets.methods.adc_set_forced_rules, 2);
        b.adc_set_pause = declared(b.anim_displayer_cls, targets.methods.adc_set_pause, 1);
        b.adc_release = declared(b.anim_displayer_cls, targets.methods.adc_release, 0);
        b.adc_setup = declared(b.anim_displayer_cls, targets.methods.adc_setup, 6);
        b.adc_setup_argc = b.adc_setup ? b.method_get_param_count(b.adc_setup) : 0u;
        if (b.adc_setup && b.method_get_param && b.class_from_type) {
            if (const void* pt0 = b.method_get_param(b.adc_setup, 0)) b.entity_look_cls = b.class_from_type(pt0);
            if (b.adc_setup_argc >= 2u) {
                if (const void* pt1 = b.method_get_param(b.adc_setup, 1)) b.anim_setup_opts_cls = b.class_from_type(pt1);
            }
        }
        if (b.played_char_svc_cls && b.method_get_return_type) {
            constexpr int kFieldAttrStatic = 0x0010;
            void* miter = nullptr;
            while (const void* m = b.class_get_methods(b.played_char_svc_cls, &miter)) {
                if (b.method_get_param_count(m) != 0u) continue;
                const void* rt = b.method_get_return_type(m);
                void* rcls = rt ? b.class_from_type(rt) : nullptr;
                if (!rcls) continue;
                if (!b.pcs_get_look && b.entity_look_cls && rcls == b.entity_look_cls) {
                    b.pcs_get_look = m;
                } else if (!b.pcs_get_breed && b.breed_enum_cls && rcls == b.breed_enum_cls) {
                    b.pcs_get_breed = m;
                } else if (!b.pcs_get_char_info && !b.class_is_valuetype(rcls) &&
                           b.entity_look_cls && b.breed_enum_cls) {
                    const void* f_str = nullptr;
                    const void* f_look = nullptr;
                    const void* f_breed = nullptr;
                    void* fiter = nullptr;
                    while (const void* f = b.class_get_fields(rcls, &fiter)) {
                        if ((b.field_get_flags(f) & kFieldAttrStatic) != 0) continue;
                        void* fcls = b.class_from_type(b.field_get_type(f));
                        if (!fcls) continue;
                        const char* fn = b.class_get_name(fcls);
                        if (!f_str && fn && std::strcmp(fn, "String") == 0) f_str = f;
                        else if (!f_look && fcls == b.entity_look_cls) f_look = f;
                        else if (!f_breed && fcls == b.breed_enum_cls) f_breed = f;
                    }
                    if (f_str && f_look && f_breed) {
                        b.pcs_get_char_info = m;
                        b.char_info_name_field = f_str;
                        b.char_info_look_field = f_look;
                        b.char_info_breed_field = f_breed;
                    }
                }
            }
        }
        if (b.anim_setup_opts_cls) {
            constexpr std::uint32_t kMethodAttrStatic = 0x0010u;
            void* miter = nullptr;
            while (const void* m = b.class_get_methods(b.anim_setup_opts_cls, &miter)) {
                if (b.method_get_param_count(m) != 4u) continue;
                if (b.method_get_flags && (b.method_get_flags(m, nullptr) & kMethodAttrStatic) == 0u) continue;
                if (b.method_get_return_type) {
                    const void* rt = b.method_get_return_type(m);
                    if (!rt || b.class_from_type(rt) != b.anim_setup_opts_cls) continue;
                }
                void* p0 = b.class_from_type(b.method_get_param(m, 0));
                void* p1 = b.class_from_type(b.method_get_param(m, 1));
                void* p2 = b.class_from_type(b.method_get_param(m, 2));
                void* p3 = b.class_from_type(b.method_get_param(m, 3));
                const char* n2 = p2 ? b.class_get_name(p2) : "";
                const char* n3 = p3 ? b.class_get_name(p3) : "";
                if (p0 && p1 && b.class_is_valuetype(p0) && b.class_is_valuetype(p1) &&
                    n2 && std::strcmp(n2, "Boolean") == 0 &&
                    n3 && std::strcmp(n3, "Boolean") == 0) {
                    b.anim_opts_factory = m;
                    break;
                }
            }
        }
        if (b.entity_look_cls) {
            constexpr int kFieldAttrStatic = 0x0010;
            for (void* c = b.entity_look_cls; c != nullptr && !b.entity_look_bones_field; c = b.class_get_parent(c)) {
                void* fiter = nullptr;
                while (const void* f = b.class_get_fields(c, &fiter)) {
                    if ((b.field_get_flags(f) & kFieldAttrStatic) != 0) continue;
                    void* fcls = b.class_from_type(b.field_get_type(f));
                    const char* tn = fcls ? b.class_get_name(fcls) : "";
                    if (!tn) continue;
                    if (std::strcmp(tn, "Int32") == 0 || std::strcmp(tn, "UInt16") == 0 || std::strcmp(tn, "Int16") == 0) {
                        const char* fn = b.field_get_name(f);
                        if (fn && (std::strstr(fn, "bone") != nullptr || std::strstr(fn, "Bone") != nullptr)) {
                            b.entity_look_bones_field = f;
                            break;
                        }
                        if (!b.entity_look_bones_field) b.entity_look_bones_field = f;
                    }
                }
            }
        }
    }

    if (b.figma_icons_enum_cls) {
        b.icon_group_search = ReadEnumInt(b, b.figma_icons_enum_cls, "groupSearch");
        b.icon_add_char = ReadEnumInt(b, b.figma_icons_enum_cls, "addCharacter");
        b.icon_cross = ReadEnumInt(b, b.figma_icons_enum_cls, "cross");
        b.icon_crossed_swords = ReadEnumInt(b, b.figma_icons_enum_cls, "crossedSwords");
        b.icon_shiny_sword = ReadEnumInt(b, b.figma_icons_enum_cls, "shinySword");
    }
    auto resolve_size_val = [&](void* enum_cls, const char* low, const char* cap, std::int32_t fallback) -> std::int32_t {
        if (!enum_cls) return fallback;
        std::int32_t v = ReadEnumInt(b, enum_cls, low);
        if (v < 0) v = ReadEnumInt(b, enum_cls, cap);
        return v >= 0 ? v : fallback;
    };
    if (b.btn_set_size && b.method_get_param && b.class_from_type) {
        void* sz_cls = b.class_from_type(b.method_get_param(b.btn_set_size, 0));
        b.btn_size_small = resolve_size_val(sz_cls, "small", "Small", 0);
        b.btn_size_medium = resolve_size_val(sz_cls, "medium", "Medium", 1);
    }
    if (b.btn_set_status && b.method_get_param && b.class_from_type) {
        void* st_cls = b.class_from_type(b.method_get_param(b.btn_set_status, 0));
        b.btn_status_normal = resolve_size_val(st_cls, "normal", "Normal", 0);
        b.btn_status_negative = resolve_size_val(st_cls, "negative", "Negative", 1);
    }
    if (b.sw_set_size && b.method_get_param && b.class_from_type) {
        void* sz_cls = b.class_from_type(b.method_get_param(b.sw_set_size, 0));
        b.sw_size_medium = resolve_size_val(sz_cls, "medium", "Medium", 1);
    }

    auto st = [&](const char* prop) -> const void* {
        std::string full = std::string("UnityEngine.UIElements.IStyle.") + prop;
        return b.class_get_method(style_cls, full.c_str(), 1);
    };
    b.st_position = st("set_position");
    b.st_left = st("set_left");
    b.st_top = st("set_top");
    b.st_right = st("set_right");
    b.st_bottom = st("set_bottom");
    b.st_width = st("set_width");
    b.st_height = st("set_height");
    b.st_min_width = st("set_minWidth");
    b.st_min_height = st("set_minHeight");
    b.st_max_width = st("set_maxWidth");
    b.st_flex_direction = st("set_flexDirection");
    b.st_flex_grow = st("set_flexGrow");
    b.st_flex_shrink = st("set_flexShrink");
    b.st_justify_content = st("set_justifyContent");
    b.st_align_items = st("set_alignItems");
    b.st_overflow = st("set_overflow");
    b.st_pad_l = st("set_paddingLeft");
    b.st_pad_r = st("set_paddingRight");
    b.st_pad_t = st("set_paddingTop");
    b.st_pad_b = st("set_paddingBottom");
    b.st_mar_l = st("set_marginLeft");
    b.st_mar_r = st("set_marginRight");
    b.st_mar_t = st("set_marginTop");
    b.st_mar_b = st("set_marginBottom");
    b.st_bg_color = st("set_backgroundColor");
    b.st_color = st("set_color");
    b.st_bg_image = st("set_backgroundImage");
    b.st_bg_scale_mode = st("set_unityBackgroundScaleMode");
    b.st_bg_tint = st("set_unityBackgroundImageTintColor");
    b.st_opacity = st("set_opacity");
    b.st_font_size = st("set_fontSize");
    b.st_font_style = st("set_unityFontStyleAndWeight");
    b.st_text_align = st("set_unityTextAlign");
    b.st_bdr_tl = st("set_borderTopLeftRadius");
    b.st_bdr_tr = st("set_borderTopRightRadius");
    b.st_bdr_bl = st("set_borderBottomLeftRadius");
    b.st_bdr_br = st("set_borderBottomRightRadius");
    b.st_bw_l = st("set_borderLeftWidth");
    b.st_bw_r = st("set_borderRightWidth");
    b.st_bw_t = st("set_borderTopWidth");
    b.st_bw_b = st("set_borderBottomWidth");
    b.st_bc_l = st("set_borderLeftColor");
    b.st_bc_r = st("set_borderRightColor");
    b.st_bc_t = st("set_borderTopColor");
    b.st_bc_b = st("set_borderBottomColor");

    b.resolved = complete && b.doc_get_root && b.ve_ctor && b.ve_add && b.ve_clear &&
                 b.ve_remove_from_hierarchy && b.ve_get_parent && b.ve_get_child_count &&
                 b.ve_element_at && b.ve_get_style && b.ve_get_world_bound &&
                 b.mag_ctor && b.tab_ctor && b.tab_set_text;
    return b.resolved;
#else
    (void)game_assembly_module;
    (void)targets;
    (void)b;
    return false;
#endif
}


}  // namespace single_window::adapters::presentation::dofus
