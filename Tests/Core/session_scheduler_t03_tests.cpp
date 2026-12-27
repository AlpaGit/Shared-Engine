#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <unordered_set>
#include <vector>

#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Scheduling/SessionScheduler.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

namespace {

using namespace single_window::core::events;
using namespace single_window::core::scheduling;
using namespace single_window::core::sessions;

#define REQUIRE(cond)                                                                             \
    do {                                                                                          \
        if (!(cond)) {                                                                            \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n";          \
            std::exit(1);                                                                         \
        }                                                                                         \
    } while (0)

SessionKey OpenReadySession(SessionRegistry& registry, std::uint64_t owner_id) {
    const OpenResult res = registry.BeginOpen(OwnerTag{owner_id});
    REQUIRE(res.Succeeded());
    REQUIRE(registry.Publish(res.key) == TransitionStatus::Applied);
    return res.key;
}

void TestCursorAndFocusSlot1Across2To8Eligible() {
    for (std::size_t eligible_count = 2; eligible_count <= 8; ++eligible_count) {
        for (std::size_t initial_cursor = 0; initial_cursor < eligible_count; ++initial_cursor) {
            SessionRegistry registry(HostIncarnation{1});
            SessionMailbox mailbox(registry);
            SessionScheduler scheduler(mailbox);

            std::vector<SessionKey> keys;
            keys.reserve(eligible_count);
            for (std::size_t i = 0; i < eligible_count; ++i) {
                keys.push_back(OpenReadySession(registry, i + 1));
            }
            std::sort(keys.begin(), keys.end());

            // Focus in slot 1 (index 0) across every cursor position 0..N-1.
            scheduler.SetFocusedSession(keys[0]);
            scheduler.SetCursor(initial_cursor);

            for (std::size_t i = 0; i < eligible_count; ++i) {
                EventEnvelope env{};
                env.target = keys[i];
                env.order = EventOrder{SourceId{1}, 1, 100};
                env.payload_tag = i + 1;
                env.payload_bytes = 64;
                REQUIRE(mailbox.EnqueueAt(std::move(env), 100).Accepted());
            }

            std::vector<SessionKey> delivered_order;
            std::uint64_t clock_ns = 1000;
            WorkBudget budget{};
            budget.frame_time_budget_ns = 0;
            budget.max_units_per_turn = 0;
            budget.max_units_per_session_per_turn = 1;
            budget.focused_extra_units = 0;

            const TurnReport report = scheduler.RunTurn(
                clock_ns,
                budget,
                [&](const EventEnvelope& env) {
                    delivered_order.push_back(env.target);
                    clock_ns += 50;
                    return true;
                },
                [&]() { return clock_ns; });

            // Every eligible head examined and served exactly once in frozen cursor order.
            REQUIRE(report.eligible_candidates == eligible_count);
            REQUIRE(report.examined_candidates == eligible_count);
            REQUIRE(report.served_candidates == eligible_count);
            REQUIRE(report.units_dispatched == eligible_count);
            REQUIRE(report.deferred.empty());
            REQUIRE(report.cursor_start == initial_cursor);
            REQUIRE(report.cursor_next == (initial_cursor + 1) % eligible_count);
            REQUIRE(scheduler.Cursor() == (initial_cursor + 1) % eligible_count);
            REQUIRE(delivered_order.size() == eligible_count);

            for (std::size_t offset = 0; offset < eligible_count; ++offset) {
                const SessionKey expected = keys[(initial_cursor + offset) % eligible_count];
                REQUIRE(delivered_order[offset] == expected);
                REQUIRE(report.visit_order[offset] == expected);
            }
            REQUIRE(mailbox.HostAccounting().IsDrained());
        }
    }
}

void TestContinuousProducerAndSevenBackgroundBurstReturnsToBaseline() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    SessionScheduler scheduler(mailbox);

    std::vector<SessionKey> keys;
    for (std::size_t i = 0; i < 8; ++i) {
        keys.push_back(OpenReadySession(registry, i + 1));
    }
    std::sort(keys.begin(), keys.end());
    scheduler.SetFocusedSession(keys[0]);

    // Continuous producer on session 0 + simultaneous burst on all 7 background sessions.
    for (std::uint64_t seq = 1; seq <= 24; ++seq) {
        EventEnvelope env{};
        env.target = keys[0];
        env.order = EventOrder{SourceId{1}, seq, seq * 10};
        env.payload_tag = seq;
        env.payload_bytes = 128;
        REQUIRE(mailbox.EnqueueAt(std::move(env), seq * 10).Accepted());
    }
    for (std::size_t bg = 1; bg < 8; ++bg) {
        for (std::uint64_t seq = 1; seq <= 6; ++seq) {
            EventEnvelope env{};
            env.target = keys[bg];
            env.order = EventOrder{SourceId{1}, seq, seq * 10};
            env.payload_tag = bg * 100 + seq;
            env.payload_bytes = 128;
            REQUIRE(mailbox.EnqueueAt(std::move(env), seq * 10).Accepted());
        }
    }

    std::uint64_t clock_ns = 1000;
    WorkBudget budget{};
    budget.max_units_per_turn = 10;
    budget.max_units_per_session_per_turn = 1;
    budget.focused_extra_units = 2;

    std::vector<std::size_t> served_per_session(8, 0);
    // First turn must serve ALL 7 background sessions before giving bounded focus extras.
    const TurnReport first = scheduler.RunTurn(
        clock_ns,
        budget,
        [&](const EventEnvelope& env) {
            for (std::size_t i = 0; i < 8; ++i) {
                if (env.target == keys[i]) {
                    ++served_per_session[i];
                }
            }
            clock_ns += 100;
            return true;
        },
        [&]() { return clock_ns; });

    REQUIRE(first.served_candidates == 8);
    for (std::size_t bg = 1; bg < 8; ++bg) {
        REQUIRE(served_per_session[bg] == 1);
    }
    REQUIRE(served_per_session[0] == 3);  // 1 fair turn + 2 bounded focus extras.

    // Drain to completion and confirm full return to baseline stock.
    int safety = 0;
    while (mailbox.HostAccounting().queued > 0 && safety < 100) {
        scheduler.RunTurn(
            clock_ns,
            budget,
            [&](const EventEnvelope& env) {
                for (std::size_t i = 0; i < 8; ++i) {
                    if (env.target == keys[i]) {
                        ++served_per_session[i];
                    }
                }
                clock_ns += 100;
                return true;
            },
            [&]() { return clock_ns; });
        ++safety;
    }

    REQUIRE(served_per_session[0] == 24);
    for (std::size_t bg = 1; bg < 8; ++bg) {
        REQUIRE(served_per_session[bg] == 6);
    }
    const AccountingSummary acc = mailbox.HostAccounting();
    REQUIRE(acc.IsDrained());
    REQUIRE(acc.proposed == 66 && acc.accepted == 66 && acc.processed == 66);
    const QueueMetrics metrics = mailbox.HostMetrics();
    REQUIRE(metrics.queued_units == 0 && metrics.queued_bytes == 0);
    REQUIRE(metrics.accepted_bytes == 66u * 128u && metrics.processed_bytes == 66u * 128u);
    REQUIRE(metrics.peak_queued_units == 66u && metrics.peak_queued_bytes == 66u * 128u);
}

void TestDeadlineBehindPredecessorNeverOvertakesSequence() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    SessionScheduler scheduler(mailbox);

    const SessionKey a = OpenReadySession(registry, 1);
    const SessionKey b = OpenReadySession(registry, 2);

    // Session A has normal work without deadline.
    EventEnvelope a1{};
    a1.target = a;
    a1.order = EventOrder{SourceId{1}, 1, 100};
    a1.payload_tag = 101;
    REQUIRE(mailbox.EnqueueAt(std::move(a1), 100).Accepted());

    // Session B has seq 1 (predecessor, no deadline) followed by seq 2 (due deadline at 1000 ns).
    EventEnvelope b1{};
    b1.target = b;
    b1.order = EventOrder{SourceId{1}, 1, 100};
    b1.payload_tag = 201;
    REQUIRE(mailbox.EnqueueAt(std::move(b1), 100).Accepted());

    EventEnvelope b2{};
    b2.target = b;
    b2.order = EventOrder{SourceId{1}, 2, 110};
    b2.payload_tag = 202;
    b2.deadline_ns = 1000;
    REQUIRE(mailbox.EnqueueAt(std::move(b2), 110).Accepted());

    // Start cursor on A (0), yet B has a due deadline behind its predecessor b1.
    scheduler.SetCursor(0);
    std::vector<std::uint64_t> tags;
    std::uint64_t clock_ns = 900;
    WorkBudget budget{};
    budget.deadline_lookahead_ns = 200;
    budget.max_units_per_turn = 4;
    budget.max_units_per_session_per_turn = 1;

    const TurnReport report = scheduler.RunTurn(
        clock_ns,
        budget,
        [&](const EventEnvelope& env) {
            tags.push_back(env.payload_tag);
            clock_ns += 20;
            return true;
        },
        [&]() { return clock_ns; });

    // B's predecessor (201) runs BEFORE B's deadline (202), both before A's non-deadline (101).
    REQUIRE(tags.size() == 3);
    REQUIRE(tags[0] == 201);
    REQUIRE(tags[1] == 202);
    REQUIRE(tags[2] == 101);
    REQUIRE(report.predecessors_dispatched_for_deadline == 1);
    REQUIRE(report.deadline_units_dispatched == 1);
    REQUIRE(report.missed_deadlines == 0);
}

void TestOversizedIndivisibleUnitAndNewArrivalsMidDrain() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    SessionScheduler scheduler(mailbox);

    const SessionKey a = OpenReadySession(registry, 1);
    const SessionKey b = OpenReadySession(registry, 2);
    const SessionKey c = OpenReadySession(registry, 3);

    for (SessionKey k : {a, b}) {
        EventEnvelope env{};
        env.target = k;
        env.order = EventOrder{SourceId{1}, 1, 100};
        env.payload_tag = k.id.value;
        env.payload_bytes = 32;
        REQUIRE(mailbox.EnqueueAt(std::move(env), 100).Accepted());
    }

    std::uint64_t clock_ns = 1000;
    WorkBudget budget{};
    budget.frame_time_budget_ns = 500;
    budget.max_indivisible_unit_ns = 500;
    budget.max_units_per_session_per_turn = 1;

    std::vector<SessionKey> turn1_targets;
    const TurnReport r1 = scheduler.RunTurn(
        clock_ns,
        budget,
        [&](const EventEnvelope& env) {
            turn1_targets.push_back(env.target);
            // Enqueue new work for C during drain AND simulate an oversized 800 ns unit on A.
            if (env.target == a) {
                EventEnvelope late_c{};
                late_c.target = c;
                late_c.order = EventOrder{SourceId{1}, 1, clock_ns};
                late_c.payload_tag = 3;
                late_c.payload_bytes = 32;
                REQUIRE(mailbox.EnqueueAt(std::move(late_c), clock_ns).Accepted());
                clock_ns += 800;
            } else {
                clock_ns += 100;
            }
            return true;
        },
        [&]() { return clock_ns; });

    // Oversized unit completes atomically, B is explicitly deferred for TimeBudgetExhausted,
    // and newly arrived C did NOT mutate the frozen turn1 candidate list.
    REQUIRE(turn1_targets.size() == 1 && turn1_targets[0] == a);
    REQUIRE(r1.eligible_candidates == 2);
    REQUIRE(r1.oversized_units == 1);
    REQUIRE(r1.longest_unit_ns == 800);
    REQUIRE(r1.deferred.size() == 1 && r1.deferred[0].session == b &&
            r1.deferred[0].reason == DeferralReason::TimeBudgetExhausted);

    // Next turn serves both B and C cleanly.
    std::vector<SessionKey> turn2_targets;
    const TurnReport r2 = scheduler.RunTurn(
        clock_ns,
        budget,
        [&](const EventEnvelope& env) {
            turn2_targets.push_back(env.target);
            clock_ns += 100;
            return true;
        },
        [&]() { return clock_ns; });

    REQUIRE(turn2_targets.size() == 2);
    REQUIRE(r2.eligible_candidates == 2);
    REQUIRE(r2.deferred.empty());
    REQUIRE(mailbox.HostAccounting().IsDrained());
}

void TestMissingPredecessorDoesNotBlockOtherSessions() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    SessionScheduler scheduler(mailbox);

    const SessionKey a = OpenReadySession(registry, 1);
    const SessionKey b = OpenReadySession(registry, 2);

    // A has seq 2 only (missing predecessor seq 1). B has ready seq 1.
    EventEnvelope a2{};
    a2.target = a;
    a2.order = EventOrder{SourceId{1}, 2, 100};
    a2.payload_tag = 12;
    a2.payload_bytes = 50;
    REQUIRE(mailbox.EnqueueAt(std::move(a2), 100).Accepted());

    EventEnvelope b1{};
    b1.target = b;
    b1.order = EventOrder{SourceId{1}, 1, 100};
    b1.payload_tag = 21;
    b1.payload_bytes = 50;
    REQUIRE(mailbox.EnqueueAt(std::move(b1), 100).Accepted());

    const auto a_metrics_before = mailbox.SessionMetrics(a);
    REQUIRE(a_metrics_before.has_value() && a_metrics_before->waiting_for_order_units == 1 &&
            a_metrics_before->waiting_for_order_bytes == 50);

    std::vector<std::uint64_t> applied;
    const TurnReport r1 = scheduler.RunTurn(
        500,
        WorkBudget{},
        [&](const EventEnvelope& env) {
            applied.push_back(env.payload_tag);
            return true;
        });

    REQUIRE(r1.waiting_for_order_sessions == 1);
    REQUIRE(r1.deferred.size() == 1 && r1.deferred[0].session == a &&
            r1.deferred[0].reason == DeferralReason::WaitingForPredecessor);
    REQUIRE(applied.size() == 1 && applied[0] == 21);

    // Cancel missing predecessor seq 1 -> seq 2 becomes ready immediately.
    REQUIRE(mailbox.CancelSequence(a, SourceId{1}, 1));
    const TurnReport r2 = scheduler.RunTurn(
        600,
        WorkBudget{},
        [&](const EventEnvelope& env) {
            applied.push_back(env.payload_tag);
            return true;
        });

    REQUIRE(r2.units_dispatched == 1);
    REQUIRE(applied.size() == 2 && applied[1] == 12);
    REQUIRE(mailbox.HostAccounting().IsDrained());
    REQUIRE(mailbox.HostMetrics().waiting_for_order_bytes == 0);
}

void TestByteBoundsReplaceableProjectionsAndUnrecoverableOverloadFault() {
    SessionMailboxConfig cfg{};
    cfg.max_queued_per_session = 4;
    cfg.max_queued_bytes_per_session = 256;
    cfg.reorder_reserved_headroom_bytes = 64;
    cfg.fault_session_on_business_saturation = true;

    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry, cfg);

    const SessionKey a = OpenReadySession(registry, 1);
    const SessionKey b = OpenReadySession(registry, 2);

    // Replaceable non-business projection supersedes older queued projection cleanly.
    int replaced_restitutions = 0;
    for (int i = 1; i <= 3; ++i) {
        EventEnvelope proj{};
        proj.target = a;
        proj.category = EventCategory::PresentationProjection;
        proj.order = EventOrder{SourceId{2}, 0, static_cast<std::uint64_t>(i * 10)};
        proj.ordering_authority = OrderingAuthority::SchedulerPlanned;
        proj.replaceable_projection = true;
        proj.projection_key = 42;
        proj.payload_tag = static_cast<std::uint64_t>(i);
        proj.payload_bytes = 64;
        proj.restitution = PayloadRestitution([&]() {
            ++replaced_restitutions;
            return true;
        });
        REQUIRE(mailbox.EnqueueAt(std::move(proj), static_cast<std::uint64_t>(i * 10)).Accepted());
    }
    REQUIRE(replaced_restitutions == 2);
    const auto a_acc = mailbox.SessionAccounting(a);
    REQUIRE(a_acc.has_value() && a_acc->IsBalanced() && a_acc->replaced == 2 && a_acc->queued == 1);

    // Business event illegally flagged replaceable_projection must be rejected observably.
    int invalid_rep_rest = 0;
    EventEnvelope bad_rep{};
    bad_rep.target = a;
    bad_rep.order = EventOrder{SourceId{1}, 1, 50};
    bad_rep.ordering_authority = OrderingAuthority::ClientGuaranteed;
    bad_rep.replaceable_projection = true;
    bad_rep.projection_key = 42;
    bad_rep.restitution = PayloadRestitution([&]() {
        ++invalid_rep_rest;
        return true;
    });
    const EnqueueResult bad_res = mailbox.EnqueueAt(std::move(bad_rep), 50);
    REQUIRE(bad_res.status == EnqueueStatus::RejectedInvalidReplacement && invalid_rep_rest == 1);

    // Out-of-order byte headroom reserves space so head-of-line seq 1 still fits.
    // Current queued_bytes on A is 64 (1 projection). Reorder limit = 256 - 64 = 192.
    EventEnvelope a_seq2{};
    a_seq2.target = a;
    a_seq2.order = EventOrder{SourceId{1}, 2, 60};
    a_seq2.payload_bytes = 128;  // 64 + 128 = 192 <= 192 -> accepted
    REQUIRE(mailbox.EnqueueAt(std::move(a_seq2), 60).Accepted());

    // Head-of-line seq 1 (64 bytes) still fits inside the reserved 64-byte headroom!
    EventEnvelope a_seq1{};
    a_seq1.target = a;
    a_seq1.order = EventOrder{SourceId{1}, 1, 70};
    a_seq1.payload_bytes = 64;  // 192 + 64 = 256 <= 256 -> accepted
    REQUIRE(mailbox.EnqueueAt(std::move(a_seq1), 70).Accepted());

    // Unrecoverable business byte saturation faults A observably while leaving B healthy!
    int sat_restitution = 0;
    EventEnvelope overflow{};
    overflow.target = a;
    overflow.order = EventOrder{SourceId{1}, 3, 80};
    overflow.payload_bytes = 64;
    overflow.restitution = PayloadRestitution([&]() {
        ++sat_restitution;
        return true;
    });
    const EnqueueResult sat_res = mailbox.EnqueueAt(std::move(overflow), 80);
    REQUIRE(sat_res.status == EnqueueStatus::RejectedByteBudgetFull);
    REQUIRE(sat_res.restitution_invoked && sat_restitution == 1);
    REQUIRE(registry.StateOf(a) == SessionState::Faulted);
    REQUIRE(mailbox.HostMetrics().unrecoverable_saturation);
    REQUIRE(registry.IsReady(b));

    // B continues working normally despite A faulting on saturation.
    EventEnvelope b_env{};
    b_env.target = b;
    b_env.order = EventOrder{SourceId{1}, 1, 90};
    b_env.payload_bytes = 32;
    REQUIRE(mailbox.EnqueueAt(std::move(b_env), 90).Accepted());
    REQUIRE(mailbox.DeliverOneAt(b, 100, [](const EventEnvelope&) { return true; }).outcome ==
            DeliveryOutcome::Applied);

    REQUIRE(mailbox.HostAccounting().IsDrained());
    REQUIRE(replaced_restitutions == 3);
}

}  // namespace

int main() {
    TestCursorAndFocusSlot1Across2To8Eligible();
    TestContinuousProducerAndSevenBackgroundBurstReturnsToBaseline();
    TestDeadlineBehindPredecessorNeverOvertakesSequence();
    TestOversizedIndivisibleUnitAndNewArrivalsMidDrain();
    TestMissingPredecessorDoesNotBlockOtherSessions();
    TestByteBoundsReplaceableProjectionsAndUnrecoverableOverloadFault();
    std::cout << "PASS: T03 SessionScheduler and SW-04 bounded queue tests passed.\n";
    return 0;
}
