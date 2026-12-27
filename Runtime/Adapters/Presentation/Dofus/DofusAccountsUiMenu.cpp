#include "Runtime/Adapters/Presentation/Dofus/DofusAccountsUiAdapter.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace single_window::adapters::presentation::dofus {

namespace {

void* BuildOutOfGamePlaceholder(const DofusUiBindings& b, float w_px, float h_px) noexcept {
    void* box = MakeVe(b);
    if (!box) return nullptr;
    SetPickingMode(b, box, 1);
    if (void* st = GetStyle(b, box)) {
        SetSt(b, st, b.st_width, Px(w_px));
        SetSt(b, st, b.st_height, Px(h_px));
        SetSt(b, st, b.st_justify_content, Enm(kJustifyCenter));
        SetSt(b, st, b.st_align_items, Enm(kAlignCenter));
    }
    if (void* halo = MakeVe(b)) {
        SetPickingMode(b, halo, 1);
        const float halo_sz = std::clamp(std::min(w_px, h_px) * 0.50f, 76.0f, 118.0f);
        if (void* hst = GetStyle(b, halo)) {
            SetSt(b, hst, b.st_width, Px(halo_sz));
            SetSt(b, hst, b.st_height, Px(halo_sz));
            SetSt(b, hst, b.st_justify_content, Enm(kJustifyCenter));
            SetSt(b, hst, b.st_align_items, Enm(kAlignCenter));
            SetSt(b, hst, b.st_bg_color, Rgba(22, 23, 28, 0.72f));
            SetBorder(b, hst, 1.0f, Rgba(62, 64, 72, 0.55f));
            SetRadius(b, hst, halo_sz * 0.5f);
        }
        if (void* ic = MakeDofusIcon(b, b.icon_group_search, std::round(halo_sz * 0.46f))) {
            AddChild(b, halo, ic);
        }
        AddChild(b, box, halo);
    }
    return box;
}

}  // namespace

void DofusAccountsUiAdapter::OpenOrRebuildMenuWindow(
    void* root, void* mount_parent, const DofusUiFrameInput& input) noexcept {
    CloseMenuWindow(input.now_ns);
    if (!mount_parent || rendered_accounts_.empty()) return;

    void* win = nullptr;
    void* exc = nullptr;
    if (b_.window_figma_cls && b_.wf_ctor) {
        win = b_.object_new(b_.window_figma_cls);
        if (win) {
            b_.runtime_invoke(b_.wf_ctor, win, nullptr, &exc);
            if (exc != nullptr) win = nullptr;
        }
    }
    if (!win) return;

    AddClass(b_, win, DetectActiveFontScaleClass(b_, root, mount_parent));
    const bool compact_grid = (rendered_accounts_.size() > 4u);

    if (b_.wf_set_title) {
        if (void* t = b_.string_new("COMPTES")) {
            void* p[1] = {t};
            b_.runtime_invoke(b_.wf_set_title, win, p, &exc);
        }
    }
    if (b_.wf_set_show_close) { std::uint8_t yes = 1u; void* p[1] = {&yes}; b_.runtime_invoke(b_.wf_set_show_close, win, p, &exc); }
    if (b_.wf_set_is_movable) { std::uint8_t yes = 1u; void* p[1] = {&yes}; b_.runtime_invoke(b_.wf_set_is_movable, win, p, &exc); }
    if (b_.wf_set_has_shadow) { std::uint8_t yes = 1u; void* p[1] = {&yes}; b_.runtime_invoke(b_.wf_set_has_shadow, win, p, &exc); }
    SetPickingMode(b_, win, 0);

    if (b_.wf_get_close_button) {
        exc = nullptr;
        if (void* cbtn = b_.runtime_invoke(b_.wf_get_close_button, win, nullptr, &exc); cbtn && exc == nullptr) {
            menu_close_gch_ = b_.gchandle_new(cbtn, false);
            menu_hits_.push_back({HitKind::MenuCloseButton, {}, menu_close_gch_, {}});
        }
    }

    const UnityRect rb = ReadPanelViewportBound(b_, root);
    const float avail_w = (rb.width > 400.0f) ? (rb.width - 72.0f) : 1200.0f;
    const float avail_h = (rb.height > 360.0f) ? (rb.height - 72.0f) : 780.0f;

    const float body_pad_x = 26.0f;
    const float card_gap_x = 16.0f;
    const float card_gap_y = 14.0f;
    float card_w = 276.0f;
    float card_h = 416.0f;
    float win_w = 960.0f;

    if (compact_grid) {
        win_w = std::clamp(1180.0f, 880.0f, std::max(880.0f, avail_w));
        const float inner_w = win_w - body_pad_x * 2.0f;
        card_w = std::floor((inner_w - card_gap_x * 3.0f) / 4.0f);
        card_h = std::clamp((avail_h - 210.0f) * 0.5f, 224.0f, 268.0f);
    } else {
        const std::size_t n = rendered_accounts_.size();
        const float ideal_card_w = (n <= 2u) ? 316.0f : (n == 3u ? 296.0f : 268.0f);
        const float ideal_win_w = std::max(
            720.0f,
            body_pad_x * 2.0f + static_cast<float>(n) * ideal_card_w +
            static_cast<float>(n > 1u ? n - 1u : 0u) * card_gap_x + 24.0f);
        win_w = std::clamp(ideal_win_w, 720.0f, std::max(720.0f, avail_w));
        const float inner_w = win_w - body_pad_x * 2.0f;
        card_w = std::min(
            ideal_card_w,
            std::floor((inner_w - card_gap_x * static_cast<float>(n > 1u ? n - 1u : 0u)) /
                       static_cast<float>(n)));
        card_h = std::clamp(avail_h - 230.0f, 360.0f, 444.0f);
    }
    const float inner_w = win_w - body_pad_x * 2.0f;
    const float grid_h = compact_grid ? (card_h * 2.0f + card_gap_y + 14.0f) : (card_h + 14.0f);
    const float est_h = compact_grid ? (card_h * 2.0f + 215.0f) : (card_h + 200.0f);
    const float left = (rb.width > win_w) ? (rb.width - win_w) * 0.5f : 24.0f;
    const float top = (rb.height > est_h) ? (rb.height - est_h) * 0.5f : 24.0f;

    if (void* wst = GetStyle(b_, win)) {
        SetSt(b_, wst, b_.st_position, Enm(kPosAbsolute));
        SetSt(b_, wst, b_.st_left, Px(left));
        SetSt(b_, wst, b_.st_top, Px(top));
        SetSt(b_, wst, b_.st_width, Px(win_w));
    }

    void* body = MakeVe(b_);
    if (!body) return;
    if (void* bst = GetStyle(b_, body)) {
        SetSt(b_, bst, b_.st_flex_direction, Enm(kFlexColumn));
        SetPadding(b_, bst, body_pad_x, 18.0f);
    }

    void* top_bar = MakeVe(b_);
    if (void* tbs = GetStyle(b_, top_bar)) {
        SetSt(b_, tbs, b_.st_width, Pct(100.0f));
        SetSt(b_, tbs, b_.st_flex_direction, Enm(kFlexRow));
        SetSt(b_, tbs, b_.st_justify_content, Enm(kJustifySpaceBetween));
        SetSt(b_, tbs, b_.st_align_items, Enm(kAlignCenter));
        SetSt(b_, tbs, b_.st_mar_b, Px(16.0f));
    }
    if (void* pill = MakeVe(b_)) {
        if (void* pst = GetStyle(b_, pill)) {
            SetSt(b_, pst, b_.st_flex_direction, Enm(kFlexRow));
            SetSt(b_, pst, b_.st_align_items, Enm(kAlignCenter));
            SetSt(b_, pst, b_.st_bg_color, Rgba(24, 25, 30, 0.92f));
            SetBorder(b_, pst, 1.0f, Rgba(58, 60, 68, 0.85f));
            SetRadius(b_, pst, 16.0f);
            SetPadding(b_, pst, 14.0f, 6.0f);
        }
        if (void* dot = MakeVe(b_)) {
            if (void* dst = GetStyle(b_, dot)) {
                SetSt(b_, dst, b_.st_width, Px(10.0f));
                SetSt(b_, dst, b_.st_height, Px(10.0f));
                SetSt(b_, dst, b_.st_bg_color, Rgba(46, 178, 118, 1.0f));
                SetRadius(b_, dst, 5.0f);
                SetSt(b_, dst, b_.st_mar_r, Px(9.0f));
            }
            AddChild(b_, pill, dot);
        }
        std::string cnt_txt = std::to_string(rendered_accounts_.size()) + " / 8 connect\xC3\xA9s";
        if (void* cl = MakeLabel(b_, cnt_txt, "textShort_mediumRegular")) {
            if (void* cst = GetStyle(b_, cl)) SetSt(b_, cst, b_.st_color, Rgba(226, 228, 234, 0.96f));
            AddChild(b_, pill, cl);
        }
        AddChild(b_, top_bar, pill);
    }

    void* reg = reinterpret_cast<void*>(input.active_registry);

    // Global previous / next account shortcut pills on the right of the header bar.
    if (void* nav_grp = MakeVe(b_)) {
        SetPickingMode(b_, nav_grp, 1);
        if (void* ngs = GetStyle(b_, nav_grp)) {
            SetSt(b_, ngs, b_.st_flex_direction, Enm(kFlexRow));
            SetSt(b_, ngs, b_.st_align_items, Enm(kAlignCenter));
        }
        auto add_nav_shortcut = [&](const char* title,
                                    const UiShortcutBindingView& sc,
                                    bool is_cap,
                                    HitKind hit_kind,
                                    std::uintptr_t& out_pill_gch,
                                    std::uintptr_t& out_lbl_gch,
                                    bool& out_cap,
                                    bool& out_set,
                                    std::string& out_txt,
                                    float margin_right) {
            if (void* lbl = MakeLabel(b_, title, "textShort_mediumRegular")) {
                SetPickingMode(b_, lbl, 1);
                if (void* ls = GetStyle(b_, lbl)) {
                    SetSt(b_, ls, b_.st_color, Rgba(174, 180, 192, 0.94f));
                    SetSt(b_, ls, b_.st_mar_r, Px(8.0f));
                }
                AddChild(b_, nav_grp, lbl);
            }
            const std::string txt = is_cap
                ? "Touche..."
                : (sc.IsSet() ? FormatShortcutText(sc) : "+ Touche");
            if (void* sp = MakeVe(b_)) {
                SetPickingMode(b_, sp, 0);
                AttachNativeTooltip(b_, reg, sp,
                                    "Cliquer pour d\xC3\xA9" "finir \xC2\xB7 Double-cliquer pour r\xC3\xA9initialiser");
                if (void* sps = GetStyle(b_, sp)) {
                    SetSt(b_, sps, b_.st_bg_color, is_cap ? Rgba(224, 177, 82, 0.28f) : Rgba(22, 24, 29, 0.92f));
                    SetBorder(b_, sps, 1.0f, is_cap ? Rgba(242, 200, 108, 1.0f) :
                              (sc.IsSet() ? Rgba(110, 114, 128, 0.90f) : Rgba(64, 68, 78, 0.80f)));
                    SetRadius(b_, sps, 7.0f);
                    SetPadding(b_, sps, 12.0f, 5.0f);
                    SetSt(b_, sps, b_.st_min_width, Px(78.0f));
                    SetSt(b_, sps, b_.st_justify_content, Enm(kJustifyCenter));
                    SetSt(b_, sps, b_.st_align_items, Enm(kAlignCenter));
                    if (margin_right > 0.0f) SetSt(b_, sps, b_.st_mar_r, Px(margin_right));
                }
                if (void* sl = MakeLabel(b_, txt, "textShort_mediumBold")) {
                    SetPickingMode(b_, sl, 1);
                    if (void* sls = GetStyle(b_, sl)) {
                        const StyleColor c = is_cap ? Rgba(246, 208, 118, 1.0f)
                                           : sc.IsSet() ? Rgba(236, 238, 244, 1.0f)
                                                        : Rgba(150, 156, 168, 0.92f);
                        SetSt(b_, sls, b_.st_color, c);
                        SetSt(b_, sls, b_.st_font_style, Enm(1));
                    }
                    AddChild(b_, sp, sl);
                    if (const auto lh = b_.gchandle_new(sl, false); lh != 0u) {
                        menu_extra_gchs_.push_back(lh);
                        out_lbl_gch = lh;
                    }
                }
                AddChild(b_, nav_grp, sp);
                if (const auto ph = b_.gchandle_new(sp, false); ph != 0u) {
                    menu_extra_gchs_.push_back(ph);
                    out_pill_gch = ph;
                    menu_hits_.push_back({hit_kind, {}, ph, {}});
                }
                out_cap = is_cap;
                out_set = sc.IsSet();
                out_txt = txt;
            }
        };
        add_nav_shortcut(
            "Pr\xC3\xA9" "c\xC3\xA9" "dent", input.prev_shortcut, input.capturing_prev_shortcut,
            HitKind::MenuPrevShortcut, menu_prev_sc_pill_gch_, menu_prev_sc_lbl_gch_,
            menu_prev_sc_cap_, menu_prev_sc_set_, menu_prev_sc_text_, 14.0f);
        add_nav_shortcut(
            "Suivant", input.next_shortcut, input.capturing_next_shortcut,
            HitKind::MenuNextShortcut, menu_next_sc_pill_gch_, menu_next_sc_lbl_gch_,
            menu_next_sc_cap_, menu_next_sc_set_, menu_next_sc_text_, 0.0f);
        AddChild(b_, top_bar, nav_grp);
    }
    AddChild(b_, body, top_bar);

    void* grid = MakeVe(b_);
    if (void* gst = GetStyle(b_, grid)) {
        SetSt(b_, gst, b_.st_position, Enm(kPosRelative));
        SetSt(b_, gst, b_.st_width, Px(inner_w));
        SetSt(b_, gst, b_.st_height, Px(grid_h));
        SetSt(b_, gst, b_.st_overflow, Enm(0));
    }
    menu_grid_gch_ = b_.gchandle_new(grid, false);
    menu_slot_coords_.clear();
    const std::size_t total_n = rendered_accounts_.size();
    const float row_w_single = static_cast<float>(total_n) * card_w +
                               static_cast<float>(total_n > 1u ? total_n - 1u : 0u) * card_gap_x;
    const float row_w_four = 4.0f * card_w + 3.0f * card_gap_x;
    const float start_x_single = std::max(0.0f, (inner_w - row_w_single) * 0.5f);
    const float start_x_four = std::max(0.0f, (inner_w - row_w_four) * 0.5f);
    for (std::size_t idx = 0; idx < total_n; ++idx) {
        if (compact_grid) {
            const std::size_t col = idx % 4u;
            const std::size_t row = idx / 4u;
            menu_slot_coords_.push_back({start_x_four + static_cast<float>(col) * (card_w + card_gap_x),
                                         7.0f + static_cast<float>(row) * (card_h + card_gap_y)});
        } else {
            menu_slot_coords_.push_back({start_x_single + static_cast<float>(idx) * (card_w + card_gap_x), 7.0f});
        }
    }

    for (std::size_t card_i = 0; card_i < rendered_accounts_.size(); ++card_i) {
        const auto& acc = rendered_accounts_[card_i];
        const SlotCoord sc_pos = menu_slot_coords_[card_i];

        void* card = MakeVe(b_);
        if (!card) continue;
        SetPickingMode(b_, card, 0);
        if (void* cst = GetStyle(b_, card)) {
            SetSt(b_, cst, b_.st_position, Enm(kPosAbsolute));
            SetSt(b_, cst, b_.st_left, Px(sc_pos.x));
            SetSt(b_, cst, b_.st_top, Px(sc_pos.y));
            SetSt(b_, cst, b_.st_width, Px(card_w));
            SetSt(b_, cst, b_.st_height, Px(card_h));
            SetSt(b_, cst, b_.st_flex_direction, Enm(kFlexColumn));
            SetSt(b_, cst, b_.st_justify_content, Enm(kJustifySpaceBetween));
            SetSt(b_, cst, b_.st_align_items, Enm(kAlignCenter));
            SetPadding(b_, cst, compact_grid ? 12.0f : 16.0f, compact_grid ? 12.0f : 16.0f);
            SetSt(b_, cst, b_.st_bg_color, acc.active ? Rgba(36, 28, 24, 0.98f) : Rgba(30, 31, 36, 0.95f));
            SetBorder(b_, cst, acc.active ? 2.0f : 1.0f,
                      acc.active ? Rgba(224, 177, 82, 0.95f) : Rgba(62, 65, 74, 0.82f));
            SetRadius(b_, cst, 12.0f);
        }

        void* chdr = MakeVe(b_);
        SetPickingMode(b_, chdr, 1);
        if (void* hs = GetStyle(b_, chdr)) {
            SetSt(b_, hs, b_.st_width, Pct(100.0f));
            SetSt(b_, hs, b_.st_flex_direction, Enm(kFlexRow));
            SetSt(b_, hs, b_.st_justify_content, Enm(kJustifySpaceBetween));
            SetSt(b_, hs, b_.st_align_items, Enm(kAlignCenter));
        }
        std::uintptr_t badge_lbl_gch = 0u;
        if (void* badge = MakeVe(b_)) {
            SetPickingMode(b_, badge, 1);
            if (void* bs = GetStyle(b_, badge)) {
                SetSt(b_, bs, b_.st_bg_color, acc.active ? Rgba(224, 177, 82, 0.22f) : Rgba(22, 24, 28, 0.88f));
                SetBorder(b_, bs, 1.0f, acc.active ? Rgba(224, 177, 82, 0.85f) : Rgba(72, 76, 86, 0.75f));
                SetRadius(b_, bs, 6.0f);
                SetPadding(b_, bs, 10.0f, 4.0f);
            }
            std::string ord_txt = "#" + std::to_string(acc.order_number);
            if (void* ol = MakeLabel(b_, ord_txt, "textShort_mediumBold")) {
                SetPickingMode(b_, ol, 1);
                if (void* os = GetStyle(b_, ol)) {
                    SetSt(b_, os, b_.st_color, acc.active ? Rgba(242, 200, 108, 1.0f) : Rgba(202, 206, 214, 0.95f));
                    SetSt(b_, os, b_.st_font_style, Enm(1));
                }
                AddChild(b_, badge, ol);
                badge_lbl_gch = b_.gchandle_new(ol, false);
                if (badge_lbl_gch != 0u) menu_extra_gchs_.push_back(badge_lbl_gch);
            }
            AddChild(b_, chdr, badge);
        }

        void* hdr_right = MakeVe(b_);
        SetPickingMode(b_, hdr_right, 1);
        if (void* hrs = GetStyle(b_, hdr_right)) {
            SetSt(b_, hrs, b_.st_flex_direction, Enm(kFlexRow));
            SetSt(b_, hrs, b_.st_align_items, Enm(kAlignCenter));
        }
        void* close_card_btn = MakeNativeButton(b_, b_.icon_cross >= 0 ? "" : "x", b_.icon_cross, 1, b_.btn_size_small);
        if (close_card_btn) {
            AttachNativeTooltip(b_, reg, close_card_btn, "D\xC3\xA9" "connecter ce compte");
            if (void* st = GetStyle(b_, close_card_btn)) {
                SetSt(b_, st, b_.st_width, Px(28.0f));
                SetSt(b_, st, b_.st_height, Px(28.0f));
                SetSt(b_, st, b_.st_min_width, Px(28.0f));
                SetSt(b_, st, b_.st_min_height, Px(28.0f));
            }
            AddChild(b_, hdr_right, close_card_btn);
        }
        AddChild(b_, chdr, hdr_right);

        const bool has_3d = AttachInventoryShowcaseToCard(card, acc, compact_grid, card_w, card_h, input.now_ns);
        AddChild(b_, card, chdr);

        if (!has_3d) {
            const float p_w = compact_grid ? (card_w - 28.0f) : (card_w - 32.0f);
            const float p_h = compact_grid ? (card_h - 96.0f) : (card_h - 166.0f);
            if (void* ph = BuildOutOfGamePlaceholder(b_, p_w, p_h)) AddChild(b_, card, ph);
        }

        const bool is_cap = input.capturing_shortcut_key.IsValid() &&
                            input.capturing_shortcut_key == acc.key;
        const std::string sc_txt = is_cap
            ? "Touche..."
            : (acc.shortcut.IsSet() ? FormatShortcutText(acc.shortcut)
                                    : (compact_grid ? "+ Touche" : "+ Raccourci"));

        void* sc_pill = MakeVe(b_);
        SetPickingMode(b_, sc_pill, 0);
        AttachNativeTooltip(b_, reg, sc_pill,
                            "Cliquer pour d\xC3\xA9" "finir \xC2\xB7 Double-cliquer pour r\xC3\xA9initialiser");
        if (void* sps = GetStyle(b_, sc_pill)) {
            SetSt(b_, sps, b_.st_bg_color, is_cap ? Rgba(224, 177, 82, 0.28f) : Rgba(22, 24, 29, 0.92f));
            SetBorder(b_, sps, 1.0f, is_cap ? Rgba(242, 200, 108, 1.0f) :
                      (acc.shortcut.IsSet() ? Rgba(110, 114, 128, 0.90f) : Rgba(64, 68, 78, 0.80f)));
            SetRadius(b_, sps, 7.0f);
            SetPadding(b_, sps, compact_grid ? 10.0f : 16.0f, 5.0f);
            SetSt(b_, sps, b_.st_min_width, Px(compact_grid ? 64.0f : 114.0f));
            SetSt(b_, sps, b_.st_justify_content, Enm(kJustifyCenter));
            SetSt(b_, sps, b_.st_align_items, Enm(kAlignCenter));
        }
        void* sc_lbl_el = MakeLabel(b_, sc_txt, "textShort_mediumBold");
        if (sc_lbl_el) {
            SetPickingMode(b_, sc_lbl_el, 1);
            if (void* sls = GetStyle(b_, sc_lbl_el)) {
                const StyleColor c = is_cap ? Rgba(246, 208, 118, 1.0f)
                                   : acc.shortcut.IsSet() ? Rgba(236, 238, 244, 1.0f)
                                                          : Rgba(150, 156, 168, 0.92f);
                SetSt(b_, sls, b_.st_color, c);
                SetSt(b_, sls, b_.st_font_style, Enm(1));
            }
            AddChild(b_, sc_pill, sc_lbl_el);
        }

        if (compact_grid) {
            void* strip = MakeVe(b_);
            SetPickingMode(b_, strip, 1);
            if (void* ss = GetStyle(b_, strip)) {
                SetSt(b_, ss, b_.st_width, Pct(100.0f));
                SetSt(b_, ss, b_.st_flex_direction, Enm(kFlexRow));
                SetSt(b_, ss, b_.st_justify_content, Enm(kJustifySpaceBetween));
                SetSt(b_, ss, b_.st_align_items, Enm(kAlignCenter));
            }
            if (void* nm = MakeLabel(b_, acc.label, "textShort_largeBold")) {
                SetPickingMode(b_, nm, 1);
                if (void* ns = GetStyle(b_, nm)) {
                    SetSt(b_, ns, b_.st_color, Rgba(244, 246, 250, 1.0f));
                    SetSt(b_, ns, b_.st_font_style, Enm(1));
                    SetSt(b_, ns, b_.st_overflow, Enm(kOverflowHidden));
                    SetSt(b_, ns, b_.st_max_width, Px(card_w - 108.0f));
                }
                AddChild(b_, strip, nm);
            }
            AddChild(b_, strip, sc_pill);
            AddChild(b_, card, strip);
        } else {
            void* cfoot = MakeVe(b_);
            SetPickingMode(b_, cfoot, 1);
            if (void* cf = GetStyle(b_, cfoot)) {
                SetSt(b_, cf, b_.st_width, Pct(100.0f));
                SetSt(b_, cf, b_.st_flex_direction, Enm(kFlexColumn));
                SetSt(b_, cf, b_.st_align_items, Enm(kAlignCenter));
            }
            if (void* nm = MakeLabel(b_, acc.label, "title_medium")) {
                SetPickingMode(b_, nm, 1);
                if (void* ns = GetStyle(b_, nm)) {
                    SetSt(b_, ns, b_.st_color, Rgba(246, 248, 252, 1.0f));
                    SetSt(b_, ns, b_.st_font_style, Enm(1));
                    SetSt(b_, ns, b_.st_text_align, Enm(kTextAlignMiddleCenter));
                    SetSt(b_, ns, b_.st_mar_b, Px(4.0f));
                }
                AddChild(b_, cfoot, nm);
            }
            const char* st_txt = acc.active ? (acc.in_game ? "Actif" : (acc.on_char_select ? "Actif \xC2\xB7 S\xC3\xA9lection" : "Actif"))
                               : acc.loading ? "Chargement..."
                               : acc.on_char_select ? "S\xC3\xA9lection de personnage"
                               : !acc.in_game ? "Connexion..."
                               : "Cliquer pour basculer";
            if (void* sl = MakeLabel(b_, st_txt, "textShort_mediumRegular")) {
                SetPickingMode(b_, sl, 1);
                if (void* ss = GetStyle(b_, sl)) {
                    SetSt(b_, ss, b_.st_color, acc.active ? Rgba(224, 177, 82, 1.0f) : Rgba(158, 164, 176, 0.92f));
                    SetSt(b_, ss, b_.st_mar_b, Px(10.0f));
                }
                AddChild(b_, cfoot, sl);
            }
            AddChild(b_, cfoot, sc_pill);
            AddChild(b_, card, cfoot);
        }

        AddChild(b_, grid, card);
        std::uintptr_t close_btn_gch = 0u;
        std::uintptr_t sc_pill_gch = 0u;
        std::uintptr_t sc_lbl_gch = 0u;
        if (const auto sh = b_.gchandle_new(sc_pill, false); sh != 0u) {
            menu_extra_gchs_.push_back(sh);
            sc_pill_gch = sh;
        }
        if (sc_lbl_el) {
            if (const auto lh = b_.gchandle_new(sc_lbl_el, false); lh != 0u) {
                menu_extra_gchs_.push_back(lh);
                sc_lbl_gch = lh;
            }
        }
        if (const auto ch = b_.gchandle_new(card, false); ch != 0u) {
            menu_extra_gchs_.push_back(ch);
            menu_hits_.push_back({HitKind::MenuCardSelect, acc.key, ch, {}});
            if (close_card_btn) {
                close_btn_gch = b_.gchandle_new(close_card_btn, false);
                if (close_btn_gch != 0u) {
                    menu_extra_gchs_.push_back(close_btn_gch);
                    menu_hits_.push_back({HitKind::MenuCardDisconnect, acc.key, close_btn_gch, {}});
                }
            }
            menu_card_refs_.push_back({acc.key, acc.order_number, acc.active, compact_grid, ch,
                                       badge_lbl_gch, close_btn_gch, sc_pill_gch, sc_lbl_gch,
                                       false, is_cap, acc.shortcut.IsSet(), sc_txt,
                                       sc_pos.x, sc_pos.y, card_w, card_h});
        }
        if (sc_pill_gch != 0u) {
            menu_hits_.push_back({HitKind::MenuCardShortcut, acc.key, sc_pill_gch, {}});
        }
    }
    AddChild(b_, body, grid);

    if (void* div = MakeVe(b_)) {
        if (void* ds = GetStyle(b_, div)) {
            SetSt(b_, ds, b_.st_width, Pct(100.0f));
            SetSt(b_, ds, b_.st_height, Px(1.0f));
            SetSt(b_, ds, b_.st_bg_color, Rgba(58, 60, 68, 0.72f));
            SetSt(b_, ds, b_.st_mar_t, Px(16.0f));
            SetSt(b_, ds, b_.st_mar_b, Px(14.0f));
        }
        AddChild(b_, body, div);
    }

    void* footer = MakeVe(b_);
    if (void* fs = GetStyle(b_, footer)) {
        SetSt(b_, fs, b_.st_width, Pct(100.0f));
        SetSt(b_, fs, b_.st_flex_direction, Enm(kFlexRow));
        SetSt(b_, fs, b_.st_justify_content, Enm(kJustifySpaceBetween));
        SetSt(b_, fs, b_.st_align_items, Enm(kAlignCenter));
    }
    if (void* hint = MakeLabel(b_, "Glisser une carte pour r\xC3\xA9ordonner  \xC2\xB7  Cliquer une carte pour basculer",
                               "textShort_mediumRegular")) {
        if (void* hs = GetStyle(b_, hint)) SetSt(b_, hs, b_.st_color, Rgba(148, 154, 166, 0.90f));
        AddChild(b_, footer, hint);
    }

    void* right_grp = MakeVe(b_);
    if (void* rs = GetStyle(b_, right_grp)) {
        SetSt(b_, rs, b_.st_flex_direction, Enm(kFlexRow));
        SetSt(b_, rs, b_.st_align_items, Enm(kAlignCenter));
        SetSt(b_, rs, b_.st_flex_shrink, Flt(0.0f));
    }
    if (void* wl = MakeLabel(b_, "Widget en jeu", "textShort_mediumRegular")) {
        if (void* ws = GetStyle(b_, wl)) {
            SetSt(b_, ws, b_.st_color, Rgba(204, 208, 218, 0.96f));
            SetSt(b_, ws, b_.st_mar_r, Px(10.0f));
        }
        AddChild(b_, right_grp, wl);
    }
    void* sw_el = nullptr;
    if (b_.dofus_switch_cls && b_.sw_ctor) {
        sw_el = b_.object_new(b_.dofus_switch_cls);
        if (sw_el) {
            exc = nullptr;
            b_.runtime_invoke(b_.sw_ctor, sw_el, nullptr, &exc);
            if (exc != nullptr) sw_el = nullptr;
        }
    }
    if (sw_el) {
        if (b_.sw_set_size) {
            std::int32_t ssz = b_.sw_size_medium;
            void* p[1] = {&ssz};
            b_.runtime_invoke(b_.sw_set_size, sw_el, p, &exc);
        }
        if (b_.sw_set_value_no_notify) {
            std::uint8_t on = input.widget_visible ? 1u : 0u;
            void* p[1] = {&on};
            b_.runtime_invoke(b_.sw_set_value_no_notify, sw_el, p, &exc);
        }
        SetPickingMode(b_, sw_el, 0);
        AddChild(b_, right_grp, sw_el);
        if (const auto h = b_.gchandle_new(sw_el, false); h != 0u) {
            menu_extra_gchs_.push_back(h);
            menu_widget_sw_gch_ = h;
            menu_widget_sw_rendered_ = input.widget_visible;
            menu_hits_.push_back({HitKind::MenuToggleWidget, {}, h, {}});
        }
    }
    AddChild(b_, footer, right_grp);
    AddChild(b_, body, footer);

    AddChild(b_, win, body);
    AddChild(b_, mount_parent, win);
    if (b_.ve_bring_to_front) b_.runtime_invoke(b_.ve_bring_to_front, win, nullptr, &exc);
    SyncMenuZOrderBehindModals(root, win);
    menu_win_gch_ = b_.gchandle_new(win, false);
}

void DofusAccountsUiAdapter::UpdateMenuCardsInPlace(
    const DofusUiFrameInput& input,
    DofusUiFrameEvents& out_events) noexcept {
    if (!input.menu_open || menu_grid_gch_ == 0u || menu_card_refs_.empty() ||
        menu_slot_coords_.size() != menu_card_refs_.size()) {
        return;
    }
    void* grid = b_.gchandle_get_target(menu_grid_gch_);
    if (!grid) return;

    const UnityRect grect = ReadWorldBound(b_, grid);
    core::sessions::SessionKey drag_src{};
    core::sessions::SessionKey hover_key{};
    core::sessions::SessionKey hover_close{};
    float drag_px = 0.0f;
    float drag_py = 0.0f;
    float grab_x = 0.0f;
    float grab_y = 0.0f;
    {
        std::lock_guard<std::mutex> lock(input_mutex_);
        drag_src = dragging_card_key_;
        hover_key = hover_card_key_;
        hover_close = hover_close_key_;
        drag_px = drag_cur_px_;
        drag_py = drag_cur_py_;
        grab_x = drag_grab_off_x_;
        grab_y = drag_grab_off_y_;
    }

    void* exc = nullptr;
    if (drag_src.IsValid() && drag_src != prev_dragging_key_) {
        for (auto& ref : menu_card_refs_) {
            if (ref.key == drag_src) {
                if (void* card = b_.gchandle_get_target(ref.card_gch); card && b_.ve_bring_to_front) {
                    b_.runtime_invoke(b_.ve_bring_to_front, card, nullptr, &exc);
                }
                break;
            }
        }
    }
    prev_dragging_key_ = drag_src;

    if (drag_src.IsValid() && grect.width > 10.0f) {
        CardVisualRef* dragged_ref = nullptr;
        for (auto& ref : menu_card_refs_) {
            if (ref.key == drag_src) {
                dragged_ref = &ref;
                break;
            }
        }
        if (dragged_ref) {
            const float max_x = std::max(0.0f, grect.width - dragged_ref->width);
            const float max_y = std::max(0.0f, grect.height - dragged_ref->height);
            const float tx = std::clamp(drag_px - grab_x - grect.x, 0.0f, max_x);
            const float ty = std::clamp(drag_py - grab_y - grect.y - 6.0f, 0.0f, max_y);
            dragged_ref->cur_x = std::clamp(dragged_ref->cur_x + (tx - dragged_ref->cur_x) * 0.62f, 0.0f, max_x);
            dragged_ref->cur_y = std::clamp(dragged_ref->cur_y + (ty - dragged_ref->cur_y) * 0.62f, 0.0f, max_y);

            const float cx = dragged_ref->cur_x + dragged_ref->width * 0.5f;
            const float cy = dragged_ref->cur_y + dragged_ref->height * 0.5f;
            std::size_t best_idx = 0u;
            float best_d2 = 1e18f;
            for (std::size_t i = 0; i < menu_slot_coords_.size(); ++i) {
                const float scx = menu_slot_coords_[i].x + dragged_ref->width * 0.5f;
                const float scy = menu_slot_coords_[i].y + dragged_ref->height * 0.5f;
                const float dx = cx - scx;
                const float dy = cy - scy;
                const float d2 = dx * dx + dy * dy;
                if (d2 < best_d2) {
                    best_d2 = d2;
                    best_idx = i;
                }
            }
            for (std::size_t i = 0; i < rendered_accounts_.size(); ++i) {
                if (rendered_accounts_[i].key == drag_src && i != best_idx) {
                    out_events.has_reorder = true;
                    out_events.reorder_key = drag_src;
                    out_events.reorder_target_index = best_idx;
                    break;
                }
            }
        }
    }

    for (auto& ref : menu_card_refs_) {
        std::size_t order_idx = 0u;
        const RenderedAccount* live_acc = nullptr;
        for (std::size_t i = 0; i < rendered_accounts_.size(); ++i) {
            if (rendered_accounts_[i].key == ref.key) {
                order_idx = i;
                live_acc = &rendered_accounts_[i];
                break;
            }
        }
        if (!live_acc || order_idx >= menu_slot_coords_.size()) continue;

        const std::uint32_t new_ord = static_cast<std::uint32_t>(order_idx + 1u);
        if (ref.order_number != new_ord) {
            ref.order_number = new_ord;
            if (ref.badge_lbl_gch != 0u) {
                if (void* lbl = b_.gchandle_get_target(ref.badge_lbl_gch)) {
                    const void* set_txt = (b_.dofus_label_set_text && b_.dofus_label_cls &&
                                           b_.is_assignable(b_.dofus_label_cls, b_.object_get_class(lbl)))
                                              ? b_.dofus_label_set_text
                                              : b_.label_set_text;
                    if (set_txt) {
                        std::string ot = "#" + std::to_string(new_ord);
                        if (void* s = b_.string_new(ot.c_str())) {
                            void* p[1] = {s};
                            b_.runtime_invoke(set_txt, lbl, p, &exc);
                        }
                    }
                }
            }
        }

        const bool is_dragged = drag_src.IsValid() && ref.key == drag_src;
        const bool is_hovered = !drag_src.IsValid() && hover_key.IsValid() && ref.key == hover_key;

        if (!is_dragged) {
            const float target_x = menu_slot_coords_[order_idx].x;
            const float target_y = menu_slot_coords_[order_idx].y - (is_hovered ? 5.0f : 0.0f);
            ref.cur_x += (target_x - ref.cur_x) * 0.28f;
            ref.cur_y += (target_y - ref.cur_y) * 0.28f;
            if (std::fabs(target_x - ref.cur_x) < 0.35f) ref.cur_x = target_x;
            if (std::fabs(target_y - ref.cur_y) < 0.35f) ref.cur_y = target_y;
        }

        if (void* card = b_.gchandle_get_target(ref.card_gch)) {
            if (void* cst = GetStyle(b_, card)) {
                SetSt(b_, cst, b_.st_left, Px(ref.cur_x));
                SetSt(b_, cst, b_.st_top, Px(ref.cur_y));
                const StyleColor bg = is_dragged ? Rgba(48, 36, 30, 0.99f)
                                    : is_hovered ? (ref.active ? Rgba(44, 34, 28, 0.98f) : Rgba(38, 39, 46, 0.96f))
                                    : ref.active ? Rgba(36, 28, 24, 0.98f)
                                                 : Rgba(30, 31, 36, 0.95f);
                const StyleColor bd = is_dragged ? Rgba(250, 210, 108, 1.0f)
                                    : is_hovered ? (ref.active ? Rgba(246, 204, 104, 1.0f) : Rgba(134, 140, 156, 0.95f))
                                    : ref.active ? Rgba(224, 177, 82, 0.95f)
                                                 : Rgba(62, 65, 74, 0.82f);
                SetSt(b_, cst, b_.st_bg_color, bg);
                SetBorder(b_, cst, (is_dragged || ref.active || is_hovered) ? 2.0f : 1.0f, bd);
                SetSt(b_, cst, b_.st_opacity, Flt(is_dragged ? 0.97f : 1.0f));
            }
        }

        const bool is_cap = input.capturing_shortcut_key.IsValid() &&
                            input.capturing_shortcut_key == ref.key;
        const bool is_set = live_acc->shortcut.IsSet();
        if (ref.sc_rendered_cap != is_cap || ref.sc_rendered_set != is_set ||
            (is_set && ref.sc_rendered_text != FormatShortcutText(live_acc->shortcut))) {
            const std::string want_txt = is_cap
                ? "Touche..."
                : (is_set ? FormatShortcutText(live_acc->shortcut)
                          : (ref.compact_grid ? "+ Touche" : "+ Raccourci"));
            ref.sc_rendered_cap = is_cap;
            ref.sc_rendered_set = is_set;
            ref.sc_rendered_text = want_txt;
            if (ref.sc_pill_gch != 0u) {
                if (void* pill = b_.gchandle_get_target(ref.sc_pill_gch)) {
                    if (void* sps = GetStyle(b_, pill)) {
                        SetSt(b_, sps, b_.st_bg_color, is_cap ? Rgba(224, 177, 82, 0.28f) : Rgba(22, 24, 29, 0.92f));
                        SetBorder(b_, sps, 1.0f, is_cap ? Rgba(242, 200, 108, 1.0f) :
                                  (is_set ? Rgba(110, 114, 128, 0.90f) : Rgba(64, 68, 78, 0.80f)));
                    }
                }
            }
            if (ref.sc_lbl_gch != 0u) {
                if (void* lbl = b_.gchandle_get_target(ref.sc_lbl_gch)) {
                    const void* set_txt = (b_.dofus_label_set_text && b_.dofus_label_cls &&
                                           b_.is_assignable(b_.dofus_label_cls, b_.object_get_class(lbl)))
                                              ? b_.dofus_label_set_text
                                              : b_.label_set_text;
                    if (set_txt) {
                        if (void* s = b_.string_new(want_txt.c_str())) {
                            void* p[1] = {s};
                            b_.runtime_invoke(set_txt, lbl, p, &exc);
                        }
                    }
                    if (void* sls = GetStyle(b_, lbl)) {
                        const StyleColor c = is_cap ? Rgba(246, 208, 118, 1.0f)
                                           : is_set ? Rgba(236, 238, 244, 1.0f)
                                                    : Rgba(150, 156, 168, 0.92f);
                        SetSt(b_, sls, b_.st_color, c);
                    }
                }
            }
        }

        const bool want_close_red = !drag_src.IsValid() && hover_close.IsValid() && hover_close == ref.key;
        if (ref.close_btn_gch != 0u && ref.close_hovered != want_close_red) {
            ref.close_hovered = want_close_red;
            if (void* cbtn = b_.gchandle_get_target(ref.close_btn_gch)) {
                if (b_.btn_set_status) {
                    std::int32_t stv = want_close_red ? b_.btn_status_negative : b_.btn_status_normal;
                    void* p[1] = {&stv};
                    b_.runtime_invoke(b_.btn_set_status, cbtn, p, &exc);
                }
                if (void* bst = GetStyle(b_, cbtn)) {
                    if (want_close_red) {
                        SetSt(b_, bst, b_.st_bg_color, Rgba(180, 52, 58, 0.24f));
                        SetBorder(b_, bst, 1.0f, Rgba(214, 78, 84, 0.65f));
                        SetRadius(b_, bst, 6.0f);
                    } else {
                        StyleColor null_col{{0, 0, 0, 0}, 1};
                        StyleFloat null_bw{0.0f, 1};
                        SetSt(b_, bst, b_.st_bg_color, null_col);
                        SetSt(b_, bst, b_.st_bc_l, null_col);
                        SetSt(b_, bst, b_.st_bc_r, null_col);
                        SetSt(b_, bst, b_.st_bc_t, null_col);
                        SetSt(b_, bst, b_.st_bc_b, null_col);
                        SetSt(b_, bst, b_.st_bw_l, null_bw);
                        SetSt(b_, bst, b_.st_bw_r, null_bw);
                        SetSt(b_, bst, b_.st_bw_t, null_bw);
                        SetSt(b_, bst, b_.st_bw_b, null_bw);
                    }
                }
            }
        }
    }

    if (menu_widget_sw_gch_ != 0u && menu_widget_sw_rendered_ != input.widget_visible) {
        menu_widget_sw_rendered_ = input.widget_visible;
        if (void* sw = b_.gchandle_get_target(menu_widget_sw_gch_); sw && b_.sw_set_value_no_notify) {
            std::uint8_t on = input.widget_visible ? 1u : 0u;
            void* p[1] = {&on};
            b_.runtime_invoke(b_.sw_set_value_no_notify, sw, p, &exc);
        }
    }

    auto sync_nav_pill = [&](std::uintptr_t pill_gch,
                             std::uintptr_t lbl_gch,
                             bool is_cap,
                             const UiShortcutBindingView& sc,
                             bool& cur_cap,
                             bool& cur_set,
                             std::string& cur_txt) {
        const bool is_set = sc.IsSet();
        if (cur_cap == is_cap && cur_set == is_set &&
            (!is_set || cur_txt == FormatShortcutText(sc))) {
            return;
        }
        const std::string want_txt = is_cap
            ? "Touche..."
            : (is_set ? FormatShortcutText(sc) : "+ Touche");
        cur_cap = is_cap;
        cur_set = is_set;
        cur_txt = want_txt;
        if (pill_gch != 0u) {
            if (void* pill = b_.gchandle_get_target(pill_gch)) {
                if (void* sps = GetStyle(b_, pill)) {
                    SetSt(b_, sps, b_.st_bg_color, is_cap ? Rgba(224, 177, 82, 0.28f) : Rgba(22, 24, 29, 0.92f));
                    SetBorder(b_, sps, 1.0f, is_cap ? Rgba(242, 200, 108, 1.0f) :
                              (is_set ? Rgba(110, 114, 128, 0.90f) : Rgba(64, 68, 78, 0.80f)));
                }
            }
        }
        if (lbl_gch != 0u) {
            if (void* lbl = b_.gchandle_get_target(lbl_gch)) {
                const void* set_txt = (b_.dofus_label_set_text && b_.dofus_label_cls &&
                                       b_.is_assignable(b_.dofus_label_cls, b_.object_get_class(lbl)))
                                          ? b_.dofus_label_set_text
                                          : b_.label_set_text;
                if (set_txt) {
                    if (void* s = b_.string_new(want_txt.c_str())) {
                        void* p[1] = {s};
                        b_.runtime_invoke(set_txt, lbl, p, &exc);
                    }
                }
                if (void* sls = GetStyle(b_, lbl)) {
                    const StyleColor c = is_cap ? Rgba(246, 208, 118, 1.0f)
                                       : is_set ? Rgba(236, 238, 244, 1.0f)
                                                : Rgba(150, 156, 168, 0.92f);
                    SetSt(b_, sls, b_.st_color, c);
                }
            }
        }
    };
    sync_nav_pill(menu_prev_sc_pill_gch_, menu_prev_sc_lbl_gch_,
                  input.capturing_prev_shortcut, input.prev_shortcut,
                  menu_prev_sc_cap_, menu_prev_sc_set_, menu_prev_sc_text_);
    sync_nav_pill(menu_next_sc_pill_gch_, menu_next_sc_lbl_gch_,
                  input.capturing_next_shortcut, input.next_shortcut,
                  menu_next_sc_cap_, menu_next_sc_set_, menu_next_sc_text_);
}

}  // namespace single_window::adapters::presentation::dofus
