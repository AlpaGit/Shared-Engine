#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Presentation/Tabs/TabStrip.h"

namespace single_window::presentation::accounts {

enum class AccountManagerLayoutMode : std::uint8_t {
    Showcase1To4 = 0,
    CompactGrid5To8 = 1,
};

struct AccountCardModel {
    core::sessions::SessionKey key{};
    std::uint32_t order_number = 1u;
    bool active = false;
    bool switchable = false;
    tabs::TabStatus status = tabs::TabStatus::Opening;
    std::int32_t breed_id = 0;
    std::string label{};
    bool hovered = false;
    bool close_hovered = false;
    bool dragging = false;
};

// Portable presentation model for the dedicated Accounts Manager modal,
// adaptive 1-4 showcase / 5-8 grid layout, card drag-and-drop, and generation-safe
// selection/close command queues.
class AccountManagerModel final {
public:
    void SetMenuOpen(bool open) noexcept;
    void ToggleMenuOpen() noexcept { SetMenuOpen(!menu_open_); }
    bool IsMenuOpen() const noexcept { return menu_open_; }

    void SetCoveredByClientModal(bool covered) noexcept { covered_by_client_modal_ = covered; }
    bool IsCoveredByClientModal() const noexcept { return covered_by_client_modal_; }

    AccountManagerLayoutMode LayoutMode(std::size_t account_count) const noexcept {
        return account_count > 4u ? AccountManagerLayoutMode::CompactGrid5To8
                                  : AccountManagerLayoutMode::Showcase1To4;
    }

    // Queues a selection or close request bound strictly to the exact SessionKey.
    // A pending command is discarded if that SessionKey retires before consumption.
    void QueueSelect(core::sessions::SessionKey key) noexcept;
    void QueueClose(core::sessions::SessionKey key) noexcept;

    // Consumes pending commands only if the exact SessionKey is still live (and switchable for select).
    std::optional<core::sessions::SessionKey> ConsumeSelect(const tabs::TabStrip& strip) noexcept;
    std::optional<core::sessions::SessionKey> ConsumeClose(const tabs::TabStrip& strip) noexcept;

    // Card hover and drag-reorder state (keyed strictly by full SessionKey).
    void SetHoverState(core::sessions::SessionKey hovered_card,
                       core::sessions::SessionKey hovered_close) noexcept;
    bool BeginCardDrag(core::sessions::SessionKey key, const tabs::TabStrip& strip) noexcept;
    bool EndCardDrag() noexcept;

    core::sessions::SessionKey HoveredCard() const noexcept { return hovered_card_; }
    core::sessions::SessionKey HoveredClose() const noexcept { return hovered_close_; }
    core::sessions::SessionKey DraggingCard() const noexcept { return dragging_card_; }

    // Immediately invalidates every pending command, hover, or drag targeting a closed session.
    void OnSessionClosed(core::sessions::SessionKey key) noexcept;

    // Revokes active drag/hover state during focus transfer or OS focus loss.
    void RevokeActiveInteractions() noexcept;

    // Builds an ordered view-model snapshot from TabStrip without reusing slot indices as identity.
    std::vector<AccountCardModel> BuildCards(const tabs::TabStrip& strip) const;

    std::uint64_t Revision() const noexcept { return revision_; }

private:
    bool menu_open_ = false;
    bool covered_by_client_modal_ = false;
    core::sessions::SessionKey hovered_card_{};
    core::sessions::SessionKey hovered_close_{};
    core::sessions::SessionKey dragging_card_{};
    core::sessions::SessionKey pending_select_{};
    core::sessions::SessionKey pending_close_{};
    std::uint64_t revision_ = 0u;
};

}  // namespace single_window::presentation::accounts
