#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <limits>
#include <unordered_map>
#include <vector>

#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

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

void TestCounterOverflowRefusal() {
    constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();

    HostIncarnationSequence host_seq(kMax);
    const auto h1 = host_seq.Next();
    REQUIRE(h1.has_value() && h1->value == kMax);
    REQUIRE(!host_seq.Next().has_value());

    // SessionId overflow refused cleanly.
    SessionRegistry id_overflow_reg(HostIncarnation{1}, SessionRegistryConfig{kMax, 1, 1});
    const OpenResult id_ok = id_overflow_reg.BeginOpen(OwnerTag{1});
    REQUIRE(id_ok.Succeeded() && id_ok.key.id.value == kMax);
    const OpenResult id_fail = id_overflow_reg.BeginOpen(OwnerTag{2});
    REQUIRE(id_fail.status == OpenStatus::SessionIdOverflow);

    // Generation overflow refused cleanly.
    SessionRegistry gen_overflow_reg(HostIncarnation{1}, SessionRegistryConfig{1, kMax, 1});
    const OpenResult gen_ok = gen_overflow_reg.BeginOpen(OwnerTag{1});
    REQUIRE(gen_ok.Succeeded() && gen_ok.key.generation.value == kMax);
    const OpenResult gen_fail = gen_overflow_reg.BeginOpen(OwnerTag{2});
    REQUIRE(gen_fail.status == OpenStatus::GenerationOverflow);

    // ObligationId overflow refused cleanly.
    SessionRegistry ob_overflow_reg(HostIncarnation{1}, SessionRegistryConfig{1, 1, kMax});
    const OpenResult s = ob_overflow_reg.BeginOpen(OwnerTag{1});
    REQUIRE(s.Succeeded());
    const auto ob1 = ob_overflow_reg.ReserveObligation(s.key, ObligationSpec{});
    REQUIRE(ob1.has_value() && ob1->value == kMax);
    const auto ob2 = ob_overflow_reg.ReserveObligation(s.key, ObligationSpec{});
    REQUIRE(!ob2.has_value());
}

void TestTwoSimultaneousOpeningsAndIndependence() {
    SessionRegistry registry(HostIncarnation{1});

    const OpenResult open_a = registry.BeginOpen(OwnerTag{10});
    const OpenResult open_b = registry.BeginOpen(OwnerTag{20});
    REQUIRE(open_a.Succeeded() && open_b.Succeeded());
    REQUIRE(open_a.key != open_b.key);
    REQUIRE(registry.StateOf(open_a.key) == SessionState::Opening);
    REQUIRE(registry.StateOf(open_b.key) == SessionState::Opening);
    REQUIRE(!registry.IsReady(open_a.key));
    REQUIRE(!registry.IsReady(open_b.key));

    int released_a = 0;
    int released_b = 0;

    REQUIRE(registry.AcquireForOpening(
                open_a.key,
                [](ObligationId) { return true; },
                ObligationSpec{[&released_a]() {
                    ++released_a;
                    return ReleaseOutcome::Completed;
                }}) == AcquireStatus::Acquired);

    REQUIRE(registry.AcquireForOpening(
                open_b.key,
                [](ObligationId) { return true; },
                ObligationSpec{[&released_b]() {
                    ++released_b;
                    return ReleaseOutcome::Completed;
                }}) == AcquireStatus::Acquired);

    // Abort A while B continues to Publish unaffected.
    REQUIRE(registry.AbortOpening(open_a.key) == CloseStatus::ClosedPhysically);
    REQUIRE(released_a == 1);
    REQUIRE(released_b == 0);
    REQUIRE(registry.IsPhysicallyClosed(open_a.key));
    REQUIRE(registry.StateOf(open_b.key) == SessionState::Opening);

    REQUIRE(registry.Publish(open_b.key) == TransitionStatus::Applied);
    REQUIRE(registry.IsReady(open_b.key));

    // Reopening A yields a strictly greater generation and leaves B untouched.
    const OpenResult reopen_a = registry.BeginOpen(OwnerTag{10});
    REQUIRE(reopen_a.Succeeded());
    REQUIRE(reopen_a.key.generation.value > open_a.key.generation.value);
    REQUIRE(registry.Publish(reopen_a.key) == TransitionStatus::Applied);
    REQUIRE(registry.IsReady(reopen_a.key));
    REQUIRE(registry.IsReady(open_b.key));

    registry.BeginHostShutdown();
    REQUIRE(released_b == 1);
    REQUIRE(registry.CanCompleteHostShutdown());
    REQUIRE(registry.HostObligationBalance().IsPhysicallyClear());
}

void TestPartialPublicationAndErrorAtEachAcquisitionStep() {
    constexpr int kSteps = 4;
    for (int failing_step = 1; failing_step <= kSteps; ++failing_step) {
        SessionRegistry registry(HostIncarnation{1});
        const OpenResult open = registry.BeginOpen(OwnerTag{1});
        REQUIRE(open.Succeeded());

        std::vector<int> rollback_order;
        for (int step = 1; step <= kSteps; ++step) {
            const AcquireStatus st = registry.AcquireForOpening(
                open.key,
                [step, failing_step](ObligationId) { return step != failing_step; },
                ObligationSpec{[&rollback_order, step]() {
                    rollback_order.push_back(step);
                    return ReleaseOutcome::Completed;
                }});

            if (step < failing_step) {
                REQUIRE(st == AcquireStatus::Acquired);
            } else {
                REQUIRE(st == AcquireStatus::FailedAndRolledBack);
                break;
            }
        }

        // Verify exact reverse (LIFO) rollback of steps 1 .. failing_step - 1.
        REQUIRE(static_cast<int>(rollback_order.size()) == failing_step - 1);
        for (int i = 0; i < failing_step - 1; ++i) {
            REQUIRE(rollback_order[static_cast<std::size_t>(i)] == (failing_step - 1 - i));
        }

        // Publishing after failed opening must be refused.
        REQUIRE(registry.Publish(open.key) == TransitionStatus::InvalidState);
        REQUIRE(!registry.IsReady(open.key));
        REQUIRE(registry.IsPhysicallyClosed(open.key));
        REQUIRE(registry.HostObligationBalance().IsPhysicallyClear());
    }

    // Also verify Publish refuses an uncommitted reservation.
    SessionRegistry registry(HostIncarnation{2});
    const OpenResult open = registry.BeginOpen(OwnerTag{1});
    REQUIRE(open.Succeeded());
    const auto res_id = registry.ReserveObligation(open.key, ObligationSpec{});
    REQUIRE(res_id.has_value());
    REQUIRE(registry.Publish(open.key) == TransitionStatus::UncommittedReservations);
    REQUIRE(registry.CommitObligation(open.key, *res_id) == TransitionStatus::Applied);
    REQUIRE(registry.Publish(open.key) == TransitionStatus::Applied);
}

void TestDuplicateIdentityRejected() {
    SessionRegistry registry(HostIncarnation{1});

    const OpenResult first = registry.BeginOpen(OwnerTag{42});
    REQUIRE(first.Succeeded());

    // Duplicate while Opening.
    const OpenResult dup_opening = registry.BeginOpen(OwnerTag{42});
    REQUIRE(dup_opening.status == OpenStatus::DuplicateActiveOwner);

    REQUIRE(registry.Publish(first.key) == TransitionStatus::Applied);

    // Duplicate while Ready.
    const OpenResult dup_ready = registry.BeginOpen(OwnerTag{42});
    REQUIRE(dup_ready.status == OpenStatus::DuplicateActiveOwner);
    REQUIRE(registry.IsReady(first.key));
}

void TestImmediateSynchronousCompletionDuringOpening() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    // synchronous close occurs inside acquire_fn before it returns true.
    // Because restitution was reserved beforehand, CommitObligation immediately releases it once.
    {
        const OpenResult open = registry.BeginOpen(OwnerTag{1});
        REQUIRE(open.Succeeded());
        int release_calls = 0;
        const AcquireStatus st = registry.AcquireForOpening(
            open.key,
            [&](ObligationId) {
                REQUIRE(registry.Close(open.key) == CloseStatus::ClosedLogicallyPendingDrain);
                return true;
            },
            ObligationSpec{[&release_calls]() {
                ++release_calls;
                return ReleaseOutcome::Completed;
            }});
        REQUIRE(st == AcquireStatus::AcquiredThenReleasedOnClose);
        REQUIRE(release_calls == 1);
        REQUIRE(registry.IsPhysicallyClosed(open.key));
        REQUIRE(registry.HostObligationBalance().IsPhysicallyClear());
    }

    // synchronous notification arrives during acquisition while still Opening.
    // It must not mutate a partially initialized owner until Publish succeeds.
    {
        const OpenResult open = registry.BeginOpen(OwnerTag{2});
        REQUIRE(open.Succeeded());
        bool published_before_mutation = false;
        int applied = 0;

        const AcquireStatus st = registry.AcquireForOpening(
            open.key,
            [&](ObligationId) {
                EventEnvelope env{};
                env.target = open.key;
                env.payload_tag = 99;
                REQUIRE(mailbox.Enqueue(std::move(env)).Accepted());
                // Trying to deliver right now must defer because session is still Opening.
                const DeliveryResult dr = mailbox.DeliverOne(open.key, [&](const EventEnvelope&) {
                    ++applied;
                    return true;
                });
                REQUIRE(dr.outcome == DeliveryOutcome::DeferredOpening);
                return true;
            },
            ObligationSpec{});
        REQUIRE(st == AcquireStatus::Acquired);
        REQUIRE(applied == 0);

        REQUIRE(registry.Publish(open.key) == TransitionStatus::Applied);
        published_before_mutation = true;

        const DeliveryResult dr = mailbox.DeliverOne(open.key, [&](const EventEnvelope& env) {
            REQUIRE(published_before_mutation);
            REQUIRE(env.payload_tag == 99);
            ++applied;
            return true;
        });
        REQUIRE(dr.outcome == DeliveryOutcome::Applied);
        REQUIRE(applied == 1);
    }
}

void TestNestedNotificationsABAToNonCorruptingOrder() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
    const OpenResult open_b = registry.BeginOpen(OwnerTag{2});
    REQUIRE(open_a.Succeeded() && open_b.Succeeded());
    REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);
    REQUIRE(registry.Publish(open_b.key) == TransitionStatus::Applied);

    int restitutions = 0;
    auto make_env = [&](SessionKey target, std::uint64_t tag) {
        EventEnvelope env{};
        env.target = target;
        env.payload_tag = tag;
        env.restitution = PayloadRestitution([&restitutions]() {
            ++restitutions;
            return true;
        });
        return env;
    };

    REQUIRE(mailbox.Enqueue(make_env(open_a.key, 1)).Accepted());

    bool a_in_mutation = false;
    std::vector<std::uint64_t> trace;

    DeliveryHandler handler_b = [&](const EventEnvelope& env) {
        trace.push_back(env.payload_tag);
        // B notifies A while A's outer mutation is still in progress:
        // Enqueue is safe and must NOT re-enter A's active mutation.
        REQUIRE(a_in_mutation);
        REQUIRE(mailbox.Enqueue(make_env(open_a.key, 3)).Accepted());
        return true;
    };

    DeliveryHandler handler_a = [&](const EventEnvelope& env) {
        REQUIRE(!a_in_mutation);
        a_in_mutation = true;
        trace.push_back(env.payload_tag);
        if (env.payload_tag == 1) {
            REQUIRE(mailbox.Enqueue(make_env(open_b.key, 2)).Accepted());
            // Dispatching B while A is mutating is allowed; B enqueues back to A.
            REQUIRE(mailbox.DeliverOne(open_b.key, handler_b).outcome == DeliveryOutcome::Applied);
            // A's tag 3 MUST still be queued, never applied while A is mid-mutation!
            REQUIRE(trace.size() == 2);
        }
        trace.push_back(env.payload_tag * 100);  // End-of-mutation marker for A.
        a_in_mutation = false;
        return true;
    };

    REQUIRE(mailbox.DeliverOne(open_a.key, handler_a).outcome == DeliveryOutcome::Applied);
    // Trace so far: A1 start (1), B2 (2), A1 end (100). A3 has not corrupted A1!
    REQUIRE(trace.size() == 3);
    REQUIRE(trace[0] == 1 && trace[1] == 2 && trace[2] == 100);

    // Now A's nested reply (3) delivers cleanly.
    REQUIRE(mailbox.DeliverOne(open_a.key, handler_a).outcome == DeliveryOutcome::Applied);
    REQUIRE(trace.size() == 5);
    REQUIRE(trace[3] == 3 && trace[4] == 300);
    REQUIRE(restitutions == 3);
    REQUIRE(mailbox.HostAccounting().IsDrained());
}

void TestIdempotentRepeatedClose() {
    SessionRegistry registry(HostIncarnation{1});
    const OpenResult open = registry.BeginOpen(OwnerTag{1});
    REQUIRE(open.Succeeded());

    int release_count = 0;
    const auto ob = registry.ReserveObligation(
        open.key,
        ObligationSpec{[&release_count]() {
            ++release_count;
            return ReleaseOutcome::Completed;
        }});
    REQUIRE(ob.has_value());
    REQUIRE(registry.CommitObligation(open.key, *ob) == TransitionStatus::Applied);
    REQUIRE(registry.Publish(open.key) == TransitionStatus::Applied);

    REQUIRE(registry.Close(open.key) == CloseStatus::ClosedPhysically);
    REQUIRE(registry.Close(open.key) == CloseStatus::AlreadyClosed);
    REQUIRE(registry.Close(open.key) == CloseStatus::AlreadyClosed);
    REQUIRE(release_count == 1);
    REQUIRE(registry.IsPhysicallyClosed(open.key));
}

void TestExpirationWithoutReuseAndFailedObligationPolicy() {
    // Part A: Asynchronous obligation expires -> Faulted, not physically closed, owner reuse blocked.
    {
        SessionRegistry registry(HostIncarnation{1});
        const OpenResult open = registry.BeginOpen(OwnerTag{7});
        REQUIRE(open.Succeeded());

        int release_calls = 0;
        const auto ob = registry.ReserveObligation(
            open.key,
            ObligationSpec{
                [&release_calls]() {
                    ++release_calls;
                    return ReleaseOutcome::Pending;
                },
                true,
                100 /* release_deadline */});
        REQUIRE(ob.has_value());
        REQUIRE(registry.CommitObligation(open.key, *ob) == TransitionStatus::Applied);
        REQUIRE(registry.Publish(open.key) == TransitionStatus::Applied);

        REQUIRE(registry.Close(open.key) == CloseStatus::ClosedLogicallyPendingDrain);
        REQUIRE(release_calls == 1);
        REQUIRE(!registry.IsPhysicallyClosed(open.key));

        // Reuse while async release is pending must be refused.
        REQUIRE(registry.BeginOpen(OwnerTag{7}).status == OpenStatus::OwnerReuseBlocked);

        // Before deadline: no expiration.
        REQUIRE(registry.ExpireDeadlines(99) == 0);
        REQUIRE(registry.StateOf(open.key) == SessionState::Closing);

        // At deadline: obligation moves to Expired (not freed), session becomes Faulted.
        REQUIRE(registry.ExpireDeadlines(100) == 1);
        const auto snap = registry.SnapshotOf(open.key);
        REQUIRE(snap.has_value());
        REQUIRE(snap->state == SessionState::Faulted);
        REQUIRE(snap->fault == FaultReason::ObligationExpired);
        REQUIRE(!snap->physically_closed);
        REQUIRE(snap->obligations.expired == 1);
        REQUIRE(snap->obligations.released == 0);
        REQUIRE(snap->obligations.IsBalanced());
        REQUIRE(registry.HasIncompleteShutdown());
        REQUIRE(!registry.CanCompleteHostShutdown());

        // Expiration NEVER allows premature owner reuse.
        REQUIRE(registry.BeginOpen(OwnerTag{7}).status == OpenStatus::OwnerReuseBlocked);

        // Repeated close on faulted session stays idempotent and does not double-invoke release.
        REQUIRE(registry.Close(open.key) == CloseStatus::ClosedWithFault);
        REQUIRE(release_calls == 1);
    }

    // Part B: Failed obligation retry policy (idempotent vs non-idempotent).
    {
        SessionRegistry registry(HostIncarnation{2});
        const OpenResult open = registry.BeginOpen(OwnerTag{8});
        REQUIRE(open.Succeeded());

        int idem_attempts = 0;
        const auto ob_idem = registry.ReserveObligation(
            open.key,
            ObligationSpec{
                [&]() {
                    ++idem_attempts;
                    if (idem_attempts == 2) {
                        const auto retry = registry.SnapshotOf(open.key);
                        REQUIRE(retry && retry->obligations.held == 1 && retry->obligations.failed == 1);
                    }
                    return idem_attempts == 1 ? ReleaseOutcome::Failed : ReleaseOutcome::Completed;
                },
                true /* idempotent */});
        const auto ob_non_idem = registry.ReserveObligation(
            open.key,
            ObligationSpec{
                []() { return ReleaseOutcome::Failed; },
                false /* non-idempotent */});
        REQUIRE(ob_idem.has_value() && ob_non_idem.has_value());
        REQUIRE(registry.CommitObligation(open.key, *ob_idem) == TransitionStatus::Applied);
        REQUIRE(registry.CommitObligation(open.key, *ob_non_idem) == TransitionStatus::Applied);
        REQUIRE(registry.Publish(open.key) == TransitionStatus::Applied);

        REQUIRE(registry.Close(open.key) == CloseStatus::ClosedWithFault);
        REQUIRE(registry.RetryFailedObligation(open.key, *ob_non_idem) ==
                TransitionStatus::ObligationNotRetryable);
        REQUIRE(registry.RetryFailedObligation(open.key, *ob_idem) == TransitionStatus::Applied);
        REQUIRE(idem_attempts == 2);

        const auto snap = registry.SnapshotOf(open.key);
        REQUIRE(snap.has_value());
        REQUIRE(snap->obligations.released == 1);
        REQUIRE(snap->obligations.failed == 1);
        REQUIRE(!snap->physically_closed);
        REQUIRE(registry.BeginOpen(OwnerTag{8}).status == OpenStatus::OwnerReuseBlocked);
    }
}

void TestHostReopenRejectsPreviousHostIncarnation() {
    HostIncarnationSequence host_seq;
    const auto h1 = host_seq.Next();
    REQUIRE(h1.has_value());

    SessionKey key_from_host1{};
    {
        SessionRegistry reg1(*h1);
        const OpenResult open = reg1.BeginOpen(OwnerTag{1});
        REQUIRE(open.Succeeded());
        REQUIRE(reg1.Publish(open.key) == TransitionStatus::Applied);
        key_from_host1 = open.key;
        reg1.BeginHostShutdown();
        REQUIRE(reg1.CanCompleteHostShutdown());
    }

    const auto h2 = host_seq.Next();
    REQUIRE(h2.has_value() && h2->value > h1->value);

    SessionRegistry reg2(*h2);
    SessionMailbox mailbox2(reg2);

    const OpenResult open2 = reg2.BeginOpen(OwnerTag{1});
    REQUIRE(open2.Succeeded());
    REQUIRE(reg2.Publish(open2.key) == TransitionStatus::Applied);

    // Host 2 registry rejects Host 1's key directly.
    REQUIRE(reg2.Close(key_from_host1) == CloseStatus::WrongHostIncarnation);
    REQUIRE(!reg2.IsKnown(key_from_host1));
    REQUIRE(reg2.IsReady(open2.key));

    // Late response from Host 1 delivered to Host 2 mailbox: rejected + restitution executed once.
    int late_restitution_count = 0;
    EventEnvelope late_env{};
    late_env.target = key_from_host1;
    late_env.payload_tag = 777;
    late_env.restitution = PayloadRestitution([&late_restitution_count]() {
        ++late_restitution_count;
        return true;
    });

    const EnqueueResult enq = mailbox2.Enqueue(std::move(late_env));
    REQUIRE(enq.status == EnqueueStatus::RejectedWrongHostIncarnation);
    REQUIRE(enq.restitution_invoked && enq.restitution_succeeded);
    REQUIRE(late_restitution_count == 1);

    // Host 2's active session receives nothing from Host 1.
    int host2_events = 0;
    REQUIRE(mailbox2.DeliverOne(open2.key, [&](const EventEnvelope&) {
        ++host2_events;
        return true;
    }).outcome == DeliveryOutcome::NoReadyEvents);
    REQUIRE(host2_events == 0);
    REQUIRE(mailbox2.HostAccounting().IsDrained());
}

void TestServerChangeAndDivergentPreferencesLateSave() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    const OpenResult open_a1 = registry.BeginOpen(OwnerTag{1});
    const OpenResult open_b1 = registry.BeginOpen(OwnerTag{2});
    REQUIRE(open_a1.Succeeded() && open_b1.Succeeded());
    REQUIRE(registry.Publish(open_a1.key) == TransitionStatus::Applied);
    REQUIRE(registry.Publish(open_b1.key) == TransitionStatus::Applied);

    std::unordered_map<std::uint64_t, std::uint64_t> prefs_by_owner;
    prefs_by_owner[1] = 10;
    prefs_by_owner[2] = 20;

    // Server change on A: invalidate A1 and reopen as A2 with strictly newer generation.
    REQUIRE(registry.Close(open_a1.key) == CloseStatus::ClosedPhysically);
    const OpenResult open_a2 = registry.BeginOpen(OwnerTag{1});
    REQUIRE(open_a2.Succeeded());
    REQUIRE(open_a2.key.generation.value > open_a1.key.generation.value);
    REQUIRE(registry.Publish(open_a2.key) == TransitionStatus::Applied);
    prefs_by_owner[1] = 30;

    // Late preference save from A1 arrives: rejected and restored once, never overwrites A2 or B1.
    int restitutions = 0;
    EventEnvelope late_save{};
    late_save.target = open_a1.key;
    late_save.category = EventCategory::Preferences;
    late_save.payload_tag = 10;
    late_save.restitution = PayloadRestitution([&restitutions]() {
        ++restitutions;
        return true;
    });
    const EnqueueResult enq = mailbox.Enqueue(std::move(late_save));
    REQUIRE(enq.status == EnqueueStatus::RejectedSessionClosingOrClosed);
    REQUIRE(restitutions == 1);

    // Valid preference update for B1 does not affect A2.
    EventEnvelope save_b{};
    save_b.target = open_b1.key;
    save_b.category = EventCategory::Preferences;
    save_b.payload_tag = 25;
    REQUIRE(mailbox.Enqueue(std::move(save_b)).Accepted());

    const auto results = mailbox.DrainAllReady([&](const EventEnvelope& env) {
        if (env.target == open_a2.key) {
            prefs_by_owner[1] = env.payload_tag;
        } else if (env.target == open_b1.key) {
            prefs_by_owner[2] = env.payload_tag;
        } else {
            return false;
        }
        return true;
    });
    REQUIRE(results.size() == 1 && results[0].outcome == DeliveryOutcome::Applied);
    REQUIRE(prefs_by_owner[1] == 30);
    REQUIRE(prefs_by_owner[2] == 25);
    REQUIRE(mailbox.HostAccounting().IsDrained());
}

void TestThrowingCloseParticipantIsolatesTeardownAndSiblings() {
    struct ThrowingParticipant final : ISessionCloseParticipant {
        bool throw_closing = true;
        bool throw_shutdown = true;
        void OnSessionClosing(SessionKey) override {
            if (throw_closing) throw std::runtime_error("participant closing threw");
        }
        void OnHostShutdown() override {
            if (throw_shutdown) throw std::runtime_error("participant shutdown threw");
        }
        bool HasPendingWork(SessionKey) const noexcept override { return false; }
        bool HasAnyPendingWork() const noexcept override { return false; }
    };
    struct DownstreamParticipant final : ISessionCloseParticipant {
        int closing_calls = 0;
        int closed_calls = 0;
        int faulted_calls = 0;
        int shutdown_calls = 0;
        void OnSessionClosing(SessionKey) override { ++closing_calls; }
        void OnSessionClosed(SessionKey) override { ++closed_calls; }
        void OnSessionFaulted(SessionKey) override { ++faulted_calls; }
        void OnHostShutdown() override { ++shutdown_calls; }
        bool HasPendingWork(SessionKey) const noexcept override { return false; }
        bool HasAnyPendingWork() const noexcept override { return false; }
    };

    SessionRegistry registry(HostIncarnation{1});
    ThrowingParticipant bad{};
    DownstreamParticipant good{};
    registry.AttachCloseParticipant(&bad);
    registry.AttachCloseParticipant(&good);

    const OpenResult oa = registry.BeginOpen(OwnerTag{1});
    const OpenResult ob = registry.BeginOpen(OwnerTag{2});
    REQUIRE(oa.Succeeded() && ob.Succeeded());
    REQUIRE(registry.Publish(oa.key) == TransitionStatus::Applied);
    REQUIRE(registry.Publish(ob.key) == TransitionStatus::Applied);

    int obligation_released = 0;
    const auto ob_id = registry.ReserveObligation(
        oa.key,
        ObligationSpec{[&]() {
            ++obligation_released;
            return ReleaseOutcome::Completed;
        }});
    REQUIRE(ob_id.has_value());
    REQUIRE(registry.CommitObligation(oa.key, *ob_id) == TransitionStatus::Applied);

    // Even when a close participant throws, RunTeardown MUST clear in_teardown, release
    // session obligations, notify all downstream participants, and record the fault.
    REQUIRE(registry.Close(oa.key) == CloseStatus::ClosedWithFault);
    REQUIRE(registry.Close(oa.key) == CloseStatus::ClosedWithFault);
    REQUIRE(obligation_released == 1);
    REQUIRE(good.closing_calls == 1 && good.closed_calls == 1 && good.faulted_calls == 1);
    REQUIRE(registry.IsReady(ob.key));
    REQUIRE(registry.BeginOpen(OwnerTag{1}).status == OpenStatus::OwnerReuseBlocked);

    bad.throw_closing = false;
    REQUIRE(registry.Close(ob.key) == CloseStatus::ClosedPhysically);

    registry.BeginHostShutdown();
    REQUIRE(good.shutdown_calls == 1);
    REQUIRE(!registry.CanCompleteHostShutdown());

    registry.DetachCloseParticipant(&good);
    registry.DetachCloseParticipant(&bad);
}

}  // namespace

int main() {
    TestCounterOverflowRefusal();
    TestTwoSimultaneousOpeningsAndIndependence();
    TestPartialPublicationAndErrorAtEachAcquisitionStep();
    TestDuplicateIdentityRejected();
    TestImmediateSynchronousCompletionDuringOpening();
    TestNestedNotificationsABAToNonCorruptingOrder();
    TestIdempotentRepeatedClose();
    TestExpirationWithoutReuseAndFailedObligationPolicy();
    TestHostReopenRejectsPreviousHostIncarnation();
    TestServerChangeAndDivergentPreferencesLateSave();
    TestThrowingCloseParticipantIsolatesTeardownAndSiblings();
    std::cout << "PASS: T02 session registry tests passed (11 scenarios).\n";
    return 0;
}
