#include "Runtime/Core/Scheduling/SessionScheduler.h"

#include <algorithm>
#include <limits>

namespace single_window::core::scheduling {

SessionScheduler::SessionScheduler(events::SessionMailbox& mailbox) noexcept
    : mailbox_(mailbox) {}

void SessionScheduler::Reserve(std::size_t expected_sessions) {
    queued_snapshot_.reserve(expected_sessions);
    frozen_candidates_.reserve(expected_sessions);
    candidate_served_units_.reserve(expected_sessions);
    candidate_deadline_units_.reserve(expected_sessions);
    candidate_examined_.reserve(expected_sessions);
    candidate_deferred_.reserve(expected_sessions);
    candidate_has_due_deadline_.reserve(expected_sessions);
    due_indices_.reserve(expected_sessions);
    non_due_indices_.reserve(expected_sessions);
}

TurnReport SessionScheduler::RunTurn(
    std::uint64_t turn_start_ns,
    const WorkBudget& budget,
    const events::DeliveryHandler& handler,
    const MonotonicClock& clock) {
    TurnReport report{};
    RunTurn(turn_start_ns, budget, handler, report, clock);
    return report;
}

void SessionScheduler::RunTurn(
    std::uint64_t turn_start_ns,
    const WorkBudget& budget,
    const events::DeliveryHandler& handler,
    TurnReport& out_report,
    const MonotonicClock& clock) {
    out_report.ResetPreservingCapacity();
    if (!mailbox_.IsOnOwnerThread()) {
        out_report.status = TurnStatus::RejectedWrongThread;
        return;
    }
    if (!handler) {
        out_report.status = TurnStatus::RejectedMissingHandler;
        return;
    }
    if (budget.RequiresClock() && !clock) {
        out_report.status = TurnStatus::RejectedMissingClock;
        ++telemetry_.rejected_invalid_config_turns;
        return;
    }

    auto read_now = [&]() noexcept -> std::uint64_t {
        if (clock) {
            return clock();
        }
        return turn_start_ns;
    };

    const std::uint64_t start_ns = read_now();
    auto elapsed_turn_ns = [&]() noexcept -> std::uint64_t {
        const std::uint64_t now = read_now();
        return now >= start_ns ? (now - start_ns) : 0u;
    };

    mailbox_.SnapshotQueuedSessions(queued_snapshot_);
    frozen_candidates_.clear();

    for (const sessions::SessionKey& key : queued_snapshot_) {
        const auto head = mailbox_.InspectReadyHead(key);
        if (!head.has_value()) {
            continue;
        }
        if (head->has_waiting_for_order && !head->has_ready) {
            ++out_report.waiting_for_order_sessions;
            out_report.deferred.push_back({key, DeferralReason::WaitingForPredecessor});
            ++telemetry_.total_deferrals;
            continue;
        }
        if (!head->has_ready) {
            continue;
        }
        if (!mailbox_.Registry().IsReady(key)) {
            out_report.deferred.push_back({key, DeferralReason::SessionNotReady});
            ++telemetry_.total_deferrals;
            continue;
        }
        frozen_candidates_.push_back(key);
    }

    const std::size_t count = frozen_candidates_.size();
    out_report.eligible_candidates = count;
    if (count == 0u) {
        const std::uint64_t total_turn = elapsed_turn_ns();
        out_report.total_turn_time_ns = total_turn;
        out_report.scheduling_overhead_ns = total_turn;
        telemetry_.total_turn_time_ns += total_turn;
        telemetry_.total_scheduling_overhead_ns += total_turn;
        ++telemetry_.total_turns;
        return;
    }

    candidate_served_units_.assign(count, 0u);
    candidate_deadline_units_.assign(count, 0u);
    candidate_examined_.assign(count, 0u);
    candidate_deferred_.assign(count, 0u);
    candidate_has_due_deadline_.assign(count, 0u);

    const std::size_t start_idx = cursor_ % count;
    out_report.cursor_start = start_idx;

    auto unit_budget_exhausted = [&]() noexcept -> bool {
        return budget.max_units_per_turn > 0u && out_report.units_dispatched >= budget.max_units_per_turn;
    };
    auto time_budget_exhausted = [&]() noexcept -> bool {
        return budget.frame_time_budget_ns > 0u && elapsed_turn_ns() >= budget.frame_time_budget_ns;
    };
    auto any_budget_exhausted = [&]() noexcept -> bool {
        return unit_budget_exhausted() || time_budget_exhausted();
    };

    auto record_deferral_once = [&](std::size_t idx, DeferralReason reason) {
        if (candidate_deferred_[idx] == 0u) {
            candidate_deferred_[idx] = 1u;
            out_report.deferred.push_back({frozen_candidates_[idx], reason});
            ++telemetry_.total_deferrals;
        }
    };

    auto dispatch_one = [&](std::size_t candidate_idx, bool for_deadline) -> events::DeliveryOutcome {
        const sessions::SessionKey key = frozen_candidates_[candidate_idx];
        const auto head_before = mailbox_.InspectReadyHead(key);
        const std::size_t head_bytes = head_before.has_value() ? head_before->head_payload_bytes : 0u;
        const std::optional<std::uint64_t> head_deadline =
            head_before.has_value() ? head_before->head_deadline_ns : std::nullopt;
        const std::optional<std::uint64_t> earliest_deadline =
            head_before.has_value() ? head_before->earliest_ready_deadline_ns : std::nullopt;

        const std::uint64_t unit_begin_ns = read_now();
        const events::DeliveryResult res = mailbox_.DeliverOneAt(key, unit_begin_ns, handler);
        const std::uint64_t unit_end_ns = read_now();
        const std::uint64_t unit_cost_ns =
            unit_end_ns >= unit_begin_ns ? (unit_end_ns - unit_begin_ns) : 0u;

        if (candidate_examined_[candidate_idx] == 0u) {
            candidate_examined_[candidate_idx] = 1u;
            ++out_report.examined_candidates;
            out_report.visit_order.push_back(key);
        }

        if (res.outcome == events::DeliveryOutcome::Applied ||
            res.outcome == events::DeliveryOutcome::FailedHandler) {
            if (candidate_served_units_[candidate_idx] == 0u) {
                ++out_report.served_candidates;
            }
            ++candidate_served_units_[candidate_idx];
            if (for_deadline) {
                ++candidate_deadline_units_[candidate_idx];
            }
            ++out_report.units_dispatched;
            out_report.bytes_dispatched += head_bytes;
            out_report.total_service_time_ns += unit_cost_ns;
            out_report.longest_unit_ns = std::max(out_report.longest_unit_ns, unit_cost_ns);

            ++telemetry_.total_units_dispatched;
            telemetry_.total_bytes_dispatched += head_bytes;
            telemetry_.total_service_time_ns += unit_cost_ns;
            telemetry_.longest_indivisible_unit_ns =
                std::max(telemetry_.longest_indivisible_unit_ns, unit_cost_ns);

            const bool is_oversized =
                (budget.max_indivisible_unit_ns > 0u && unit_cost_ns > budget.max_indivisible_unit_ns) ||
                (budget.frame_time_budget_ns > 0u && unit_cost_ns > budget.frame_time_budget_ns);
            if (is_oversized) {
                ++out_report.oversized_units;
                ++telemetry_.total_oversized_units;
            }

            // Evaluate deadlines at completion time (unit_end_ns) for every event carrying
            // its own deadline, independent of whether it also acted as a predecessor for
            // an even more urgent event later in the same session queue.
            if (head_deadline.has_value()) {
                ++out_report.deadline_units_dispatched;
                ++telemetry_.total_deadline_units;
                if (unit_end_ns > *head_deadline) {
                    ++out_report.missed_deadlines;
                    ++telemetry_.total_missed_deadlines;
                }
            }
            if (for_deadline &&
                (!head_deadline.has_value() ||
                 (earliest_deadline.has_value() && *head_deadline > *earliest_deadline))) {
                ++out_report.predecessors_dispatched_for_deadline;
                ++telemetry_.total_predecessors_for_deadline;
            }
        }
        return res.outcome;
    };

    const std::uint64_t deadline_horizon_ns =
        start_ns <= (std::numeric_limits<std::uint64_t>::max() - budget.deadline_lookahead_ns)
            ? (start_ns + budget.deadline_lookahead_ns)
            : std::numeric_limits<std::uint64_t>::max();

    const std::size_t per_session_cap =
        budget.max_units_per_session_per_turn == 0u ? 1u : budget.max_units_per_session_per_turn;
    const std::size_t max_deadline_per_session =
        budget.max_deadline_units_per_session_per_turn == 0u
            ? std::max<std::size_t>(2u, per_session_cap)
            : budget.max_deadline_units_per_session_per_turn;

    due_indices_.clear();
    non_due_indices_.clear();
    for (std::size_t idx = 0u; idx < count; ++idx) {
        const auto head = mailbox_.InspectReadyHead(frozen_candidates_[idx]);
        if (head.has_value() && head->has_ready &&
            head->earliest_ready_deadline_ns.has_value() &&
            *head->earliest_ready_deadline_ns <= deadline_horizon_ns) {
            candidate_has_due_deadline_[idx] = 1u;
            due_indices_.push_back(idx);
        } else {
            non_due_indices_.push_back(idx);
        }
    }
    const std::size_t due_candidate_count = due_indices_.size();
    const std::size_t non_due_count = non_due_indices_.size();

    // Reserve bounded progress for non-due sessions even when due sessions saturate
    // the turn budget, preventing indefinite starvation on constrained CPUs.
    constexpr std::size_t kMaxConsecutiveStarvedNonDueTurns = 3u;
    const bool force_non_due_anti_starvation =
        due_candidate_count > 0u && non_due_count > 0u &&
        consecutive_non_due_starved_turns_ >= kMaxConsecutiveStarvedNonDueTurns;

    std::size_t non_due_reserve = 0u;
    std::size_t deadline_unit_limit = std::numeric_limits<std::size_t>::max();
    if (due_candidate_count > 0u) {
        if (force_non_due_anti_starvation) {
            non_due_reserve = 1u;
            deadline_unit_limit = 0u;
        } else if (budget.max_units_per_turn > 0u) {
            if (non_due_count > 0u && budget.max_units_per_turn >= 2u) {
                if (budget.max_units_per_turn > due_candidate_count) {
                    non_due_reserve = std::min(non_due_count, budget.max_units_per_turn - due_candidate_count);
                } else {
                    non_due_reserve =
                        std::min(non_due_count, std::max<std::size_t>(1u, budget.max_units_per_turn / 4u));
                }
            }
            deadline_unit_limit = budget.max_units_per_turn - non_due_reserve;
        }
    }

    // A deadline cannot bypass earlier events in its queue or starve other sessions.
    bool due_work_unserved = false;
    if (due_candidate_count > 0u && deadline_unit_limit > 0u) {
        std::uint64_t deadline_time_limit_ns = budget.deadline_time_budget_ns;
        if (deadline_time_limit_ns == 0u && budget.frame_time_budget_ns > 0u && non_due_count > 0u) {
            deadline_time_limit_ns = std::max<std::uint64_t>(1u, budget.frame_time_budget_ns / 2u);
        }

        auto deadline_budget_exhausted = [&]() noexcept -> bool {
            if (any_budget_exhausted()) {
                return true;
            }
            if (out_report.units_dispatched >= deadline_unit_limit) {
                return true;
            }
            if (deadline_time_limit_ns > 0u && elapsed_turn_ns() >= deadline_time_limit_ns) {
                return true;
            }
            return false;
        };

        const std::size_t due_start = due_cursor_ % due_candidate_count;
        std::size_t due_advanced = 0u;
        bool progress = true;
        while (progress && !deadline_budget_exhausted()) {
            progress = false;
            for (std::size_t offset = 0u; offset < due_candidate_count && !deadline_budget_exhausted(); ++offset) {
                const std::size_t idx = due_indices_[(due_start + offset) % due_candidate_count];
                if (candidate_has_due_deadline_[idx] == 0u ||
                    candidate_deadline_units_[idx] >= max_deadline_per_session) {
                    continue;
                }
                const sessions::SessionKey key = frozen_candidates_[idx];
                const auto head = mailbox_.InspectReadyHead(key);
                if (!head.has_value() || !head->has_ready ||
                    !head->earliest_ready_deadline_ns.has_value() ||
                    *head->earliest_ready_deadline_ns > deadline_horizon_ns) {
                    candidate_has_due_deadline_[idx] = 0u;
                    continue;
                }
                const auto outcome = dispatch_one(idx, true);
                if (outcome == events::DeliveryOutcome::Applied ||
                    outcome == events::DeliveryOutcome::FailedHandler) {
                    progress = true;
                    ++due_advanced;
                } else {
                    candidate_has_due_deadline_[idx] = 0u;
                    if (outcome == events::DeliveryOutcome::RejectedReentrantCycle) {
                        record_deferral_once(idx, DeferralReason::ReentrantCycle);
                    }
                }
            }
        }

        if (due_advanced > 0u) {
            due_cursor_ = (due_start + due_advanced) % due_candidate_count;
        }
        if (deadline_budget_exhausted()) {
            for (std::size_t idx : due_indices_) {
                if (candidate_has_due_deadline_[idx] != 0u && candidate_deadline_units_[idx] == 0u) {
                    due_work_unserved = true;
                    break;
                }
            }
        }
    } else if (due_candidate_count > 0u && deadline_unit_limit == 0u) {
        due_work_unserved = true;
    }

    if (due_candidate_count > 0u &&
        (due_candidate_count > deadline_unit_limit ||
         due_work_unserved ||
         (budget.max_units_per_turn == 1u && non_due_count > 0u))) {
        out_report.deadline_overload = true;
        ++telemetry_.total_deadline_overload_turns;
    }

    // Only sessions without due work may consume the reserved share.
    std::size_t non_due_served_reserved = 0u;
    if (non_due_reserve > 0u && non_due_count > 0u && !any_budget_exhausted()) {
        const std::size_t non_due_start = non_due_cursor_ % non_due_count;
        for (std::size_t offset = 0u;
             offset < non_due_count && non_due_served_reserved < non_due_reserve && !any_budget_exhausted();
             ++offset) {
            const std::size_t idx = non_due_indices_[(non_due_start + offset) % non_due_count];
            if (candidate_served_units_[idx] >= per_session_cap) {
                continue;
            }
            const sessions::SessionKey key = frozen_candidates_[idx];
            const auto head = mailbox_.InspectReadyHead(key);
            if (!head.has_value() || !head->has_ready) {
                continue;
            }
            const auto outcome = dispatch_one(idx, false);
            if (outcome == events::DeliveryOutcome::Applied ||
                outcome == events::DeliveryOutcome::FailedHandler) {
                ++non_due_served_reserved;
            } else if (outcome == events::DeliveryOutcome::RejectedReentrantCycle) {
                record_deferral_once(idx, DeferralReason::ReentrantCycle);
            }
        }
        if (non_due_served_reserved > 0u) {
            non_due_cursor_ = (non_due_start + non_due_served_reserved) % non_due_count;
        }
    }

    // Account for every eligible head, including work deferred by the budget.
    for (std::size_t offset = 0u; offset < count; ++offset) {
        const std::size_t idx = (start_idx + offset) % count;
        const sessions::SessionKey key = frozen_candidates_[idx];

        if (candidate_served_units_[idx] >= per_session_cap) {
            continue;
        }
        if (any_budget_exhausted()) {
            if (candidate_examined_[idx] == 0u) {
                record_deferral_once(
                    idx,
                    time_budget_exhausted() ? DeferralReason::TimeBudgetExhausted
                                            : DeferralReason::UnitBudgetExhausted);
            }
            continue;
        }

        while (candidate_served_units_[idx] < per_session_cap && !any_budget_exhausted()) {
            const auto head = mailbox_.InspectReadyHead(key);
            if (!head.has_value() || !head->has_ready) {
                break;
            }
            const auto outcome = dispatch_one(idx, false);
            if (outcome != events::DeliveryOutcome::Applied &&
                outcome != events::DeliveryOutcome::FailedHandler) {
                if (outcome == events::DeliveryOutcome::RejectedReentrantCycle) {
                    record_deferral_once(idx, DeferralReason::ReentrantCycle);
                }
                break;
            }
        }
    }

    if (due_candidate_count > 0u && non_due_count > 0u) {
        bool any_non_due_served = non_due_served_reserved > 0u;
        if (!any_non_due_served) {
            for (std::size_t idx : non_due_indices_) {
                if (candidate_served_units_[idx] > 0u) {
                    any_non_due_served = true;
                    break;
                }
            }
        }
        if (any_non_due_served) {
            consecutive_non_due_starved_turns_ = 0u;
        } else {
            ++consecutive_non_due_starved_turns_;
        }
    } else {
        consecutive_non_due_starved_turns_ = 0u;
    }

    // Focus can use spare capacity only after every candidate has had a turn.
    if (focused_session_.has_value() && budget.focused_extra_units > 0u && !any_budget_exhausted()) {
        for (std::size_t idx = 0u; idx < count; ++idx) {
            if (frozen_candidates_[idx] != *focused_session_) {
                continue;
            }
            std::size_t extra = 0u;
            while (extra < budget.focused_extra_units && !any_budget_exhausted()) {
                const auto head = mailbox_.InspectReadyHead(*focused_session_);
                if (!head.has_value() || !head->has_ready) {
                    break;
                }
                const auto outcome = dispatch_one(idx, false);
                if (outcome != events::DeliveryOutcome::Applied &&
                    outcome != events::DeliveryOutcome::FailedHandler) {
                    break;
                }
                ++extra;
            }
            break;
        }
    }

    cursor_ = (start_idx + 1u) % count;
    out_report.cursor_next = cursor_;

    const std::uint64_t total_turn = elapsed_turn_ns();
    out_report.total_turn_time_ns = total_turn;
    out_report.scheduling_overhead_ns =
        total_turn >= out_report.total_service_time_ns
            ? (total_turn - out_report.total_service_time_ns)
            : 0u;

    telemetry_.total_turn_time_ns += total_turn;
    telemetry_.total_scheduling_overhead_ns += out_report.scheduling_overhead_ns;
    ++telemetry_.total_turns;
}

}  // namespace single_window::core::scheduling
