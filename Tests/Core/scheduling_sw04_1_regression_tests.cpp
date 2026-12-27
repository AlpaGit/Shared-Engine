#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <new>
#include <vector>

#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Scheduling/SessionScheduler.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

namespace {

std::atomic<bool> g_count_allocations{false};
std::atomic<std::uint64_t> g_allocation_count{0};

}  // namespace

void* operator new(std::size_t size) {
    if (g_count_allocations.load(std::memory_order_relaxed)) {
        g_allocation_count.fetch_add(1u, std::memory_order_relaxed);
    }
    void* ptr = std::malloc(size == 0u ? 1u : size);
    if (ptr == nullptr) {
        throw std::bad_alloc();
    }
    return ptr;
}

void operator delete(void* ptr) noexcept {
    std::free(ptr);
}

void operator delete(void* ptr, std::size_t) noexcept {
    std::free(ptr);
}

namespace {

using namespace single_window::core::events;
using namespace single_window::core::scheduling;
using namespace single_window::core::sessions;

int g_failures = 0;

void Expect(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++g_failures;
    }
}

SessionKey OpenReady(SessionRegistry& registry, std::uint64_t owner_id) {
    const OpenResult res = registry.BeginOpen(OwnerTag{owner_id});
    Expect(res.Succeeded(), "OpenReady BeginOpen succeeded");
    Expect(registry.Publish(res.key) == TransitionStatus::Applied, "OpenReady Publish succeeded");
    return res.key;
}

// Regression 1: Budget must account for scheduling overhead elapsed since turn start.
void TestBudgetIncludesSchedulingOverhead() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    SessionScheduler scheduler(mailbox);

    const SessionKey a = OpenReady(registry, 1);
    const SessionKey b = OpenReady(registry, 2);

    for (SessionKey k : {a, b}) {
        EventEnvelope env{};
        env.target = k;
        env.order = EventOrder{SourceId{1}, 1, 10};
        env.payload_tag = k.id.value;
        Expect(mailbox.EnqueueAt(std::move(env), 10).Accepted(), "Enqueue for overhead test");
    }

    // Controlled clock: start_ns = 0, then already at 100 ns before any unit runs
    // (simulating 100 ns of scheduling overhead when frame_time_budget_ns = 50 ns).
    int clock_reads = 0;
    std::uint64_t clock_ns = 0;
    auto controlled_clock = [&]() -> std::uint64_t {
        ++clock_reads;
        if (clock_reads == 1) {
            clock_ns = 0;
        } else if (clock_reads == 2) {
            clock_ns = 100;
        }
        return clock_ns;
    };

    WorkBudget budget{};
    budget.frame_time_budget_ns = 50;
    budget.max_units_per_session_per_turn = 1;

    int executed = 0;
    const TurnReport report = scheduler.RunTurn(
        0,
        budget,
        [&](const EventEnvelope&) {
            ++executed;
            clock_ns += 10;
            return true;
        },
        controlled_clock);

    Expect(executed == 0 && report.units_dispatched == 0,
           "R1: Scheduler must execute 0 units when scheduling overhead already exceeded budget (100 ns >= 50 ns)");
    Expect(report.deferred.size() == 2 &&
               report.deferred[0].reason == DeferralReason::TimeBudgetExhausted &&
               report.deferred[1].reason == DeferralReason::TimeBudgetExhausted,
           "R1: Both candidates must be explicitly deferred for TimeBudgetExhausted");
}

// Regression 2: Business events (e.g. Combat) can NEVER be silently replaced.
void TestBusinessEventCannotBeReplaced() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    const SessionKey a = OpenReady(registry, 1);

    const EventCategory forbidden_categories[] = {
        EventCategory::Lifecycle,
        EventCategory::Network,
        EventCategory::World,
        EventCategory::Combat,
        EventCategory::AsyncResult,
        EventCategory::Preferences,
    };

    for (EventCategory cat : forbidden_categories) {
        int restitutions = 0;
        EventEnvelope env{};
        env.target = a;
        env.category = cat;
        env.order = EventOrder{SourceId{1}, 0, 100};
        env.ordering_authority = OrderingAuthority::SchedulerPlanned;
        env.replaceable_projection = true;
        env.projection_key = 77;
        env.payload_tag = static_cast<std::uint64_t>(cat) + 1;
        env.restitution = PayloadRestitution([&]() {
            ++restitutions;
            return true;
        });

        const EnqueueResult res = mailbox.EnqueueAt(std::move(env), 100);
        Expect(res.status == EnqueueStatus::RejectedInvalidReplacement && restitutions == 1,
               "R3: Core must reject replaceable_projection on any non-presentation business category");
    }

    const auto acc = mailbox.SessionAccounting(a);
    Expect(acc.has_value() && acc->replaced == 0 && acc->accepted == 0 && acc->IsDrained(),
           "R3: Zero business events accepted or replaced when misconfigured as replaceable");
}

// Regression 3: Deadline flood on one session cannot starve other sessions AND
// missed deadlines are evaluated at completion (unit_end_ns > deadline), not start!
void TestDeadlineFairnessAndCompletionCheck() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    SessionScheduler scheduler(mailbox);

    std::vector<SessionKey> keys;
    for (std::size_t i = 0; i < 8; ++i) {
        keys.push_back(OpenReady(registry, i + 1));
    }

    // Session 0 floods 16 due deadlines; sessions 1..7 have normal work.
    for (std::uint64_t seq = 1; seq <= 16; ++seq) {
        EventEnvelope env{};
        env.target = keys[0];
        env.order = EventOrder{SourceId{1}, seq, 100};
        env.deadline_ns = 1000;
        env.payload_tag = seq;
        Expect(mailbox.EnqueueAt(std::move(env), 100).Accepted(), "Enqueue flooded deadline on S0");
    }
    for (std::size_t bg = 1; bg < 8; ++bg) {
        EventEnvelope env{};
        env.target = keys[bg];
        env.order = EventOrder{SourceId{1}, 1, 100};
        env.payload_tag = 1000 + bg;
        Expect(mailbox.EnqueueAt(std::move(env), 100).Accepted(), "Enqueue normal work on background session");
    }

    std::uint64_t clock_ns = 995;  // Starts 5 ns BEFORE deadline=1000, finishes 45 ns AFTER!
    WorkBudget budget{};
    budget.max_units_per_turn = 10;
    budget.max_units_per_session_per_turn = 1;
    budget.deadline_lookahead_ns = 100;

    std::vector<std::size_t> served(8, 0);
    const TurnReport report = scheduler.RunTurn(
        clock_ns,
        budget,
        [&](const EventEnvelope& env) {
            for (std::size_t i = 0; i < 8; ++i) {
                if (env.target == keys[i]) {
                    ++served[i];
                }
            }
            clock_ns += 50;  // Finishes at 1045 > 1000 -> missed deadline!
            return true;
        },
        [&]() { return clock_ns; });

    Expect(report.missed_deadlines >= 1,
           "R4: Operation started at 995 ns and completed at 1045 ns (> 1000 ns deadline) must count as missed");
    std::size_t bg_served = 0;
    for (std::size_t bg = 1; bg < 8; ++bg) {
        if (served[bg] > 0) {
            ++bg_served;
        }
    }
    Expect(bg_served == 7,
           "R4: Deadline flood on S0 must not starve any of the 7 background sessions in the turn");

    // Single-unit check: starts at 995 ns (< 1000 ns deadline), completes at 1045 ns (> 1000 ns).
    {
        SessionRegistry single_reg(HostIncarnation{2});
        SessionMailbox single_mb(single_reg);
        SessionScheduler single_sched(single_mb);
        const SessionKey s = OpenReady(single_reg, 1);

        EventEnvelope env{};
        env.target = s;
        env.order = EventOrder{SourceId{1}, 1, 100};
        env.deadline_ns = 1000;
        Expect(single_mb.EnqueueAt(std::move(env), 100).Accepted(), "Enqueue single deadline check");

        std::uint64_t t = 995;
        WorkBudget b{};
        b.deadline_lookahead_ns = 100;
        const TurnReport r = single_sched.RunTurn(
            t,
            b,
            [&](const EventEnvelope&) {
                t += 50;
                return true;
            },
            [&]() { return t; });
        Expect(r.units_dispatched == 1 && r.deadline_units_dispatched == 1 && r.missed_deadlines == 1,
               "R4-single: Single unit starting before deadline (995) and ending after (1045) must count as missed");
    }

    // Continuous 8-session overload: 8 sessions constantly refilled over 60 turns with S0
    // flooding deadlines and a tight 1,000 ns per-turn budget -> every session makes progress.
    {
        SessionRegistry ov_reg(HostIncarnation{3});
        SessionMailbox ov_mb(ov_reg);
        SessionScheduler ov_sched(ov_mb);
        ov_sched.Reserve(8);

        std::vector<SessionKey> ov_keys;
        std::vector<std::uint64_t> next_seq(8, 1);
        std::vector<std::size_t> ov_served(8, 0);
        for (std::size_t i = 0; i < 8; ++i) {
            ov_keys.push_back(OpenReady(ov_reg, i + 1));
        }

        std::uint64_t now = 10000;
        WorkBudget ov_budget{};
        ov_budget.frame_time_budget_ns = 1000;
        ov_budget.max_units_per_turn = 10;
        ov_budget.max_units_per_session_per_turn = 1;
        ov_budget.deadline_lookahead_ns = 500;

        TurnReport reused_report{};
        reused_report.Reserve(8);
        const DeliveryHandler ov_handler = [&](const EventEnvelope& env) {
            for (std::size_t i = 0; i < 8; ++i) {
                if (env.target == ov_keys[i]) {
                    ++ov_served[i];
                    break;
                }
            }
            now += 100;
            return true;
        };
        const MonotonicClock ov_clock = [&]() { return now; };

        for (int turn = 0; turn < 60; ++turn) {
            for (std::size_t i = 0; i < 8; ++i) {
                for (int k = 0; k < 2; ++k) {
                    EventEnvelope env{};
                    env.target = ov_keys[i];
                    env.category = EventCategory::Combat;
                    env.order = EventOrder{SourceId{1}, next_seq[i]++, now};
                    env.payload_bytes = 64;
                    if (i == 0) {
                        env.deadline_ns = now + 200;
                    }
                    ov_mb.EnqueueAt(std::move(env), now);
                }
            }
            ov_sched.RunTurn(now, ov_budget, ov_handler, reused_report, ov_clock);
            now += 50;
        }

        for (std::size_t i = 0; i < 8; ++i) {
            Expect(ov_served[i] >= 30,
                   "R4-overload: Every one of the 8 concurrent sessions must make sustained progress under continuous overload");
        }
        Expect(ov_mb.HostAccounting().IsBalanced(), "R4-overload: Host accounting remains balanced under continuous overload");
    }

    // Residual R6: 8 sessions (4 urgent A..D + 4 ordinary E..H), budget = 4 units/turn
    // over 32 turns. Ordinary sessions E..H must NOT starve (each must make bounded progress),
    // and unfulfillable deadline saturation must be explicitly flagged.
    {
        SessionRegistry r6_reg(HostIncarnation{4});
        SessionMailbox r6_mb(r6_reg);
        SessionScheduler r6_sched(r6_mb);
        r6_sched.Reserve(8);

        std::vector<SessionKey> r6_keys;
        std::vector<std::uint64_t> r6_seq(8, 1);
        std::vector<std::size_t> r6_served(8, 0);
        for (std::size_t i = 0; i < 8; ++i) {
            r6_keys.push_back(OpenReady(r6_reg, i + 1));
        }

        WorkBudget r6_budget{};
        r6_budget.max_units_per_turn = 4;
        r6_budget.max_units_per_session_per_turn = 1;
        r6_budget.deadline_lookahead_ns = 100;

        TurnReport r6_rep{};
        r6_rep.Reserve(8);
        const DeliveryHandler r6_handler = [&](const EventEnvelope& env) {
            for (std::size_t i = 0; i < 8; ++i) {
                if (env.target == r6_keys[i]) {
                    ++r6_served[i];
                    break;
                }
            }
            return true;
        };

        for (int turn = 0; turn < 32; ++turn) {
            const std::uint64_t now = 1000u + static_cast<std::uint64_t>(turn) * 100u;
            for (std::size_t i = 0; i < 8; ++i) {
                EventEnvelope env{};
                env.target = r6_keys[i];
                env.category = EventCategory::Combat;
                env.order = EventOrder{SourceId{1}, r6_seq[i]++, now};
                env.payload_bytes = 32;
                if (i < 4) {
                    env.deadline_ns = now + 50;
                }
                Expect(r6_mb.EnqueueAt(std::move(env), now).Accepted(), "R6 enqueue");
            }
            r6_sched.RunTurn(now, r6_budget, r6_handler, r6_rep);
        }

        for (std::size_t i = 0; i < 4; ++i) {
            Expect(r6_served[i] == 24, "R6: Urgent sessions A..D must share the 3-unit deadline slice evenly (24 each)");
        }
        for (std::size_t i = 4; i < 8; ++i) {
            Expect(r6_served[i] == 8,
                   "R6: Ordinary sessions E..H must receive balanced bounded progress (8 each, never 0) when 4 urgent sessions match budget=4");
        }
        Expect(r6_rep.deadline_overload && r6_sched.Telemetry().total_deadline_overload_turns == 32,
               "R6: Unfulfillable deadline saturation must be explicitly reported on every overloaded turn");
        Expect(r6_mb.HostAccounting().IsBalanced(), "R6: Host accounting remains balanced");
    }

    // Residual R6b: Extreme budget = 1 unit/turn with 4 urgent + 4 ordinary sessions over 32 turns.
    // Anti-starvation still prevents indefinite starvation of ordinary sessions and flags overload.
    {
        SessionRegistry r6b_reg(HostIncarnation{6});
        SessionMailbox r6b_mb(r6b_reg);
        SessionScheduler r6b_sched(r6b_mb);
        r6b_sched.Reserve(8);

        std::vector<SessionKey> r6b_keys;
        std::vector<std::uint64_t> r6b_seq(8, 1);
        std::vector<std::size_t> r6b_served(8, 0);
        for (std::size_t i = 0; i < 8; ++i) {
            r6b_keys.push_back(OpenReady(r6b_reg, i + 1));
        }

        WorkBudget r6b_budget{};
        r6b_budget.max_units_per_turn = 1;
        r6b_budget.max_units_per_session_per_turn = 1;
        r6b_budget.deadline_lookahead_ns = 100;

        TurnReport r6b_rep{};
        r6b_rep.Reserve(8);
        const DeliveryHandler r6b_handler = [&](const EventEnvelope& env) {
            for (std::size_t i = 0; i < 8; ++i) {
                if (env.target == r6b_keys[i]) {
                    ++r6b_served[i];
                    break;
                }
            }
            return true;
        };

        for (int turn = 0; turn < 32; ++turn) {
            const std::uint64_t now = 2000u + static_cast<std::uint64_t>(turn) * 100u;
            for (std::size_t i = 0; i < 8; ++i) {
                EventEnvelope env{};
                env.target = r6b_keys[i];
                env.category = EventCategory::Combat;
                env.order = EventOrder{SourceId{1}, r6b_seq[i]++, now};
                env.payload_bytes = 32;
                if (i < 4) {
                    env.deadline_ns = now + 50;
                }
                Expect(r6b_mb.EnqueueAt(std::move(env), now).Accepted(), "R6b enqueue");
            }
            r6b_sched.RunTurn(now, r6b_budget, r6b_handler, r6b_rep);
        }

        for (std::size_t i = 0; i < 4; ++i) {
            Expect(r6b_served[i] == 6, "R6b: Urgent sessions A..D share 24/32 turns evenly (6 each)");
        }
        for (std::size_t i = 4; i < 8; ++i) {
            Expect(r6b_served[i] == 2,
                   "R6b: Even at budget=1 unit/turn, ordinary sessions E..H make bounded anti-starvation progress (2 each)");
        }
        Expect(r6b_sched.Telemetry().total_deadline_overload_turns == 32,
               "R6b: Every saturated budget=1 turn reports deadline_overload");
    }

    // Residual R7: Two consecutive events each carrying their own deadline where the second
    // is more urgent (d1=950, d2=900). Both complete past their deadlines -> BOTH missed
    // deadlines must be counted (never masked by predecessor classification).
    {
        SessionRegistry r7_reg(HostIncarnation{5});
        SessionMailbox r7_mb(r7_reg);
        SessionScheduler r7_sched(r7_mb);
        const SessionKey s = OpenReady(r7_reg, 1);

        EventEnvelope e1{};
        e1.target = s;
        e1.category = EventCategory::Combat;
        e1.order = EventOrder{SourceId{1}, 1, 100};
        e1.deadline_ns = 950;
        e1.payload_tag = 1;
        Expect(r7_mb.EnqueueAt(std::move(e1), 100).Accepted(), "R7 enqueue e1");

        EventEnvelope e2{};
        e2.target = s;
        e2.category = EventCategory::Combat;
        e2.order = EventOrder{SourceId{1}, 2, 110};
        e2.deadline_ns = 900;  // More urgent than predecessor e1!
        e2.payload_tag = 2;
        Expect(r7_mb.EnqueueAt(std::move(e2), 110).Accepted(), "R7 enqueue e2");

        std::uint64_t t = 1000;  // Both e1 (950) and e2 (900) are already overdue.
        WorkBudget r7_budget{};
        r7_budget.max_units_per_turn = 4;
        r7_budget.deadline_lookahead_ns = 100;
        const TurnReport r7 = r7_sched.RunTurn(
            t,
            r7_budget,
            [&](const EventEnvelope&) {
                t += 10;
                return true;
            },
            [&]() { return t; });

        Expect(r7.units_dispatched == 2 && r7.deadline_units_dispatched == 2 &&
                   r7.missed_deadlines == 2 && r7.predecessors_dispatched_for_deadline == 1,
               "R7: Predecessor carrying its own missed deadline must count as both predecessor AND missed deadline (2/2)");
    }
}

// Regression 4: Zero heap allocations after warm-up across steady-state RunTurn calls.
void TestZeroHeapAllocationsInSteadyState() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    SessionScheduler scheduler(mailbox);

    std::vector<SessionKey> keys;
    for (std::size_t i = 0; i < 8; ++i) {
        keys.push_back(OpenReady(registry, i + 1));
    }

    // Pre-populate 8 sessions with 40 events each (320 total) BEFORE measuring allocations.
    for (std::size_t i = 0; i < 8; ++i) {
        for (std::uint64_t seq = 1; seq <= 40; ++seq) {
            EventEnvelope env{};
            env.target = keys[i];
            env.order = EventOrder{SourceId{1}, seq, seq * 10};
            env.payload_tag = seq;
            env.payload_bytes = 64;
            Expect(mailbox.EnqueueAt(std::move(env), seq * 10).Accepted(), "Pre-enqueue for zero-alloc");
        }
    }

    WorkBudget budget{};
    budget.max_units_per_turn = 8;
    budget.max_units_per_session_per_turn = 1;

    std::uint64_t delivered = 0;
    const DeliveryHandler handler = [&](const EventEnvelope&) {
        ++delivered;
        return true;
    };

    scheduler.Reserve(8);
    TurnReport reusable_report{};
    reusable_report.Reserve(8);

    // Warm-up turn (pre-sizes internal scratch buffers).
    scheduler.RunTurn(1000, budget, handler, reusable_report);
    Expect(reusable_report.units_dispatched == 8, "Warm-up turn dispatches 8 units");

    // Measure 20 steady-state turns using BOTH the reusable TurnReport overload AND
    // the value-returning overload (inline capacity = 16 -> 0 heap allocations for 8 sessions).
    g_allocation_count.store(0u, std::memory_order_relaxed);
    g_count_allocations.store(true, std::memory_order_relaxed);
    for (int t = 0; t < 10; ++t) {
        scheduler.RunTurn(2000 + static_cast<std::uint64_t>(t) * 100, budget, handler, reusable_report);
    }
    for (int t = 10; t < 20; ++t) {
        const TurnReport r = scheduler.RunTurn(2000 + static_cast<std::uint64_t>(t) * 100, budget, handler);
        (void)r;
    }
    g_count_allocations.store(false, std::memory_order_relaxed);

    const std::uint64_t allocs = g_allocation_count.load(std::memory_order_relaxed);
    Expect(allocs == 0u, "R5: Steady-state RunTurn must perform 0 heap allocations after warm-up");
    Expect(delivered == 168u, "R5: Warm-up + 20 steady-state turns delivered 168 units");
}

void TestLinearScalingOnLargeDeadlineBurst() {
    auto measure_drain_us = [](std::size_t per_session_events) -> double {
        SessionMailboxConfig cfg{};
        cfg.max_queued_per_session = per_session_events + 16;
        cfg.max_queued_bytes_per_session = (per_session_events + 16) * 64;

        SessionRegistry registry(HostIncarnation{1});
        SessionMailbox mailbox(registry, cfg);
        SessionScheduler scheduler(mailbox);

        std::vector<SessionKey> keys;
        for (std::size_t i = 0; i < 8; ++i) {
            keys.push_back(OpenReady(registry, i + 1));
            for (std::uint64_t seq = 1; seq <= per_session_events; ++seq) {
                EventEnvelope env{};
                env.target = keys[i];
                env.order = EventOrder{SourceId{1}, seq, seq};
                env.category = EventCategory::Combat;
                // Put a far-future deadline at the end of the queue to exercise worst-case scan.
                if (seq == per_session_events) {
                    env.deadline_ns = 1000000000ULL;
                }
                env.payload_tag = seq;
                env.payload_bytes = 32;
                Expect(mailbox.EnqueueAt(std::move(env), seq).Accepted(), "Enqueue deadline burst");
            }
        }

        WorkBudget budget{};
        budget.max_units_per_turn = 64;
        budget.max_units_per_session_per_turn = 8;

        Expect(mailbox.HostAccounting().queued == keys.size() * per_session_events,
               "The measured burst must contain every scheduled event");
        const auto t0 = std::chrono::steady_clock::now();
        while (mailbox.HostAccounting().queued > 0) {
            scheduler.RunTurn(100, budget, [](const EventEnvelope&) { return true; });
        }
        const auto t1 = std::chrono::steady_clock::now();
        return std::chrono::duration<double, std::micro>(t1 - t0).count();
    };

    // An eightfold increase in events would cost roughly 64x with a quadratic scan.
    const double us_small = measure_drain_us(250);
    const double us_large = measure_drain_us(2000);
    Expect(us_small > 0.0 && us_large > 0.0, "Both bursts must register on the steady clock");
    const double ratio = us_small > 0.0 ? (us_large / us_small) : 0.0;
    std::cout << "  [Bench 8-session combat burst] 2k events=" << us_small
              << " us, 16k events=" << us_large << " us (8x size ratio=" << ratio << "x)\n";
    Expect(ratio < 20.0,
           "R2: 8x larger 8-session deadline burst must scale near-linearly (ratio < 20x, not O(n^2) ~64x)");
}

// P2.2 Regression: A time-based WorkBudget (frame_time_budget_ns / deadline_time_budget_ns /
// max_indivisible_unit_ns) WITHOUT an explicit MonotonicClock MUST be rejected instead of
// silently dispatching all units with 0 reported turn time. Pure unit-budget mode still works.
void TestTimeBudgetRequiresExplicitClock() {
    SessionRegistry registry(HostIncarnation{99});
    SessionMailbox mailbox(registry);
    SessionScheduler scheduler(mailbox);

    for (unsigned i = 1; i <= 8; ++i) {
        EventEnvelope ev{};
        ev.target = OpenReady(registry, i);
        Expect(mailbox.Enqueue(std::move(ev)).Accepted(), "P2.2 enqueue");
    }

    WorkBudget time_budget{};
    time_budget.frame_time_budget_ns = 50;
    time_budget.max_units_per_session_per_turn = 2;

    std::uint64_t simulated_now = 100;
    auto handler = [&](const EventEnvelope&) {
        simulated_now += 100;
        return true;
    };

    // Without a clock: MUST reject and dispatch 0 units (never run all 8 with 0 reported time).
    const TurnReport rejected = scheduler.RunTurn(100, time_budget, handler);
    Expect(rejected.status == TurnStatus::RejectedMissingClock,
           "P2.2: time budget without clock must report RejectedMissingClock");
    Expect(rejected.units_dispatched == 0u,
           "P2.2: time budget without clock must dispatch zero units");
    Expect(scheduler.Telemetry().rejected_invalid_config_turns == 1u,
           "P2.2: telemetry must count invalid missing-clock turns");
    Expect(mailbox.HostAccounting().queued == 8u,
           "P2.2: rejected turn must leave queued envelopes intact");

    // With an explicit clock: dispatches 1 indivisible unit and counts 100 ns.
    const TurnReport timed = scheduler.RunTurn(100, time_budget, handler, [&]() { return simulated_now; });
    Expect(timed.status == TurnStatus::Completed,
           "P2.2: time budget with clock completes normally");
    Expect(timed.units_dispatched == 1u,
           "P2.2: time budget with clock stops after one 100 ns indivisible unit");
    Expect(timed.total_turn_time_ns == 100u,
           "P2.2: time budget with clock reports actual 100 ns turn time");

    // Explicit unit-count mode (no time dimensions set) works cleanly without a clock.
    WorkBudget unit_budget{};
    unit_budget.max_units_per_turn = 3;
    unit_budget.max_units_per_session_per_turn = 1;
    const TurnReport unit_turn = scheduler.RunTurn(200, unit_budget, handler);
    Expect(unit_turn.status == TurnStatus::Completed,
           "P2.2: pure unit-budget mode completes without a clock");
    Expect(unit_turn.units_dispatched == 3u,
           "P2.2: pure unit-budget mode works without a clock");
    Expect(mailbox.HostAccounting().queued == 4u,
           "P2.2: remaining queued events preserved");

    registry.BeginHostShutdown();
    Expect(mailbox.HostAccounting().IsDrained(), "P2.2: drained on shutdown");
}

}  // namespace

int main() {
    TestBudgetIncludesSchedulingOverhead();
    TestBusinessEventCannotBeReplaced();
    TestDeadlineFairnessAndCompletionCheck();
    TestZeroHeapAllocationsInSteadyState();
    TestLinearScalingOnLargeDeadlineBurst();
    TestTimeBudgetRequiresExplicitClock();

    if (g_failures > 0) {
        std::cerr << "SW-04.1 regressions FAILED with " << g_failures << " failure(s).\n";
        return 1;
    }
    std::cout << "PASS: All SW-04.1 consolidation regression tests and 8-session scaling check passed.\n";
    return 0;
}
