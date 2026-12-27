#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "Runtime/Core/Sessions/SessionKey.h"

namespace single_window::core::scheduling {

using MonotonicClock = std::function<std::uint64_t()>;

// Fixed-inline-capacity list avoiding heap allocations for up to InlineCap items
// (covering 1..16 sessions completely on stack in both Release and Debug builds),
// constructing its heap overflow vector lazily only beyond InlineCap.
template <typename T, std::size_t InlineCap>
class InlineList {
public:
    std::size_t size() const noexcept { return size_; }
    bool empty() const noexcept { return size_ == 0u; }

    void clear() noexcept {
        size_ = 0u;
        if (overflow_.has_value()) {
            overflow_->clear();
        }
    }

    void reserve(std::size_t cap) {
        if (cap > InlineCap) {
            if (!overflow_.has_value()) {
                overflow_.emplace();
            }
            overflow_->reserve(cap - InlineCap);
        }
    }

    void push_back(const T& value) {
        if (size_ < InlineCap) {
            inline_data_[size_] = value;
        } else {
            if (!overflow_.has_value()) {
                overflow_.emplace();
            }
            overflow_->push_back(value);
        }
        ++size_;
    }

    const T& operator[](std::size_t index) const noexcept {
        return index < InlineCap ? inline_data_[index] : (*overflow_)[index - InlineCap];
    }

    T& operator[](std::size_t index) noexcept {
        return index < InlineCap ? inline_data_[index] : (*overflow_)[index - InlineCap];
    }

private:
    std::array<T, InlineCap> inline_data_{};
    // std::optional avoids default-constructing std::vector (and its Debug iterator proxy)
    // on the zero-allocation hot path.
    std::optional<std::vector<T>> overflow_{};
    std::size_t size_ = 0u;
};

// Per-turn work budget checked strictly between indivisible event units.
// Zero values mean unbounded for that dimension (or default policy where noted).
struct WorkBudget {
    std::uint64_t frame_time_budget_ns = 0;
    std::size_t max_units_per_turn = 0;
    std::size_t max_units_per_session_per_turn = 1;
    // Per-session cap for deadline advancement (0 -> max(2, max_units_per_session_per_turn)).
    std::size_t max_deadline_units_per_session_per_turn = 0;
    // Optional time cap for deadline advancement when non-deadline
    // sessions are also eligible (0 -> frame_time_budget_ns / 2 if frame_time_budget_ns > 0).
    std::uint64_t deadline_time_budget_ns = 0;
    // Bounded extra units granted to the focused session only after every
    // eligible candidate has had its turn and budget still remains.
    std::size_t focused_extra_units = 0;
    // Lookahead window for classifying ready deadlines as due in the current turn.
    std::uint64_t deadline_lookahead_ns = 0;
    // Optional threshold for flagging oversized indivisible units in telemetry.
    std::uint64_t max_indivisible_unit_ns = 0;

    // Any time-bounded dimension requires an explicit MonotonicClock in SessionScheduler::RunTurn.
    constexpr bool RequiresClock() const noexcept {
        return frame_time_budget_ns > 0u ||
               deadline_time_budget_ns > 0u ||
               max_indivisible_unit_ns > 0u;
    }
};

enum class TurnStatus : std::uint8_t {
    Completed = 0,
    RejectedWrongThread = 1,
    RejectedMissingHandler = 2,
    RejectedMissingClock = 3,
};

enum class DeferralReason : std::uint8_t {
    TimeBudgetExhausted = 0,
    UnitBudgetExhausted = 1,
    WaitingForPredecessor = 2,
    SessionNotReady = 3,
    ReentrantCycle = 4,
};

struct DeferredCandidate {
    sessions::SessionKey session{};
    DeferralReason reason = DeferralReason::TimeBudgetExhausted;
};

struct TurnReport {
    static constexpr std::size_t kInlineSessionCapacity = 16;

    TurnStatus status = TurnStatus::Completed;
    std::size_t cursor_start = 0;
    std::size_t cursor_next = 0;
    std::size_t eligible_candidates = 0;
    std::size_t examined_candidates = 0;
    std::size_t served_candidates = 0;
    std::size_t waiting_for_order_sessions = 0;
    std::size_t units_dispatched = 0;
    std::uint64_t bytes_dispatched = 0;
    std::size_t deadline_units_dispatched = 0;
    std::size_t predecessors_dispatched_for_deadline = 0;
    std::size_t missed_deadlines = 0;
    std::size_t oversized_units = 0;
    std::uint64_t longest_unit_ns = 0;
    std::uint64_t total_service_time_ns = 0;
    std::uint64_t total_turn_time_ns = 0;
    std::uint64_t scheduling_overhead_ns = 0;
    bool deadline_overload = false;
    InlineList<sessions::SessionKey, kInlineSessionCapacity> visit_order{};
    InlineList<DeferredCandidate, kInlineSessionCapacity> deferred{};

    void ResetPreservingCapacity() noexcept {
        status = TurnStatus::Completed;
        cursor_start = 0;
        cursor_next = 0;
        eligible_candidates = 0;
        examined_candidates = 0;
        served_candidates = 0;
        waiting_for_order_sessions = 0;
        units_dispatched = 0;
        bytes_dispatched = 0;
        deadline_units_dispatched = 0;
        predecessors_dispatched_for_deadline = 0;
        missed_deadlines = 0;
        oversized_units = 0;
        longest_unit_ns = 0;
        total_service_time_ns = 0;
        total_turn_time_ns = 0;
        scheduling_overhead_ns = 0;
        deadline_overload = false;
        visit_order.clear();
        deferred.clear();
    }

    void Reserve(std::size_t expected_sessions) {
        visit_order.reserve(expected_sessions);
        deferred.reserve(expected_sessions);
    }
};

struct SchedulerTelemetry {
    std::uint64_t total_turns = 0;
    std::uint64_t total_units_dispatched = 0;
    std::uint64_t total_bytes_dispatched = 0;
    std::uint64_t total_service_time_ns = 0;
    std::uint64_t total_turn_time_ns = 0;
    std::uint64_t total_scheduling_overhead_ns = 0;
    std::uint64_t total_deadline_units = 0;
    std::uint64_t total_predecessors_for_deadline = 0;
    std::uint64_t total_missed_deadlines = 0;
    std::uint64_t total_deadline_overload_turns = 0;
    std::uint64_t total_oversized_units = 0;
    std::uint64_t longest_indivisible_unit_ns = 0;
    std::uint64_t total_deferrals = 0;
    std::uint64_t rejected_invalid_config_turns = 0;
};

}  // namespace single_window::core::scheduling
