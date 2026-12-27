#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "Runtime/Adapters/Presentation/Dofus/DofusAccountsUiTargets.h"

namespace single_window::adapters::presentation::dofus {

// Public Unity UIElements ABI value types passed via il2cpp_runtime_invoke.
struct StyleFloat {
    float value = 0.0f;
    std::int32_t keyword = 0;
};
struct StyleEnum {
    std::int32_t value = 0;
    std::int32_t keyword = 0;
};
struct UnityLength {
    float value = 0.0f;
    std::int32_t unit = 0;  // 0 = Pixel, 1 = Percent
};
struct StyleLength {
    UnityLength value{};
    std::int32_t keyword = 0;
};
struct UnityColor {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
};
struct StyleColor {
    UnityColor value{};
    std::int32_t keyword = 0;
};
struct UnityRect {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
};

static_assert(sizeof(StyleFloat) == 8u);
static_assert(sizeof(StyleEnum) == 8u);
static_assert(sizeof(StyleLength) == 12u);
static_assert(sizeof(StyleColor) == 20u);
static_assert(sizeof(UnityRect) == 16u);

constexpr StyleLength Px(float v) noexcept { return StyleLength{{v, 0}, 0}; }
constexpr StyleLength Pct(float v) noexcept { return StyleLength{{v, 1}, 0}; }
constexpr StyleFloat Flt(float v) noexcept { return StyleFloat{v, 0}; }
constexpr StyleEnum Enm(std::int32_t v) noexcept { return StyleEnum{v, 0}; }
constexpr StyleColor Rgba(std::uint8_t r, std::uint8_t g, std::uint8_t b, float a = 1.0f) noexcept {
    return StyleColor{{r / 255.0f, g / 255.0f, b / 255.0f, a}, 0};
}

inline constexpr std::int32_t kPosRelative = 0;
inline constexpr std::int32_t kPosAbsolute = 1;
inline constexpr std::int32_t kFlexColumn = 0;
inline constexpr std::int32_t kFlexRow = 2;
inline constexpr std::int32_t kJustifyStart = 0;
inline constexpr std::int32_t kJustifyCenter = 1;
inline constexpr std::int32_t kJustifySpaceBetween = 3;
inline constexpr std::int32_t kAlignCenter = 2;
inline constexpr std::int32_t kAlignStretch = 4;
inline constexpr std::int32_t kOverflowHidden = 1;
inline constexpr std::int32_t kTextAlignMiddleLeft = 3;
inline constexpr std::int32_t kTextAlignMiddleCenter = 4;

struct DofusUiBindings {
    using FnDomainGet = void* (*)();
    using FnDomainGetAssemblies = const void** (*)(const void*, std::size_t*);
    using FnAssemblyGetImage = const void* (*)(const void*);
    using FnImageGetClassCount = std::size_t (*)(const void*);
    using FnImageGetClass = void* (*)(const void*, std::size_t);
    using FnImageGetName = const char* (*)(const void*);
    using FnClassFromName = void* (*)(const void*, const char*, const char*);
    using FnRuntimeClassInit = void (*)(void*);
    using FnClassGetMethod = const void* (*)(void*, const char*, int);
    using FnClassGetMethods = const void* (*)(void*, void**);
    using FnMethodGetName = const char* (*)(const void*);
    using FnMethodGetParamCount = std::uint32_t (*)(const void*);
    using FnMethodGetFlags = std::uint32_t (*)(const void*, std::uint32_t*);
    using FnMethodGetReturnType = const void* (*)(const void*);
    using FnObjectGetVirtualMethod = const void* (*)(void*, const void*);
    using FnClassGetFields = const void* (*)(void*, void**);
    using FnClassGetFieldFromName = const void* (*)(void*, const char*);
    using FnFieldGetType = const void* (*)(const void*);
    using FnFieldGetFlags = int (*)(const void*);
    using FnFieldGetName = const char* (*)(const void*);
    using FnFieldGetValue = void (*)(void*, const void*, void*);
    using FnFieldSetValue = void (*)(void*, const void*, void*);
    using FnFieldSetValueObject = void (*)(void*, const void*, void*);
    using FnFieldStaticGetValue = void (*)(const void*, void*);
    using FnClassIsValueType = bool (*)(const void*);
    using FnClassGetName = const char* (*)(const void*);
    using FnClassGetNamespace = const char* (*)(const void*);
    using FnMethodGetParam = const void* (*)(const void*, std::uint32_t);
    using FnClassGetType = const void* (*)(void*);
    using FnTypeGetObject = void* (*)(const void*);
    using FnClassFromType = void* (*)(const void*);
    using FnClassGetParent = void* (*)(void*);
    using FnObjectGetClass = void* (*)(void*);
    using FnObjectNew = void* (*)(void*);
    using FnObjectUnbox = void* (*)(void*);
    using FnArrayNew = void* (*)(void*, std::uintptr_t);
    using FnArrayLength = std::uint32_t (*)(void*);
    using FnRuntimeInvoke = void* (*)(const void*, void*, void**, void**);
    using FnStringNew = void* (*)(const char*);
    using FnStringChars = const char16_t* (*)(void*);
    using FnStringLength = std::int32_t (*)(void*);
    using FnGcHandleNew = std::uintptr_t (*)(void*, bool);
    using FnGcHandleGetTarget = void* (*)(std::uintptr_t);
    using FnGcHandleFree = void (*)(std::uintptr_t);
    using FnIsAssignable = bool (*)(void*, void*);

    FnDomainGet domain_get = nullptr;
    FnDomainGetAssemblies domain_get_assemblies = nullptr;
    FnAssemblyGetImage assembly_get_image = nullptr;
    FnImageGetClassCount image_get_class_count = nullptr;
    FnImageGetClass image_get_class = nullptr;
    FnImageGetName image_get_name = nullptr;
    FnClassFromName class_from_name = nullptr;
    FnRuntimeClassInit runtime_class_init = nullptr;
    FnClassGetMethod class_get_method = nullptr;
    FnClassGetMethods class_get_methods = nullptr;
    FnMethodGetName method_get_name = nullptr;
    FnMethodGetParamCount method_get_param_count = nullptr;
    FnMethodGetFlags method_get_flags = nullptr;
    FnMethodGetReturnType method_get_return_type = nullptr;
    FnObjectGetVirtualMethod object_get_virtual_method = nullptr;
    FnClassGetFields class_get_fields = nullptr;
    FnClassGetFieldFromName class_get_field = nullptr;
    FnFieldGetType field_get_type = nullptr;
    FnFieldGetFlags field_get_flags = nullptr;
    FnFieldGetName field_get_name = nullptr;
    FnFieldGetValue field_get_value = nullptr;
    FnFieldSetValue field_set_value = nullptr;
    FnFieldSetValueObject field_set_value_object = nullptr;
    FnFieldStaticGetValue field_static_get_value = nullptr;
    FnClassIsValueType class_is_valuetype = nullptr;
    FnClassGetName class_get_name = nullptr;
    FnClassGetNamespace class_get_namespace = nullptr;
    FnMethodGetParam method_get_param = nullptr;
    FnClassGetType class_get_type = nullptr;
    FnTypeGetObject type_get_object = nullptr;
    FnClassFromType class_from_type = nullptr;
    FnClassGetParent class_get_parent = nullptr;
    FnObjectGetClass object_get_class = nullptr;
    FnObjectNew object_new = nullptr;
    FnObjectUnbox object_unbox = nullptr;
    FnArrayNew array_new = nullptr;
    FnArrayLength array_length = nullptr;
    FnRuntimeInvoke runtime_invoke = nullptr;
    FnStringNew string_new = nullptr;
    FnStringChars string_chars = nullptr;
    FnStringLength string_length = nullptr;
    FnGcHandleNew gchandle_new = nullptr;
    FnGcHandleGetTarget gchandle_get_target = nullptr;
    FnGcHandleFree gchandle_free = nullptr;
    FnIsAssignable is_assignable = nullptr;

    // Public UnityEngine / System classes + catalog-resolved Dofus UI classes.
    void* ui_document_cls = nullptr;
    void* ve_cls = nullptr;
    void* ipanel_cls = nullptr;
    void* focus_ctrl_cls = nullptr;
    void* text_input_base_cls = nullptr;
    void* label_cls = nullptr;
    void* dofus_label_cls = nullptr;
    void* magnetic_window_cls = nullptr;
    void* resizable_window_cls = nullptr;
    void* dofus_tab_cls = nullptr;
    void* dofus_tab_group_cls = nullptr;
    void* header_widget_cls = nullptr;
    void* dragger_cls = nullptr;
    void* window_figma_cls = nullptr;
    void* dofus_button_cls = nullptr;
    void* dofus_toggle_cls = nullptr;
    void* shortcut_input_cls = nullptr;
    void* entity_portrait_cls = nullptr;
    void* anim_displayer_cls = nullptr;
    void* entity_look_cls = nullptr;
    void* anim_setup_opts_cls = nullptr;
    void* dofus_icon_cls = nullptr;
    void* dofus_switch_cls = nullptr;
    void* ctx_header_cls = nullptr;
    void* ctx_divider_cls = nullptr;
    void* list_el_basic_cls = nullptr;
    void* list_el_radio_cls = nullptr;
    void* list_el_check_cls = nullptr;
    void* figma_icons_enum_cls = nullptr;
    void* object_cls = nullptr;
    void* idict_cls = nullptr;
    void* icoll_cls = nullptr;
    void* tex2d_cls = nullptr;
    void* sprite_cls = nullptr;
    void* style_bg_cls = nullptr;
    void* resources_cls = nullptr;
    void* asset_bundle_cls = nullptr;
    void* addr_entry_cls = nullptr;
    void* addr_entry_type_cls = nullptr;
    void* breed_data_cls = nullptr;
    void* breed_enum_cls = nullptr;
    void* equip_comp_cls = nullptr;
    void* char_header_cls = nullptr;
    void* played_char_svc_cls = nullptr;
    void* player_svc_cls = nullptr;
    void* fight_svc_cls = nullptr;
    void* char_wrapper_cls = nullptr;
    void* tooltip_manip_cls = nullptr;
    void* tooltip_svc_cls = nullptr;
    void* ve_ext_cls = nullptr;
    void* ep_look_cls = nullptr;

    // Methods & fields
    const void* obj_op_implicit = nullptr;
    const void* obj_get_name = nullptr;
    const void* doc_get_root = nullptr;
    const void* resources_find_all = nullptr;
    const void* ab_get_all_loaded = nullptr;
    const void* ab_load_asset_2 = nullptr;
    const void* pcs_get_look = nullptr;
    const void* pcs_get_breed = nullptr;
    const void* pcs_get_char_info = nullptr;
    const void* char_info_name_field = nullptr;
    const void* char_info_look_field = nullptr;
    const void* char_info_breed_field = nullptr;
    const void* player_svc_get_nickname = nullptr;
    const void* fight_svc_in_fight_field = nullptr;

    const void* ve_ctor = nullptr;
    const void* ve_add = nullptr;
    const void* ve_insert = nullptr;
    const void* ve_clear = nullptr;
    const void* ve_remove_from_hierarchy = nullptr;
    const void* ve_get_parent = nullptr;
    const void* ve_get_panel = nullptr;
    const void* ipanel_get_visual_tree = nullptr;
    const void* ipanel_get_focus_ctrl = nullptr;
    const void* focus_ctrl_get_focused = nullptr;
    const void* ve_get_child_count = nullptr;
    const void* ve_element_at = nullptr;
    const void* ve_index_of = nullptr;
    const void* ve_get_style = nullptr;
    const void* ve_get_world_bound = nullptr;
    const void* ve_get_name = nullptr;
    const void* ve_set_name = nullptr;
    const void* ve_bring_to_front = nullptr;
    const void* ve_place_behind = nullptr;
    const void* ve_set_picking_mode = nullptr;
    const void* ve_add_class = nullptr;
    const void* ve_class_list_contains = nullptr;
    const void* ve_get_classes = nullptr;
    const void* ve_set_tooltip = nullptr;
    const void* tooltip_manip_ctor = nullptr;
    const void* ve_add_manipulator = nullptr;
    const void* label_ctor = nullptr;
    const void* label_get_text = nullptr;
    const void* label_set_text = nullptr;
    const void* dofus_label_ctor = nullptr;
    const void* dofus_label_set_text = nullptr;

    const void* mag_ctor = nullptr;
    const void* mag_init = nullptr;
    const void* mag_set_is_magnetic = nullptr;
    const void* mag_set_is_magnetic_for_others = nullptr;
    const void* mag_set_allow_snap_preview = nullptr;
    const void* mag_set_has_background = nullptr;
    const void* mag_set_has_shadow = nullptr;
    const void* rw_set_has_header = nullptr;
    const void* rw_set_header_title = nullptr;
    const void* rw_set_header_show_close = nullptr;
    const void* rw_get_header_widget = nullptr;
    const void* rw_set_horiz_resizable = nullptr;
    const void* rw_set_vert_resizable = nullptr;
    const void* rw_set_corner_resizable = nullptr;
    const void* rw_set_is_ui_locked = nullptr;
    const void* hw_set_show_right_btn = nullptr;
    const void* hw_set_icon_title = nullptr;
    const void* hw_right_button_field = nullptr;
    const void* dragger_init = nullptr;

    const void* tab_ctor = nullptr;
    const void* tab_set_text = nullptr;
    const void* tab_set_size = nullptr;
    const void* tab_set_value_no_notify = nullptr;
    const void* tab_set_is_on = nullptr;
    const void* tab_get_text_container = nullptr;
    const void* tab_group_ctor = nullptr;

    const void* wf_ctor = nullptr;
    const void* wf_set_title = nullptr;
    const void* wf_set_show_close = nullptr;
    const void* wf_set_is_movable = nullptr;
    const void* wf_set_has_shadow = nullptr;
    const void* wf_get_close_button = nullptr;

    const void* btn_ctor = nullptr;
    const void* btn_set_text = nullptr;
    const void* btn_set_icon = nullptr;
    const void* btn_set_icon_type = nullptr;
    const void* btn_set_icon_pos = nullptr;
    const void* btn_set_size = nullptr;
    const void* btn_get_size = nullptr;
    const void* btn_set_main_style = nullptr;
    const void* btn_get_main_style = nullptr;
    const void* btn_set_status = nullptr;
    const void* style_bg_ctor_tex = nullptr;
    const void* addr_entry_ctor_int = nullptr;
    const void* ve_load_addr_sprite = nullptr;
    const void* breed_from_skin = nullptr;
    const void* breed_symbol_entry_field = nullptr;
    void* breed_symbol_entry_owner_cls = nullptr;
    const void* breed_icon_entry_field = nullptr;
    void* breed_icon_entry_owner_cls = nullptr;
    const void* tog_ctor = nullptr;
    const void* tog_set_icon_val = nullptr;
    const void* tog_set_icon_sel_val = nullptr;
    const void* tog_set_icon_type = nullptr;
    const void* tog_get_main_style = nullptr;
    const void* tog_set_main_style = nullptr;
    const void* tog_get_main_color = nullptr;
    const void* tog_set_main_color = nullptr;
    const void* tog_get_toggle_size = nullptr;
    const void* tog_set_toggle_size = nullptr;
    const void* tog_set_value_no_notify = nullptr;
    const void* icon_ctor = nullptr;
    const void* icon_set_icon = nullptr;
    const void* icon_set_color = nullptr;
    const void* sw_ctor = nullptr;
    const void* sw_set_value_no_notify = nullptr;
    const void* sw_set_size = nullptr;
    const void* ctx_header_ctor = nullptr;
    const void* ctx_header_set_text = nullptr;
    const void* ctx_divider_ctor = nullptr;
    const void* ctx_divider_set_style = nullptr;
    const void* list_basic_ctor = nullptr;
    const void* list_basic_set_text = nullptr;
    const void* list_basic_set_icon_l = nullptr;
    const void* list_radio_ctor = nullptr;
    const void* list_radio_set_text = nullptr;
    const void* list_radio_set_is_on = nullptr;
    const void* list_check_ctor = nullptr;
    const void* list_check_set_text = nullptr;
    const void* list_check_set_is_on = nullptr;
    const void* idict_get_values = nullptr;
    const void* icoll_get_count = nullptr;
    const void* icoll_copy_to = nullptr;

    const void* ep_release = nullptr;
    const void* adc_ctor = nullptr;
    const void* adc_setup = nullptr;
    std::uint32_t adc_setup_argc = 0u;
    const void* adc_set_auto = nullptr;
    const void* adc_set_forced_rules = nullptr;
    const void* adc_set_pause = nullptr;
    const void* adc_release = nullptr;
    const void* anim_opts_factory = nullptr;
    const void* entity_look_bones_field = nullptr;

    // InlineStyleAccess
    const void* st_position = nullptr;
    const void* st_left = nullptr;
    const void* st_top = nullptr;
    const void* st_right = nullptr;
    const void* st_bottom = nullptr;
    const void* st_width = nullptr;
    const void* st_height = nullptr;
    const void* st_min_width = nullptr;
    const void* st_min_height = nullptr;
    const void* st_max_width = nullptr;
    const void* st_flex_direction = nullptr;
    const void* st_flex_grow = nullptr;
    const void* st_flex_shrink = nullptr;
    const void* st_justify_content = nullptr;
    const void* st_align_items = nullptr;
    const void* st_overflow = nullptr;
    const void* st_pad_l = nullptr;
    const void* st_pad_r = nullptr;
    const void* st_pad_t = nullptr;
    const void* st_pad_b = nullptr;
    const void* st_mar_l = nullptr;
    const void* st_mar_r = nullptr;
    const void* st_mar_t = nullptr;
    const void* st_mar_b = nullptr;
    const void* st_bg_color = nullptr;
    const void* st_color = nullptr;
    const void* st_bg_image = nullptr;
    const void* st_bg_scale_mode = nullptr;
    const void* st_bg_tint = nullptr;
    const void* st_opacity = nullptr;
    const void* st_font_size = nullptr;
    const void* st_font_style = nullptr;
    const void* st_text_align = nullptr;
    const void* st_bdr_tl = nullptr;
    const void* st_bdr_tr = nullptr;
    const void* st_bdr_bl = nullptr;
    const void* st_bdr_br = nullptr;
    const void* st_bw_l = nullptr;
    const void* st_bw_r = nullptr;
    const void* st_bw_t = nullptr;
    const void* st_bw_b = nullptr;
    const void* st_bc_l = nullptr;
    const void* st_bc_r = nullptr;
    const void* st_bc_t = nullptr;
    const void* st_bc_b = nullptr;

    std::int32_t icon_group_search = -1;
    std::int32_t icon_add_char = -1;
    std::int32_t icon_cross = -1;
    std::int32_t icon_crossed_swords = -1;
    std::int32_t icon_shiny_sword = -1;
    std::int32_t btn_size_small = 0;
    std::int32_t btn_size_medium = 1;
    std::int32_t btn_status_normal = 0;
    std::int32_t btn_status_negative = 1;
    std::int32_t sw_size_medium = 1;

    bool breed_loader_scanned = false;
    bool resolved = false;
};

struct MagneticSiblingInfo {
    void* parent = nullptr;
    void* sibling_window = nullptr;
};

bool ResolveDofusUiBindings(
    void* game_assembly_module,
    const DofusAccountsUiTargets& targets,
    DofusUiBindings& out) noexcept;

const void* FindMethodInHierarchy(
    const DofusUiBindings& b, void* cls, const char* name, int nargs) noexcept;
bool IsUnityObjectAlive(const DofusUiBindings& b, void* obj) noexcept;
void* GetStyle(const DofusUiBindings& b, void* ve) noexcept;
void SetRadius(const DofusUiBindings& b, void* style, float r) noexcept;
void SetBorder(const DofusUiBindings& b, void* style, float w, StyleColor c) noexcept;
void SetPadding(const DofusUiBindings& b, void* style, float lr, float tb) noexcept;
void AddClass(const DofusUiBindings& b, void* ve, const char* cls_name) noexcept;
bool HasClass(const DofusUiBindings& b, void* ve, const char* cls_name) noexcept;
void SetPickingMode(const DofusUiBindings& b, void* ve, std::int32_t mode) noexcept;
void AddChild(const DofusUiBindings& b, void* parent, void* child) noexcept;
void InsertChild(const DofusUiBindings& b, void* parent, std::int32_t idx, void* child) noexcept;
void RemoveFromParent(const DofusUiBindings& b, void* ve) noexcept;
UnityRect ReadWorldBound(const DofusUiBindings& b, void* ve) noexcept;
UnityRect ReadPanelViewportBound(const DofusUiBindings& b, void* root) noexcept;
bool IsTextInputFocusedInPanel(const DofusUiBindings& b, void* root) noexcept;
std::string ReadIl2CppStringAscii(const DofusUiBindings& b, void* str_obj);
std::string ReadIl2CppStringUtf8(const DofusUiBindings& b, void* str_obj);
std::int32_t GetChildCount(const DofusUiBindings& b, void* ve) noexcept;
void* GetChildAt(const DofusUiBindings& b, void* ve, std::int32_t idx) noexcept;
void* FindElementByName(const DofusUiBindings& b, void* node, const char* target_name,
                        int max_depth = 10, int depth = 0) noexcept;
MagneticSiblingInfo FindExistingMagneticSibling(
    const DofusUiBindings& b, void* node, void* exclude_win, int depth = 0) noexcept;
void* FindExistingEntityPortrait(
    const DofusUiBindings& b, void* node, void* exclude_root, int depth = 0) noexcept;
void* FindDofusUiRoot(const DofusUiBindings& b, void* root, void* any_descendant) noexcept;
void* MakeVe(const DofusUiBindings& b) noexcept;
void* MakeLabel(const DofusUiBindings& b, const std::string& text, const char* uss_class = nullptr) noexcept;
void* MakeDofusIcon(const DofusUiBindings& b, std::int32_t icon_id, float size_px) noexcept;
void* MakeNativeButton(const DofusUiBindings& b, const std::string& text, std::int32_t icon_val = -1,
                       std::int32_t style_val = 1, std::int32_t size_val = 0) noexcept;
const char* DetectActiveFontScaleClass(const DofusUiBindings& b, void* root, void* mount_parent) noexcept;
std::vector<void*> CollectRegistryServices(const DofusUiBindings& b, void* registry);
void* ResolveObjectByTypeBfs(
    const DofusUiBindings& b, void* target_cls, void* const* roots, std::size_t count, int max_hops = 3) noexcept;
bool AttachNativeTooltip(
    const DofusUiBindings& b, void* registry, void* target_ve, const std::string& text) noexcept;
void* FindLoadedTexture2DByName(
    const DofusUiBindings& b, const char* target_name, const char* full_asset_path = nullptr) noexcept;
void* InvokeVirtualMethod(
    const DofusUiBindings& b, void* inst, const void* iface_method, void** params, void** exc) noexcept;
bool SetElementBackgroundTexture(
    const DofusUiBindings& b, void* ve, void* tex2d, std::int32_t scale_mode = 2) noexcept;
void* CreateRightFacingIdleOpts(const DofusUiBindings& b, void* look) noexcept;
bool LoadBreedSymbolOnElement(DofusUiBindings& b, void* target_ve, std::int32_t breed_id) noexcept;
bool LoadBreedIconOnElement(DofusUiBindings& b, void* target_ve, std::int32_t breed_id) noexcept;
void ExtractInGameBreedAndName(
    const DofusUiBindings& b, const std::vector<void*>& svcs,
    std::int32_t& out_breed_id, std::string& out_name) noexcept;
std::int32_t TryResolveBreedFromEntityLook(const DofusUiBindings& b, void* look) noexcept;
bool MirrorMagneticInitFromSibling(const DofusUiBindings& b, void* win, void* sibling_win) noexcept;

template <typename T>
inline void SetSt(const DofusUiBindings& b, void* style, const void* mi, T val) noexcept {
    if (!style || !mi) return;
    void* params[1] = {&val};
    void* exc = nullptr;
    b.runtime_invoke(mi, style, params, &exc);
}

inline void FreeGcHandle(const DofusUiBindings& b, std::uintptr_t& h) noexcept {
    if (h != 0u && b.gchandle_free != nullptr) {
        b.gchandle_free(h);
        h = 0u;
    }
}

inline void FreeGcHandleVec(const DofusUiBindings& b, std::vector<std::uintptr_t>& vec) noexcept {
    if (b.gchandle_free != nullptr) {
        for (auto h : vec) {
            if (h != 0u) b.gchandle_free(h);
        }
    }
    vec.clear();
}

}  // namespace single_window::adapters::presentation::dofus
