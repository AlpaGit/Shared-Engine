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

bool IsUnityObjectAlive(const DofusUiBindings& b, void* obj) noexcept {
    if (!obj) return false;
    if (!b.obj_op_implicit) return true;
    void* params[1] = {obj};
    void* exc = nullptr;
    void* boxed = b.runtime_invoke(b.obj_op_implicit, nullptr, params, &exc);
    if (!boxed || exc != nullptr) return false;
    const auto* raw = static_cast<const std::uint8_t*>(b.object_unbox(boxed));
    return raw != nullptr && *raw != 0u;
}

void* GetStyle(const DofusUiBindings& b, void* ve) noexcept {
    if (!ve || !b.ve_get_style) return nullptr;
    void* exc = nullptr;
    return b.runtime_invoke(b.ve_get_style, ve, nullptr, &exc);
}

void SetRadius(const DofusUiBindings& b, void* style, float r) noexcept {
    SetSt(b, style, b.st_bdr_tl, Px(r));
    SetSt(b, style, b.st_bdr_tr, Px(r));
    SetSt(b, style, b.st_bdr_bl, Px(r));
    SetSt(b, style, b.st_bdr_br, Px(r));
}

void SetBorder(const DofusUiBindings& b, void* style, float w, StyleColor c) noexcept {
    SetSt(b, style, b.st_bw_l, w);
    SetSt(b, style, b.st_bw_r, w);
    SetSt(b, style, b.st_bw_t, w);
    SetSt(b, style, b.st_bw_b, w);
    SetSt(b, style, b.st_bc_l, c);
    SetSt(b, style, b.st_bc_r, c);
    SetSt(b, style, b.st_bc_t, c);
    SetSt(b, style, b.st_bc_b, c);
}

void SetPadding(const DofusUiBindings& b, void* style, float lr, float tb) noexcept {
    SetSt(b, style, b.st_pad_l, Px(lr));
    SetSt(b, style, b.st_pad_r, Px(lr));
    SetSt(b, style, b.st_pad_t, Px(tb));
    SetSt(b, style, b.st_pad_b, Px(tb));
}

void AddClass(const DofusUiBindings& b, void* ve, const char* cls_name) noexcept {
    if (!ve || !cls_name || !b.ve_add_class) return;
    if (void* s = b.string_new(cls_name)) {
        void* p[1] = {s};
        void* exc = nullptr;
        b.runtime_invoke(b.ve_add_class, ve, p, &exc);
    }
}

bool HasClass(const DofusUiBindings& b, void* ve, const char* cls_name) noexcept {
    if (!ve || !cls_name || !b.ve_class_list_contains) return false;
    if (void* s = b.string_new(cls_name)) {
        void* p[1] = {s};
        void* exc = nullptr;
        void* boxed = b.runtime_invoke(b.ve_class_list_contains, ve, p, &exc);
        if (boxed && exc == nullptr) {
            const auto* raw = static_cast<const std::uint8_t*>(b.object_unbox(boxed));
            return raw != nullptr && *raw != 0u;
        }
    }
    return false;
}

void SetPickingMode(const DofusUiBindings& b, void* ve, std::int32_t mode) noexcept {
    if (!ve || !b.ve_set_picking_mode) return;
    void* p[1] = {&mode};
    void* exc = nullptr;
    b.runtime_invoke(b.ve_set_picking_mode, ve, p, &exc);
}

void AddChild(const DofusUiBindings& b, void* parent, void* child) noexcept {
    if (!parent || !child) return;
    void* params[1] = {child};
    void* exc = nullptr;
    b.runtime_invoke(b.ve_add, parent, params, &exc);
}

void InsertChild(const DofusUiBindings& b, void* parent, std::int32_t idx, void* child) noexcept {
    if (!parent || !child) return;
    if (!b.ve_insert) {
        AddChild(b, parent, child);
        return;
    }
    void* params[2] = {&idx, child};
    void* exc = nullptr;
    b.runtime_invoke(b.ve_insert, parent, params, &exc);
}

void RemoveFromParent(const DofusUiBindings& b, void* ve) noexcept {
    if (!ve || !b.ve_remove_from_hierarchy) return;
    void* exc = nullptr;
    b.runtime_invoke(b.ve_remove_from_hierarchy, ve, nullptr, &exc);
}

UnityRect ReadWorldBound(const DofusUiBindings& b, void* ve) noexcept {
    UnityRect out{};
    if (!ve || !b.ve_get_world_bound) return out;
    void* exc = nullptr;
    void* boxed = b.runtime_invoke(b.ve_get_world_bound, ve, nullptr, &exc);
    if (!boxed || exc != nullptr) return out;
    if (void* raw = b.object_unbox(boxed)) {
        std::memcpy(&out, raw, sizeof(UnityRect));
    }
    return out;
}

UnityRect ReadPanelViewportBound(const DofusUiBindings& b, void* root) noexcept {
    if (root && b.ve_get_panel && b.ipanel_get_visual_tree) {
        void* exc = nullptr;
        if (void* panel = b.runtime_invoke(b.ve_get_panel, root, nullptr, &exc); panel && exc == nullptr) {
            if (void* vt = InvokeVirtualMethod(b, panel, b.ipanel_get_visual_tree, nullptr, &exc);
                vt && exc == nullptr) {
                const UnityRect vtb = ReadWorldBound(b, vt);
                if (vtb.width > 10.0f && vtb.height > 10.0f) return vtb;
            }
        }
    }
    return ReadWorldBound(b, root);
}

bool IsTextInputFocusedInPanel(const DofusUiBindings& b, void* root) noexcept {
    if (!root || !b.ve_get_panel || !b.ipanel_get_focus_ctrl || !b.focus_ctrl_get_focused) {
        return false;
    }
    void* exc = nullptr;
    void* panel = b.runtime_invoke(b.ve_get_panel, root, nullptr, &exc);
    if (!panel || exc != nullptr) return false;
    void* fc = InvokeVirtualMethod(b, panel, b.ipanel_get_focus_ctrl, nullptr, &exc);
    if (!fc || exc != nullptr) return false;
    void* focused = b.runtime_invoke(b.focus_ctrl_get_focused, fc, nullptr, &exc);
    if (!focused || exc != nullptr) return false;
    void* cls = b.object_get_class ? b.object_get_class(focused) : nullptr;
    if (!cls) return false;
    // Custom editors inherit text handling without necessarily retaining the base class name.
    for (auto* type = cls; type; type = b.class_get_parent ? b.class_get_parent(type) : nullptr) {
        const char* name = b.class_get_name ? b.class_get_name(type) : nullptr;
        if (name && (std::strstr(name, "TextInput") || std::strstr(name, "TextField") ||
                     std::strstr(name, "InputField"))) return true;
    }
    return false;
}

std::string ReadIl2CppStringAscii(const DofusUiBindings& b, void* str_obj) {
    if (!str_obj || !b.string_chars || !b.string_length) return {};
    const std::int32_t len = b.string_length(str_obj);
    if (len <= 0 || len > 512) return {};
    const char16_t* chars = b.string_chars(str_obj);
    if (!chars) return {};
    std::string out;
    out.reserve(static_cast<std::size_t>(len));
    for (std::int32_t i = 0; i < len; ++i) {
        const char16_t ch = chars[i];
        out.push_back(ch < 128 ? static_cast<char>(ch) : '?');
    }
    return out;
}

std::string ReadIl2CppStringUtf8(const DofusUiBindings& b, void* str_obj) {
    if (!str_obj || !b.string_chars || !b.string_length) return {};
    const std::int32_t len = b.string_length(str_obj);
    if (len <= 0 || len > 256) return {};
    const char16_t* chars = b.string_chars(str_obj);
    if (!chars) return {};
#ifdef _WIN32
    const int utf8_len = WideCharToMultiByte(
        CP_UTF8, 0, reinterpret_cast<const wchar_t*>(chars), len, nullptr, 0, nullptr, nullptr);
    if (utf8_len <= 0) return {};
    std::string out(static_cast<std::size_t>(utf8_len), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, reinterpret_cast<const wchar_t*>(chars), len, out.data(), utf8_len, nullptr, nullptr);
    return out;
#else
    return ReadIl2CppStringAscii(b, str_obj);
#endif
}

std::int32_t GetChildCount(const DofusUiBindings& b, void* ve) noexcept {
    if (!ve || !b.ve_get_child_count) return 0;
    void* exc = nullptr;
    void* boxed = b.runtime_invoke(b.ve_get_child_count, ve, nullptr, &exc);
    std::int32_t cnt = 0;
    if (boxed && exc == nullptr) {
        if (void* raw = b.object_unbox(boxed)) std::memcpy(&cnt, raw, sizeof(cnt));
    }
    return cnt;
}

void* GetChildAt(const DofusUiBindings& b, void* ve, std::int32_t idx) noexcept {
    if (!ve || !b.ve_element_at) return nullptr;
    void* exc = nullptr;
    void* p[1] = {&idx};
    void* child = b.runtime_invoke(b.ve_element_at, ve, p, &exc);
    return exc == nullptr ? child : nullptr;
}

void* FindElementByName(const DofusUiBindings& b, void* node, const char* target_name,
                        int max_depth, int depth) noexcept {
    if (!node || !target_name || !*target_name || depth > max_depth) return nullptr;
    if (b.ve_get_name && b.string_length && b.string_chars) {
        void* exc = nullptr;
        void* nm = b.runtime_invoke(b.ve_get_name, node, nullptr, &exc);
        // Selectors are ASCII. Avoid allocating or replacing unrelated Unicode names with '?'.
        if (nm && exc == nullptr) {
            const auto length = b.string_length(nm);
            if (length > 0 && static_cast<std::size_t>(length) == std::strlen(target_name)) {
                const auto* chars = b.string_chars(nm);
                if (chars && std::equal(chars, chars + length, target_name)) return node;
            }
        }
    }
    const std::int32_t cnt = GetChildCount(b, node);
    for (std::int32_t i = 0; i < cnt; ++i) {
        if (void* ch = GetChildAt(b, node, i)) {
            if (void* found = FindElementByName(b, ch, target_name, max_depth, depth + 1)) {
                return found;
            }
        }
    }
    return nullptr;
}

MagneticSiblingInfo FindExistingMagneticSibling(
    const DofusUiBindings& b, void* node, void* exclude_win, int depth) noexcept {
    if (!node || depth > 8 || node == exclude_win) return {};
    void* cls = b.object_get_class(node);
    if (cls && b.is_assignable(b.magnetic_window_cls, cls)) {
        void* exc = nullptr;
        void* parent = b.runtime_invoke(b.ve_get_parent, node, nullptr, &exc);
        if (parent && exc == nullptr) {
            return {parent, node};
        }
    }
    const std::int32_t cnt = GetChildCount(b, node);
    for (std::int32_t i = 0; i < cnt; ++i) {
        if (void* ch = GetChildAt(b, node, i)) {
            if (const auto found = FindExistingMagneticSibling(b, ch, exclude_win, depth + 1);
                found.parent != nullptr) {
                return found;
            }
        }
    }
    return {};
}

void* FindExistingEntityPortrait(
    const DofusUiBindings& b, void* node, void* exclude_root, int depth) noexcept {
    if (!node || !b.entity_portrait_cls || depth > 24 || node == exclude_root) return nullptr;
    void* cls = b.object_get_class(node);
    if (cls && b.is_assignable(b.entity_portrait_cls, cls)) {
        return node;
    }
    const std::int32_t cnt = GetChildCount(b, node);
    for (std::int32_t i = 0; i < cnt; ++i) {
        if (void* ch = GetChildAt(b, node, i)) {
            if (void* found = FindExistingEntityPortrait(b, ch, exclude_root, depth + 1)) {
                return found;
            }
        }
    }
    return nullptr;
}

void* FindDofusUiRoot(const DofusUiBindings& b, void* root, void* any_descendant) noexcept {
    if (!root) return nullptr;
    if (any_descendant) {
        void* cur = any_descendant;
        for (int i = 0; i < 16 && cur != nullptr; ++i) {
            void* exc = nullptr;
            void* par = b.runtime_invoke(b.ve_get_parent, cur, nullptr, &exc);
            if (exc != nullptr || !par) break;
            if (par == root) return cur;
            cur = par;
        }
    }
    if (GetChildCount(b, root) > 0) {
        if (void* ch = GetChildAt(b, root, 0)) return ch;
    }
    return root;
}

void* MakeVe(const DofusUiBindings& b) noexcept {
    void* ve = b.object_new(b.ve_cls);
    if (!ve) return nullptr;
    void* exc = nullptr;
    b.runtime_invoke(b.ve_ctor, ve, nullptr, &exc);
    return exc == nullptr ? ve : nullptr;
}

void* MakeLabel(const DofusUiBindings& b, const std::string& text, const char* uss_class) noexcept {
    void* lbl = nullptr;
    void* exc = nullptr;
    if (b.dofus_label_cls && b.dofus_label_ctor && b.dofus_label_set_text) {
        lbl = b.object_new(b.dofus_label_cls);
        if (lbl) {
            b.runtime_invoke(b.dofus_label_ctor, lbl, nullptr, &exc);
            if (exc != nullptr) lbl = nullptr;
        }
    }
    if (!lbl) {
        lbl = b.object_new(b.label_cls);
        if (!lbl) return nullptr;
        exc = nullptr;
        b.runtime_invoke(b.label_ctor, lbl, nullptr, &exc);
        if (exc != nullptr) return nullptr;
    }
    const void* set_txt = (b.dofus_label_set_text && b.dofus_label_cls &&
                           b.is_assignable(b.dofus_label_cls, b.object_get_class(lbl)))
                              ? b.dofus_label_set_text
                              : b.label_set_text;
    if (set_txt) {
        if (void* s = b.string_new(text.c_str())) {
            void* p[1] = {s};
            b.runtime_invoke(set_txt, lbl, p, &exc);
        }
    }
    if (uss_class && uss_class[0] != '\0') AddClass(b, lbl, uss_class);
    return lbl;
}

void* MakeDofusIcon(const DofusUiBindings& b, std::int32_t icon_id, float size_px) noexcept {
    if (!b.dofus_icon_cls || !b.icon_ctor || !b.icon_set_icon || icon_id < 0) return nullptr;
    void* ic = b.object_new(b.dofus_icon_cls);
    if (!ic) return nullptr;
    void* exc = nullptr;
    b.runtime_invoke(b.icon_ctor, ic, nullptr, &exc);
    if (exc != nullptr) return nullptr;
    void* p[1] = {&icon_id};
    b.runtime_invoke(b.icon_set_icon, ic, p, &exc);
    if (void* st = GetStyle(b, ic)) {
        SetSt(b, st, b.st_width, Px(size_px));
        SetSt(b, st, b.st_height, Px(size_px));
        SetSt(b, st, b.st_flex_shrink, Flt(0.0f));
    }
    SetPickingMode(b, ic, 1);
    return ic;
}

void* MakeNativeButton(const DofusUiBindings& b, const std::string& text, std::int32_t icon_val,
                       std::int32_t style_val, std::int32_t size_val) noexcept {
    if (!b.dofus_button_cls || !b.btn_ctor) return MakeLabel(b, text);
    void* btn = b.object_new(b.dofus_button_cls);
    if (!btn) return nullptr;
    void* exc = nullptr;
    b.runtime_invoke(b.btn_ctor, btn, nullptr, &exc);
    if (exc != nullptr) return nullptr;
    if (style_val >= 0 && b.btn_set_main_style) {
        void* p[1] = {&style_val};
        b.runtime_invoke(b.btn_set_main_style, btn, p, &exc);
    }
    if (size_val >= 0 && b.btn_set_size) {
        void* p[1] = {&size_val};
        b.runtime_invoke(b.btn_set_size, btn, p, &exc);
    }
    if (icon_val >= 0 && b.btn_set_icon) {
        if (b.btn_set_icon_type) {
            std::int32_t it = 0;
            void* p[1] = {&it};
            b.runtime_invoke(b.btn_set_icon_type, btn, p, &exc);
        }
        if (b.btn_set_icon_pos) {
            std::int32_t pos = 0;
            void* p[1] = {&pos};
            b.runtime_invoke(b.btn_set_icon_pos, btn, p, &exc);
        }
        void* p[1] = {&icon_val};
        b.runtime_invoke(b.btn_set_icon, btn, p, &exc);
    }
    if (!text.empty() && b.btn_set_text) {
        if (void* s = b.string_new(text.c_str())) {
            void* p[1] = {s};
            b.runtime_invoke(b.btn_set_text, btn, p, &exc);
        }
    }
    SetPickingMode(b, btn, 0);
    return btn;
}

const char* DetectActiveFontScaleClass(const DofusUiBindings& b, void* root, void* mount_parent) noexcept {
    static constexpr const char* kFontClasses[4] = {"xlargeFont", "largeFont", "mediumFont", "smallFont"};
    auto check_node = [&](void* n) -> const char* {
        if (!n) return nullptr;
        for (const char* fc : kFontClasses) {
            if (HasClass(b, n, fc)) return fc;
        }
        return nullptr;
    };
    if (const char* c = check_node(mount_parent)) return c;
    if (const char* c = check_node(root)) return c;
    if (root && b.ve_get_panel && b.ipanel_get_visual_tree) {
        void* exc = nullptr;
        if (void* panel = b.runtime_invoke(b.ve_get_panel, root, nullptr, &exc); panel && exc == nullptr) {
            if (void* vt = InvokeVirtualMethod(b, panel, b.ipanel_get_visual_tree, nullptr, &exc);
                vt && exc == nullptr) {
                if (const char* c = check_node(vt)) return c;
            }
        }
    }
    if (root) {
        const std::int32_t cnt = GetChildCount(b, root);
        for (std::int32_t i = 0; i < cnt && i < 6; ++i) {
            void* ch = GetChildAt(b, root, i);
            if (const char* c = check_node(ch)) return c;
            const std::int32_t sub = GetChildCount(b, ch);
            for (std::int32_t j = 0; j < sub && j < 4; ++j) {
                if (const char* c = check_node(GetChildAt(b, ch, j))) return c;
            }
        }
    }
    return "mediumFont";
}

}  // namespace single_window::adapters::presentation::dofus
