#include "Runtime/Presentation/Accounts/AccountManagerModel.h"

namespace single_window::presentation::accounts {

void AccountManagerModel::SetMenuOpen(bool open) noexcept {
    if (menu_open_ == open) {
        return;
    }
    menu_open_ = open;
    if (!open) {
        RevokeActiveInteractions();
    }
    ++revision_;
}

void AccountManagerModel::QueueSelect(core::sessions::SessionKey key) noexcept {
    if (!key.IsValid()) {
        return;
    }
    // Never queue selection for a session that already has a pending close in the same cycle.
    if (pending_close_ == key) {
        return;
    }
    pending_select_ = key;
}

void AccountManagerModel::QueueClose(core::sessions::SessionKey key) noexcept {
    if (!key.IsValid()) {
        return;
    }
    if (pending_select_ == key) {
        pending_select_ = {};
    }
    pending_close_ = key;
}

std::optional<core::sessions::SessionKey> AccountManagerModel::ConsumeSelect(
    const tabs::TabStrip& strip) noexcept {
    const core::sessions::SessionKey candidate = pending_select_;
    pending_select_ = {};
    if (!candidate.IsValid() || !strip.IsSwitchable(candidate)) {
        return std::nullopt;
    }
    if (pending_close_ == candidate) {
        return std::nullopt;
    }
    return candidate;
}

std::optional<core::sessions::SessionKey> AccountManagerModel::ConsumeClose(
    const tabs::TabStrip& strip) noexcept {
    const core::sessions::SessionKey candidate = pending_close_;
    pending_close_ = {};
    if (!candidate.IsValid() || !strip.Contains(candidate)) {
        return std::nullopt;
    }
    return candidate;
}

void AccountManagerModel::SetHoverState(
    core::sessions::SessionKey hovered_card,
    core::sessions::SessionKey hovered_close) noexcept {
    if (hovered_card_ != hovered_card || hovered_close_ != hovered_close) {
        hovered_card_ = hovered_card;
        hovered_close_ = hovered_close;
        ++revision_;
    }
}

bool AccountManagerModel::BeginCardDrag(
    core::sessions::SessionKey key,
    const tabs::TabStrip& strip) noexcept {
    if (!menu_open_ || !key.IsValid() || !strip.Contains(key)) {
        return false;
    }
    dragging_card_ = key;
    ++revision_;
    return true;
}

bool AccountManagerModel::EndCardDrag() noexcept {
    if (!dragging_card_.IsValid()) {
        return false;
    }
    dragging_card_ = {};
    ++revision_;
    return true;
}

void AccountManagerModel::OnSessionClosed(core::sessions::SessionKey key) noexcept {
    if (!key.IsValid()) {
        return;
    }
    bool changed = false;
    if (pending_select_ == key) {
        pending_select_ = {};
        changed = true;
    }
    if (pending_close_ == key) {
        pending_close_ = {};
        changed = true;
    }
    if (hovered_card_ == key) {
        hovered_card_ = {};
        changed = true;
    }
    if (hovered_close_ == key) {
        hovered_close_ = {};
        changed = true;
    }
    if (dragging_card_ == key) {
        dragging_card_ = {};
        changed = true;
    }
    if (changed) {
        ++revision_;
    }
}

void AccountManagerModel::RevokeActiveInteractions() noexcept {
    const bool had_any = hovered_card_.IsValid() || hovered_close_.IsValid() || dragging_card_.IsValid();
    hovered_card_ = {};
    hovered_close_ = {};
    dragging_card_ = {};
    if (had_any) {
        ++revision_;
    }
}

std::vector<AccountCardModel> AccountManagerModel::BuildCards(const tabs::TabStrip& strip) const {
    const auto& entries = strip.OrderedEntries();
    std::vector<AccountCardModel> out;
    out.reserve(entries.size());
    for (const auto& entry : entries) {
        AccountCardModel card{};
        card.key = entry.key;
        card.order_number = entry.order_number;
        card.active = entry.active;
        card.switchable = entry.switchable;
        card.status = entry.status;
        card.breed_id = entry.breed_id;
        card.label = entry.label;
        card.hovered = (hovered_card_ == entry.key);
        card.close_hovered = (hovered_close_ == entry.key);
        card.dragging = (dragging_card_ == entry.key);
        out.push_back(std::move(card));
    }
    return out;
}

}  // namespace single_window::presentation::accounts
