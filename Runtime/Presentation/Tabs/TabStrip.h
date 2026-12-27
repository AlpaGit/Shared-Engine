#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "Runtime/Core/Sessions/SessionKey.h"

namespace single_window::presentation::tabs {

enum class TabStatus : std::uint8_t {
    Opening = 0,
    CharacterSelection = 1,
    InGame = 2,
    Closing = 3,
    Failed = 4,
};

// Portable presentation snapshot of one account tab.
// Identity is always the full SessionKey (HostIncarnation, SessionId, SessionGeneration);
// visual rank (order_number 1..8) is strictly presentational and never identifies a session.
struct TabEntry {
    core::sessions::SessionKey key{};
    std::uint32_t order_number = 1u;
    bool active = false;
    bool switchable = false;
    TabStatus status = TabStatus::Opening;
    std::int32_t breed_id = 0;
    std::string label{};
};

// Portable tab strip state managing visual order, confirmed active selection,
// wheel cycling, and drag-reordering without any OS, Unity, or client dependency.
class TabStrip final {
public:
    static constexpr std::size_t kMaxTabs = 8u;

    struct OrderChanges {
        std::array<core::sessions::SessionKey, kMaxTabs> retired{};
        std::size_t retired_count = 0u;
        bool order_changed = false;
    };

    // Synchronizes the strip against the current live sessions and confirmed focus owner.
    // Preserves user visual order for surviving SessionKeys and prunes retired generations.
    OrderChanges Sync(
        const std::vector<TabEntry>& live_entries,
        core::sessions::SessionKey confirmed_active);

    // Moves dragged_key to target_index in the visual order. Returns false if unknown.
    bool Reorder(core::sessions::SessionKey dragged_key, std::size_t target_index) noexcept;

    // Returns the next/previous switchable SessionKey relative to confirmed_active.
    std::optional<core::sessions::SessionKey> StepWheel(
        int wheel_delta,
        core::sessions::SessionKey confirmed_active) const noexcept;

    // Immediately removes a retired SessionKey from visual order and entries.
    bool OnSessionClosed(core::sessions::SessionKey key) noexcept;

    bool Contains(core::sessions::SessionKey key) const noexcept;
    bool IsSwitchable(core::sessions::SessionKey key) const noexcept;
    std::optional<std::size_t> OrderIndexOf(core::sessions::SessionKey key) const noexcept;
    std::optional<core::sessions::SessionKey> KeyAtOrderIndex(std::size_t index) const noexcept;

    const std::vector<TabEntry>& OrderedEntries() const noexcept { return ordered_; }
    core::sessions::SessionKey ConfirmedActive() const noexcept { return confirmed_active_; }
    std::size_t Count() const noexcept { return ordered_.size(); }
    std::uint64_t Revision() const noexcept { return revision_; }

private:
    void Renumber() noexcept;
    std::vector<TabEntry> ordered_{};
    core::sessions::SessionKey confirmed_active_{};
    std::uint64_t revision_ = 0u;
};

}  // namespace single_window::presentation::tabs
