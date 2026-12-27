#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "Runtime/Core/Layout/PopoverPlacement.h"

namespace single_window::presentation::widgets {

enum class WidgetOrientation : std::uint8_t {
    Horizontal = 0,
    Vertical = 1,
};

enum class WidgetDensity : std::uint8_t {
    Full = 0,
    Compact = 1,
};

struct ShortcutChord {
    std::uint32_t key_code = 0u;
    bool ctrl = false;
    bool alt = false;
    bool shift = false;

    bool IsSet() const noexcept { return key_code != 0u; }
    bool operator==(const ShortcutChord& other) const noexcept {
        return key_code == other.key_code && ctrl == other.ctrl &&
               alt == other.alt && shift == other.shift;
    }
    bool operator!=(const ShortcutChord& other) const noexcept { return !(*this == other); }
};

struct WidgetPreferences {
    static constexpr std::size_t kMaxSavedShortcuts = 8u;

    bool widget_visible = true;
    WidgetOrientation orientation = WidgetOrientation::Horizontal;
    WidgetDensity density = WidgetDensity::Full;
    bool show_shortcuts = true;
    bool has_saved_position = false;
    float left_px = 12.0f;
    float top_px = 86.0f;
    ShortcutChord prev_account_shortcut{};
    ShortcutChord next_account_shortcut{};
    std::array<ShortcutChord, kMaxSavedShortcuts> order_shortcuts{};
};

// Provider-agnostic persistence port so Presentation never hardcodes OS/client paths.
class IUiPreferencesStore {
public:
    virtual ~IUiPreferencesStore() = default;
    virtual bool Load(std::string& out_utf8) const = 0;
    virtual bool Save(std::string_view utf8) = 0;
};

using core::layout::ComputePopoverPlacement;
using core::layout::PopoverPlacement;
using core::layout::UiRect;

std::string SerializeWidgetPreferences(const WidgetPreferences& prefs);
bool DeserializeWidgetPreferences(std::string_view text, WidgetPreferences& out_prefs) noexcept;

// Portable state holder for the in-game movable accounts widget and its 3-dots popover.
class AccountsWidgetModel final {
public:
    explicit AccountsWidgetModel(IUiPreferencesStore* store = nullptr) noexcept;

    bool LoadPreferences() noexcept;
    bool SavePreferences() noexcept;

    void SetWidgetVisible(bool visible) noexcept;
    void ToggleWidgetVisible() noexcept { SetWidgetVisible(!prefs_.widget_visible); }
    void SetOrientation(WidgetOrientation orientation) noexcept;
    void SetDensity(WidgetDensity density) noexcept;
    void SetShowShortcuts(bool show) noexcept;
    void ToggleShowShortcuts() noexcept { SetShowShortcuts(!prefs_.show_shortcuts); }

    void SetPopoverOpen(bool open) noexcept;
    void TogglePopover() noexcept { SetPopoverOpen(!popover_open_); }
    void ClosePopover() noexcept { SetPopoverOpen(false); }

    // Tracks widget drag position with debounce frames before persisting to disk.
    void ObserveWidgetPosition(float left_px, float top_px, int settle_frames = 30) noexcept;
    void TickPositionPersistence() noexcept;

    void SetOrderShortcut(std::size_t order_index_zero_based, const ShortcutChord& chord) noexcept;
    ShortcutChord OrderShortcut(std::size_t order_index_zero_based) const noexcept;
    void SetPrevAccountShortcut(const ShortcutChord& chord) noexcept;
    ShortcutChord PrevAccountShortcut() const noexcept { return prefs_.prev_account_shortcut; }
    void SetNextAccountShortcut(const ShortcutChord& chord) noexcept;
    ShortcutChord NextAccountShortcut() const noexcept { return prefs_.next_account_shortcut; }

    const WidgetPreferences& Preferences() const noexcept { return prefs_; }
    bool IsWidgetVisible() const noexcept { return prefs_.widget_visible; }
    bool IsPopoverOpen() const noexcept { return popover_open_; }
    std::uint64_t Revision() const noexcept { return revision_; }

private:
    IUiPreferencesStore* store_ = nullptr;
    WidgetPreferences prefs_{};
    bool popover_open_ = false;
    float persisted_left_ = -9999.0f;
    float persisted_top_ = -9999.0f;
    int pos_save_cooldown_ = 0;
    std::uint64_t revision_ = 0u;
};

}  // namespace single_window::presentation::widgets
