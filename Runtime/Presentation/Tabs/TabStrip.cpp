#include "Runtime/Presentation/Tabs/TabStrip.h"

#include <algorithm>

namespace single_window::presentation::tabs {

void TabStrip::Renumber() noexcept {
    for (std::size_t i = 0; i < ordered_.size(); ++i) {
        ordered_[i].order_number = static_cast<std::uint32_t>(i + 1u);
    }
}

TabStrip::OrderChanges TabStrip::Sync(
    const std::vector<TabEntry>& live_entries,
    core::sessions::SessionKey confirmed_active) {
    OrderChanges changes{};
    bool changed = false;
    // Keep the user's order and existing label storage for surviving generations.
    for (auto it = ordered_.begin(); it != ordered_.end();) {
        const auto src = std::find_if(live_entries.begin(), live_entries.end(),
            [&](const TabEntry& candidate) { return candidate.key == it->key; });
        if (src == live_entries.end()) {
            changes.retired[changes.retired_count++] = it->key;
            it = ordered_.erase(it);
            changes.order_changed = true;
            continue;
        }
        const bool active = it->key == confirmed_active;
        if (it->active != active || it->switchable != src->switchable ||
            it->status != src->status || it->breed_id != src->breed_id || it->label != src->label) {
            it->active = active;
            it->switchable = src->switchable;
            it->status = src->status;
            it->breed_id = src->breed_id;
            it->label = src->label;
            changed = true;
        }
        ++it;
    }

    for (const auto& entry : live_entries) {
        if (ordered_.size() == kMaxTabs) break;
        if (entry.key.IsValid() && !Contains(entry.key)) {
            ordered_.push_back(entry);
            ordered_.back().active = entry.key == confirmed_active;
            changes.order_changed = true;
        }
    }

    confirmed_active_ = Contains(confirmed_active) ? confirmed_active : core::sessions::SessionKey{};
    if (changes.order_changed) Renumber();
    if (changed || changes.order_changed) ++revision_;
    return changes;
}

bool TabStrip::Reorder(core::sessions::SessionKey dragged_key, std::size_t target_index) noexcept {
    const auto source = OrderIndexOf(dragged_key);
    if (!source) return false;
    const auto target = std::min(target_index, ordered_.size() - 1u);
    if (*source == target) return false;

    const auto from = ordered_.begin() + static_cast<std::ptrdiff_t>(*source);
    const auto to = ordered_.begin() + static_cast<std::ptrdiff_t>(target);
    if (from < to) {
        std::rotate(from, from + 1, to + 1);
    } else {
        std::rotate(to, from, from + 1);
    }
    Renumber();
    ++revision_;
    return true;
}

std::optional<core::sessions::SessionKey> TabStrip::StepWheel(
    int wheel_delta,
    core::sessions::SessionKey confirmed_active) const noexcept {
    if (wheel_delta == 0 || ordered_.size() < 2u) {
        return std::nullopt;
    }
    const std::size_t n = ordered_.size();
    std::size_t start_idx = 0u;
    bool found_active = false;
    for (std::size_t i = 0; i < n; ++i) {
        if (confirmed_active.IsValid() && ordered_[i].key == confirmed_active) {
            start_idx = i;
            found_active = true;
            break;
        }
    }
    const std::size_t step = wheel_delta > 0 ? 1u : (n - 1u);
    for (std::size_t tries = 1u; tries <= n; ++tries) {
        const std::size_t candidate_idx = found_active
            ? ((start_idx + step * tries) % n)
            : ((wheel_delta > 0 ? (tries - 1u) : (n - tries)) % n);
        const auto& candidate = ordered_[candidate_idx];
        if (candidate.switchable && candidate.key != confirmed_active) {
            return candidate.key;
        }
    }
    return std::nullopt;
}

bool TabStrip::OnSessionClosed(core::sessions::SessionKey key) noexcept {
    const auto index = OrderIndexOf(key);
    if (!index) return false;
    ordered_.erase(ordered_.begin() + static_cast<std::ptrdiff_t>(*index));
    if (confirmed_active_ == key) confirmed_active_ = {};
    Renumber();
    ++revision_;
    return true;
}

bool TabStrip::Contains(core::sessions::SessionKey key) const noexcept {
    for (const auto& e : ordered_) {
        if (e.key == key) return true;
    }
    return false;
}

bool TabStrip::IsSwitchable(core::sessions::SessionKey key) const noexcept {
    for (const auto& e : ordered_) {
        if (e.key == key) return e.switchable;
    }
    return false;
}

std::optional<std::size_t> TabStrip::OrderIndexOf(core::sessions::SessionKey key) const noexcept {
    for (std::size_t i = 0; i < ordered_.size(); ++i) {
        if (ordered_[i].key == key) return i;
    }
    return std::nullopt;
}

std::optional<core::sessions::SessionKey> TabStrip::KeyAtOrderIndex(std::size_t index) const noexcept {
    if (index >= ordered_.size()) return std::nullopt;
    return ordered_[index].key;
}

}  // namespace single_window::presentation::tabs
