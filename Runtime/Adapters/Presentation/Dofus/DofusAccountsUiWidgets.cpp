#include "Runtime/Adapters/Presentation/Dofus/DofusAccountsUiAdapter.h"
#include "Runtime/Core/Layout/PopoverPlacement.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace single_window::adapters::presentation::dofus {

void DofusAccountsUiAdapter::ClosePopover() noexcept {
    if (popover_gch_ != 0u) {
        if (void* p = b_.gchandle_get_target(popover_gch_)) RemoveFromParent(b_, p);
        FreeGcHandle(b_, popover_gch_);
    }
    FreeGcHandleVec(b_, popover_extra_gchs_);
    popover_hits_.clear();
    popover_mounted_ = false;
}

void DofusAccountsUiAdapter::ReleaseWidgetTabs() noexcept {
    for (auto& tab : widget_tabs_) FreeGcHandle(b_, tab.ve_gchandle);
    widget_tabs_.clear();
}

void DofusAccountsUiAdapter::DetachWidget() noexcept {
    ClosePopover();
    if (widget_win_gch_ != 0u) {
        if (void* win = b_.gchandle_get_target(widget_win_gch_)) {
            const UnityRect wb = ReadWorldBound(b_, win);
            UnityRect pb{};
            void* exc_p = nullptr;
            if (void* par = b_.runtime_invoke(b_.ve_get_parent, win, nullptr, &exc_p);
                par && exc_p == nullptr) {
                pb = ReadWorldBound(b_, par);
            }
            if (wb.width > 20.0f && wb.height > 20.0f && std::isfinite(wb.x) && std::isfinite(wb.y)) {
                last_widget_left_ = wb.x - (std::isfinite(pb.x) ? pb.x : 0.0f);
                last_widget_top_ = wb.y - (std::isfinite(pb.y) ? pb.y : 0.0f);
                has_last_widget_pos_ = true;
            }
            RemoveFromParent(b_, win);
        }
        FreeGcHandle(b_, widget_win_gch_);
    }
    FreeGcHandle(b_, widget_dots_gch_);
    FreeGcHandle(b_, widget_tabs_row_gch_);
    ReleaseWidgetTabs();
    magnetic_initialized_ = false;
    has_widget_fp_ = false;
}

void DofusAccountsUiAdapter::ShiftWidgetManagerLeftOfGameMenu(void* root) noexcept {
    if (!root || gamemenu_btn_gch_ == 0u) return;
    void* wm = FindElementByName(b_, root, elements_.widget_menu.c_str(), 10);
    if (!wm) {
        if (void* bm = FindElementByName(b_, root, elements_.maximize_button.c_str(), 10)) {
            void* exc = nullptr;
            wm = b_.runtime_invoke(b_.ve_get_parent, bm, nullptr, &exc);
        }
    }
    if (!wm) return;

    void* exc = nullptr;
    void* gm_box = nullptr;
    if (void* btn = b_.gchandle_get_target(gamemenu_btn_gch_)) {
        void* bar = b_.runtime_invoke(b_.ve_get_parent, btn, nullptr, &exc);
        if (bar && exc == nullptr) {
            gm_box = bar;
            void* p2 = b_.runtime_invoke(b_.ve_get_parent, bar, nullptr, &exc);
            if (p2 && exc == nullptr) {
                const UnityRect p2r = ReadWorldBound(b_, p2);
                const UnityRect br = ReadWorldBound(b_, bar);
                if (p2r.width > br.width && p2r.width < br.width + 48.0f && p2r.y <= 96.0f) {
                    gm_box = p2;
                }
            }
        }
    }
    if (!gm_box) return;

    const UnityRect gm_rect = ReadWorldBound(b_, gm_box);
    const UnityRect wm_rect = ReadWorldBound(b_, wm);
    if (gm_rect.width < 20.0f || gm_rect.x <= 1.0f || wm_rect.width < 10.0f) return;

    constexpr float kGapPx = 8.0f;
    const float target_wm_right = gm_rect.x - kGapPx;
    const float current_wm_right = wm_rect.x + wm_rect.width;
    const float err = current_wm_right - target_wm_right;

    if (wm != shifted_widget_menu_raw_) {
        void* wm_parent = b_.runtime_invoke(b_.ve_get_parent, wm, nullptr, &exc);
        const UnityRect ref_rect = (wm_parent && exc == nullptr)
            ? ReadWorldBound(b_, wm_parent)
            : ReadPanelViewportBound(b_, root);
        const float init_mr = (ref_rect.width > 20.0f)
            ? std::clamp((ref_rect.x + ref_rect.width) - target_wm_right, 0.0f, 600.0f)
            : std::clamp(92.0f + std::max(0.0f, err), 0.0f, 600.0f);
        if (void* st = GetStyle(b_, wm)) {
            SetSt(b_, st, b_.st_mar_r, Px(init_mr));
            shifted_widget_menu_raw_ = wm;
            widget_menu_mr_ = init_mr;
            widget_menu_settle_ticks_ = 2;
        }
        return;
    }

    if (widget_menu_settle_ticks_ > 0) {
        --widget_menu_settle_ticks_;
        return;
    }

    if (std::fabs(err) > 2.5f) {
        const float next_mr = std::clamp(widget_menu_mr_ + err, 0.0f, 600.0f);
        if (std::fabs(next_mr - widget_menu_mr_) > 1.0f) {
            if (void* st = GetStyle(b_, wm)) {
                SetSt(b_, st, b_.st_mar_r, Px(next_mr));
                widget_menu_mr_ = next_mr;
                widget_menu_settle_ticks_ = 2;
            }
        }
    }
}

void DofusAccountsUiAdapter::EnsureGameMenuButton(
    void* root, void* registry, int connected_count) noexcept {
    if (gamemenu_btn_gch_ != 0u) {
        void* btn = b_.gchandle_get_target(gamemenu_btn_gch_);
        void* exc = nullptr;
        void* par = btn ? b_.runtime_invoke(b_.ve_get_parent, btn, nullptr, &exc) : nullptr;
        const UnityRect bb = btn ? ReadWorldBound(b_, btn) : UnityRect{};
        const bool wrong_modal_parent = (bb.height > 1.0f && bb.y > 96.0f);
        if (!btn || !par || exc != nullptr || wrong_modal_parent) {
            if (btn && par && wrong_modal_parent) RemoveFromParent(b_, btn);
            FreeGcHandle(b_, gamemenu_btn_gch_);
            FreeGcHandle(b_, gamemenu_badge_lbl_gch_);
            FreeGcHandle(b_, gamemenu_anchor_gch_);
            last_badge_count_ = -1;
        }
    }

    if (gamemenu_btn_gch_ == 0u) {
        void* bar_member = FindElementByName(b_, root, elements_.bug_button.c_str(), 10);
        if (!bar_member) bar_member = FindElementByName(b_, root, elements_.subscription_button.c_str(), 10);
        if (!bar_member) bar_member = FindElementByName(b_, root, elements_.menu_button.c_str(), 10);
        if (!bar_member) return;
        void* exc = nullptr;
        void* bar = b_.runtime_invoke(b_.ve_get_parent, bar_member, nullptr, &exc);
        if (!bar || exc != nullptr) return;
        const UnityRect bar_rect = ReadWorldBound(b_, bar);
        if (bar_rect.height > 1.0f && bar_rect.y > 96.0f) return;

        void* anchor = FindElementByName(b_, bar, elements_.options_button.c_str(), 1);
        if (!anchor) anchor = FindElementByName(b_, bar, elements_.menu_button.c_str(), 1);
        if (!anchor) anchor = bar_member;

        std::int32_t grey_style = 1;
        std::int32_t btn_size = b_.btn_size_medium;
        if (b_.dofus_button_cls) {
            void* acls = b_.object_get_class(anchor);
            if (acls && b_.is_assignable(b_.dofus_button_cls, acls)) {
                if (b_.btn_get_main_style) {
                    void* boxed = b_.runtime_invoke(b_.btn_get_main_style, anchor, nullptr, &exc);
                    if (boxed && exc == nullptr) {
                        if (void* raw = b_.object_unbox(boxed)) std::memcpy(&grey_style, raw, sizeof(grey_style));
                    }
                }
                if (b_.btn_get_size) {
                    void* boxed = b_.runtime_invoke(b_.btn_get_size, anchor, nullptr, &exc);
                    if (boxed && exc == nullptr) {
                        if (void* raw = b_.object_unbox(boxed)) std::memcpy(&btn_size, raw, sizeof(btn_size));
                    }
                }
            }
        }

        std::int32_t icon_id = (b_.icon_group_search >= 0) ? b_.icon_group_search : b_.icon_add_char;
        void* btn = MakeNativeButton(b_, "", icon_id, grey_style, btn_size);
        if (!btn) return;
        if (b_.dofus_icon_cls && b_.object_get_class && b_.is_assignable) {
            auto size_btn_icons = [&](auto& self_fn, void* ve, int depth) -> void {
                if (!ve || depth > 3) return;
                const std::int32_t n = GetChildCount(b_, ve);
                for (std::int32_t i = 0; i < n && i < 16; ++i) {
                    void* ch = GetChildAt(b_, ve, i);
                    if (!ch) continue;
                    void* ccls = b_.object_get_class(ch);
                    if (ccls && b_.is_assignable(b_.dofus_icon_cls, ccls)) {
                        if (void* ist = GetStyle(b_, ch)) {
                            SetSt(b_, ist, b_.st_width, Px(20.0f));
                            SetSt(b_, ist, b_.st_height, Px(20.0f));
                        }
                    } else {
                        self_fn(self_fn, ch, depth + 1);
                    }
                }
            };
            size_btn_icons(size_btn_icons, btn, 0);
        }
        if (b_.ve_set_name) {
            if (void* nm = b_.string_new("btn_single_window_accounts")) {
                void* p[1] = {nm};
                b_.runtime_invoke(b_.ve_set_name, btn, p, &exc);
            }
        }
        AttachNativeTooltip(b_, registry, btn, "Comptes");
        const UnityRect ab = ReadWorldBound(b_, anchor);
        const float sz = (ab.height >= 18.0f && ab.height <= 44.0f) ? ab.height : 28.0f;
        if (void* st = GetStyle(b_, btn)) {
            SetSt(b_, st, b_.st_width, Px(sz));
            SetSt(b_, st, b_.st_height, Px(sz));
            SetSt(b_, st, b_.st_min_width, Px(sz));
            SetSt(b_, st, b_.st_min_height, Px(sz));
            SetSt(b_, st, b_.st_mar_r, Px(4.0f));
            SetSt(b_, st, b_.st_flex_shrink, Flt(0.0f));
            SetSt(b_, st, b_.st_justify_content, Enm(kJustifyCenter));
            SetSt(b_, st, b_.st_align_items, Enm(kAlignCenter));
            SetSt(b_, st, b_.st_overflow, Enm(0));
        }

        void* badge = MakeVe(b_);
        void* badge_lbl = MakeLabel(b_, std::to_string(connected_count), "textShort_mediumBold");
        if (badge && badge_lbl) {
            SetPickingMode(b_, badge, 1);
            SetPickingMode(b_, badge_lbl, 1);
            if (void* bst = GetStyle(b_, badge)) {
                SetSt(b_, bst, b_.st_position, Enm(kPosAbsolute));
                SetSt(b_, bst, b_.st_right, Px(-3.0f));
                SetSt(b_, bst, b_.st_bottom, Px(-3.0f));
                SetSt(b_, bst, b_.st_min_width, Px(16.0f));
                SetSt(b_, bst, b_.st_height, Px(16.0f));
                SetSt(b_, bst, b_.st_justify_content, Enm(kJustifyCenter));
                SetSt(b_, bst, b_.st_align_items, Enm(kAlignCenter));
                SetSt(b_, bst, b_.st_bg_color, Rgba(24, 25, 29, 0.96f));
                SetRadius(b_, bst, 8.0f);
                SetBorder(b_, bst, 1.25f, Rgba(218, 174, 86, 0.92f));
                SetPadding(b_, bst, 2.0f, 0.0f);
            }
            if (void* lst = GetStyle(b_, badge_lbl)) {
                SetSt(b_, lst, b_.st_color, Rgba(246, 214, 134, 1.0f));
                SetSt(b_, lst, b_.st_font_size, Px(11.0f));
                SetSt(b_, lst, b_.st_font_style, Enm(1));
                SetSt(b_, lst, b_.st_text_align, Enm(kTextAlignMiddleCenter));
                SetPadding(b_, lst, 0.0f, 0.0f);
                SetSt(b_, lst, b_.st_mar_t, Px(0.0f));
                SetSt(b_, lst, b_.st_mar_b, Px(0.0f));
            }
            AddChild(b_, badge, badge_lbl);
            AddChild(b_, btn, badge);
            gamemenu_badge_lbl_gch_ = b_.gchandle_new(badge_lbl, false);
            last_badge_count_ = connected_count;
        }

        std::int32_t insert_idx = 0;
        if (b_.ve_index_of) {
            void* p[1] = {anchor};
            void* boxed = b_.runtime_invoke(b_.ve_index_of, bar, p, &exc);
            if (boxed && exc == nullptr) {
                if (void* raw = b_.object_unbox(boxed)) std::memcpy(&insert_idx, raw, sizeof(insert_idx));
            }
        }
        InsertChild(b_, bar, std::max<std::int32_t>(0, insert_idx), btn);
        gamemenu_btn_gch_ = b_.gchandle_new(btn, false);
        gamemenu_anchor_gch_ = b_.gchandle_new(anchor, false);
    } else if (gamemenu_badge_lbl_gch_ != 0u && last_badge_count_ != connected_count) {
        if (void* lbl = b_.gchandle_get_target(gamemenu_badge_lbl_gch_)) {
            const void* set_txt = (b_.dofus_label_set_text && b_.dofus_label_cls &&
                                   b_.is_assignable(b_.dofus_label_cls, b_.object_get_class(lbl)))
                                      ? b_.dofus_label_set_text
                                      : b_.label_set_text;
            if (set_txt) {
                if (void* txt = b_.string_new(std::to_string(connected_count).c_str())) {
                    void* p[1] = {txt};
                    void* exc = nullptr;
                    b_.runtime_invoke(set_txt, lbl, p, &exc);
                    last_badge_count_ = connected_count;
                }
            }
        }
    }
}

bool DofusAccountsUiAdapter::EnsureWidgetManagerToggle(
    void* root, void* registry, bool widget_visible) noexcept {
    if (widgetmgr_tog_gch_ != 0u) {
        void* tog = b_.gchandle_get_target(widgetmgr_tog_gch_);
        void* exc = nullptr;
        void* par = tog ? b_.runtime_invoke(b_.ve_get_parent, tog, nullptr, &exc) : nullptr;
        if (!tog || !par || exc != nullptr) {
            FreeGcHandle(b_, widgetmgr_tog_gch_);
        } else {
            if (b_.tog_set_value_no_notify) {
                std::uint8_t on = widget_visible ? 1u : 0u;
                void* p[1] = {&on};
                b_.runtime_invoke(b_.tog_set_value_no_notify, tog, p, &exc);
            }
            return true;
        }
    }

    // The style source can differ from the insertion point.
    void* xp_tog = FindElementByName(b_, root, elements_.experience_toggle.c_str(), 10);
    void* chat_tog = FindElementByName(b_, root, elements_.chat_toggle.c_str(), 10);
    void* anchor = chat_tog ? chat_tog : xp_tog;
    if (!anchor) return false;
    void* exc = nullptr;
    void* bar = b_.runtime_invoke(b_.ve_get_parent, anchor, nullptr, &exc);
    if (!bar || exc != nullptr) return false;

    void* tog = nullptr;
    if (b_.dofus_toggle_cls && b_.tog_ctor) {
        tog = b_.object_new(b_.dofus_toggle_cls);
        if (tog) {
            b_.runtime_invoke(b_.tog_ctor, tog, nullptr, &exc);
            if (exc != nullptr) tog = nullptr;
        }
    }
    if (!tog) return true;

    if (b_.ve_set_name) {
        if (void* nm = b_.string_new("tg_single_window_accounts")) {
            void* p[1] = {nm};
            b_.runtime_invoke(b_.ve_set_name, tog, p, &exc);
        }
    }

    if (b_.dofus_toggle_cls && b_.object_get_class && b_.is_assignable) {
        void* acls = b_.object_get_class(anchor);
        if (acls && b_.is_assignable(b_.dofus_toggle_cls, acls)) {
            auto copy_enum = [&](const void* getter, const void* setter) {
                if (!getter || !setter) return;
                void* e1 = nullptr;
                void* boxed = b_.runtime_invoke(getter, anchor, nullptr, &e1);
                if (boxed && e1 == nullptr) {
                    if (void* raw = b_.object_unbox(boxed)) {
                        std::int32_t val = 0;
                        std::memcpy(&val, raw, sizeof(val));
                        void* p[1] = {&val};
                        void* e2 = nullptr;
                        b_.runtime_invoke(setter, tog, p, &e2);
                    }
                }
            };
            copy_enum(b_.tog_get_main_style, b_.tog_set_main_style);
            copy_enum(b_.tog_get_main_color, b_.tog_set_main_color);
            copy_enum(b_.tog_get_toggle_size, b_.tog_set_toggle_size);
        }
    }

    if (b_.ve_get_classes && b_.ve_add_class && b_.object_get_class) {
        void* e1 = nullptr;
        void* cls_list = b_.runtime_invoke(b_.ve_get_classes, anchor, nullptr, &e1);
        if (cls_list && e1 == nullptr) {
            void* lcls = b_.object_get_class(cls_list);
            const void* m_count = FindMethodInHierarchy(b_, lcls, "get_Count", 0);
            const void* m_item = FindMethodInHierarchy(b_, lcls, "get_Item", 1);
            if (m_count && m_item) {
                std::int32_t cnt = 0;
                void* boxed_cnt = b_.runtime_invoke(m_count, cls_list, nullptr, &e1);
                if (boxed_cnt && e1 == nullptr) {
                    if (void* raw = b_.object_unbox(boxed_cnt)) std::memcpy(&cnt, raw, sizeof(cnt));
                }
                for (std::int32_t i = 0; i < cnt && i < 32; ++i) {
                    void* idx_p[1] = {&i};
                    void* e2 = nullptr;
                    void* str_obj = b_.runtime_invoke(m_item, cls_list, idx_p, &e2);
                    if (!str_obj || e2 != nullptr) continue;
                    const std::string cname = ReadIl2CppStringAscii(b_, str_obj);
                    if (cname.empty()) continue;
                    if (cname.find("selected") != std::string::npos ||
                        cname.find("checked") != std::string::npos ||
                        cname.find("active") != std::string::npos) {
                        continue;
                    }
                    void* add_p[1] = {str_obj};
                    void* e3 = nullptr;
                    b_.runtime_invoke(b_.ve_add_class, tog, add_p, &e3);
                }
            }
        }
    }

    AttachNativeTooltip(b_, registry, tog, "Comptes");
    std::int32_t icon_id = (b_.icon_group_search >= 0) ? b_.icon_group_search : b_.icon_add_char;
    if (icon_id >= 0) {
        if (b_.tog_set_icon_type) {
            std::int32_t it = 0;
            void* p[1] = {&it};
            b_.runtime_invoke(b_.tog_set_icon_type, tog, p, &exc);
        }
        if (b_.tog_set_icon_val) {
            void* p[1] = {&icon_id};
            b_.runtime_invoke(b_.tog_set_icon_val, tog, p, &exc);
        }
        if (b_.tog_set_icon_sel_val) {
            void* p[1] = {&icon_id};
            b_.runtime_invoke(b_.tog_set_icon_sel_val, tog, p, &exc);
        }
    }
    if (b_.tog_set_value_no_notify) {
        std::uint8_t on = widget_visible ? 1u : 0u;
        void* p[1] = {&on};
        b_.runtime_invoke(b_.tog_set_value_no_notify, tog, p, &exc);
    }

    if (b_.dofus_icon_cls && b_.object_get_class && b_.is_assignable) {
        auto shrink_icons = [&](auto& self_fn, void* ve, int depth) -> void {
            if (!ve || depth > 3) return;
            const std::int32_t n = GetChildCount(b_, ve);
            for (std::int32_t i = 0; i < n && i < 16; ++i) {
                void* ch = GetChildAt(b_, ve, i);
                if (!ch) continue;
                void* ccls = b_.object_get_class(ch);
                if (ccls && b_.is_assignable(b_.dofus_icon_cls, ccls)) {
                    if (void* ist = GetStyle(b_, ch)) {
                        SetSt(b_, ist, b_.st_width, Px(20.0f));
                        SetSt(b_, ist, b_.st_height, Px(20.0f));
                    }
                } else {
                    self_fn(self_fn, ch, depth + 1);
                }
            }
        };
        shrink_icons(shrink_icons, tog, 0);
    }
    SetPickingMode(b_, tog, 0);

    std::int32_t insert_idx = GetChildCount(b_, bar);
    void* pos_ref = xp_tog ? xp_tog : anchor;
    if (b_.ve_index_of && pos_ref) {
        void* p[1] = {pos_ref};
        void* boxed = b_.runtime_invoke(b_.ve_index_of, bar, p, &exc);
        if (boxed && exc == nullptr) {
            if (void* raw = b_.object_unbox(boxed)) std::memcpy(&insert_idx, raw, sizeof(insert_idx));
        }
    }
    InsertChild(b_, bar, insert_idx, tog);
    widgetmgr_tog_gch_ = b_.gchandle_new(tog, false);
    return true;
}

bool DofusAccountsUiAdapter::MountInGameQuickWidget(
    void* root, void* ui_root, const MagneticSiblingInfo& sibling,
    void* compositor, void* registry, void* event_bus,
    const DofusUiFrameInput& input) noexcept {
    if (!ui_root) return false;
    (void)root;

    void* win = b_.object_new(b_.magnetic_window_cls);
    if (!win) return false;
    void* exc = nullptr;
    b_.runtime_invoke(b_.mag_ctor, win, nullptr, &exc);
    if (exc != nullptr) return false;

    if (b_.ve_set_name) {
        if (void* nm = b_.string_new("SingleWindowAccountsWidget")) {
            void* p[1] = {nm};
            b_.runtime_invoke(b_.ve_set_name, win, p, &exc);
        }
    }
    auto set_bool_prop = [&](const void* mi, bool val) {
        if (!mi) return;
        std::uint8_t v = val ? 1u : 0u;
        void* p[1] = {&v};
        void* e = nullptr;
        b_.runtime_invoke(mi, win, p, &e);
    };
    set_bool_prop(b_.mag_set_has_background, true);
    set_bool_prop(b_.mag_set_has_shadow, true);
    set_bool_prop(b_.mag_set_is_magnetic, true);
    set_bool_prop(b_.mag_set_is_magnetic_for_others, true);
    set_bool_prop(b_.mag_set_allow_snap_preview, true);
    set_bool_prop(b_.rw_set_has_header, true);
    if (b_.rw_set_header_title) {
        if (void* t = b_.string_new("COMPTES")) {
            void* p[1] = {t};
            b_.runtime_invoke(b_.rw_set_header_title, win, p, &exc);
        }
    }
    set_bool_prop(b_.rw_set_header_show_close, false);
    set_bool_prop(b_.rw_set_horiz_resizable, false);
    set_bool_prop(b_.rw_set_vert_resizable, false);
    set_bool_prop(b_.rw_set_corner_resizable, false);
    set_bool_prop(b_.rw_set_is_ui_locked, false);

    if (b_.rw_get_header_widget) {
        exc = nullptr;
        if (void* hw = b_.runtime_invoke(b_.rw_get_header_widget, win, nullptr, &exc); hw && exc == nullptr) {
            if (b_.hw_set_show_right_btn) {
                std::uint8_t yes = 1u;
                void* p[1] = {&yes};
                b_.runtime_invoke(b_.hw_set_show_right_btn, hw, p, &exc);
            }
            if (b_.hw_set_icon_title && b_.icon_group_search >= 0) {
                std::int32_t ic = b_.icon_group_search;
                void* p[1] = {&ic};
                b_.runtime_invoke(b_.hw_set_icon_title, hw, p, &exc);
            }
            if (b_.hw_right_button_field) {
                void* rbtn = nullptr;
                b_.field_get_value(hw, b_.hw_right_button_field, &rbtn);
                if (rbtn) {
                    SetPickingMode(b_, rbtn, 0);
                    widget_dots_gch_ = b_.gchandle_new(rbtn, false);
                }
            }
        }
    }
    SetPickingMode(b_, win, 0);

    bool mag_inited = false;
    if (b_.mag_init && b_.method_get_param && b_.class_from_type) {
        const void* ptype = b_.method_get_param(b_.mag_init, 0);
        void* target_cls = ptype ? b_.class_from_type(ptype) : nullptr;
        auto svcs = CollectRegistryServices(b_, registry);
        svcs.push_back(compositor);
        svcs.push_back(event_bus);
        if (void* init_arg = ResolveObjectByTypeBfs(b_, target_cls, svcs.data(), svcs.size(), 1)) {
            void* p[1] = {init_arg};
            exc = nullptr;
            b_.runtime_invoke(b_.mag_init, win, p, &exc);
            if (exc == nullptr) mag_inited = true;
        }
    }
    if (!mag_inited && sibling.sibling_window != nullptr) {
        mag_inited = MirrorMagneticInitFromSibling(b_, win, sibling.sibling_window);
    }

    const float init_left = has_last_widget_pos_
        ? last_widget_left_
        : (input.has_saved_widget_pos ? input.saved_widget_left : 12.0f);
    const float init_top = has_last_widget_pos_
        ? last_widget_top_
        : (input.has_saved_widget_pos ? input.saved_widget_top : 86.0f);
    if (void* wst = GetStyle(b_, win)) {
        SetSt(b_, wst, b_.st_position, Enm(kPosAbsolute));
        SetSt(b_, wst, b_.st_left, Px(init_left));
        SetSt(b_, wst, b_.st_top, Px(init_top));
    }

    void* tabs_row = nullptr;
    if (b_.dofus_tab_group_cls && b_.tab_group_ctor) {
        tabs_row = b_.object_new(b_.dofus_tab_group_cls);
        if (tabs_row) {
            exc = nullptr;
            b_.runtime_invoke(b_.tab_group_ctor, tabs_row, nullptr, &exc);
            if (exc != nullptr) tabs_row = nullptr;
        }
    }
    if (!tabs_row) tabs_row = MakeVe(b_);
    if (!tabs_row) return false;
    const bool is_vertical = (input.widget_orientation == DofusWidgetOrientation::Vertical);
    if (void* tst = GetStyle(b_, tabs_row)) {
        SetSt(b_, tst, b_.st_flex_direction, Enm(is_vertical ? kFlexColumn : kFlexRow));
        SetSt(b_, tst, b_.st_align_items, Enm(is_vertical ? kAlignStretch : kAlignCenter));
        SetPadding(b_, tst, 6.0f, 4.0f);
    }
    SetPickingMode(b_, tabs_row, 0);
    AddChild(b_, win, tabs_row);

    AddChild(b_, ui_root, win);
    if (b_.ve_bring_to_front) b_.runtime_invoke(b_.ve_bring_to_front, win, nullptr, &exc);

    widget_win_gch_ = b_.gchandle_new(win, false);
    widget_tabs_row_gch_ = b_.gchandle_new(tabs_row, false);
    magnetic_initialized_ = mag_inited;
    has_widget_fp_ = false;
    return widget_win_gch_ != 0u && widget_tabs_row_gch_ != 0u;
}

void DofusAccountsUiAdapter::RebuildWidgetTabs(
    const DofusUiFrameInput& input, void* registry) noexcept {
    ReleaseWidgetTabs();
    if (!widget_tabs_row_gch_) return;
    void* tabs_row = b_.gchandle_get_target(widget_tabs_row_gch_);
    if (!tabs_row) return;

    void* exc = nullptr;
    b_.runtime_invoke(b_.ve_clear, tabs_row, nullptr, &exc);
    if (exc != nullptr) return;
    const bool is_vertical = (input.widget_orientation == DofusWidgetOrientation::Vertical);
    const bool is_compact = (input.widget_density == DofusWidgetDensity::Compact);
    if (void* tst = GetStyle(b_, tabs_row)) {
        SetSt(b_, tst, b_.st_flex_direction, Enm(is_vertical ? kFlexColumn : kFlexRow));
        SetSt(b_, tst, b_.st_align_items, Enm(is_vertical ? kAlignStretch : kAlignCenter));
    }

    bool any_has_icon = false;
    for (const auto& a : rendered_accounts_) {
        if (a.in_game && a.breed_id > 0) {
            any_has_icon = true;
            break;
        }
    }

    for (const auto& acc : rendered_accounts_) {
        void* tab = b_.object_new(b_.dofus_tab_cls);
        if (!tab) continue;
        exc = nullptr;
        b_.runtime_invoke(b_.tab_ctor, tab, nullptr, &exc);
        if (exc != nullptr) continue;

        if (b_.tab_set_size) {
            std::int32_t sz = 0;
            void* p[1] = {&sz};
            b_.runtime_invoke(b_.tab_set_size, tab, p, &exc);
        }

        std::string caption;
        if (is_compact) {
            caption = std::to_string(acc.order_number);
            if (input.widget_show_shortcuts && acc.shortcut.IsSet()) {
                caption += " [" + FormatShortcutText(acc.shortcut) + "]";
            } else if (!acc.label.empty()) {
                caption += " " + acc.label.substr(0, std::min<std::size_t>(4u, acc.label.size()));
            }
        } else {
            caption = std::to_string(acc.order_number) + "  " +
                      (acc.loading ? (acc.label + "...") : acc.label);
            if (input.widget_show_shortcuts && acc.shortcut.IsSet()) {
                caption += " [" + FormatShortcutText(acc.shortcut) + "]";
            }
        }
        if (void* txt = b_.string_new(caption.c_str())) {
            void* p[1] = {txt};
            b_.runtime_invoke(b_.tab_set_text, tab, p, &exc);
        }
        std::string tip = "#" + std::to_string(acc.order_number) + " " + acc.label;
        if (acc.in_fight) tip += " - En combat";
        if (acc.shortcut.IsSet()) tip += " (" + FormatShortcutText(acc.shortcut) + ")";
        AttachNativeTooltip(b_, registry, tab, tip);

        if (b_.tab_get_text_container) {
            if (void* txt_el = b_.runtime_invoke(b_.tab_get_text_container, tab, nullptr, &exc);
                txt_el && exc == nullptr) {
                if (void* tst_el = GetStyle(b_, txt_el)) {
                    // Clear asymmetric native tab USS vertical offsets so text centers on the row axis.
                    SetSt(b_, tst_el, b_.st_pad_t, Px(0.0f));
                    SetSt(b_, tst_el, b_.st_pad_b, Px(0.0f));
                    SetSt(b_, tst_el, b_.st_mar_t, Px(0.0f));
                    SetSt(b_, tst_el, b_.st_mar_b, Px(0.0f));
                    if (b_.st_text_align) {
                        SetSt(b_, tst_el, b_.st_text_align,
                              Enm(is_vertical ? kTextAlignMiddleLeft : kTextAlignMiddleCenter));
                    }
                    if (is_vertical && b_.st_flex_grow) {
                        SetSt(b_, tst_el, b_.st_flex_grow, Flt(1.0f));
                    }
                }
                void* row = b_.runtime_invoke(b_.ve_get_parent, txt_el, nullptr, &exc);
                if (row && exc == nullptr) {
                    if (void* rst = GetStyle(b_, row)) {
                        SetSt(b_, rst, b_.st_flex_direction, Enm(kFlexRow));
                        SetSt(b_, rst, b_.st_align_items, Enm(kAlignCenter));
                        SetSt(b_, rst, b_.st_justify_content, Enm(is_vertical ? kJustifyStart : kJustifyCenter));
                        SetSt(b_, rst, b_.st_pad_t, Px(0.0f));
                        SetSt(b_, rst, b_.st_pad_b, Px(0.0f));
                        SetSt(b_, rst, b_.st_mar_t, Px(0.0f));
                        SetSt(b_, rst, b_.st_mar_b, Px(0.0f));
                        if (is_vertical) {
                            SetSt(b_, rst, b_.st_flex_grow, Flt(1.0f));
                            SetSt(b_, rst, b_.st_pad_l, Px(8.0f));
                            SetSt(b_, rst, b_.st_pad_r, Px(8.0f));
                        }
                    }
                    const bool has_icon = (acc.in_game && acc.breed_id > 0);
                    if (has_icon || (is_vertical && any_has_icon)) {
                        if (void* ic = MakeVe(b_)) {
                            SetPickingMode(b_, ic, 1);
                            const float isz = is_compact ? 18.0f : 20.0f;
                            if (void* ist = GetStyle(b_, ic)) {
                                SetSt(b_, ist, b_.st_width, Px(isz));
                                SetSt(b_, ist, b_.st_height, Px(isz));
                                SetSt(b_, ist, b_.st_min_width, Px(isz));
                                SetSt(b_, ist, b_.st_min_height, Px(isz));
                                SetSt(b_, ist, b_.st_flex_shrink, Flt(0.0f));
                                SetSt(b_, ist, b_.st_mar_t, Px(0.0f));
                                SetSt(b_, ist, b_.st_mar_b, Px(0.0f));
                                SetSt(b_, ist, b_.st_mar_r, Px(6.0f));
                                if (b_.st_bg_scale_mode) SetSt(b_, ist, b_.st_bg_scale_mode, Enm(2));
                                if (b_.st_opacity) SetSt(b_, ist, b_.st_opacity, Flt(acc.active ? 1.0f : 0.78f));
                            }
                            const bool should_insert = !has_icon || LoadBreedIconOnElement(b_, ic, acc.breed_id);
                            if (should_insert) {
                                std::int32_t idx = 0;
                                if (b_.ve_index_of) {
                                    void* tp[1] = {txt_el};
                                    if (void* bx = b_.runtime_invoke(b_.ve_index_of, row, tp, &exc); bx && exc == nullptr) {
                                        if (void* raw = b_.object_unbox(bx)) std::memcpy(&idx, raw, sizeof(idx));
                                    }
                                }
                                InsertChild(b_, row, std::max<std::int32_t>(0, idx), ic);
                            }
                        }
                    }
                    if (acc.in_fight) {
                        const std::int32_t sword_icon_id =
                            (b_.icon_crossed_swords >= 0) ? b_.icon_crossed_swords : b_.icon_shiny_sword;
                        if (sword_icon_id >= 0) {
                            const float sword_sz = is_compact ? 13.0f : 15.0f;
                            if (void* sword = MakeDofusIcon(b_, sword_icon_id, sword_sz)) {
                                if (b_.icon_set_color) {
                                    UnityColor sword_col = acc.active
                                        ? UnityColor{238.0f / 255.0f, 102.0f / 255.0f, 96.0f / 255.0f, 1.0f}
                                        : UnityColor{216.0f / 255.0f, 88.0f / 255.0f, 84.0f / 255.0f, 0.90f};
                                    void* cp[1] = {&sword_col};
                                    void* cexc = nullptr;
                                    b_.runtime_invoke(b_.icon_set_color, sword, cp, &cexc);
                                }
                                if (void* sst = GetStyle(b_, sword)) {
                                    SetSt(b_, sst, b_.st_mar_t, Px(0.0f));
                                    SetSt(b_, sst, b_.st_mar_b, Px(0.0f));
                                    SetSt(b_, sst, b_.st_mar_l, Px(is_vertical ? 6.0f : 5.0f));
                                    SetSt(b_, sst, b_.st_min_width, Px(sword_sz));
                                    SetSt(b_, sst, b_.st_min_height, Px(sword_sz));
                                    if (b_.st_opacity) {
                                        SetSt(b_, sst, b_.st_opacity, Flt(acc.active ? 0.96f : 0.82f));
                                    }
                                }
                                AddChild(b_, row, sword);
                            }
                        }
                    }
                }
            }
        }
        if (b_.tab_set_value_no_notify) {
            std::uint8_t on = acc.active ? 1u : 0u;
            void* p[1] = {&on};
            b_.runtime_invoke(b_.tab_set_value_no_notify, tab, p, &exc);
        } else if (b_.tab_set_is_on) {
            std::uint8_t on = acc.active ? 1u : 0u;
            void* p[1] = {&on};
            b_.runtime_invoke(b_.tab_set_is_on, tab, p, &exc);
        }
        if (void* st = GetStyle(b_, tab)) {
            const float mw = is_compact
                ? (is_vertical ? 84.0f : 56.0f)
                : (is_vertical ? 142.0f : 96.0f);
            const float pad_v = is_compact ? 5.0f : 7.0f;
            SetSt(b_, st, b_.st_min_width, Px(mw));
            SetSt(b_, st, b_.st_min_height, Px(is_compact ? 28.0f : 34.0f));
            SetSt(b_, st, b_.st_flex_shrink, Flt(0.0f));
            SetSt(b_, st, b_.st_justify_content, Enm(kJustifyCenter));
            SetSt(b_, st, b_.st_pad_t, Px(pad_v));
            SetSt(b_, st, b_.st_pad_b, Px(pad_v));
            if (is_vertical) {
                SetSt(b_, st, b_.st_align_items, Enm(kAlignStretch));
                // Reserve identical left border width on every row so combat rows stay aligned with others.
                SetSt(b_, st, b_.st_bw_l, Flt(2.5f));
                SetSt(b_, st, b_.st_bc_l,
                      acc.in_fight
                          ? (acc.active ? Rgba(238, 92, 86, 0.92f) : Rgba(214, 72, 68, 0.72f))
                          : Rgba(0, 0, 0, 0.0f));
            } else {
                SetSt(b_, st, b_.st_bw_t, Flt(2.0f));
                SetSt(b_, st, b_.st_bc_t,
                      acc.in_fight
                          ? (acc.active ? Rgba(238, 92, 86, 0.92f) : Rgba(214, 72, 68, 0.72f))
                          : Rgba(0, 0, 0, 0.0f));
            }
            if (acc.in_fight) {
                // Subtle crimson wash preserves native gold active underline and text contrast.
                SetSt(b_, st, b_.st_bg_color,
                      acc.active ? Rgba(196, 46, 50, 0.23f) : Rgba(174, 40, 44, 0.15f));
            }
        }
        SetPickingMode(b_, tab, 0);
        // A failed sibling leaves a gap. Bind the element to its owner at creation.
        if (const auto handle = b_.gchandle_new(tab, false)) {
            widget_tabs_.push_back({HitKind::WidgetTab, acc.key, handle, {}});
            AddChild(b_, tabs_row, tab);
        }
    }
}

void DofusAccountsUiAdapter::PositionPopoverBesideWidget(
    void* pop, void* win, void* ui_root, const UnityRect& viewport_rb) noexcept {
    if (!pop || !win || !ui_root) return;
    const UnityRect wb = ReadWorldBound(b_, win);
    if (wb.width < 10.0f || wb.height < 10.0f) return;

    const UnityRect urb = ReadWorldBound(b_, ui_root);
    const UnityRect pb = ReadWorldBound(b_, pop);
    const float menu_w = (pb.width > 10.0f) ? pb.width : 244.0f;
    const float menu_h = (pb.height > 10.0f) ? pb.height : 304.0f;
    const auto rect = [](const UnityRect& r) {
        return core::layout::UiRect{r.x, r.y, r.width, r.height};
    };
    const auto pos = core::layout::ComputePopoverPlacement(
        rect(wb), rect(urb), rect(viewport_rb), menu_w, menu_h, 6.f, 8.f);
    if (void* st = GetStyle(b_, pop)) {
        SetSt(b_, st, b_.st_left, Px(pos.left_px));
        SetSt(b_, st, b_.st_top, Px(pos.top_px));
    }
}

void DofusAccountsUiAdapter::OpenOrRebuildPopover(
    void* root, void* ui_root, const DofusUiFrameInput& input) noexcept {
    ClosePopover();
    if (!ui_root || !widget_win_gch_) return;
    void* win = b_.gchandle_get_target(widget_win_gch_);
    if (!win) return;

    void* pop = MakeVe(b_);
    if (!pop) return;
    AddClass(b_, pop, "contextMenu");
    AddClass(b_, pop, DetectActiveFontScaleClass(b_, ui_root, ui_root));
    SetPickingMode(b_, pop, 0);

    if (void* st = GetStyle(b_, pop)) {
        SetSt(b_, st, b_.st_position, Enm(kPosAbsolute));
        SetSt(b_, st, b_.st_min_width, Px(244.0f));
        SetSt(b_, st, b_.st_flex_direction, Enm(kFlexColumn));
    }
    PositionPopoverBesideWidget(pop, win, ui_root, ReadPanelViewportBound(b_, root));

    auto add_header = [&](const char* title) {
        void* exc = nullptr;
        void* hdr = nullptr;
        if (b_.ctx_header_cls && b_.ctx_header_ctor) {
            hdr = b_.object_new(b_.ctx_header_cls);
            if (hdr) {
                b_.runtime_invoke(b_.ctx_header_ctor, hdr, nullptr, &exc);
                if (exc != nullptr) hdr = nullptr;
            }
        }
        if (hdr && b_.ctx_header_set_text) {
            if (void* ts = b_.string_new(title)) {
                void* p[1] = {ts};
                b_.runtime_invoke(b_.ctx_header_set_text, hdr, p, &exc);
            }
            AddChild(b_, pop, hdr);
        } else if (void* l = MakeLabel(b_, title, "section_small")) {
            AddClass(b_, l, "contextMenu__title");
            AddChild(b_, pop, l);
        }
    };

    auto add_divider = [&]() {
        void* exc = nullptr;
        if (b_.ctx_divider_cls && b_.ctx_divider_ctor) {
            void* div = b_.object_new(b_.ctx_divider_cls);
            if (div) {
                b_.runtime_invoke(b_.ctx_divider_ctor, div, nullptr, &exc);
                if (exc == nullptr) {
                    if (b_.ctx_divider_set_style) {
                        std::int32_t style0 = 0;
                        void* p[1] = {&style0};
                        b_.runtime_invoke(b_.ctx_divider_set_style, div, p, &exc);
                    }
                    AddChild(b_, pop, div);
                    return;
                }
            }
        }
        if (void* sep = MakeVe(b_)) {
            AddClass(b_, sep, "contextMenu__separator");
            AddChild(b_, pop, sep);
        }
    };

    auto add_radio = [&](const char* label, bool checked, HitKind kind) {
        void* exc = nullptr;
        void* row = nullptr;
        if (b_.list_el_radio_cls && b_.list_radio_ctor) {
            row = b_.object_new(b_.list_el_radio_cls);
            if (row) {
                b_.runtime_invoke(b_.list_radio_ctor, row, nullptr, &exc);
                if (exc != nullptr) row = nullptr;
            }
        }
        if (row) {
            if (b_.list_radio_set_text) {
                if (void* ts = b_.string_new(label)) {
                    void* p[1] = {ts};
                    b_.runtime_invoke(b_.list_radio_set_text, row, p, &exc);
                }
            }
            if (b_.list_radio_set_is_on) {
                std::uint8_t on = checked ? 1u : 0u;
                void* p[1] = {&on};
                b_.runtime_invoke(b_.list_radio_set_is_on, row, p, &exc);
            }
            SetPickingMode(b_, row, 0);
            AddChild(b_, pop, row);
            if (const auto h = b_.gchandle_new(row, false); h != 0u) {
                popover_extra_gchs_.push_back(h);
                popover_hits_.push_back({kind, {}, h, {}});
            }
        }
    };

    auto add_checkbox = [&](const char* label, bool checked, HitKind kind) {
        void* exc = nullptr;
        void* row = nullptr;
        if (b_.list_el_check_cls && b_.list_check_ctor) {
            row = b_.object_new(b_.list_el_check_cls);
            if (row) {
                b_.runtime_invoke(b_.list_check_ctor, row, nullptr, &exc);
                if (exc != nullptr) row = nullptr;
            }
        }
        if (row) {
            if (b_.list_check_set_text) {
                if (void* ts = b_.string_new(label)) {
                    void* p[1] = {ts};
                    b_.runtime_invoke(b_.list_check_set_text, row, p, &exc);
                }
            }
            if (b_.list_check_set_is_on) {
                std::uint8_t on = checked ? 1u : 0u;
                void* p[1] = {&on};
                b_.runtime_invoke(b_.list_check_set_is_on, row, p, &exc);
            }
            SetPickingMode(b_, row, 0);
            AddChild(b_, pop, row);
            if (const auto h = b_.gchandle_new(row, false); h != 0u) {
                popover_extra_gchs_.push_back(h);
                popover_hits_.push_back({kind, {}, h, {}});
            }
        }
    };

    auto add_action = [&](const char* label, std::int32_t icon_id, HitKind kind) {
        void* exc = nullptr;
        void* row = nullptr;
        if (b_.list_el_basic_cls && b_.list_basic_ctor) {
            row = b_.object_new(b_.list_el_basic_cls);
            if (row) {
                b_.runtime_invoke(b_.list_basic_ctor, row, nullptr, &exc);
                if (exc != nullptr) row = nullptr;
            }
        }
        if (row) {
            if (b_.list_basic_set_text) {
                if (void* ts = b_.string_new(label)) {
                    void* p[1] = {ts};
                    b_.runtime_invoke(b_.list_basic_set_text, row, p, &exc);
                }
            }
            if (icon_id >= 0 && b_.list_basic_set_icon_l) {
                void* p[1] = {&icon_id};
                b_.runtime_invoke(b_.list_basic_set_icon_l, row, p, &exc);
            }
            SetPickingMode(b_, row, 0);
            AddChild(b_, pop, row);
            if (const auto h = b_.gchandle_new(row, false); h != 0u) {
                popover_extra_gchs_.push_back(h);
                popover_hits_.push_back({kind, {}, h, {}});
            }
        }
    };

    add_header("Disposition");
    add_radio("Horizontale", input.widget_orientation == DofusWidgetOrientation::Horizontal, HitKind::PopoverOrientH);
    add_radio("Verticale", input.widget_orientation == DofusWidgetOrientation::Vertical, HitKind::PopoverOrientV);
    add_divider();
    add_header("Affichage");
    add_radio("Onglets complets", input.widget_density == DofusWidgetDensity::Full, HitKind::PopoverStyleFull);
    add_radio("Mode compact", input.widget_density == DofusWidgetDensity::Compact, HitKind::PopoverStyleCompact);
    add_checkbox("Afficher les raccourcis", input.widget_show_shortcuts, HitKind::PopoverToggleShortcuts);
    add_divider();
    add_action("G\xC3\xA9rer les comptes...", b_.icon_group_search, HitKind::PopoverOpenFullMenu);
    add_action("Masquer le widget", b_.icon_cross, HitKind::PopoverHideWidget);

    AddChild(b_, ui_root, pop);
    void* exc = nullptr;
    if (b_.ve_bring_to_front) b_.runtime_invoke(b_.ve_bring_to_front, pop, nullptr, &exc);
    popover_gch_ = b_.gchandle_new(pop, false);
    popover_mounted_ = true;
}

}  // namespace single_window::adapters::presentation::dofus
