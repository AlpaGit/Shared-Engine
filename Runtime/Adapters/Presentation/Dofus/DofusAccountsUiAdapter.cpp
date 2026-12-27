#include "Runtime/Adapters/Presentation/Dofus/DofusAccountsUiAdapter.h"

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
#include <cmath>
#include <cstring>
#include <utility>

namespace single_window::adapters::presentation::dofus {

std::atomic<DofusAccountsUiAdapter*> DofusAccountsUiAdapter::active_wndproc_owner_{nullptr};

namespace {

constexpr std::uint64_t kFnvOffset = 14695981039346656037ull;
constexpr std::uint64_t kFnvPrime = 1099511628211ull;

inline void HashU64(std::uint64_t& h, std::uint64_t v) noexcept {
    for (int i = 0; i < 8; ++i) {
        h ^= (v & 0xFFu);
        h *= kFnvPrime;
        v >>= 8u;
    }
}

inline void HashStr(std::uint64_t& h, std::string_view s) noexcept {
    HashU64(h, s.size());
    for (unsigned char c : s) {
        h ^= c;
        h *= kFnvPrime;
    }
}

#ifdef _WIN32
std::string ReadWindowCharacterName(HWND hwnd) {
    if (!hwnd) return {};
    wchar_t wbuf[256]{};
    const int len = GetWindowTextW(hwnd, wbuf, 255);
    if (len <= 0) return {};
    std::wstring ws(wbuf, static_cast<std::size_t>(len));
    if (ws.rfind(L"Dofus", 0) == 0) return {};
    const auto sep = ws.find(L" - ");
    if (sep != std::wstring::npos && sep > 0) ws = ws.substr(0, sep);
    if (ws.empty()) return {};
    const int utf8_len = WideCharToMultiByte(
        CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), nullptr, 0, nullptr, nullptr);
    if (utf8_len <= 0) return {};
    std::string out(static_cast<std::size_t>(utf8_len), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, ws.c_str(), static_cast<int>(ws.size()), out.data(), utf8_len, nullptr, nullptr);
    return out;
}

std::string FormatVkName(std::uint32_t vk) {
    if (vk == 0u) return "Aucun";
    if (vk >= VK_F1 && vk <= VK_F12) return "F" + std::to_string(vk - VK_F1 + 1u);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return "Num" + std::to_string(vk - VK_NUMPAD0);
    if (vk >= '0' && vk <= '9') return std::string(1, static_cast<char>(vk));
    if (vk >= 'A' && vk <= 'Z') return std::string(1, static_cast<char>(vk));
    if (vk == VK_TAB) return "Tab";
    if (vk == VK_SPACE) return "Espace";
    const UINT sc = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    wchar_t wname[32]{};
    if (sc != 0 && GetKeyNameTextW(static_cast<LONG>(sc << 16), wname, 31) > 0) {
        char buf[64]{};
        if (WideCharToMultiByte(CP_UTF8, 0, wname, -1, buf, sizeof(buf), nullptr, nullptr) > 0) {
            return std::string(buf);
        }
    }
    return "Key#" + std::to_string(vk);
}
#else
std::string FormatVkName(std::uint32_t vk) {
    return vk == 0u ? "Aucun" : ("Key#" + std::to_string(vk));
}
#endif

}  // namespace

std::string DofusAccountsUiAdapter::FormatShortcutText(const UiShortcutBindingView& sc) {
    if (!sc.IsSet()) return "D\xC3\xA9" "finir...";
    std::string out;
    if (sc.ctrl) out += "Ctrl+";
    if (sc.alt) out += "Alt+";
    if (sc.shift) out += "Shift+";
    out += FormatVkName(sc.key_code);
    return out;
}

DofusAccountsUiAdapter::~DofusAccountsUiAdapter() {
    Shutdown(0u);
}

bool DofusAccountsUiAdapter::Initialize(
    void* game_assembly_module,
    const DofusAccountsUiTargets& targets,
    shared_assets::loading::SharedAssetHost* shared_assets,
    PortraitAssetProvider* portrait_asset_provider) {
    if (initialized_) return true;
    if (!game_assembly_module || !ResolveDofusUiBindings(game_assembly_module, targets, b_)) {
        return false;
    }
    elements_ = targets.elements;
    shared_assets_ = shared_assets;
    portrait_provider_ = portrait_asset_provider;
    if (portrait_provider_ != nullptr) {
        portrait_provider_->BindRuntime(
            [this](std::uint64_t content_id) { return FindShowcaseTexture(content_id); },
            b_.gchandle_new,
            b_.gchandle_get_target,
            b_.gchandle_free);
    }
    rendered_accounts_.reserve(8u);
    widget_tabs_.reserve(8u);
    scratch_hits_.reserve(48u);
    hits_.reserve(48u);
    mounted_layout_.hits.reserve(48u);
    initialized_ = true;
    return true;
}

void DofusAccountsUiAdapter::OnSessionClosed(
    core::sessions::SessionKey key,
    std::uint64_t now_ns) noexcept {
    if (!key.IsValid()) return;
    if (auto it = session_caches_.find(key); it != session_caches_.end()) {
        FreeGcHandle(b_, it->second.look_gch);
        FreeGcHandle(b_, it->second.char_select_look_gch);
        session_caches_.erase(it);
    }
    bool release_drag = false;
    {
        std::lock_guard<std::mutex> lock(input_mutex_);
        hits_.erase(std::remove_if(hits_.begin(), hits_.end(),
            [&](const HitTarget& hit) { return hit.key == key; }), hits_.end());
        mounted_layout_.hits.erase(std::remove_if(mounted_layout_.hits.begin(), mounted_layout_.hits.end(),
            [&](const HitTarget& hit) { return hit.key == key; }), mounted_layout_.hits.end());
        if (down_key_ == key || dragging_card_key_ == key) release_drag = CancelPressLocked();
        if (middle_down_key_ == key) middle_down_key_ = {};
        if (hover_card_key_ == key) hover_card_key_ = {};
        if (hover_close_key_ == key) hover_close_key_ = {};
        if (queued_events_.select_key == key) queued_events_.select_key = {};
        if (queued_events_.close_key == key) queued_events_.close_key = {};
        if (queued_events_.shortcut_pill_click_key == key) {
            queued_events_.shortcut_pill_click_key = {};
            queued_events_.shortcut_pill_double_click = false;
        }
        if (queued_events_.reorder_key == key) {
            queued_events_.has_reorder = false;
            queued_events_.reorder_key = {};
        }
    }
    if (release_drag) ReleaseDragCapture();
    has_widget_fp_ = false;
    has_menu_fp_ = false;
    (void)now_ns;
}

void DofusAccountsUiAdapter::DetachFromActiveDocument() noexcept {
    InvalidateMountedLayout();
    RevokeTransientInput();
    DetachWidget();
    CloseMenuWindow(0u);
    if (gamemenu_btn_gch_ != 0u) {
        if (void* btn = b_.gchandle_get_target(gamemenu_btn_gch_)) RemoveFromParent(b_, btn);
        FreeGcHandle(b_, gamemenu_btn_gch_);
    }
    FreeGcHandle(b_, gamemenu_badge_lbl_gch_);
    FreeGcHandle(b_, gamemenu_anchor_gch_);
    last_badge_count_ = -1;
    if (widgetmgr_tog_gch_ != 0u) {
        if (void* tog = b_.gchandle_get_target(widgetmgr_tog_gch_)) RemoveFromParent(b_, tog);
        FreeGcHandle(b_, widgetmgr_tog_gch_);
    }
    shifted_widget_menu_raw_ = nullptr;
    widget_menu_mr_ = -1.0f;
    widget_menu_settle_ticks_ = 0;
    active_doc_raw_ = nullptr;
    mounted_owner_ = {};
    in_game_ = false;
}

void DofusAccountsUiAdapter::Shutdown(std::uint64_t now_ns) noexcept {
    RevokeTransientInput();
    UnsubclassWindow();
    if (initialized_) {
        DetachFromActiveDocument();
        ReleaseMenuTextureLeases(now_ns);
        for (auto& [k, cache] : session_caches_) {
            FreeGcHandle(b_, cache.look_gch);
            FreeGcHandle(b_, cache.char_select_look_gch);
        }
        session_caches_.clear();
        if (portrait_provider_ != nullptr) {
            portrait_provider_->ClearRuntime();
        }
    }
    initialized_ = false;
    shared_assets_ = nullptr;
    portrait_provider_ = nullptr;
}

void* DofusAccountsUiAdapter::FindHudAnchor(void* root) const noexcept {
    if (auto* party = FindElementByName(b_, root, elements_.party_toggle.c_str(), 10)) return party;
    return FindElementByName(b_, root, elements_.chat_toggle.c_str(), 10);
}

void DofusAccountsUiAdapter::RefreshCharacterCaches(
    const DofusUiFrameInput& input, void* active_root) noexcept {
    void* look_cls = b_.entity_look_cls ? b_.entity_look_cls : b_.ep_look_cls;
    if (!look_cls) return;
    void* menu_win = menu_win_gch_ ? b_.gchandle_get_target(menu_win_gch_) : nullptr;

    for (std::size_t i = 0; i < input.slot_count && i < input.slots.size(); ++i) {
        const auto& sl = input.slots[i];
        if (!sl.key.IsValid()) continue;
        auto& cache = session_caches_[sl.key];

        bool is_in_game = false;
        bool is_char_select = false;
        void* root = nullptr;

        if (sl.active) {
            root = active_root;
            is_in_game = in_game_;
        } else if (sl.ui_doc_gchandle != 0u) {
            void* doc = b_.gchandle_get_target(sl.ui_doc_gchandle);
            if (IsUnityObjectAlive(b_, doc)) {
                void* exc = nullptr;
                root = b_.runtime_invoke(b_.doc_get_root, doc, nullptr, &exc);
                if (exc != nullptr) root = nullptr;
                if (root) {
                    void* cur_widget = widget_win_gch_ ? b_.gchandle_get_target(widget_win_gch_) : nullptr;
                    is_in_game = (FindHudAnchor(root) != nullptr ||
                                  FindExistingMagneticSibling(b_, root, cur_widget).sibling_window != nullptr);
                }
            }
        }
        void* preview = nullptr;
        if (root && !is_in_game) {
            preview = FindElementByName(b_, root, elements_.character_preview.c_str(), 24);
            is_char_select = preview || FindElementByName(b_, root, elements_.character_pedestal.c_str(), 24);
        }
        // Map transitions can briefly detach the HUD anchor without leaving the game;
        // hold the cached in-game visual state across a short grace window unless character
        // selection is explicitly present so 3D cards do not flicker to placeholders.
        constexpr std::uint8_t kOutOfGameDebouncePolls = 4u;
        if (is_in_game) {
            cache.out_of_game_polls = 0u;
            cache.in_game = true;
            cache.on_char_select = false;
        } else if (is_char_select) {
            cache.out_of_game_polls = 0u;
            cache.in_game = false;
            cache.on_char_select = true;
        } else if (cache.in_game && cache.out_of_game_polls < kOutOfGameDebouncePolls) {
            ++cache.out_of_game_polls;
            continue;
        } else {
            cache.in_game = false;
            cache.on_char_select = false;
        }

        const std::uintptr_t reg_ptr = sl.registry != 0u ? sl.registry : (sl.active ? input.active_registry : 0u);
        std::vector<void*> svcs;
        if (reg_ptr != 0u) {
            svcs = CollectRegistryServices(b_, reinterpret_cast<void*>(reg_ptr));
        }

        if (!svcs.empty() && b_.player_svc_cls && b_.player_svc_get_nickname) {
            if (void* ps = ResolveObjectByTypeBfs(b_, b_.player_svc_cls, svcs.data(), svcs.size(), 1)) {
                void* exc = nullptr;
                if (void* ns = InvokeVirtualMethod(b_, ps, b_.player_svc_get_nickname, nullptr, &exc);
                    ns && exc == nullptr) {
                    const std::string nick = ReadIl2CppStringUtf8(b_, ns);
                    if (!nick.empty()) cache.account_nickname = nick;
                }
            }
        }
        if (cache.account_nickname.empty() && root && b_.label_get_text) {
            if (void* hdr = FindElementByName(b_, root, elements_.character_header.c_str(), 12)) {
                if (void* lbl = FindElementByName(b_, hdr, elements_.character_name.c_str(), 6)) {
                    void* exc = nullptr;
                    if (void* ns = b_.runtime_invoke(b_.label_get_text, lbl, nullptr, &exc); ns && exc == nullptr) {
                        const std::string nick = ReadIl2CppStringUtf8(b_, ns);
                        if (!nick.empty()) cache.account_nickname = nick;
                    }
                }
            }
        }

        if (!is_in_game) {
            if (is_char_select && root) {
                if (void* ed = preview; ed && ed != menu_win) {
                    if (void* cs_look = ResolveObjectByTypeBfs(b_, look_cls, &ed, 1u, 3)) {
                        void* prev = cache.char_select_look_gch ? b_.gchandle_get_target(cache.char_select_look_gch) : nullptr;
                        if (prev != cs_look) {
                            FreeGcHandle(b_, cache.char_select_look_gch);
                            cache.char_select_look_gch = b_.gchandle_new(cs_look, false);
                        }
                    }
                }
            }
            FreeGcHandle(b_, cache.look_gch);
            cache.breed_id = 0;
            cache.in_fight = false;
            cache.character_name.clear();
            continue;
        }

        bool in_fight = false;
        if (!svcs.empty() && b_.fight_svc_cls && b_.fight_svc_in_fight_field) {
            if (void* fs = ResolveObjectByTypeBfs(b_, b_.fight_svc_cls, svcs.data(), svcs.size(), 1)) {
                std::uint8_t fighting = 0u;
                b_.field_get_value(fs, b_.fight_svc_in_fight_field, &fighting);
                in_fight = (fighting != 0u);
            }
        }
        cache.in_fight = in_fight;

        void* found_look = nullptr;
        std::int32_t breed_id = cache.breed_id;
        std::string reg_name;

        if (!svcs.empty()) {
            if (b_.played_char_svc_cls) {
                if (void* pcs = ResolveObjectByTypeBfs(b_, b_.played_char_svc_cls, svcs.data(), svcs.size(), 1)) {
                    void* exc = nullptr;
                    if (b_.pcs_get_char_info && b_.char_info_name_field) {
                        if (void* ci = InvokeVirtualMethod(b_, pcs, b_.pcs_get_char_info, nullptr, &exc);
                            ci && exc == nullptr) {
                            void* name_obj = nullptr;
                            b_.field_get_value(ci, b_.char_info_name_field, &name_obj);
                            if (name_obj) {
                                const std::string cn = ReadIl2CppStringUtf8(b_, name_obj);
                                if (!cn.empty()) reg_name = cn;
                            }
                            if (!found_look && b_.char_info_look_field) {
                                void* lk = nullptr;
                                b_.field_get_value(ci, b_.char_info_look_field, &lk);
                                if (lk) found_look = lk;
                            }
                            if (breed_id <= 0 && b_.char_info_breed_field) {
                                std::int32_t bv = 0;
                                b_.field_get_value(ci, b_.char_info_breed_field, &bv);
                                if (bv >= 1 && bv <= 24) breed_id = bv;
                            }
                        }
                    }
                    if (!found_look && b_.pcs_get_look) {
                        void* lk = InvokeVirtualMethod(b_, pcs, b_.pcs_get_look, nullptr, &exc);
                        if (lk && exc == nullptr) found_look = lk;
                    }
                    if (breed_id <= 0 && b_.pcs_get_breed) {
                        void* br = InvokeVirtualMethod(b_, pcs, b_.pcs_get_breed, nullptr, &exc);
                        if (br && exc == nullptr) {
                            std::int32_t bv = 0;
                            if (void* raw = b_.object_unbox(br)) std::memcpy(&bv, raw, sizeof(bv));
                            if (bv >= 1 && bv <= 24) breed_id = bv;
                        }
                    }
                }
            }
            if (!found_look && cache.look_gch == 0u) {
                found_look = ResolveObjectByTypeBfs(b_, look_cls, svcs.data(), svcs.size(), 4);
                if (!found_look && b_.ep_look_cls && b_.ep_look_cls != look_cls) {
                    found_look = ResolveObjectByTypeBfs(b_, b_.ep_look_cls, svcs.data(), svcs.size(), 4);
                }
            }
            if (breed_id <= 0 || reg_name.empty()) {
                ExtractInGameBreedAndName(b_, svcs, breed_id, reg_name);
            }
        }

        if (!found_look && cache.look_gch == 0u && root) {
            if (void* ep = FindExistingEntityPortrait(b_, root, menu_win, 0)) {
                found_look = ResolveObjectByTypeBfs(b_, look_cls, &ep, 1u, 3);
                if (!found_look && b_.ep_look_cls && b_.ep_look_cls != look_cls) {
                    found_look = ResolveObjectByTypeBfs(b_, b_.ep_look_cls, &ep, 1u, 3);
                }
            }
        }
        if (!found_look && cache.look_gch == 0u && cache.char_select_look_gch != 0u) {
            found_look = b_.gchandle_get_target(cache.char_select_look_gch);
        }

        void* active_look_for_breed = found_look ? found_look : (cache.look_gch ? b_.gchandle_get_target(cache.look_gch) : nullptr);
        if (breed_id <= 0 && active_look_for_breed) {
            breed_id = TryResolveBreedFromEntityLook(b_, active_look_for_breed);
        }
        if (breed_id > 0) cache.breed_id = breed_id;
        if (!reg_name.empty()) cache.character_name = reg_name;

        if (found_look) {
            void* prev_look = cache.look_gch ? b_.gchandle_get_target(cache.look_gch) : nullptr;
            if (prev_look != found_look) {
                FreeGcHandle(b_, cache.look_gch);
                cache.look_gch = b_.gchandle_new(found_look, false);
            }
        }
    }
}

std::uint64_t DofusAccountsUiAdapter::ComputeWidgetFingerprint(const DofusUiFrameInput& input) const noexcept {
    std::uint64_t h = kFnvOffset;
    HashU64(h, static_cast<std::uint64_t>(input.widget_orientation));
    HashU64(h, static_cast<std::uint64_t>(input.widget_density));
    HashU64(h, input.widget_show_shortcuts ? 1u : 0u);
    HashU64(h, rendered_accounts_.size());
    for (const auto& a : rendered_accounts_) {
        HashU64(h, a.key.host.value);
        HashU64(h, a.key.id.value);
        HashU64(h, a.key.generation.value);
        HashU64(h, a.order_number);
        HashU64(h, (a.active ? 1u : 0u) | (a.loading ? 2u : 0u) |
                   (a.in_game ? 4u : 0u) | (a.in_fight ? 8u : 0u));
        HashU64(h, static_cast<std::uint64_t>(a.breed_id));
        HashU64(h, a.shortcut.key_code);
        HashU64(h, (a.shortcut.ctrl ? 1u : 0u) | (a.shortcut.alt ? 2u : 0u) | (a.shortcut.shift ? 4u : 0u));
        HashStr(h, a.label);
    }
    return h;
}

std::uint64_t DofusAccountsUiAdapter::ComputeMenuFingerprint() const noexcept {
    // Excludes order_number, shortcuts, capturing_shortcut_key, and widget_visible so drag,
    // shortcut capture/reset, and widget toggle update IN PLACE with zero 3D flicker!
    std::uint64_t h = kFnvOffset;
    HashU64(h, rendered_accounts_.size());
    // Order-independent hash across SessionKeys via sorting indices on the stack (max 8 slots).
    std::size_t idx[8]{};
    const std::size_t n = std::min<std::size_t>(rendered_accounts_.size(), 8u);
    for (std::size_t i = 0; i < n; ++i) idx[i] = i;
    std::sort(idx, idx + n, [&](std::size_t a, std::size_t b) {
        const auto& ka = rendered_accounts_[a].key;
        const auto& kb = rendered_accounts_[b].key;
        if (ka.id.value != kb.id.value) return ka.id.value < kb.id.value;
        return ka.generation.value < kb.generation.value;
    });
    for (std::size_t i = 0; i < n; ++i) {
        const auto& a = rendered_accounts_[idx[i]];
        HashU64(h, a.key.host.value);
        HashU64(h, a.key.id.value);
        HashU64(h, a.key.generation.value);
        HashU64(h, (a.active ? 1u : 0u) | (a.loading ? 2u : 0u) | (a.in_game ? 4u : 0u) |
                   (a.on_char_select ? 8u : 0u));
        HashU64(h, static_cast<std::uint64_t>(a.breed_id));
        // Hash look presence rather than the raw GCHandle value: map changes allocate fresh
        // EntityLook instances for the same character, which must not tear down 3D cards.
        HashU64(h, a.look_gchandle != 0u ? 1u : 0u);
        HashU64(h, ped_is_real_plateform_ ? 1u : 0u);
        HashStr(h, a.label);
    }
    return h;
}

void DofusAccountsUiAdapter::CollectHitTargets() {
    scratch_hits_.clear();
    auto push_hit = [&](HitKind k, core::sessions::SessionKey key, std::uintptr_t gch) {
        if (gch == 0u) return;
        if (void* ve = b_.gchandle_get_target(gch)) {
            scratch_hits_.push_back({k, key, gch, ReadWorldBound(b_, ve)});
        }
    };
    push_hit(HitKind::GameMenuButton, {}, gamemenu_btn_gch_);
    push_hit(HitKind::WidgetManagerToggle, {}, widgetmgr_tog_gch_);
    push_hit(HitKind::WidgetDotsButton, {}, widget_dots_gch_);
    for (const auto* group : {&widget_tabs_, &menu_hits_, &popover_hits_}) {
        for (const auto& hit : *group) push_hit(hit.kind, hit.key, hit.ve_gchandle);
    }
}

DofusUiFrameEvents DofusAccountsUiAdapter::Tick(const DofusUiFrameInput& input) {
    DofusUiFrameEvents events{};
    if (!initialized_) return events;
    const auto document = input.ActiveDocument();
    void* active_doc = document ? b_.gchandle_get_target(document) : nullptr;
    if (!IsUnityObjectAlive(b_, active_doc)) {
        InvalidateMountedLayout();
        RevokeTransientInput();
        return events;
    }

    void* exc = nullptr;
    void* root = b_.runtime_invoke(b_.doc_get_root, active_doc, nullptr, &exc);
    if (!root || exc != nullptr) {
        InvalidateMountedLayout();
        RevokeTransientInput();
        return events;
    }

    EnsureWindowSubclassed();
    if (active_doc_raw_ != active_doc || mounted_owner_ != input.active_session) {
        DetachFromActiveDocument();
        active_doc_raw_ = active_doc;
        mounted_owner_ = input.active_session;
    }
    {
        std::lock_guard<std::mutex> lock(input_mutex_);
        events = std::move(queued_events_);
        queued_events_ = {};
    }

    const bool panel_text_focused = IsTextInputFocusedInPanel(b_, root);

#ifdef _WIN32
    if (hwnd_) {
        const std::string title = ReadWindowCharacterName(reinterpret_cast<HWND>(hwnd_));
        if (!title.empty()) {
            for (std::size_t i = 0; i < input.slot_count && i < input.slots.size(); ++i) {
                if (input.slots[i].active && input.slots[i].key.IsValid()) {
                    auto it = session_caches_.find(input.slots[i].key);
                    if (it != session_caches_.end() && it->second.in_game) {
                        it->second.character_name = title;
                    }
                    break;
                }
            }
        }
    }
#endif

    void* cur_widget = widget_win_gch_ ? b_.gchandle_get_target(widget_win_gch_) : nullptr;
    const auto sibling = FindExistingMagneticSibling(b_, root, cur_widget);
    void* widget_mgr_el = sibling.sibling_window ? nullptr : FindHudAnchor(root);
    const bool now_in_game = (widget_mgr_el != nullptr || sibling.sibling_window != nullptr);
    in_game_ = now_in_game;
    if (--look_scan_cooldown_ <= 0) {
        look_scan_cooldown_ = 20;
        RefreshCharacterCaches(input, root);
    }

    std::size_t visible_count = 0u;
    for (std::size_t i = 0; i < input.slot_count && i < input.slots.size(); ++i) {
        const auto& sl = input.slots[i];
        if (!sl.key.IsValid()) continue;
        if (visible_count == rendered_accounts_.size()) rendered_accounts_.emplace_back();
        auto& acc = rendered_accounts_[visible_count++];
        acc.key = sl.key;
        acc.order_number = sl.order_number;
        acc.active = sl.active;
        acc.switchable = sl.switchable;
        acc.loading = sl.loading;
        acc.shortcut = sl.shortcut;
        acc.in_game = acc.in_fight = acc.on_char_select = false;
        acc.look_gchandle = 0u;
        acc.breed_id = 0;
        acc.label.clear();

        const auto cit = session_caches_.find(sl.key);
        if (cit != session_caches_.end()) {
            acc.in_game = cit->second.in_game;
            acc.on_char_select = cit->second.on_char_select;
            acc.in_fight = acc.in_game && cit->second.in_fight;
            acc.breed_id = cit->second.breed_id;
            if (acc.in_game) acc.look_gchandle = cit->second.look_gch;
            if (acc.in_game && !cit->second.character_name.empty()) {
                acc.label = cit->second.character_name;
            } else if (!cit->second.account_nickname.empty()) {
                acc.label = cit->second.account_nickname;
            }
        }
        if (acc.label.empty()) acc.label = sl.fallback_label;

    }
    rendered_accounts_.resize(visible_count);

    void* comp = reinterpret_cast<void*>(input.active_compositor);
    void* reg = reinterpret_cast<void*>(input.active_registry);
    void* bus = reinterpret_cast<void*>(input.active_event_bus);

    EnsureGameMenuButton(root, reg, static_cast<int>(rendered_accounts_.size()));

    if (now_in_game) {
        ShiftWidgetManagerLeftOfGameMenu(root);
        EnsureWidgetManagerToggle(root, reg, input.widget_visible);
    } else if (widgetmgr_tog_gch_ != 0u) {
        if (void* tog = b_.gchandle_get_target(widgetmgr_tog_gch_)) RemoveFromParent(b_, tog);
        FreeGcHandle(b_, widgetmgr_tog_gch_);
    }

    void* ui_root = now_in_game
        ? FindDofusUiRoot(b_, root, sibling.sibling_window ? sibling.sibling_window : widget_mgr_el)
        : root;

    if (now_in_game && input.widget_visible) {
        if (widget_win_gch_ == 0u || (!magnetic_initialized_ && sibling.sibling_window != nullptr)) {
            DetachWidget();
            MountInGameQuickWidget(root, ui_root, sibling, comp, reg, bus, input);
        }
        const std::uint64_t wfp = ComputeWidgetFingerprint(input);
        if (!has_widget_fp_ || wfp != last_widget_fp_) {
            last_widget_fp_ = wfp;
            has_widget_fp_ = true;
            RebuildWidgetTabs(input, reg);
            if (input.popover_open && popover_mounted_) {
                OpenOrRebuildPopover(root, ui_root, input);
            }
        }
    } else if (widget_win_gch_ != 0u) {
        DetachWidget();
    }

    if (input.menu_open) {
        const std::uint64_t mfp = ComputeMenuFingerprint();
        if (menu_win_gch_ == 0u || !has_menu_fp_ || mfp != last_menu_fp_) {
            OpenOrRebuildMenuWindow(root, ui_root, input);
            last_menu_fp_ = mfp;
            has_menu_fp_ = true;
        }
        UpdateMenuCardsInPlace(input, events);
    } else if (menu_win_gch_ != 0u) {
        CloseMenuWindow(input.now_ns);
    }

    if (input.popover_open && widget_win_gch_ != 0u) {
        if (!popover_mounted_) {
            OpenOrRebuildPopover(root, ui_root, input);
        }
    } else if (popover_mounted_) {
        ClosePopover();
    }

    const UnityRect rb = ReadPanelViewportBound(b_, root);
    UnityRect wr{};
    UnityRect pr{};
    UnityRect mr{};
    if (widget_win_gch_ != 0u) {
        if (void* w = b_.gchandle_get_target(widget_win_gch_)) {
            wr = ReadWorldBound(b_, w);
            UnityRect pb{};
            if (void* par = b_.runtime_invoke(b_.ve_get_parent, w, nullptr, &exc); par && exc == nullptr) {
                pb = ReadWorldBound(b_, par);
            }
            if (wr.width > 20.0f && wr.height > 20.0f && std::isfinite(wr.x) && std::isfinite(wr.y)) {
                const float nl = wr.x - (std::isfinite(pb.x) ? pb.x : 0.0f);
                const float nt = wr.y - (std::isfinite(pb.y) ? pb.y : 0.0f);
                last_widget_left_ = nl;
                last_widget_top_ = nt;
                has_last_widget_pos_ = true;
                events.has_widget_position = true;
                events.widget_left_px = nl;
                events.widget_top_px = nt;
            }
        }
    }
    if (popover_gch_ != 0u) {
        if (void* p = b_.gchandle_get_target(popover_gch_)) {
            if (widget_win_gch_ != 0u) {
                if (void* w = b_.gchandle_get_target(widget_win_gch_)) {
                    PositionPopoverBesideWidget(p, w, ui_root, rb);
                }
            }
            pr = ReadWorldBound(b_, p);
        }
    }
    bool covered = false;
    if (menu_win_gch_ != 0u) {
        if (void* m = b_.gchandle_get_target(menu_win_gch_)) {
            covered = SyncMenuZOrderBehindModals(root, m);
            mr = ReadWorldBound(b_, m);
        }
    }
    events.modal_covering_menu = covered;

    CollectHitTargets();

    std::lock_guard<std::mutex> lock(input_mutex_);
    root_rect_ = rb;
    widget_rect_ = wr;
    menu_open_mirror_ = input.menu_open;
    popover_open_mirror_ = input.popover_open;
    capturing_shortcut_mirror_ = input.capturing_shortcut_key.IsValid() ||
                                 input.capturing_prev_shortcut ||
                                 input.capturing_next_shortcut;
    text_input_active_mirror_ = input.text_input_active || panel_text_focused;
    modal_covering_menu_ = covered;
    const bool menu_layout_ready = (!input.menu_open || mr.width > 10.0f) &&
                                   (!input.popover_open || pr.width > 10.0f);
    if (menu_layout_ready) {
        popover_rect_ = pr;
        menu_rect_ = mr;
        hits_.swap(scratch_hits_);
        mounted_layout_.valid = true;
        mounted_layout_.root_rect = rb;
        mounted_layout_.popover_rect = pr;
        mounted_layout_.menu_rect = mr;
        mounted_layout_.menu_open = input.menu_open;
        mounted_layout_.popover_open = input.popover_open;
        mounted_layout_.modal_covering_menu = covered;
        mounted_layout_.hits = hits_;
    }
    if (!window_focus_.focused || window_focus_.lost_since_poll) {
        input_ready_ = false;
        return {};
    }
    if (ime_composing_ || (panel_text_focused && !capturing_shortcut_mirror_)) {
        events.has_key_down = false;
    }
    input_ready_ = true;
    return events;
}

}  // namespace single_window::adapters::presentation::dofus
