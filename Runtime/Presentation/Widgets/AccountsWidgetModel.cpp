#include "Runtime/Presentation/Widgets/AccountsWidgetModel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace single_window::presentation::widgets {

namespace {

bool ParseIntField(std::string_view value, int& out) noexcept {
    if (value.empty()) return false;
    std::string tmp(value);
    char* end = nullptr;
    const long parsed = std::strtol(tmp.c_str(), &end, 10);
    if (end == tmp.c_str()) return false;
    out = static_cast<int>(parsed);
    return true;
}

bool ParseFloatField(std::string_view value, float& out) noexcept {
    if (value.empty()) return false;
    std::string tmp(value);
    char* end = nullptr;
    const float parsed = std::strtof(tmp.c_str(), &end);
    if (end == tmp.c_str() || !std::isfinite(parsed)) return false;
    out = parsed;
    return true;
}

bool ParseShortcutChord(std::string_view val, ShortcutChord& out) noexcept {
    int parts[4]{};
    std::size_t p_idx = 0u;
    std::size_t cur = 0u;
    while (p_idx < 4u && cur <= val.size()) {
        std::size_t comma = val.find(',', cur);
        if (comma == std::string_view::npos) comma = val.size();
        if (!ParseIntField(val.substr(cur, comma - cur), parts[p_idx])) {
            return false;
        }
        ++p_idx;
        if (comma == val.size()) break;
        cur = comma + 1u;
    }
    if (p_idx != 4u || parts[0] <= 0) {
        return false;
    }
    out = ShortcutChord{
        static_cast<std::uint32_t>(parts[0]),
        parts[1] != 0,
        parts[2] != 0,
        parts[3] != 0};
    return true;
}

}  // namespace

std::string SerializeWidgetPreferences(const WidgetPreferences& prefs) {
    std::string out;
    out.reserve(256u);
    char buf[128]{};
    std::snprintf(buf, sizeof(buf), "widget_visible=%d\n", prefs.widget_visible ? 1 : 0);
    out += buf;
    std::snprintf(buf, sizeof(buf), "widget_orientation=%d\n", static_cast<int>(prefs.orientation));
    out += buf;
    std::snprintf(buf, sizeof(buf), "widget_style=%d\n", static_cast<int>(prefs.density));
    out += buf;
    std::snprintf(buf, sizeof(buf), "widget_show_shortcuts=%d\n", prefs.show_shortcuts ? 1 : 0);
    out += buf;
    if (prefs.has_saved_position && std::isfinite(prefs.left_px) && std::isfinite(prefs.top_px)) {
        std::snprintf(buf, sizeof(buf), "widget_left=%.1f\n", prefs.left_px);
        out += buf;
        std::snprintf(buf, sizeof(buf), "widget_top=%.1f\n", prefs.top_px);
        out += buf;
    }
    if (prefs.prev_account_shortcut.IsSet()) {
        const auto& sc = prefs.prev_account_shortcut;
        std::snprintf(buf, sizeof(buf), "prev_shortcut=%u,%d,%d,%d\n",
                      sc.key_code, sc.ctrl ? 1 : 0, sc.alt ? 1 : 0, sc.shift ? 1 : 0);
        out += buf;
    }
    if (prefs.next_account_shortcut.IsSet()) {
        const auto& sc = prefs.next_account_shortcut;
        std::snprintf(buf, sizeof(buf), "next_shortcut=%u,%d,%d,%d\n",
                      sc.key_code, sc.ctrl ? 1 : 0, sc.alt ? 1 : 0, sc.shift ? 1 : 0);
        out += buf;
    }
    for (std::size_t i = 0u; i < WidgetPreferences::kMaxSavedShortcuts; ++i) {
        const auto& sc = prefs.order_shortcuts[i];
        if (sc.IsSet()) {
            std::snprintf(buf, sizeof(buf), "shortcut_%zu=%u,%d,%d,%d\n",
                          i + 1u, sc.key_code, sc.ctrl ? 1 : 0, sc.alt ? 1 : 0, sc.shift ? 1 : 0);
            out += buf;
        }
    }
    return out;
}

bool DeserializeWidgetPreferences(std::string_view text, WidgetPreferences& out_prefs) noexcept {
    WidgetPreferences parsed{};
    bool has_x = false;
    bool has_y = false;
    bool any_field = false;

    std::size_t pos = 0u;
    while (pos < text.size()) {
        std::size_t nl = text.find('\n', pos);
        if (nl == std::string_view::npos) nl = text.size();
        std::string_view line = text.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1u);
        }
        pos = nl + 1u;
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string_view key = line.substr(0u, eq);
        const std::string_view val = line.substr(eq + 1u);

        int iv = 0;
        float fv = 0.0f;
        if (key == "widget_visible" && ParseIntField(val, iv)) {
            parsed.widget_visible = (iv != 0);
            any_field = true;
        } else if (key == "widget_orientation" && ParseIntField(val, iv)) {
            parsed.orientation = (iv == 1) ? WidgetOrientation::Vertical : WidgetOrientation::Horizontal;
            any_field = true;
        } else if (key == "widget_style" && ParseIntField(val, iv)) {
            parsed.density = (iv == 1) ? WidgetDensity::Compact : WidgetDensity::Full;
            any_field = true;
        } else if (key == "widget_show_shortcuts" && ParseIntField(val, iv)) {
            parsed.show_shortcuts = (iv != 0);
            any_field = true;
        } else if (key == "widget_left" && ParseFloatField(val, fv)) {
            parsed.left_px = std::clamp(fv, 0.0f, 3600.0f);
            has_x = true;
            any_field = true;
        } else if (key == "widget_top" && ParseFloatField(val, fv)) {
            parsed.top_px = std::clamp(fv, 0.0f, 2000.0f);
            has_y = true;
            any_field = true;
        } else if (key == "prev_shortcut") {
            ShortcutChord sc{};
            if (ParseShortcutChord(val, sc)) {
                parsed.prev_account_shortcut = sc;
                any_field = true;
            }
        } else if (key == "next_shortcut") {
            ShortcutChord sc{};
            if (ParseShortcutChord(val, sc)) {
                parsed.next_account_shortcut = sc;
                any_field = true;
            }
        } else if (key.size() > 9u && key.substr(0u, 9u) == "shortcut_") {
            int slot_1based = 0;
            ShortcutChord sc{};
            if (ParseIntField(key.substr(9u), slot_1based) &&
                slot_1based >= 1 &&
                slot_1based <= static_cast<int>(WidgetPreferences::kMaxSavedShortcuts) &&
                ParseShortcutChord(val, sc)) {
                parsed.order_shortcuts[static_cast<std::size_t>(slot_1based - 1)] = sc;
                any_field = true;
            }
        }
    }
    if (has_x && has_y) {
        parsed.has_saved_position = true;
    }
    if (any_field) {
        out_prefs = parsed;
    }
    return any_field;
}

AccountsWidgetModel::AccountsWidgetModel(IUiPreferencesStore* store) noexcept
    : store_(store) {}

bool AccountsWidgetModel::LoadPreferences() noexcept {
    if (!store_) {
        return false;
    }
    std::string raw;
    if (!store_->Load(raw)) {
        return false;
    }
    if (!DeserializeWidgetPreferences(raw, prefs_)) {
        return false;
    }
    if (prefs_.has_saved_position) {
        persisted_left_ = prefs_.left_px;
        persisted_top_ = prefs_.top_px;
    }
    ++revision_;
    return true;
}

bool AccountsWidgetModel::SavePreferences() noexcept {
    if (!store_) {
        return false;
    }
    const std::string encoded = SerializeWidgetPreferences(prefs_);
    if (!store_->Save(encoded)) {
        return false;
    }
    if (prefs_.has_saved_position) {
        persisted_left_ = prefs_.left_px;
        persisted_top_ = prefs_.top_px;
    }
    return true;
}

void AccountsWidgetModel::SetWidgetVisible(bool visible) noexcept {
    if (prefs_.widget_visible == visible) return;
    prefs_.widget_visible = visible;
    if (!visible) {
        popover_open_ = false;
    }
    ++revision_;
    SavePreferences();
}

void AccountsWidgetModel::SetOrientation(WidgetOrientation orientation) noexcept {
    if (prefs_.orientation == orientation) return;
    prefs_.orientation = orientation;
    ++revision_;
    SavePreferences();
}

void AccountsWidgetModel::SetDensity(WidgetDensity density) noexcept {
    if (prefs_.density == density) return;
    prefs_.density = density;
    ++revision_;
    SavePreferences();
}

void AccountsWidgetModel::SetShowShortcuts(bool show) noexcept {
    if (prefs_.show_shortcuts == show) return;
    prefs_.show_shortcuts = show;
    ++revision_;
    SavePreferences();
}

void AccountsWidgetModel::SetPopoverOpen(bool open) noexcept {
    if (popover_open_ == open) return;
    popover_open_ = open;
    ++revision_;
}

void AccountsWidgetModel::ObserveWidgetPosition(
    float left_px, float top_px, int settle_frames) noexcept {
    if (!std::isfinite(left_px) || !std::isfinite(top_px)) {
        return;
    }
    if (!prefs_.has_saved_position ||
        std::fabs(left_px - prefs_.left_px) > 1.0f ||
        std::fabs(top_px - prefs_.top_px) > 1.0f) {
        prefs_.left_px = std::clamp(left_px, 0.0f, 3600.0f);
        prefs_.top_px = std::clamp(top_px, 0.0f, 2000.0f);
        prefs_.has_saved_position = true;
        pos_save_cooldown_ = std::max(1, settle_frames);
    }
}

void AccountsWidgetModel::TickPositionPersistence() noexcept {
    if (pos_save_cooldown_ > 0 && --pos_save_cooldown_ == 0) {
        if (prefs_.has_saved_position &&
            (std::fabs(prefs_.left_px - persisted_left_) > 1.0f ||
             std::fabs(prefs_.top_px - persisted_top_) > 1.0f)) {
            SavePreferences();
        }
    }
}

void AccountsWidgetModel::SetOrderShortcut(
    std::size_t order_index_zero_based,
    const ShortcutChord& chord) noexcept {
    if (order_index_zero_based >= WidgetPreferences::kMaxSavedShortcuts) {
        return;
    }
    if (chord.IsSet()) {
        for (auto& existing : prefs_.order_shortcuts) {
            if (existing == chord) {
                existing = {};
            }
        }
        if (prefs_.prev_account_shortcut == chord) prefs_.prev_account_shortcut = {};
        if (prefs_.next_account_shortcut == chord) prefs_.next_account_shortcut = {};
    }
    prefs_.order_shortcuts[order_index_zero_based] = chord;
    ++revision_;
    SavePreferences();
}

ShortcutChord AccountsWidgetModel::OrderShortcut(std::size_t order_index_zero_based) const noexcept {
    if (order_index_zero_based >= WidgetPreferences::kMaxSavedShortcuts) {
        return {};
    }
    return prefs_.order_shortcuts[order_index_zero_based];
}

void AccountsWidgetModel::SetPrevAccountShortcut(const ShortcutChord& chord) noexcept {
    if (chord.IsSet()) {
        for (auto& existing : prefs_.order_shortcuts) {
            if (existing == chord) existing = {};
        }
        if (prefs_.next_account_shortcut == chord) prefs_.next_account_shortcut = {};
    }
    prefs_.prev_account_shortcut = chord;
    ++revision_;
    SavePreferences();
}

void AccountsWidgetModel::SetNextAccountShortcut(const ShortcutChord& chord) noexcept {
    if (chord.IsSet()) {
        for (auto& existing : prefs_.order_shortcuts) {
            if (existing == chord) existing = {};
        }
        if (prefs_.prev_account_shortcut == chord) prefs_.prev_account_shortcut = {};
    }
    prefs_.next_account_shortcut = chord;
    ++revision_;
    SavePreferences();
}

}  // namespace single_window::presentation::widgets
