#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "Runtime/Adapters/Presentation/Dofus/DofusAccountsUiTargets.h"
#include "Runtime/Adapters/Presentation/Dofus/DofusUiBindings.h"
#include "Runtime/Adapters/Presentation/Dofus/PortraitAssetProvider.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/SharedAssets/Loading/SharedLoad.h"

namespace single_window::adapters::presentation::dofus {

// Concrete Dofus 3 Figma/UIElements presentation adapter implementing the
// GameMenu button, WidgetManager toggle, movable MagneticDragWindow quick widget,
// 3-dots native contextual menu, and adaptive 1-4 / 5-8 3D Accounts Manager.
//
// Invariants:
// - Zero hardcoded Dofus client type names (all supplied via DofusAccountsUiTargets).
// - Every interactive hit target, drag, hover, cache entry, and emitted event carries
//   a full core::sessions::SessionKey (never bare slot indices).
// - Shared read-only Inventory textures are acquired and released via SharedAssetHost.
// - Structural fingerprints avoid rebuilding unchanged visual trees.
class DofusAccountsUiAdapter final {
public:
    DofusAccountsUiAdapter() = default;
    ~DofusAccountsUiAdapter();

    DofusAccountsUiAdapter(const DofusAccountsUiAdapter&) = delete;
    DofusAccountsUiAdapter& operator=(const DofusAccountsUiAdapter&) = delete;

    bool Initialize(
        void* game_assembly_module,
        const DofusAccountsUiTargets& targets,
        shared_assets::loading::SharedAssetHost* shared_assets = nullptr,
        PortraitAssetProvider* portrait_asset_provider = nullptr);

    // Must run on the Unity main thread inside the active account's static context.
    DofusUiFrameEvents Tick(const DofusUiFrameInput& input);

    // Detaches mounted UI elements from the current UIDocument (call inside the
    // outgoing slot's static context before switching to another slot).
    void DetachFromActiveDocument() noexcept;

    // SharedAssetHost retires leases. The adapter owns the look cache and input targets.
    void OnSessionClosed(core::sessions::SessionKey key, std::uint64_t now_ns) noexcept;

    // Discard the outgoing document's input before publishing new hit targets.
    void RevokeTransientInput() noexcept;

    // Clears cached hit layout when the mounted document/view is no longer valid or switched.
    void InvalidateMountedLayout() noexcept;

    struct WindowFocus {
        bool focused = true;
        bool lost_since_poll = false;
    };
    WindowFocus TakeWindowFocus() noexcept;

    void Shutdown(std::uint64_t now_ns = 0u) noexcept;
    bool IsInitialized() const noexcept { return initialized_; }

    static std::string FormatShortcutText(const UiShortcutBindingView& sc);

private:
    friend struct AccountsUiAdapterProbe;

    enum class HitKind : std::uint8_t {
        None = 0,
        GameMenuButton,
        WidgetManagerToggle,
        WidgetDotsButton,
        WidgetTab,
        PopoverOrientH,
        PopoverOrientV,
        PopoverStyleFull,
        PopoverStyleCompact,
        PopoverToggleShortcuts,
        PopoverOpenFullMenu,
        PopoverHideWidget,
        MenuCloseButton,
        MenuPrevShortcut,
        MenuNextShortcut,
        MenuCardSelect,
        MenuCardShortcut,
        MenuCardDisconnect,
        MenuToggleWidget,
    };

    struct HitTarget {
        HitKind kind = HitKind::None;
        core::sessions::SessionKey key{};
        std::uintptr_t ve_gchandle = 0u;
        UnityRect rect{};
    };

    struct SessionVisualCache {
        std::string character_name{};
        std::string account_nickname{};
        std::uintptr_t look_gch = 0u;
        std::uintptr_t char_select_look_gch = 0u;
        std::int32_t breed_id = 0;
        std::uint8_t out_of_game_polls = 0u;
        bool in_game = false;
        bool on_char_select = false;
        bool in_fight = false;
    };

    struct RenderedAccount {
        core::sessions::SessionKey key{};
        std::uint32_t order_number = 1u;
        bool active = false;
        bool switchable = false;
        bool loading = false;
        bool in_game = false;
        bool on_char_select = false;
        bool in_fight = false;
        std::int32_t breed_id = 0;
        std::string label{};
        UiShortcutBindingView shortcut{};
        std::uintptr_t look_gchandle = 0u;
    };

    struct SlotCoord {
        float x = 0.0f;
        float y = 0.0f;
    };

    struct CardVisualRef {
        core::sessions::SessionKey key{};
        std::uint32_t order_number = 1u;
        bool active = false;
        bool compact_grid = false;
        std::uintptr_t card_gch = 0u;
        std::uintptr_t badge_lbl_gch = 0u;
        std::uintptr_t close_btn_gch = 0u;
        std::uintptr_t sc_pill_gch = 0u;
        std::uintptr_t sc_lbl_gch = 0u;
        bool close_hovered = false;
        bool sc_rendered_cap = false;
        bool sc_rendered_set = false;
        std::string sc_rendered_text{};
        float cur_x = 0.0f;
        float cur_y = 0.0f;
        float width = 0.0f;
        float height = 0.0f;
    };

    void EnsureWindowSubclassed() noexcept;
    bool HandleMiddleButtonLocked(bool pressed, core::sessions::SessionKey tab) noexcept;
    bool CancelPressLocked() noexcept;
    void ReleaseDragCapture() noexcept;
    void CollectHitTargets();
    void UnsubclassWindow() noexcept;
    long long HandleWindowMessage(void* hwnd, unsigned int msg,
                                  unsigned long long wp, long long lp) noexcept;

    void* FindHudAnchor(void* root) const noexcept;
    void RefreshCharacterCaches(const DofusUiFrameInput& input, void* active_root) noexcept;
    void* FindShowcaseTexture(std::uint64_t content_id) const noexcept;
    void ReleaseMenuTextureLeases(std::uint64_t now_ns) noexcept;
    void* ResolveSharedTexture(std::uint64_t content_id, core::sessions::SessionKey consumer, std::uint64_t now_ns) noexcept;

    void ShiftWidgetManagerLeftOfGameMenu(void* root) noexcept;
    void EnsureGameMenuButton(void* root, void* registry, int connected_count) noexcept;
    bool EnsureWidgetManagerToggle(void* root, void* registry, bool widget_visible) noexcept;
    bool MountInGameQuickWidget(
        void* root, void* ui_root, const MagneticSiblingInfo& sibling,
        void* compositor, void* registry, void* event_bus,
        const DofusUiFrameInput& input) noexcept;
    void RebuildWidgetTabs(const DofusUiFrameInput& input, void* registry) noexcept;
    void ReleaseWidgetTabs() noexcept;
    void PositionPopoverBesideWidget(void* pop, void* win, void* ui_root, const UnityRect& viewport_rb) noexcept;
    void OpenOrRebuildPopover(void* root, void* ui_root, const DofusUiFrameInput& input) noexcept;
    void ClosePopover() noexcept;
    void DetachWidget() noexcept;

    bool AttachInventoryShowcaseToCard(
        void* card, const RenderedAccount& acc,
        bool compact_grid, float card_w, float card_h, std::uint64_t now_ns) noexcept;
    bool SyncMenuZOrderBehindModals(void* root, void* win) noexcept;
    void OpenOrRebuildMenuWindow(void* root, void* mount_parent, const DofusUiFrameInput& input) noexcept;
    void UpdateMenuCardsInPlace(const DofusUiFrameInput& input, DofusUiFrameEvents& out_events) noexcept;
    void ReleasePortraits() noexcept;
    void CloseMenuWindow(std::uint64_t now_ns) noexcept;

    std::uint64_t ComputeWidgetFingerprint(const DofusUiFrameInput& input) const noexcept;
    std::uint64_t ComputeMenuFingerprint() const noexcept;

    DofusUiBindings b_{};
    UiElementNames elements_{};
    bool initialized_ = false;
    shared_assets::loading::SharedAssetHost* shared_assets_ = nullptr;
    PortraitAssetProvider* portrait_provider_ = nullptr;

    void* active_doc_raw_ = nullptr;
    core::sessions::SessionKey mounted_owner_{};
    bool in_game_ = false;

    // GameMenu button
    std::uintptr_t gamemenu_btn_gch_ = 0u;
    std::uintptr_t gamemenu_badge_lbl_gch_ = 0u;
    std::uintptr_t gamemenu_anchor_gch_ = 0u;
    int last_badge_count_ = -1;

    // WidgetManager toggle
    std::uintptr_t widgetmgr_tog_gch_ = 0u;
    void* shifted_widget_menu_raw_ = nullptr;
    float widget_menu_mr_ = -1.0f;
    int widget_menu_settle_ticks_ = 0;

    // Movable quick widget and popover
    bool magnetic_initialized_ = false;
    std::uintptr_t widget_win_gch_ = 0u;
    std::uintptr_t widget_dots_gch_ = 0u;
    std::uintptr_t widget_tabs_row_gch_ = 0u;
    std::vector<HitTarget> widget_tabs_{};
    bool has_last_widget_pos_ = false;
    float last_widget_left_ = 12.0f;
    float last_widget_top_ = 86.0f;

    bool popover_mounted_ = false;
    std::uintptr_t popover_gch_ = 0u;
    std::vector<std::uintptr_t> popover_extra_gchs_{};
    std::vector<HitTarget> popover_hits_{};

    // Accounts Manager window
    std::uintptr_t menu_win_gch_ = 0u;
    std::uintptr_t menu_grid_gch_ = 0u;
    std::uintptr_t menu_close_gch_ = 0u;
    std::uintptr_t menu_widget_sw_gch_ = 0u;
    bool menu_widget_sw_rendered_ = true;
    std::uintptr_t menu_prev_sc_pill_gch_ = 0u;
    std::uintptr_t menu_prev_sc_lbl_gch_ = 0u;
    bool menu_prev_sc_cap_ = false;
    bool menu_prev_sc_set_ = false;
    std::string menu_prev_sc_text_{};
    std::uintptr_t menu_next_sc_pill_gch_ = 0u;
    std::uintptr_t menu_next_sc_lbl_gch_ = 0u;
    bool menu_next_sc_cap_ = false;
    bool menu_next_sc_set_ = false;
    std::string menu_next_sc_text_{};
    std::vector<std::uintptr_t> menu_portraits_gchs_{};
    std::vector<std::uintptr_t> menu_displayers_gchs_{};
    std::vector<std::uintptr_t> menu_extra_gchs_{};
    std::vector<CardVisualRef> menu_card_refs_{};
    std::vector<SlotCoord> menu_slot_coords_{};
    std::vector<HitTarget> menu_hits_{};
    core::sessions::SessionKey prev_dragging_key_{};

    // Shared texture leases owned by the open menu (released cleanly on menu close/shutdown).
    std::vector<shared_assets::ownership::LeaseId> menu_texture_leases_{};
    bool ped_is_real_plateform_ = false;

    // Per-SessionKey character & look cache (pruned immediately on session close).
    std::unordered_map<core::sessions::SessionKey, SessionVisualCache, core::sessions::SessionKeyHash>
        session_caches_{};
    int look_scan_cooldown_ = 0;

    // Reusable frame buffers and structural fingerprints.
    std::vector<RenderedAccount> rendered_accounts_{};
    std::vector<HitTarget> scratch_hits_{};
    std::uint64_t last_widget_fp_ = 0u;
    bool has_widget_fp_ = false;
    std::uint64_t last_menu_fp_ = 0u;
    bool has_menu_fp_ = false;

    // Window subclassing & synchronized input state (all targets keyed by full SessionKey).
    void* hwnd_ = nullptr;
    void* orig_wndproc_ = nullptr;

    std::mutex input_mutex_{};
    WindowFocus window_focus_{};
    bool ime_composing_ = false;
    struct MountedHitLayout {
        bool valid = false;
        UnityRect root_rect{};
        UnityRect popover_rect{};
        UnityRect menu_rect{};
        std::vector<HitTarget> hits{};
        bool menu_open = false;
        bool popover_open = false;
        bool modal_covering_menu = false;
    };

    UnityRect root_rect_{};
    UnityRect widget_rect_{};
    UnityRect popover_rect_{};
    UnityRect menu_rect_{};
    std::vector<HitTarget> hits_{};
    MountedHitLayout mounted_layout_{};
    bool input_ready_ = false;
    bool menu_open_mirror_ = false;
    bool popover_open_mirror_ = false;
    bool capturing_shortcut_mirror_ = false;
    bool text_input_active_mirror_ = false;
    bool modal_covering_menu_ = false;

    bool down_valid_ = false;
    HitKind down_kind_ = HitKind::None;
    core::sessions::SessionKey down_key_{};
    core::sessions::SessionKey middle_down_key_{};
    float down_px_ = 0.0f;
    float down_py_ = 0.0f;
    bool card_drag_active_ = false;

    core::sessions::SessionKey hover_card_key_{};
    core::sessions::SessionKey hover_close_key_{};
    core::sessions::SessionKey dragging_card_key_{};
    float drag_cur_px_ = 0.0f;
    float drag_cur_py_ = 0.0f;
    float drag_grab_off_x_ = 0.0f;
    float drag_grab_off_y_ = 0.0f;

    // Queued events drained once per main-thread Tick into AccountsUiCoordinator.
    DofusUiFrameEvents queued_events_{};

    static std::atomic<DofusAccountsUiAdapter*> active_wndproc_owner_;
    friend long long __stdcall DofusUiWndProcThunk(void* hwnd, unsigned int msg,
                                                   unsigned long long wp, long long lp);
};

}  // namespace single_window::adapters::presentation::dofus
