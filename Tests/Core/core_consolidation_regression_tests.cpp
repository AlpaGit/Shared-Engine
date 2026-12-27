#include <atomic>
#include <cstdlib>
#include <iostream>
#include <new>
#include <thread>
#include <vector>

#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Scheduling/SessionScheduler.h"
#include "Runtime/Core/Sessions/HostFeatureConfig.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

namespace {

std::atomic<bool> g_count_allocations{false};
std::atomic<std::uint64_t> g_allocation_count{0};

}  // namespace

void* operator new(std::size_t size) {
    if (g_count_allocations.load(std::memory_order_relaxed)) {
        g_allocation_count.fetch_add(1, std::memory_order_relaxed);
    }
    void* ptr = std::malloc(size == 0 ? 1 : size);
    if (ptr == nullptr) {
        throw std::bad_alloc();
    }
    return ptr;
}

void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }

namespace {

using namespace single_window::core::events;
using namespace single_window::core::sessions;

#define REQUIRE(cond)                                                                             \
    do {                                                                                          \
        if (!(cond)) {                                                                            \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n";          \
            std::exit(1);                                                                         \
        }                                                                                         \
    } while (0)

void TestP1SessionMonopolizationBounded() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
    const OpenResult open_b = registry.BeginOpen(OwnerTag{2});
    REQUIRE(open_a.Succeeded() && open_b.Succeeded());
    REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);
    REQUIRE(registry.Publish(open_b.key) == TransitionStatus::Applied);

    auto enqueue_tag = [&](SessionKey target, std::uint64_t tag) {
        EventEnvelope env{};
        env.target = target;
        env.payload_tag = tag;
        return mailbox.Enqueue(std::move(env)).Accepted();
    };

    REQUIRE(enqueue_tag(open_a.key, 1));
    REQUIRE(enqueue_tag(open_b.key, 1));

    int a_count = 0;
    int b_count = 0;
    int a_before_first_b = -1;

    // Continuous producer on A re-enqueues on every handled event; B has 1 event waiting.
    // Bounded round-robin must serve B immediately on the first round and respect max_total_events.
    const std::size_t processed = mailbox.DeliverRoundRobin(16, 1, [&](const EventEnvelope& env) {
        if (env.target == open_a.key) {
            ++a_count;
            if (a_count < 10000) {
                (void)enqueue_tag(open_a.key, static_cast<std::uint64_t>(a_count + 1));
            }
        } else if (env.target == open_b.key) {
            if (a_before_first_b < 0) {
                a_before_first_b = a_count;
            }
            ++b_count;
        }
        return true;
    });

    REQUIRE(processed == 16);
    REQUIRE(b_count == 1);
    REQUIRE(a_before_first_b >= 0 && a_before_first_b <= 1);

    // Also verify DrainAllReady itself is bounded and fair (never processes 10,000 of A before B).
    REQUIRE(enqueue_tag(open_b.key, 2));
    int drain_a_before_b = -1;
    int drain_a = 0;
    int drain_b = 0;
    const auto drained = mailbox.DrainAllReady(
        [&](const EventEnvelope& env) {
            if (env.target == open_a.key) {
                ++drain_a;
                if (drain_a < 10000) {
                    (void)enqueue_tag(open_a.key, static_cast<std::uint64_t>(drain_a + 100));
                }
            } else if (env.target == open_b.key) {
                if (drain_a_before_b < 0) {
                    drain_a_before_b = drain_a;
                }
                ++drain_b;
            }
            return true;
        },
        32,
        1);
    REQUIRE(drained.size() == 32);
    REQUIRE(drain_b == 1);
    REQUIRE(drain_a_before_b >= 0 && drain_a_before_b <= 1);

    // DeliverUpTo enforces a strict cap for one session.
    const std::size_t up_to = mailbox.DeliverUpTo(open_a.key, 5, [&](const EventEnvelope&) {
        (void)enqueue_tag(open_a.key, 999);
        return true;
    });
    REQUIRE(up_to == 5);

    registry.BeginHostShutdown();
    REQUIRE(registry.CanCompleteHostShutdown());
    REQUIRE(mailbox.HostAccounting().IsDrained());
}

void TestP1SaturatedReorderQueueDoesNotDeadlock() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry, SessionMailboxConfig{2, 64});

    const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
    REQUIRE(open_a.Succeeded());
    REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);

    int restitutions = 0;
    auto make_seq = [&](std::uint64_t seq) {
        EventEnvelope env{};
        env.target = open_a.key;
        env.order = EventOrder{SourceId{1}, seq, seq};
        env.payload_tag = seq;
        env.restitution = PayloadRestitution([&restitutions]() {
            ++restitutions;
            return true;
        });
        return env;
    };

    // Capacity = 2: seq 2 is buffered (waiting_for_order = 1), seq 3 must be rejected to keep
    // 1 slot reserved for head-of-line seq 1.
    REQUIRE(mailbox.Enqueue(make_seq(2)).Accepted());
    const EnqueueResult r3 = mailbox.Enqueue(make_seq(3));
    REQUIRE(r3.status == EnqueueStatus::RejectedQueueFull);
    REQUIRE(r3.restitution_invoked && r3.restitution_succeeded);

    // Now seq 1 MUST be accepted and immediately unblock [1, 2].
    REQUIRE(mailbox.Enqueue(make_seq(1)).Accepted());

    std::vector<std::uint64_t> delivered;
    const std::size_t count = mailbox.DeliverUpTo(open_a.key, 8, [&](const EventEnvelope& env) {
        delivered.push_back(env.payload_tag);
        return true;
    });
    REQUIRE(count == 2);
    REQUIRE(delivered.size() == 2 && delivered[0] == 1 && delivered[1] == 2);
    REQUIRE(restitutions == 3);
    REQUIRE(mailbox.HostAccounting().IsDrained());

    // Edge case: capacity = 1 must reject out-of-order seq 2 and still accept seq 1.
    SessionRegistry reg1(HostIncarnation{2});
    SessionMailbox mb1(reg1, SessionMailboxConfig{1, 64});
    const OpenResult s1 = reg1.BeginOpen(OwnerTag{1});
    REQUIRE(s1.Succeeded() && reg1.Publish(s1.key) == TransitionStatus::Applied);

    int rest_cap1 = 0;
    EventEnvelope ooo{};
    ooo.target = s1.key;
    ooo.order = EventOrder{SourceId{1}, 2, 2};
    ooo.restitution = PayloadRestitution([&rest_cap1]() {
        ++rest_cap1;
        return true;
    });
    REQUIRE(mb1.Enqueue(std::move(ooo)).status == EnqueueStatus::RejectedQueueFull);
    REQUIRE(rest_cap1 == 1);

    EventEnvelope hol{};
    hol.target = s1.key;
    hol.order = EventOrder{SourceId{1}, 1, 1};
    hol.restitution = PayloadRestitution([&rest_cap1]() {
        ++rest_cap1;
        return true;
    });
    REQUIRE(mb1.Enqueue(std::move(hol)).Accepted());
    REQUIRE(mb1.DeliverOne(s1.key, [](const EventEnvelope&) { return true; }).outcome ==
            DeliveryOutcome::Applied);
    REQUIRE(rest_cap1 == 2);
    REQUIRE(mb1.HostAccounting().IsDrained());
}

void TestP1CoordinatedHostClosureDrainsMailboxRestitutions() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
    REQUIRE(open_a.Succeeded());
    REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);

    int restitution_runs = 0;
    EventEnvelope env{};
    env.target = open_a.key;
    env.payload_tag = 42;
    env.restitution = PayloadRestitution([&restitution_runs]() {
        ++restitution_runs;
        return true;
    });
    REQUIRE(mailbox.Enqueue(std::move(env)).Accepted());

    // Calling BeginHostShutdown alone MUST coordinate with SessionMailbox so pending
    // envelopes are cancelled and their restitutions executed before CanCompleteHostShutdown is true.
    registry.BeginHostShutdown();
    REQUIRE(registry.CanCompleteHostShutdown());
    REQUIRE(!registry.HasIncompleteShutdown());
    REQUIRE(restitution_runs == 1);
    REQUIRE(mailbox.HostAccounting().IsDrained());
    REQUIRE(mailbox.HostAccounting().cancelled == 1);

    // Also verify mid-delivery closure: physical closure is NOT reported while a callback is on stack.
    SessionRegistry reg2(HostIncarnation{2});
    SessionMailbox mb2(reg2);
    const OpenResult s2 = reg2.BeginOpen(OwnerTag{1});
    REQUIRE(s2.Succeeded() && reg2.Publish(s2.key) == TransitionStatus::Applied);

    int rest_mid[2] = {0, 0};
    for (int i = 0; i < 2; ++i) {
        EventEnvelope e{};
        e.target = s2.key;
        e.payload_tag = static_cast<std::uint64_t>(i + 1);
        e.restitution = PayloadRestitution([&rest_mid, i]() {
            ++rest_mid[i];
            return true;
        });
        REQUIRE(mb2.Enqueue(std::move(e)).Accepted());
    }

    bool checked_in_handler = false;
    const DeliveryResult dr = mb2.DeliverOne(s2.key, [&](const EventEnvelope&) {
        reg2.BeginHostShutdown();
        // While handler 1 is still executing, host cannot be destroyed yet,
        // even though queued event 2 was already cancelled and restored.
        REQUIRE(!reg2.CanCompleteHostShutdown());
        REQUIRE(!reg2.IsPhysicallyClosed(s2.key));
        REQUIRE(rest_mid[1] == 1);
        REQUIRE(rest_mid[0] == 0);
        checked_in_handler = true;
        return true;
    });
    REQUIRE(checked_in_handler);
    REQUIRE(dr.outcome == DeliveryOutcome::Applied);
    REQUIRE(rest_mid[0] == 1 && rest_mid[1] == 1);
    REQUIRE(reg2.IsPhysicallyClosed(s2.key));
    REQUIRE(reg2.CanCompleteHostShutdown());
}

void TestP2EmptyHandlerExplicitlyRejectedWithoutDroppingEvent() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
    REQUIRE(open_a.Succeeded());
    REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);

    int restitutions = 0;
    EventEnvelope env{};
    env.target = open_a.key;
    env.payload_tag = 7;
    env.restitution = PayloadRestitution([&restitutions]() {
        ++restitutions;
        return true;
    });
    REQUIRE(mailbox.Enqueue(std::move(env)).Accepted());

    DeliveryHandler empty_handler{};
    const DeliveryResult dr = mailbox.DeliverOne(open_a.key, empty_handler);
    REQUIRE(dr.outcome == DeliveryOutcome::RejectedMissingHandler);

    DeliveryResult last{};
    REQUIRE(mailbox.DeliverUpTo(open_a.key, 4, empty_handler, &last) == 0);
    REQUIRE(last.outcome == DeliveryOutcome::RejectedMissingHandler);

    REQUIRE(mailbox.DeliverRoundRobin(4, 1, empty_handler, &last) == 0);
    REQUIRE(last.outcome == DeliveryOutcome::RejectedMissingHandler);

    // Event was NOT lost or prematurely restored.
    REQUIRE(restitutions == 0);
    REQUIRE(mailbox.HostAccounting().queued == 1);
    REQUIRE(mailbox.HostAccounting().processed == 0);

    // Now deliver with a real handler.
    std::uint64_t seen_tag = 0;
    const DeliveryResult ok = mailbox.DeliverOne(open_a.key, [&](const EventEnvelope& e) {
        seen_tag = e.payload_tag;
        return true;
    });
    REQUIRE(ok.outcome == DeliveryOutcome::Applied);
    REQUIRE(seen_tag == 7);
    REQUIRE(restitutions == 1);
    REQUIRE(mailbox.HostAccounting().IsDrained());
}

void TestExplicitThreadingContractRejectsOffThreadCalls() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    REQUIRE(registry.IsOnOwnerThread());
    REQUIRE(mailbox.IsOnOwnerThread());

    const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
    REQUIRE(open_a.Succeeded());
    REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);

    OpenStatus off_open = OpenStatus::Opened;
    TransitionStatus off_publish = TransitionStatus::Applied;
    CloseStatus off_close = CloseStatus::ClosedPhysically;
    EnqueueResult off_enq{};
    DeliveryResult off_deliver{};
    bool off_thread_flag = true;
    int off_restitution = 0;

    std::thread worker([&]() {
        off_thread_flag = registry.IsOnOwnerThread() || mailbox.IsOnOwnerThread();
        off_open = registry.BeginOpen(OwnerTag{2}).status;
        off_publish = registry.Publish(open_a.key);
        off_close = registry.Close(open_a.key);

        EventEnvelope env{};
        env.target = open_a.key;
        env.payload_tag = 55;
        env.restitution = PayloadRestitution([&off_restitution]() {
            ++off_restitution;
            return true;
        });
        off_enq = mailbox.Enqueue(std::move(env));
        off_deliver = mailbox.DeliverOne(open_a.key, [](const EventEnvelope&) { return true; });
    });
    worker.join();

    REQUIRE(!off_thread_flag);
    REQUIRE(off_open == OpenStatus::WrongThread);
    REQUIRE(off_publish == TransitionStatus::WrongThread);
    REQUIRE(off_close == CloseStatus::WrongThread);
    REQUIRE(off_enq.status == EnqueueStatus::RejectedWrongThread);
    REQUIRE(off_enq.restitution_invoked && off_enq.restitution_succeeded);
    REQUIRE(off_restitution == 1);
    REQUIRE(off_deliver.outcome == DeliveryOutcome::RejectedWrongThread);

    // Owner thread state remained completely intact and uncorrupted.
    REQUIRE(registry.IsReady(open_a.key));
    REQUIRE(mailbox.HostAccounting().IsDrained());
    registry.BeginHostShutdown();
    REQUIRE(registry.CanCompleteHostShutdown());
}

void TestEnduranceFiveThousandReopensBoundedMemory() {
    constexpr std::size_t kArchiveLimit = 32;
    constexpr std::size_t kCycles = 5000;

    SessionRegistryConfig reg_cfg{};
    reg_cfg.max_archived_closed_sessions = kArchiveLimit;
    SessionRegistry registry(HostIncarnation{1}, reg_cfg);

    SessionMailboxConfig mb_cfg{};
    mb_cfg.max_queued_per_session = 64;
    mb_cfg.max_archived_session_queues = kArchiveLimit;
    SessionMailbox mailbox(registry, mb_cfg);

    std::uint64_t last_generation = 0;
    std::uint64_t active_obligations = 0;

    auto open_owner = [&](OwnerTag owner, std::uint64_t map_rev) -> SessionKey {
        const OpenResult res = registry.BeginOpen(owner);
        REQUIRE(res.Succeeded());
        REQUIRE(res.key.generation.value > last_generation);
        last_generation = res.key.generation.value;

        REQUIRE(registry.AcquireForOpening(
                    res.key,
                    [&active_obligations](ObligationId) {
                        ++active_obligations;
                        return true;
                    },
                    ObligationSpec{[&active_obligations]() {
                        --active_obligations;
                        return ReleaseOutcome::Completed;
                    }}) == AcquireStatus::Acquired);

        REQUIRE(registry.Publish(res.key) == TransitionStatus::Applied);
        REQUIRE(mailbox.SetWorldRevision(res.key, WorldRevision{map_rev, 1}));
        REQUIRE(mailbox.SetEntityIncarnation(res.key, EntityStamp{owner.value, map_rev}));
        return res.key;
    };

    SessionKey key_a = open_owner(OwnerTag{1}, 1);
    SessionKey key_b = open_owner(OwnerTag{2}, 1);
    std::uint64_t next_seq_a = 1;
    std::uint64_t next_seq_b = 1;
    std::uint64_t restitutions_done = 0;

    for (std::size_t cycle = 0; cycle < kCycles; ++cycle) {
        const bool close_a = (cycle % 2 == 0);
        const OwnerTag closing_owner = close_a ? OwnerTag{1} : OwnerTag{2};
        SessionKey& closing_key = close_a ? key_a : key_b;
        const SessionKey& survivor_key = close_a ? key_b : key_a;
        std::uint64_t& survivor_seq = close_a ? next_seq_b : next_seq_a;
        std::uint64_t& closing_seq = close_a ? next_seq_a : next_seq_b;

        // Ordered traffic + pending async event for closing session.
        for (std::uint64_t i = 0; i < 2; ++i) {
            const std::uint64_t seq = survivor_seq++;
            EventEnvelope e{};
            e.target = survivor_key;
            e.order = EventOrder{SourceId{1}, seq, seq};
            e.payload_tag = seq;
            e.restitution = PayloadRestitution([&restitutions_done]() {
                ++restitutions_done;
                return true;
            });
            REQUIRE(mailbox.Enqueue(std::move(e)).Accepted());
        }

        EventEnvelope pending{};
        pending.target = closing_key;
        pending.order = EventOrder{SourceId{2}, 1, 1};
        pending.payload_tag = 99;
        pending.restitution = PayloadRestitution([&restitutions_done]() {
            ++restitutions_done;
            return true;
        });
        REQUIRE(mailbox.Enqueue(std::move(pending)).Accepted());

        // Bounded round-robin delivers survivor traffic (2 events for survivor; closing has 1).
        const std::size_t delivered = mailbox.DeliverUpTo(survivor_key, 2, [](const EventEnvelope&) {
            return true;
        });
        REQUIRE(delivered == 2);

        // Close closing_key (coordinated close drains its pending event automatically) and reopen.
        const SessionKey old_key = closing_key;
        REQUIRE(registry.Close(old_key) == CloseStatus::ClosedPhysically);
        closing_key = open_owner(closing_owner, static_cast<std::uint64_t>(cycle + 2));
        closing_seq = 1;

        // Late envelope for old_key must be rejected and restored once.
        EventEnvelope late{};
        late.target = old_key;
        late.restitution = PayloadRestitution([&restitutions_done]() {
            ++restitutions_done;
            return true;
        });
        const EnqueueResult late_res = mailbox.Enqueue(std::move(late));
        REQUIRE(!late_res.Accepted() && late_res.restitution_invoked);

        // Operational retention stays strictly bounded throughout all 5,000 cycles!
        REQUIRE(registry.TrackedSessionCount() <= kArchiveLimit + 2);
        REQUIRE(mailbox.TrackedQueueCount() <= kArchiveLimit + 2);
        REQUIRE(mailbox.ActiveQueuedSessionCount() <= 2);
    }

    registry.BeginHostShutdown();
    REQUIRE(registry.CanCompleteHostShutdown());
    REQUIRE(active_obligations == 0);
    REQUIRE(registry.TrackedSessionCount() <= kArchiveLimit);
    REQUIRE(mailbox.TrackedQueueCount() <= kArchiveLimit);
    REQUIRE(mailbox.ActiveQueuedSessionCount() == 0);

    // Exact cumulative balances remain preserved even after thousands of prunings.
    const ObligationBalance ob = registry.HostObligationBalance();
    REQUIRE(ob.IsPhysicallyClear());
    REQUIRE(ob.released == kCycles + 2);

    const AccountingSummary acc = mailbox.HostAccounting();
    REQUIRE(acc.IsDrained());
    REQUIRE(acc.restitutions_expected == acc.restitutions_executed);
    REQUIRE(acc.restitutions_executed == restitutions_done);
    REQUIRE(acc.restitutions_failed == 0);
}

void TestHotPathDispatchZeroAllocationsAfterWarmup() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
    const OpenResult open_b = registry.BeginOpen(OwnerTag{2});
    REQUIRE(open_a.Succeeded() && open_b.Succeeded());
    REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);
    REQUIRE(registry.Publish(open_b.key) == TransitionStatus::Applied);

    auto enqueue_batch = [&](std::size_t per_session) {
        for (std::size_t i = 0; i < per_session; ++i) {
            EventEnvelope ea{};
            ea.target = open_a.key;
            ea.payload_tag = i + 1;
            REQUIRE(mailbox.Enqueue(std::move(ea)).Accepted());

            EventEnvelope eb{};
            eb.target = open_b.key;
            eb.payload_tag = i + 1;
            REQUIRE(mailbox.Enqueue(std::move(eb)).Accepted());
        }
    };

    std::uint64_t handled = 0;
    const DeliveryHandler handler = [&handled](const EventEnvelope&) {
        ++handled;
        return true;
    };

    // Warm-up pass initializes reusable scratch vectors and dispatch stack capacity.
    enqueue_batch(8);
    REQUIRE(mailbox.DeliverRoundRobin(16, 1, handler) == 16);
    REQUIRE(handled == 16);

    // Measured hot-path pass: zero heap allocations during DeliverRoundRobin and DeliverUpTo.
    enqueue_batch(16);
    g_allocation_count.store(0, std::memory_order_relaxed);
    g_count_allocations.store(true, std::memory_order_relaxed);

    const std::size_t rr = mailbox.DeliverRoundRobin(20, 1, handler);
    const std::size_t up_a = mailbox.DeliverUpTo(open_a.key, 8, handler);
    const std::size_t up_b = mailbox.DeliverUpTo(open_b.key, 8, handler);

    g_count_allocations.store(false, std::memory_order_relaxed);
    const std::uint64_t allocs = g_allocation_count.load(std::memory_order_relaxed);

    REQUIRE(rr == 20);
    REQUIRE(up_a == 6);
    REQUIRE(up_b == 6);
    REQUIRE(handled == 48);
    REQUIRE(allocs == 0);
    REQUIRE(mailbox.HostAccounting().IsDrained());
}

void TestP1HostShutdownDuringRoundRobinDoesNotCrash() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
    const OpenResult open_b = registry.BeginOpen(OwnerTag{2});
    REQUIRE(open_a.Succeeded() && open_b.Succeeded());
    REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);
    REQUIRE(registry.Publish(open_b.key) == TransitionStatus::Applied);

    int rest_a = 0;
    int rest_b = 0;
    EventEnvelope ea{};
    ea.target = open_a.key;
    ea.payload_tag = 1;
    ea.restitution = PayloadRestitution([&rest_a]() {
        ++rest_a;
        return true;
    });
    EventEnvelope eb{};
    eb.target = open_b.key;
    eb.payload_tag = 2;
    eb.restitution = PayloadRestitution([&rest_b]() {
        ++rest_b;
        return true;
    });
    REQUIRE(mailbox.Enqueue(std::move(ea)).Accepted());
    REQUIRE(mailbox.Enqueue(std::move(eb)).Accepted());

    int b_handled = 0;
    const std::size_t delivered = mailbox.DeliverRoundRobin(4, 1, [&](const EventEnvelope& env) {
        if (env.target == open_a.key) {
            // Triggers OnHostShutdown() -> CancelAll() while DeliverRoundRobin is iterating.
            registry.BeginHostShutdown();
        } else if (env.target == open_b.key) {
            ++b_handled;
        }
        return true;
    });

    REQUIRE(delivered == 1);
    REQUIRE(b_handled == 0);
    REQUIRE(rest_a == 1 && rest_b == 1);
    REQUIRE(registry.CanCompleteHostShutdown());
    REQUIRE(mailbox.HostAccounting().IsDrained());
}

void TestP1CloseInsideHandlerPrunesRegistryOverFiveThousandCycles() {
    constexpr std::size_t kArchiveLimit = 32;
    constexpr std::size_t kCycles = 5000;

    SessionRegistryConfig reg_cfg{};
    reg_cfg.max_archived_closed_sessions = kArchiveLimit;
    SessionRegistry registry(HostIncarnation{1}, reg_cfg);

    SessionMailboxConfig mb_cfg{};
    mb_cfg.max_queued_per_session = 16;
    mb_cfg.max_archived_session_queues = kArchiveLimit;
    SessionMailbox mailbox(registry, mb_cfg);

    for (std::size_t cycle = 0; cycle < kCycles; ++cycle) {
        const OpenResult open = registry.BeginOpen(OwnerTag{1});
        REQUIRE(open.Succeeded());
        REQUIRE(registry.Publish(open.key) == TransitionStatus::Applied);

        EventEnvelope env{};
        env.target = open.key;
        env.payload_tag = cycle + 1;
        REQUIRE(mailbox.Enqueue(std::move(env)).Accepted());

        const DeliveryResult dr = mailbox.DeliverOne(open.key, [&](const EventEnvelope&) {
            REQUIRE(registry.Close(open.key) == CloseStatus::ClosedLogicallyPendingDrain);
            return true;
        });
        REQUIRE(dr.outcome == DeliveryOutcome::Applied);
        REQUIRE(registry.IsPhysicallyClosed(open.key));
    }

    REQUIRE(registry.TrackedSessionCount() <= kArchiveLimit);
    REQUIRE(mailbox.TrackedQueueCount() <= kArchiveLimit);
    REQUIRE(registry.CanCompleteHostShutdown());
    REQUIRE(mailbox.HostAccounting().IsDrained());
}

void TestP1PhysicalClosureBlockedDuringAndAfterFailedRestitution() {
    // Subcase A: During restitution callback itself, physical closure & host shutdown MUST be false.
    {
        SessionRegistry registry(HostIncarnation{1});
        SessionMailbox mailbox(registry);

        const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
        REQUIRE(open_a.Succeeded());
        REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);

        bool observed_can_stop_during_restitution = true;
        bool observed_closed_during_restitution = true;

        EventEnvelope env{};
        env.target = open_a.key;
        env.payload_tag = 1;
        env.restitution = PayloadRestitution([&]() {
            observed_can_stop_during_restitution = registry.CanCompleteHostShutdown();
            observed_closed_during_restitution = registry.IsPhysicallyClosed(open_a.key);
            return true;
        });
        REQUIRE(mailbox.Enqueue(std::move(env)).Accepted());

        const DeliveryResult dr = mailbox.DeliverOne(open_a.key, [&](const EventEnvelope&) {
            registry.BeginHostShutdown();
            return true;
        });
        REQUIRE(dr.outcome == DeliveryOutcome::Applied);
        REQUIRE(!observed_can_stop_during_restitution);
        REQUIRE(!observed_closed_during_restitution);
        REQUIRE(registry.IsPhysicallyClosed(open_a.key));
        REQUIRE(registry.CanCompleteHostShutdown());
    }

    // Subcase B: After a failed restitution, physical closure, owner reuse, and host shutdown MUST stay blocked.
    {
        SessionRegistry registry(HostIncarnation{2});
        SessionMailbox mailbox(registry);

        const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
        REQUIRE(open_a.Succeeded());
        REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);

        EventEnvelope env{};
        env.target = open_a.key;
        env.payload_tag = 2;
        env.restitution = PayloadRestitution([]() { return false; });
        REQUIRE(mailbox.Enqueue(std::move(env)).Accepted());

        const DeliveryResult dr = mailbox.DeliverOne(open_a.key, [&](const EventEnvelope&) {
            REQUIRE(registry.Close(open_a.key) == CloseStatus::ClosedLogicallyPendingDrain);
            return true;
        });
        REQUIRE(dr.outcome == DeliveryOutcome::Applied);
        REQUIRE(dr.restitution_invoked && !dr.restitution_succeeded);
        REQUIRE(!registry.IsPhysicallyClosed(open_a.key));
        REQUIRE(registry.BeginOpen(OwnerTag{1}).status == OpenStatus::OwnerReuseBlocked);
        registry.BeginHostShutdown();
        REQUIRE(!registry.CanCompleteHostShutdown());
        REQUIRE(registry.HasIncompleteShutdown());
    }
}

void TestStaleRejectionRestitutionClosingSessionPrunesOverFiveThousandCycles() {
    constexpr std::size_t kArchiveLimit = 32;
    constexpr std::size_t kCycles = 5000;

    SessionRegistryConfig reg_cfg{};
    reg_cfg.max_archived_closed_sessions = kArchiveLimit;
    SessionRegistry registry(HostIncarnation{1}, reg_cfg);

    SessionMailboxConfig mb_cfg{};
    mb_cfg.max_queued_per_session = 16;
    mb_cfg.max_archived_session_queues = kArchiveLimit;
    SessionMailbox mailbox(registry, mb_cfg);

    for (std::size_t cycle = 0; cycle < kCycles; ++cycle) {
        const OpenResult open = registry.BeginOpen(OwnerTag{1});
        REQUIRE(open.Succeeded());
        REQUIRE(registry.Publish(open.key) == TransitionStatus::Applied);
        REQUIRE(mailbox.SetWorldRevision(open.key, WorldRevision{1, 1}));

        EventEnvelope stale{};
        stale.target = open.key;
        stale.revision_guard.expected_map_revision = 1;
        stale.payload_tag = cycle + 1;
        stale.restitution = PayloadRestitution([&]() {
            REQUIRE(registry.Close(open.key) == CloseStatus::ClosedLogicallyPendingDrain);
            return true;
        });
        REQUIRE(mailbox.Enqueue(std::move(stale)).Accepted());

        // Advance map revision so delivery rejects the envelope as stale and invokes its restitution.
        REQUIRE(mailbox.AdvanceMapRevision(open.key) == 2);

        const DeliveryResult dr = mailbox.DeliverOne(open.key, [](const EventEnvelope&) {
            return true;
        });
        REQUIRE(dr.outcome == DeliveryOutcome::RejectedStaleMapRevision);
        REQUIRE(dr.restitution_invoked && dr.restitution_succeeded);
        REQUIRE(registry.IsPhysicallyClosed(open.key));
    }

    REQUIRE(registry.TrackedSessionCount() <= kArchiveLimit);
    REQUIRE(mailbox.TrackedQueueCount() <= kArchiveLimit);
    REQUIRE(registry.CanCompleteHostShutdown());
    REQUIRE(mailbox.HostAccounting().IsDrained());
}

void TestFailedRestitutionProtectionSurvivesMailboxDestruction() {
    SessionRegistry registry(HostIncarnation{1});
    SessionKey key_a{};

    {
        SessionMailbox mailbox(registry);
        const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
        REQUIRE(open_a.Succeeded());
        REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);
        key_a = open_a.key;

        EventEnvelope env{};
        env.target = key_a;
        env.payload_tag = 1;
        env.restitution = PayloadRestitution([]() { return false; });
        REQUIRE(mailbox.Enqueue(std::move(env)).Accepted());

        const DeliveryResult dr = mailbox.DeliverOne(key_a, [&](const EventEnvelope&) {
            REQUIRE(registry.Close(key_a) == CloseStatus::ClosedLogicallyPendingDrain);
            return true;
        });
        REQUIRE(dr.outcome == DeliveryOutcome::Applied);
        REQUIRE(dr.restitution_invoked && !dr.restitution_succeeded);

        // Before mailbox destruction: closure, reuse, and shutdown are blocked.
        REQUIRE(!registry.IsPhysicallyClosed(key_a));
        REQUIRE(!registry.CanCompleteHostShutdown());
        REQUIRE(registry.BeginOpen(OwnerTag{1}).status == OpenStatus::OwnerReuseBlocked);
    }

    // After mailbox destruction: registry MUST retain the failed-restitution protection!
    REQUIRE(!registry.IsPhysicallyClosed(key_a));
    REQUIRE(!registry.CanCompleteHostShutdown());
    REQUIRE(registry.HasIncompleteShutdown());
    REQUIRE(registry.BeginOpen(OwnerTag{1}).status == OpenStatus::OwnerReuseBlocked);
    registry.BeginHostShutdown();
    REQUIRE(!registry.CanCompleteHostShutdown());
    REQUIRE(registry.HasIncompleteShutdown());
}

void TestMultiWindowParityBackgroundBurstsWithoutStarvationBySessionKey() {
    using namespace single_window::core::scheduling;
    // Mirrors multi-window's background network/work burst pacing strictly by SessionKey
    // (window-independent): 1 foreground + 7 hidden sessions under sustained bursts.
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    SessionScheduler scheduler(mailbox);
    scheduler.Reserve(16u);

    std::vector<SessionKey> keys;
    keys.reserve(8u);
    for (std::uint64_t owner = 1u; owner <= 8u; ++owner) {
        const OpenResult opened = registry.BeginOpen(OwnerTag{owner});
        REQUIRE(opened.Succeeded());
        REQUIRE(registry.Publish(opened.key) == TransitionStatus::Applied);
        keys.push_back(opened.key);
    }
    scheduler.SetFocusedSession(keys[0]);

    std::uint64_t delivered_per_session[8]{};
    WorkBudget budget{};
    budget.max_units_per_turn = 10u;
    budget.max_units_per_session_per_turn = 1u;
    budget.focused_extra_units = 2u;

    for (std::uint64_t turn = 0u; turn < 20u; ++turn) {
        // Flood foreground session (keys[0]) every turn while all 7 background sessions enqueue work.
        for (std::uint64_t f = 0u; f < 6u; ++f) {
            EventEnvelope fg{};
            fg.target = keys[0];
            fg.payload_tag = 1000u + turn * 10u + f;
            REQUIRE(mailbox.Enqueue(std::move(fg)).Accepted());
        }
        for (std::size_t bg = 1u; bg < 8u; ++bg) {
            EventEnvelope ev{};
            ev.target = keys[bg];
            ev.payload_tag = bg * 100u + turn;
            REQUIRE(mailbox.Enqueue(std::move(ev)).Accepted());
        }

        const TurnReport rep = scheduler.RunTurn(
            turn * 16'000'000ull,
            budget,
            [&](const EventEnvelope& e) {
                for (std::size_t i = 0u; i < 8u; ++i) {
                    if (keys[i] == e.target) {
                        ++delivered_per_session[i];
                        return true;
                    }
                }
                return false;
            });
        REQUIRE(rep.status == TurnStatus::Completed);
        REQUIRE(rep.units_dispatched == 10u);
    }

    // Every background session MUST progress every single turn (zero starvation).
    for (std::size_t bg = 1u; bg < 8u; ++bg) {
        REQUIRE(delivered_per_session[bg] == 20u);
    }
    REQUIRE(delivered_per_session[0] == 60u);

    registry.BeginHostShutdown();
    REQUIRE(registry.CanCompleteHostShutdown());
    REQUIRE(mailbox.HostAccounting().IsDrained());
}

void TestMultiWindowParityReusedEntityAndReentrantResumptionsBySessionKey() {
    using namespace single_window::core::scheduling;
    // Mirrors multi-window's reused object/element protection and reentrant drain resumptions,
    // identifying ownership strictly by full SessionKey rather than OS window handle.
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    SessionScheduler scheduler(mailbox);
    scheduler.Reserve(8u);

    const OpenResult open_b = registry.BeginOpen(OwnerTag{2});
    REQUIRE(open_b.Succeeded());
    REQUIRE(registry.Publish(open_b.key) == TransitionStatus::Applied);
    REQUIRE(mailbox.SetWorldRevision(open_b.key, WorldRevision{1, 0}));

    constexpr std::uint64_t kReusedExternalObjectId = 4242u;
    std::uint64_t sibling_deliveries = 0u;
    std::uint64_t reopened_deliveries = 0u;

    for (std::uint64_t cycle = 1u; cycle <= 20u; ++cycle) {
        const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
        REQUIRE(open_a.Succeeded());
        REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);
        REQUIRE(mailbox.SetWorldRevision(open_a.key, WorldRevision{1, 0}));
        REQUIRE(mailbox.SetEntityIncarnation(open_a.key, EntityStamp{kReusedExternalObjectId, 1u}));

        const SessionKey old_a = open_a.key;
        int old_a_restitutions = 0;

        // First event triggers reentrant enqueue to sibling B AND closes old_a mid-callback.
        EventEnvelope trigger{};
        trigger.target = old_a;
        trigger.payload_tag = 1u;
        trigger.revision_guard.expected_entity = EntityStamp{kReusedExternalObjectId, 1u};
        trigger.restitution = PayloadRestitution([&]() {
            ++old_a_restitutions;
            return true;
        });
        REQUIRE(mailbox.Enqueue(std::move(trigger)).Accepted());

        // Second queued event on old_a must be cancelled with restitution on mid-callback close.
        EventEnvelope trailing{};
        trailing.target = old_a;
        trailing.payload_tag = 2u;
        trailing.restitution = PayloadRestitution([&]() {
            ++old_a_restitutions;
            return true;
        });
        REQUIRE(mailbox.Enqueue(std::move(trailing)).Accepted());

        WorkBudget budget{};
        budget.max_units_per_turn = 8u;
        budget.max_units_per_session_per_turn = 4u;

        const TurnReport t1 = scheduler.RunTurn(
            cycle * 1'000'000ull,
            budget,
            [&](const EventEnvelope& e) {
                if (e.target == old_a && e.payload_tag == 1u) {
                    // Reentrant enqueue to sibling B and self-close of old_a.
                    EventEnvelope re_b{};
                    re_b.target = open_b.key;
                    re_b.payload_tag = 700u + cycle;
                    REQUIRE(mailbox.Enqueue(std::move(re_b)).Accepted());
                    REQUIRE(registry.Close(old_a) == CloseStatus::ClosedLogicallyPendingDrain);
                    return true;
                }
                if (e.target == open_b.key) {
                    ++sibling_deliveries;
                    return true;
                }
                return false;
            });
        REQUIRE(t1.status == TurnStatus::Completed);
        REQUIRE(old_a_restitutions == 2);
        REQUIRE(registry.IsPhysicallyClosed(old_a));

        // Reopen owner 1 reusing the exact same external object id and map revision.
        const OpenResult reopen_a = registry.BeginOpen(OwnerTag{1});
        REQUIRE(reopen_a.Succeeded());
        REQUIRE(reopen_a.key != old_a);
        REQUIRE(registry.Publish(reopen_a.key) == TransitionStatus::Applied);
        REQUIRE(mailbox.SetWorldRevision(reopen_a.key, WorldRevision{1, 0}));
        REQUIRE(mailbox.SetEntityIncarnation(reopen_a.key, EntityStamp{kReusedExternalObjectId, 1u}));

        // Late event targeting old_a for the reused object MUST be rejected without disturbing reopen_a.
        int stale_rest = 0;
        EventEnvelope stale{};
        stale.target = old_a;
        stale.payload_tag = 999u;
        stale.revision_guard.expected_entity = EntityStamp{kReusedExternalObjectId, 1u};
        stale.restitution = PayloadRestitution([&]() {
            ++stale_rest;
            return true;
        });
        const EnqueueResult stale_enq = mailbox.Enqueue(std::move(stale));
        REQUIRE(!stale_enq.Accepted());
        REQUIRE(stale_rest == 1);

        // Fresh event targeting reopen_a for the same external object id succeeds cleanly.
        EventEnvelope fresh{};
        fresh.target = reopen_a.key;
        fresh.payload_tag = 500u + cycle;
        fresh.revision_guard.expected_entity = EntityStamp{kReusedExternalObjectId, 1u};
        REQUIRE(mailbox.Enqueue(std::move(fresh)).Accepted());

        const TurnReport t2 = scheduler.RunTurn(
            cycle * 1'000'000ull + 500'000ull,
            budget,
            [&](const EventEnvelope& e) {
                if (e.target == reopen_a.key) {
                    ++reopened_deliveries;
                    return true;
                }
                if (e.target == open_b.key) {
                    ++sibling_deliveries;
                    return true;
                }
                return false;
            });
        REQUIRE(t2.status == TurnStatus::Completed);
        REQUIRE(registry.Close(reopen_a.key) == CloseStatus::ClosedPhysically);
    }

    REQUIRE(sibling_deliveries == 20u);
    REQUIRE(reopened_deliveries == 20u);
    registry.BeginHostShutdown();
    REQUIRE(registry.CanCompleteHostShutdown());
    REQUIRE(mailbox.HostAccounting().IsDrained());
}

void TestHostFeatureConfigIniAndClamping() {
    const HostFeatureConfig defaults{};
    REQUIRE(defaults.enable_multi_session);
    REQUIRE(defaults.enable_animator2d_pacing);
    REQUIRE(defaults.enable_ui_memory_cleanup);
    REQUIRE(defaults.enable_runtime_tuning);
    REQUIRE(defaults.enable_lazy_background_ui);
    REQUIRE(defaults.enable_shared_map_environment);
    REQUIRE(defaults.max_accounts_per_host == 8u);
    REQUIRE(defaults.max_host_shards == 4u);

    const char* ini =
        "[shared-engine]\n"
        "# Comment line\n"
        "optimizations_only = yes  ; disable multi-session window\n"
        "enable_animator2d_pacing = FALSE\n"
        "enable_ui_memory_cleanup = on\n"
        "enable_runtime_tuning = 1\n"
        "enable_lazy_background_ui = off\n"
        "enable_shared_map_environment = 0\n"
        "max_accounts_per_host = 4 # 2x4 sharding\n"
        "max_host_shards = 99\n"
        "unknown_setting = 123\n";
    const HostFeatureConfig parsed = ParseHostFeatureConfigIni(ini);
    REQUIRE(!parsed.enable_multi_session);
    REQUIRE(!parsed.enable_animator2d_pacing);
    REQUIRE(parsed.enable_ui_memory_cleanup);
    REQUIRE(parsed.enable_runtime_tuning);
    REQUIRE(!parsed.enable_lazy_background_ui);
    REQUIRE(!parsed.enable_shared_map_environment);
    REQUIRE(parsed.max_accounts_per_host == 4u);
    REQUIRE(parsed.max_host_shards == kMaxHostShards);

    // Zero or out-of-range values clamp safely, and invalid booleans leave settings untouched.
    HostFeatureConfig clamped = parsed;
    REQUIRE(ApplyHostFeatureSetting(clamped, "max_accounts_per_host", "0"));
    REQUIRE(clamped.max_accounts_per_host == kMinAccountsPerHost);
    REQUIRE(ApplyHostFeatureSetting(clamped, "max_host_shards", "0"));
    REQUIRE(clamped.max_host_shards == kMinHostShards);
    REQUIRE(!ApplyHostFeatureSetting(clamped, "enable_multi_session", "maybe"));
    REQUIRE(!clamped.enable_multi_session);
    REQUIRE(ApplyHostFeatureSetting(clamped, "enable_multi_session", "true"));
    REQUIRE(clamped.enable_multi_session);
}

}  // namespace

int main() {
    TestP1SessionMonopolizationBounded();
    TestP1SaturatedReorderQueueDoesNotDeadlock();
    TestP1CoordinatedHostClosureDrainsMailboxRestitutions();
    TestP2EmptyHandlerExplicitlyRejectedWithoutDroppingEvent();
    TestExplicitThreadingContractRejectsOffThreadCalls();
    TestEnduranceFiveThousandReopensBoundedMemory();
    TestHotPathDispatchZeroAllocationsAfterWarmup();
    TestP1HostShutdownDuringRoundRobinDoesNotCrash();
    TestP1CloseInsideHandlerPrunesRegistryOverFiveThousandCycles();
    TestP1PhysicalClosureBlockedDuringAndAfterFailedRestitution();
    TestStaleRejectionRestitutionClosingSessionPrunesOverFiveThousandCycles();
    TestFailedRestitutionProtectionSurvivesMailboxDestruction();
    TestMultiWindowParityBackgroundBurstsWithoutStarvationBySessionKey();
    TestMultiWindowParityReusedEntityAndReentrantResumptionsBySessionKey();
    TestHostFeatureConfigIniAndClamping();
    std::cout << "PASS: SW-02.1 consolidation regression, zero-alloc, multi-window parity & endurance tests passed (15 scenarios).\n";
    return 0;
}
