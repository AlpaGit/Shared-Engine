#include "Runtime/Adapters/Presentation/Dofus/DofusAccountsUiAdapter.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

namespace single_window::adapters::presentation::dofus {

namespace {

void PlaceBehindSibling(const DofusUiBindings& b, void* ve, void* sibling) noexcept {
    if (!ve || !sibling || ve == sibling || !b.ve_place_behind) return;
    void* p[1] = {sibling};
    void* exc = nullptr;
    b.runtime_invoke(b.ve_place_behind, ve, p, &exc);
}

void* FindDirectChildContaining(const DofusUiBindings& b, void* parent, void* descendant) noexcept {
    if (!parent || !descendant) return nullptr;
    void* cur = descendant;
    for (int i = 0; i < 24 && cur != nullptr; ++i) {
        void* exc = nullptr;
        void* p = b.runtime_invoke(b.ve_get_parent, cur, nullptr, &exc);
        if (!p || exc != nullptr) return nullptr;
        if (p == parent) return cur;
        cur = p;
    }
    return nullptr;
}

bool ContainsAsciiIgnoreCase(const std::string& haystack, const char* needle) noexcept {
    if (!needle || needle[0] == '\0') return false;
    const std::size_t nlen = std::strlen(needle);
    if (haystack.size() < nlen) return false;
    for (std::size_t i = 0; i + nlen <= haystack.size(); ++i) {
        bool match = true;
        for (std::size_t j = 0; j < nlen; ++j) {
            const char a = static_cast<char>(std::tolower(static_cast<unsigned char>(haystack[i + j])));
            const char c = static_cast<char>(std::tolower(static_cast<unsigned char>(needle[j])));
            if (a != c) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

}  // namespace

void DofusAccountsUiAdapter::ReleasePortraits() noexcept {
    for (auto h : menu_portraits_gchs_) {
        if (h != 0u) {
            if (void* ep = b_.gchandle_get_target(h); ep && b_.ep_release) {
                void* exc = nullptr;
                b_.runtime_invoke(b_.ep_release, ep, nullptr, &exc);
            }
            b_.gchandle_free(h);
        }
    }
    menu_portraits_gchs_.clear();
    for (auto h : menu_displayers_gchs_) {
        if (h != 0u) {
            if (void* adc = b_.gchandle_get_target(h); adc && b_.adc_release) {
                void* exc = nullptr;
                b_.runtime_invoke(b_.adc_release, adc, nullptr, &exc);
            }
            b_.gchandle_free(h);
        }
    }
    menu_displayers_gchs_.clear();
}

void DofusAccountsUiAdapter::ReleaseMenuTextureLeases(std::uint64_t now_ns) noexcept {
    if (shared_assets_ != nullptr) {
        for (const auto id : menu_texture_leases_) {
            // The session registry can retire one consumer before the shared menu closes.
            if (shared_assets_->InspectLease(id)) {
                (void)shared_assets_->ReleaseLease(id, now_ns);
            }
        }
    }
    menu_texture_leases_.clear();
}

void* DofusAccountsUiAdapter::ResolveSharedTexture(
    std::uint64_t content_id,
    core::sessions::SessionKey consumer,
    std::uint64_t now_ns) noexcept {
    if (content_id == 0u || !consumer.IsValid()) return nullptr;
    if (shared_assets_ != nullptr && portrait_provider_ != nullptr) {
        shared_assets::loading::AssetRequest req{};
        req.consumer = consumer;
        req.key.content_id = content_id;
        req.key.variant_id = 0u;
        req.key.ownership_kind = shared_assets::loading::AssetOwnershipKind::HostManagedShared;
        const auto res = shared_assets_->RequestAsset(req, now_ns);
        if (res.status != shared_assets::loading::AssetRequestStatus::DeliveredImmediately) return nullptr;
        if (void* texture = portrait_provider_->ResolveTextureObject(res.handle)) {
            menu_texture_leases_.push_back(res.lease_id);
            return texture;
        }
        (void)shared_assets_->ReleaseLease(res.lease_id, now_ns);
        return nullptr;
    }
    return FindShowcaseTexture(content_id);
}

void* DofusAccountsUiAdapter::FindShowcaseTexture(std::uint64_t content_id) const noexcept {
    switch (content_id) {
        case kShowcaseAssetPedestal:
            return FindLoadedTexture2DByName(b_, "plateformCharacter", "Assets/UI/Themes/Figma/plateformCharacter.png");
        case kShowcaseAssetPedestalFallback:
            return FindLoadedTexture2DByName(b_, "CharacterCreationPlateform");
        case kShowcaseAssetGlow:
            return FindLoadedTexture2DByName(b_, "bgGlowCharacter");
        case kShowcaseAssetRadial:
            return FindLoadedTexture2DByName(b_, "radialGradientCharact_white");
        case kShowcaseAssetLight: {
            void* tex = FindLoadedTexture2DByName(b_, "lightCharacter", "Assets/UI/Themes/Figma/lightCharacter.png");
            return tex ? tex : FindLoadedTexture2DByName(b_, "light_bg_inventory");
        }
        default:
            return nullptr;
    }
}

void DofusAccountsUiAdapter::CloseMenuWindow(std::uint64_t now_ns) noexcept {
    ReleasePortraits();
    ReleaseMenuTextureLeases(now_ns);
    if (menu_win_gch_ != 0u) {
        if (void* w = b_.gchandle_get_target(menu_win_gch_)) RemoveFromParent(b_, w);
        FreeGcHandle(b_, menu_win_gch_);
    }
    FreeGcHandle(b_, menu_grid_gch_);
    FreeGcHandle(b_, menu_close_gch_);
    menu_widget_sw_gch_ = 0u;
    menu_prev_sc_pill_gch_ = 0u;
    menu_prev_sc_lbl_gch_ = 0u;
    menu_prev_sc_cap_ = false;
    menu_prev_sc_set_ = false;
    menu_prev_sc_text_.clear();
    menu_next_sc_pill_gch_ = 0u;
    menu_next_sc_lbl_gch_ = 0u;
    menu_next_sc_cap_ = false;
    menu_next_sc_set_ = false;
    menu_next_sc_text_.clear();
    FreeGcHandleVec(b_, menu_extra_gchs_);
    menu_card_refs_.clear();
    menu_slot_coords_.clear();
    menu_hits_.clear();
    prev_dragging_key_ = {};
    has_menu_fp_ = false;
}

bool DofusAccountsUiAdapter::SyncMenuZOrderBehindModals(void* root, void* win) noexcept {
    if (!root || !win) return false;

    void* exc = nullptr;
    void* win_parent = b_.runtime_invoke(b_.ve_get_parent, win, nullptr, &exc);
    if (!win_parent || exc != nullptr) return false;

    const std::int32_t cnt = GetChildCount(b_, win_parent);
    for (std::int32_t i = 0; i < cnt; ++i) {
        void* ch = GetChildAt(b_, win_parent, i);
        if (!ch || ch == win) continue;
        void* nm_obj = b_.ve_get_name ? b_.runtime_invoke(b_.ve_get_name, ch, nullptr, &exc) : nullptr;
        const std::string nm = (nm_obj && exc == nullptr) ? ReadIl2CppStringAscii(b_, nm_obj) : "";
        if (ContainsAsciiIgnoreCase(nm, "tooltip") ||
            ContainsAsciiIgnoreCase(nm, "popup") ||
            ContainsAsciiIgnoreCase(nm, "modal") ||
            ContainsAsciiIgnoreCase(nm, "context") ||
            ContainsAsciiIgnoreCase(nm, "mainmenu") ||
            ContainsAsciiIgnoreCase(nm, "pausemenu") ||
            ContainsAsciiIgnoreCase(nm, "notification") ||
            ContainsAsciiIgnoreCase(nm, "top")) {
            std::int32_t win_idx = -1;
            if (b_.ve_index_of) {
                void* wp[1] = {win};
                void* boxed = b_.runtime_invoke(b_.ve_index_of, win_parent, wp, &exc);
                if (boxed && exc == nullptr) {
                    if (void* raw = b_.object_unbox(boxed)) std::memcpy(&win_idx, raw, sizeof(win_idx));
                }
            }
            if (win_idx > i) PlaceBehindSibling(b_, win, ch);
            break;
        }
    }

    for (const char* mname : {elements_.pause_menu.c_str(), elements_.pre_game_menu.c_str(),
                              elements_.main_menu.c_str(), elements_.modal_cover.c_str()}) {
        void* modal = FindElementByName(b_, root, mname, 14);
        if (!modal || modal == win) continue;
        const UnityRect mr = ReadWorldBound(b_, modal);
        if (mr.width < 40.0f || mr.height < 40.0f) continue;

        if (void* modal_sib = FindDirectChildContaining(b_, win_parent, modal);
            modal_sib && modal_sib != win) {
            std::int32_t win_idx = -1;
            std::int32_t mod_idx = -1;
            if (b_.ve_index_of) {
                void* wp[1] = {win};
                if (void* bx = b_.runtime_invoke(b_.ve_index_of, win_parent, wp, &exc); bx && exc == nullptr) {
                    if (void* raw = b_.object_unbox(bx)) std::memcpy(&win_idx, raw, sizeof(win_idx));
                }
                void* mp[1] = {modal_sib};
                if (void* bx = b_.runtime_invoke(b_.ve_index_of, win_parent, mp, &exc); bx && exc == nullptr) {
                    if (void* raw = b_.object_unbox(bx)) std::memcpy(&mod_idx, raw, sizeof(mod_idx));
                }
            }
            if (win_idx < 0 || mod_idx < 0 || win_idx > mod_idx) {
                PlaceBehindSibling(b_, win, modal_sib);
            }
        }
        return true;
    }
    return false;
}

bool DofusAccountsUiAdapter::AttachInventoryShowcaseToCard(
    void* card, const RenderedAccount& acc,
    bool compact_grid, float card_w, float card_h, std::uint64_t now_ns) noexcept {
    void* look = (acc.in_game && acc.look_gchandle != 0u) ? b_.gchandle_get_target(acc.look_gchandle) : nullptr;
    if (!look || !b_.anim_displayer_cls || !b_.adc_ctor || !b_.adc_setup ||
        !b_.entity_look_cls || !b_.is_assignable(b_.entity_look_cls, b_.object_get_class(look))) {
        return false;
    }

    void* adc = b_.object_new(b_.anim_displayer_cls);
    void* exc = nullptr;
    if (!adc) return false;
    b_.runtime_invoke(b_.adc_ctor, adc, nullptr, &exc);
    if (exc != nullptr) return false;

    const float footer_reserve = compact_grid ? 44.0f : 96.0f;
    const float stage_h = std::max(140.0f, card_h - footer_reserve);
    const float k = std::min(card_w / 420.0f, stage_h / 620.0f);

    const float adc_sz = 650.0f * k;
    const float adc_left = (card_w - adc_sz) * 0.5f;
    const float adc_top = compact_grid ? (-14.0f * k) : (-22.0f * k);
    const float y_feet = adc_top + 0.855f * adc_sz;

    if (void* ast = GetStyle(b_, adc)) {
        SetSt(b_, ast, b_.st_position, Enm(kPosAbsolute));
        SetSt(b_, ast, b_.st_left, Px(adc_left));
        SetSt(b_, ast, b_.st_top, Px(adc_top));
        SetSt(b_, ast, b_.st_width, Px(adc_sz));
        SetSt(b_, ast, b_.st_height, Px(adc_sz));
    }
    SetPickingMode(b_, adc, 1);

    void* right_opts = CreateRightFacingIdleOpts(b_, look);
    std::uint8_t locked_first_frame = 0u;
    std::uint8_t auto_updates = 1u;
    std::uint8_t bfalse = 0u;
    void* setup_args[8] = {look, right_opts, &locked_first_frame, &auto_updates,
                           &bfalse, &bfalse, &bfalse, &bfalse};
    exc = nullptr;
    b_.runtime_invoke(b_.adc_setup, adc, setup_args, &exc);
    if (exc != nullptr) return false;

    if (b_.adc_set_forced_rules) {
        float forced_ratio = 0.7f;
        float forced_scale = 0.8f;
        void* fr_args[2] = {&forced_ratio, &forced_scale};
        b_.runtime_invoke(b_.adc_set_forced_rules, adc, fr_args, &exc);
    } else if (b_.adc_set_auto) {
        float scale = 0.80f;
        void* sp[1] = {&scale};
        b_.runtime_invoke(b_.adc_set_auto, adc, sp, &exc);
    }
    if (b_.adc_set_pause) {
        std::uint8_t no = 0u;
        void* pp[1] = {&no};
        b_.runtime_invoke(b_.adc_set_pause, adc, pp, &exc);
    }

    if (void* bg_clip = MakeVe(b_)) {
        SetPickingMode(b_, bg_clip, 1);
        if (void* bst = GetStyle(b_, bg_clip)) {
            SetSt(b_, bst, b_.st_position, Enm(kPosAbsolute));
            SetSt(b_, bst, b_.st_left, Px(0.0f));
            SetSt(b_, bst, b_.st_top, Px(0.0f));
            SetSt(b_, bst, b_.st_width, Px(card_w));
            SetSt(b_, bst, b_.st_height, Px(card_h));
            SetSt(b_, bst, b_.st_overflow, Enm(kOverflowHidden));
            SetRadius(b_, bst, 11.0f);
        }

        void* rad_tex = ResolveSharedTexture(kShowcaseAssetRadial, acc.key, now_ns);
        void* glow_tex = ResolveSharedTexture(kShowcaseAssetGlow, acc.key, now_ns);
        if (rad_tex || glow_tex) {
            if (void* rad = MakeVe(b_)) {
                SetPickingMode(b_, rad, 1);
                if (void* rst = GetStyle(b_, rad)) {
                    const float rw = card_w * 1.48f;
                    const float rh = card_h * 1.18f;
                    SetSt(b_, rst, b_.st_position, Enm(kPosAbsolute));
                    SetSt(b_, rst, b_.st_left, Px((card_w - rw) * 0.5f));
                    SetSt(b_, rst, b_.st_top, Px(-card_h * 0.06f));
                    SetSt(b_, rst, b_.st_width, Px(rw));
                    SetSt(b_, rst, b_.st_height, Px(rh));
                    SetElementBackgroundTexture(b_, rad, rad_tex ? rad_tex : glow_tex, 0);
                    if (b_.st_bg_tint) {
                        SetSt(b_, rst, b_.st_bg_tint,
                              acc.active ? Rgba(184, 88, 56, 0.82f) : Rgba(146, 78, 54, 0.50f));
                    }
                }
                AddChild(b_, bg_clip, rad);
            }
        }

        if (acc.breed_id > 0) {
            if (void* emb = MakeVe(b_)) {
                SetPickingMode(b_, emb, 1);
                const float ew = 428.0f * k;
                const float eh = 346.0f * k;
                if (void* est = GetStyle(b_, emb)) {
                    SetSt(b_, est, b_.st_position, Enm(kPosAbsolute));
                    SetSt(b_, est, b_.st_left, Px((card_w - ew) * 0.5f));
                    SetSt(b_, est, b_.st_top, Px(y_feet - eh * 1.18f));
                    SetSt(b_, est, b_.st_width, Px(ew));
                    SetSt(b_, est, b_.st_height, Px(eh));
                    if (b_.st_bg_scale_mode) SetSt(b_, est, b_.st_bg_scale_mode, Enm(2));
                    if (b_.st_bg_tint) {
                        SetSt(b_, est, b_.st_bg_tint,
                              acc.active ? Rgba(255, 240, 228, 0.96f) : Rgba(235, 224, 216, 0.72f));
                    }
                }
                if (LoadBreedSymbolOnElement(b_, emb, acc.breed_id)) {
                    AddChild(b_, bg_clip, emb);
                }
            }
        }

        void* ped_tex = ResolveSharedTexture(kShowcaseAssetPedestal, acc.key, now_ns);
        bool real_plateform = (ped_tex != nullptr);
        if (!ped_tex) {
            ped_tex = ResolveSharedTexture(kShowcaseAssetPedestalFallback, acc.key, now_ns);
        }
        ped_is_real_plateform_ = real_plateform;
        if (ped_tex) {
            if (void* ped = MakeVe(b_)) {
                SetPickingMode(b_, ped, 1);
                if (void* pst = GetStyle(b_, ped)) {
                    const float pw = std::min(card_w * 0.80f, 390.0f * k);
                    const float ph = real_plateform
                        ? (pw * (292.0f / 376.0f))
                        : (pw * (848.0f / 812.0f));
                    const float top_diamond_frac = real_plateform ? 0.35f : 0.21f;
                    const float ped_top = y_feet - ph * top_diamond_frac;
                    SetSt(b_, pst, b_.st_position, Enm(kPosAbsolute));
                    SetSt(b_, pst, b_.st_left, Px((card_w - pw) * 0.5f));
                    SetSt(b_, pst, b_.st_top, Px(ped_top));
                    SetSt(b_, pst, b_.st_width, Px(pw));
                    SetSt(b_, pst, b_.st_height, Px(ph));
                    SetElementBackgroundTexture(b_, ped, ped_tex, 2);
                    if (b_.st_bg_tint) {
                        SetSt(b_, pst, b_.st_bg_tint,
                              acc.active ? Rgba(210, 146, 120, 1.0f) : Rgba(184, 142, 126, 0.94f));
                    }
                }
                AddChild(b_, bg_clip, ped);
            }
        }

        if (glow_tex) {
            if (void* gl = MakeVe(b_)) {
                SetPickingMode(b_, gl, 1);
                if (void* gst = GetStyle(b_, gl)) {
                    const float gsz = 512.0f * k;
                    SetSt(b_, gst, b_.st_position, Enm(kPosAbsolute));
                    SetSt(b_, gst, b_.st_left, Px((card_w - gsz) * 0.5f));
                    SetSt(b_, gst, b_.st_top, Px(y_feet - gsz * 0.62f));
                    SetSt(b_, gst, b_.st_width, Px(gsz));
                    SetSt(b_, gst, b_.st_height, Px(gsz));
                    SetElementBackgroundTexture(b_, gl, glow_tex, 0);
                    if (b_.st_bg_tint) {
                        SetSt(b_, gst, b_.st_bg_tint,
                              acc.active ? Rgba(248, 152, 96, 0.54f) : Rgba(210, 134, 88, 0.32f));
                    }
                }
                AddChild(b_, bg_clip, gl);
            }
        }

        if (void* lgt_tex = ResolveSharedTexture(kShowcaseAssetLight, acc.key, now_ns)) {
            if (void* lgt = MakeVe(b_)) {
                SetPickingMode(b_, lgt, 1);
                if (void* lst = GetStyle(b_, lgt)) {
                    const float lw = 420.0f * k;
                    const float lh = 480.0f * k;
                    SetSt(b_, lst, b_.st_position, Enm(kPosAbsolute));
                    SetSt(b_, lst, b_.st_left, Px((card_w - lw) * 0.5f));
                    SetSt(b_, lst, b_.st_top, Px(-8.0f * k));
                    SetSt(b_, lst, b_.st_width, Px(lw));
                    SetSt(b_, lst, b_.st_height, Px(lh));
                    SetElementBackgroundTexture(b_, lgt, lgt_tex, 2);
                    if (b_.st_bg_tint) {
                        SetSt(b_, lst, b_.st_bg_tint,
                              acc.active ? Rgba(255, 212, 172, 0.34f) : Rgba(230, 194, 162, 0.20f));
                    }
                }
                AddChild(b_, bg_clip, lgt);
            }
        }

        AddChild(b_, card, bg_clip);
    }

    AddChild(b_, card, adc);
    menu_displayers_gchs_.push_back(b_.gchandle_new(adc, false));
    return true;
}

}  // namespace single_window::adapters::presentation::dofus
