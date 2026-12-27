#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Scheduling/WorkBudget.h"
#include "Runtime/Core/Sessions/SessionKey.h"

namespace single_window::core::scheduling {

// Fair, bounded, owner-preserving turn scheduler operating over SessionMailbox.
// Invariants:
// - Accounts for total turn elapsed time from turn start, including scheduling overhead.
// - Freezes the eligible candidate set and cursor at the start of every turn,
//   advancing the cursor only at turn completion.
// - Prioritizes due deadlines round-robin across due sessions with explicit fairness
//   reserves so a deadline flood cannot starve other sessions, advancing predecessors
//   strictly in order and evaluating missed deadlines at completion time.
// - Uses optional focused_session solely for bounded post-fairness extra units,
//   never for event destination routing.
class SessionScheduler {
public:
    explicit SessionScheduler(events::SessionMailbox& mailbox) noexcept;

    SessionScheduler(const SessionScheduler&) = delete;
    SessionScheduler& operator=(const SessionScheduler&) = delete;

    // Pre-sizes internal scratch buffers for expected_sessions to avoid warm-up allocations.
    void Reserve(std::size_t expected_sessions);

    void SetFocusedSession(std::optional<sessions::SessionKey> focused) noexcept {
        focused_session_ = focused;
    }
    std::optional<sessions::SessionKey> FocusedSession() const noexcept {
        return focused_session_;
    }

    void SetCursor(std::size_t cursor) noexcept { cursor_ = cursor; }
    std::size_t Cursor() const noexcept { return cursor_; }

    // Runs one bounded scheduling turn into a reusable TurnReport (zero allocation
    // after warm-up for any session count).
    void RunTurn(
        std::uint64_t turn_start_ns,
        const WorkBudget& budget,
        const events::DeliveryHandler& handler,
        TurnReport& out_report,
        const MonotonicClock& clock = {});

    // Convenience overload returning TurnReport by value (zero heap allocation up to
    // TurnReport::kInlineSessionCapacity sessions).
    TurnReport RunTurn(
        std::uint64_t turn_start_ns,
        const WorkBudget& budget,
        const events::DeliveryHandler& handler,
        const MonotonicClock& clock = {});

    SchedulerTelemetry Telemetry() const noexcept { return telemetry_; }

private:
    events::SessionMailbox& mailbox_;
    std::optional<sessions::SessionKey> focused_session_{};
    std::size_t cursor_ = 0;
    std::size_t due_cursor_ = 0;
    std::size_t non_due_cursor_ = 0;
    std::size_t consecutive_non_due_starved_turns_ = 0;
    SchedulerTelemetry telemetry_{};

    // Reusable scratch buffers to keep steady-state scheduling allocation-free.
    std::vector<sessions::SessionKey> queued_snapshot_{};
    std::vector<sessions::SessionKey> frozen_candidates_{};
    std::vector<std::size_t> candidate_served_units_{};
    std::vector<std::size_t> candidate_deadline_units_{};
    std::vector<std::uint8_t> candidate_examined_{};
    std::vector<std::uint8_t> candidate_deferred_{};
    std::vector<std::uint8_t> candidate_has_due_deadline_{};
    std::vector<std::size_t> due_indices_{};
    std::vector<std::size_t> non_due_indices_{};
};

}  // namespace single_window::core::scheduling
