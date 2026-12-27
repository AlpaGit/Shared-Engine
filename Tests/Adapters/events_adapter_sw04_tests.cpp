#include <array>
#include <cstdlib>
#include <iostream>
#include <vector>

#include "Runtime/Adapters/Events/Dofus/CompletionSource.h"
#include "Runtime/Adapters/Events/Dofus/EventSource.h"
#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Scheduling/SessionScheduler.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

namespace {

using namespace single_window::adapters::events::dofus;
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

SessionKey OpenReady(SessionRegistry& registry, std::uint64_t owner_id) {
    const OpenResult res = registry.BeginOpen(OwnerTag{owner_id});
    REQUIRE(res.Succeeded());
    REQUIRE(registry.Publish(res.key) == TransitionStatus::Applied);
    return res.key;
}

void TestProducerBindingOriginsAndUnknownProducerError() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    SessionScheduler scheduler(mailbox);
    EventSource events(registry, mailbox);
    CompletionSource completions(registry, mailbox);

    const SessionKey a = OpenReady(registry, 1);
    const SessionKey b = OpenReady(registry, 2);
    // Set focus explicitly to A; events from B's producer must still route strictly to B.
    scheduler.SetFocusedSession(a);

    REQUIRE(events.RegisterProducer(
        ProducerHandle{10}, a, SourceId{1}, EventOriginKind::SynchronousEvent, OrderingAuthority::ClientGuaranteed));
    REQUIRE(events.RegisterProducer(
        ProducerHandle{20}, b, SourceId{1}, EventOriginKind::DeferredContinuation, OrderingAuthority::ClientGuaranteed));
    // Duplicate producer handle across another owner must be rejected.
    REQUIRE(!events.RegisterProducer(ProducerHandle{10}, b, SourceId{2}));

    // Unknown producer fails observably and executes restitution without touching A or B.
    int unknown_rest = 0;
    IncomingEventData unknown_data{};
    unknown_data.timestamp_ns = 100;
    unknown_data.payload_tag = 999;
    unknown_data.restitution = PayloadRestitution([&]() {
        ++unknown_rest;
        return true;
    });
    const EnqueueResult unk_res = events.Emit(ProducerHandle{999}, std::move(unknown_data));
    REQUIRE(unk_res.status == EnqueueStatus::RejectedUnknownSession);
    REQUIRE(unk_res.restitution_invoked && unknown_rest == 1);
    REQUIRE(events.UnknownProducerRejectionCount() == 1);

    // Origin mismatch (calling EmitSynchronous on a DeferredContinuation producer) is rejected.
    int mismatch_rest = 0;
    IncomingEventData mismatch_data{};
    mismatch_data.timestamp_ns = 110;
    mismatch_data.restitution = PayloadRestitution([&]() {
        ++mismatch_rest;
        return true;
    });
    REQUIRE(events.EmitSynchronous(ProducerHandle{20}, std::move(mismatch_data)).status ==
            EnqueueStatus::RejectedInvalidKey);
    REQUIRE(mismatch_rest == 1);

    // Emit synchronous event on A, deferred continuation on B, and operation result on B.
    IncomingEventData sync_a{};
    sync_a.sequence = 1;
    sync_a.timestamp_ns = 200;
    sync_a.payload_tag = 1001;
    sync_a.payload_bytes = 40;
    REQUIRE(events.EmitSynchronous(ProducerHandle{10}, std::move(sync_a)).Accepted());

    IncomingEventData cont_b{};
    cont_b.sequence = 1;
    cont_b.timestamp_ns = 210;
    cont_b.payload_tag = 2001;
    cont_b.payload_bytes = 50;
    REQUIRE(events.EmitDeferredContinuation(ProducerHandle{20}, std::move(cont_b)).Accepted());

    OperationReserveRequest op_req{};
    op_req.owner = b;
    op_req.source = SourceId{2};
    op_req.sequence = 1;
    const auto tok = completions.ReserveOperation(op_req);
    REQUIRE(tok.has_value() && completions.IsPending(*tok));

    OperationCompletionData op_done{};
    op_done.timestamp_ns = 220;
    op_done.payload_tag = 2002;
    op_done.payload_bytes = 60;
    REQUIRE(completions.CompleteOperation(*tok, std::move(op_done)).Accepted());
    REQUIRE(!completions.IsPending(*tok));

    struct Seen {
        SessionKey key;
        EventOriginKind origin;
        std::uint64_t tag;
    };
    std::vector<Seen> seen;
    WorkBudget budget{};
    budget.max_units_per_session_per_turn = 4;
    scheduler.RunTurn(300, budget, [&](const EventEnvelope& env) {
        seen.push_back({env.target, env.origin_kind, env.payload_tag});
        return true;
    });

    REQUIRE(seen.size() == 3);
    int count_sync_a = 0;
    int count_cont_b = 0;
    int count_op_b = 0;
    for (const Seen& s : seen) {
        if (s.key == a && s.origin == EventOriginKind::SynchronousEvent && s.tag == 1001) ++count_sync_a;
        if (s.key == b && s.origin == EventOriginKind::DeferredContinuation && s.tag == 2001) ++count_cont_b;
        if (s.key == b && s.origin == EventOriginKind::OperationResult && s.tag == 2002) ++count_op_b;
    }
    REQUIRE(count_sync_a == 1 && count_cont_b == 1 && count_op_b == 1);
    REQUIRE(mailbox.HostAccounting().IsDrained());
}

void TestEightProducersReversedCompletionsAndCancellation() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    SessionScheduler scheduler(mailbox);
    CompletionSource completions(registry, mailbox);

    std::vector<SessionKey> keys;
    for (std::size_t i = 0; i < 8; ++i) {
        keys.push_back(OpenReady(registry, i + 1));
    }

    // Reserve seq 1, 2, 3 on all 8 sessions; complete 3 then cancel 1 then complete 2.
    std::vector<std::array<OperationToken, 3>> tokens(8);
    for (std::size_t i = 0; i < 8; ++i) {
        for (std::uint64_t seq = 1; seq <= 3; ++seq) {
            OperationReserveRequest req{};
            req.owner = keys[i];
            req.source = SourceId{1};
            req.sequence = seq;
            const auto tok = completions.ReserveOperation(req);
            REQUIRE(tok.has_value());
            tokens[i][seq - 1] = *tok;
        }
    }

    for (std::size_t i = 0; i < 8; ++i) {
        OperationCompletionData d3{};
        d3.timestamp_ns = 100;
        d3.payload_tag = i * 10 + 3;
        d3.payload_bytes = 32;
        REQUIRE(completions.CompleteOperation(tokens[i][2], std::move(d3)).Accepted());

        REQUIRE(completions.CancelOperation(tokens[i][0]));

        OperationCompletionData d2{};
        d2.timestamp_ns = 110;
        d2.payload_tag = i * 10 + 2;
        d2.payload_bytes = 32;
        REQUIRE(completions.CompleteOperation(tokens[i][1], std::move(d2)).Accepted());
    }

    std::vector<std::vector<std::uint64_t>> applied_per_session(8);
    WorkBudget budget{};
    budget.max_units_per_session_per_turn = 4;
    scheduler.RunTurn(200, budget, [&](const EventEnvelope& env) {
        for (std::size_t i = 0; i < 8; ++i) {
            if (env.target == keys[i]) {
                applied_per_session[i].push_back(env.payload_tag);
            }
        }
        return true;
    });

    for (std::size_t i = 0; i < 8; ++i) {
        REQUIRE(applied_per_session[i].size() == 2);
        REQUIRE(applied_per_session[i][0] == i * 10 + 2);
        REQUIRE(applied_per_session[i][1] == i * 10 + 3);
    }
    REQUIRE(completions.PendingOperationCount() == 0);
    REQUIRE(mailbox.HostAccounting().IsDrained());
}

void TestRetireOldOwnerBeforeOpeningNewGeneration20Cycles() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    SessionScheduler scheduler(mailbox);
    EventSource events(registry, mailbox);
    CompletionSource completions(registry, mailbox);

    const SessionKey b = OpenReady(registry, 2);
    REQUIRE(events.RegisterProducer(ProducerHandle{200}, b, SourceId{1}));

    int b_applied = 0;
    int late_restitutions = 0;

    for (int cycle = 0; cycle < 20; ++cycle) {
        const SessionKey a_old = OpenReady(registry, 1);
        const ProducerHandle p_old{static_cast<std::uint64_t>(1000 + cycle)};
        REQUIRE(events.RegisterProducer(p_old, a_old, SourceId{1}));

        OperationReserveRequest op_req{};
        op_req.owner = a_old;
        op_req.source = SourceId{2};
        op_req.sequence = 1;
        const auto old_op = completions.ReserveOperation(op_req);
        REQUIRE(old_op.has_value());

        // Emit one event on B and one on A_old.
        IncomingEventData eb{};
        eb.sequence = static_cast<std::uint64_t>(cycle + 1);
        eb.timestamp_ns = static_cast<std::uint64_t>(cycle * 100 + 10);
        eb.payload_tag = 2;
        REQUIRE(events.Emit(ProducerHandle{200}, std::move(eb)).Accepted());

        IncomingEventData ea{};
        ea.sequence = 1;
        ea.timestamp_ns = static_cast<std::uint64_t>(cycle * 100 + 20);
        ea.payload_tag = 1;
        REQUIRE(events.Emit(p_old, std::move(ea)).Accepted());

        // Retire A_old completely BEFORE opening A_new.
        REQUIRE(registry.Close(a_old) == CloseStatus::ClosedPhysically);
        REQUIRE(events.ActiveProducerCountFor(a_old) == 0);
        REQUIRE(completions.PendingOperationCountFor(a_old) == 0);

        const SessionKey a_new = OpenReady(registry, 1);
        REQUIRE(a_new.generation != a_old.generation);
        const ProducerHandle p_new{static_cast<std::uint64_t>(2000 + cycle)};
        REQUIRE(events.RegisterProducer(p_new, a_new, SourceId{1}));

        // Late event from revoked old producer + late completion from old generation
        // must ONLY run restitution and NEVER touch A_new or B.
        IncomingEventData late_ev{};
        late_ev.timestamp_ns = static_cast<std::uint64_t>(cycle * 100 + 30);
        late_ev.restitution = PayloadRestitution([&]() {
            ++late_restitutions;
            return true;
        });
        REQUIRE(!events.Emit(p_old, std::move(late_ev)).Accepted());

        OperationCompletionData late_op{};
        late_op.timestamp_ns = static_cast<std::uint64_t>(cycle * 100 + 40);
        late_op.restitution = PayloadRestitution([&]() {
            ++late_restitutions;
            return true;
        });
        REQUIRE(!completions.CompleteOperation(*old_op, std::move(late_op)).Accepted());

        // Emit valid event for A_new and drain.
        IncomingEventData e_new{};
        e_new.sequence = 1;
        e_new.timestamp_ns = static_cast<std::uint64_t>(cycle * 100 + 50);
        e_new.payload_tag = 100 + static_cast<std::uint64_t>(cycle);
        REQUIRE(events.Emit(p_new, std::move(e_new)).Accepted());

        int a_new_applied = 0;
        scheduler.RunTurn(
            static_cast<std::uint64_t>(cycle * 100 + 60),
            WorkBudget{},
            [&](const EventEnvelope& env) {
                REQUIRE(env.target != a_old);
                if (env.target == b) ++b_applied;
                if (env.target == a_new) ++a_new_applied;
                return true;
            });
        REQUIRE(a_new_applied == 1);

        REQUIRE(registry.Close(a_new) == CloseStatus::ClosedPhysically);
    }

    REQUIRE(b_applied == 20);
    REQUIRE(late_restitutions == 40);
    REQUIRE(registry.Close(b) == CloseStatus::ClosedPhysically);
    REQUIRE(events.ActiveProducerCount() == 0);
    REQUIRE(completions.PendingOperationCount() == 0);
    REQUIRE(mailbox.HostAccounting().IsDrained());
}

void TestReservationsSurviveSourceReplacementWithoutAliasing() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    const auto a = OpenReady(registry, 1);
    const auto b = OpenReady(registry, 2);
    unsigned restitutions = 0;
    for (unsigned cycle = 0; cycle < 20; ++cycle) {
        OperationReserveRequest request{};
        request.owner = a;
        OperationToken retired{};
        ProducerSubscription old_subscription{};
        {
            CompletionSource previous(registry, mailbox);
            EventSource previous_events(registry, mailbox);
            const auto operation = previous.ReserveOperation(request);
            const auto sub = previous_events.SubscribeProducer(ProducerHandle{70}, a, SourceId{3});
            REQUIRE(operation && sub);
            retired = *operation;
            old_subscription = *sub;
        }
        CompletionSource current(registry, mailbox);
        EventSource events(registry, mailbox);
        request.owner = cycle % 2 == 0 ? b : a;
        const auto operation = current.ReserveOperation(request);
        const auto sub = events.SubscribeProducer(ProducerHandle{70}, a, SourceId{3});
        REQUIRE(operation && sub);
        OperationCompletionData stale{};
        stale.restitution = PayloadRestitution([&] { ++restitutions; return true; });
        REQUIRE(!current.CompleteOperation(retired, std::move(stale)).Accepted());
        REQUIRE(!current.CancelOperation(retired));
        REQUIRE(current.IsPending(*operation) && current.CancelOperation(*operation));
        REQUIRE(!events.RevokeSubscription(old_subscription));
        REQUIRE(events.IsSubscriptionActive(*sub));
    }
    REQUIRE(restitutions == 20 && mailbox.HostAccounting().IsDrained());
    SessionRegistry other_registry(HostIncarnation{2});
    SessionMailbox other_mailbox(other_registry);
    CompletionSource other(other_registry, other_mailbox);
    const auto other_owner = OpenReady(other_registry, 1);
    OperationReserveRequest request{};
    request.owner = other_owner;
    const auto valid = other.ReserveOperation(request);
    REQUIRE(valid && valid->IsValid());
    // Independent hosts may legitimately assign the same numeric incarnation.
    const OperationToken wrong_host{valid->value, a};
    REQUIRE(!other.IsPending(wrong_host));
    REQUIRE(!other.CancelOperation(wrong_host));
    REQUIRE(other.CancelOperation(*valid));
    REQUIRE(other_registry.Close(other_owner) == CloseStatus::ClosedPhysically);
    REQUIRE(registry.Close(a) == CloseStatus::ClosedPhysically);
    REQUIRE(registry.Close(b) == CloseStatus::ClosedPhysically);
}

void TestBareProducerHandleReuseRejectedAfterClose() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    EventSource events(registry, mailbox);

    const SessionKey a1 = OpenReady(registry, 1);
    REQUIRE(events.RegisterProducer(
        ProducerHandle{11}, a1, SourceId{3}, EventOriginKind::DeferredContinuation));
    const ProducerSubscription mismatched{ProducerHandle{11}, a1, 1u};
    REQUIRE(!events.IsSubscriptionActive(mismatched));
    REQUIRE(!events.RevokeSubscription(mismatched));
    REQUIRE(events.RegisterProducer(
        ProducerHandle{12}, a1, SourceId{3}, EventOriginKind::DeferredContinuation));
    REQUIRE(events.RevokeProducer(ProducerHandle{12}));
    REQUIRE(registry.Close(a1) == CloseStatus::ClosedPhysically);

    const SessionKey a2 = OpenReady(registry, 1);
    // Bare ProducerHandle lacks an incarnation token, so re-binding a previously retired bare
    // handle MUST be rejected explicitly instead of aliasing old late continuations onto a2.
    REQUIRE(!events.RegisterProducer(
        ProducerHandle{11}, a2, SourceId{3}, EventOriginKind::DeferredContinuation));
    REQUIRE(registry.Close(a2) == CloseStatus::ClosedPhysically);
}

void TestProducerSubscriptionIncarnationAcrossReopenAndSameSessionResubscribe20Cycles() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    EventSource events(registry, mailbox);

    const SessionKey b = OpenReady(registry, 2);
    const auto sub_b = events.SubscribeProducer(
        ProducerHandle{200}, b, SourceId{1}, EventOriginKind::SynchronousEvent);
    REQUIRE(sub_b.has_value() && sub_b->IsValid());

    int late_restitutions = 0;
    int stale_routed_to_new = 0;
    int new_delivered = 0;

    for (unsigned cycle = 0; cycle < 20; ++cycle) {
        const SessionKey a1 = OpenReady(registry, 1);
        const auto sub_a1 = events.SubscribeProducer(
            ProducerHandle{11}, a1, SourceId{3}, EventOriginKind::DeferredContinuation);
        REQUIRE(sub_a1.has_value() && sub_a1->IsValid());

        // Same-session revoke & re-subscribe with the SAME external ProducerHandle{11}:
        // old subscription token MUST be rejected while the new incarnation delivers cleanly.
        REQUIRE(events.RevokeSubscription(*sub_a1));
        const auto sub_a1_re = events.SubscribeProducer(
            ProducerHandle{11}, a1, SourceId{3}, EventOriginKind::DeferredContinuation);
        REQUIRE(sub_a1_re.has_value() && sub_a1_re->binding_incarnation > sub_a1->binding_incarnation);
        // Revoking with the stale token MUST NOT revoke the active re-subscription.
        REQUIRE(!events.RevokeSubscription(*sub_a1));
        REQUIRE(!events.RevokeProducer(ProducerHandle{11}));
        REQUIRE(events.IsSubscriptionActive(*sub_a1_re));

        {
            IncomingEventData stale_same_session{};
            stale_same_session.payload_tag = 777;
            stale_same_session.sequence = 1;
            stale_same_session.restitution = PayloadRestitution([&]() {
                ++late_restitutions;
                return true;
            });
            const auto res = events.EmitDeferredContinuation(*sub_a1, std::move(stale_same_session));
            REQUIRE(!res.Accepted() && res.restitution_invoked && res.restitution_succeeded);
        }

        // Bare ProducerHandle emission cannot bypass subscription incarnation verification.
        {
            IncomingEventData bare_bypass{};
            bare_bypass.payload_tag = 778;
            bare_bypass.sequence = 1;
            bare_bypass.restitution = PayloadRestitution([&]() {
                ++late_restitutions;
                return true;
            });
            const auto res = events.EmitDeferredContinuation(ProducerHandle{11}, std::move(bare_bypass));
            REQUIRE(!res.Accepted() && res.restitution_invoked && res.restitution_succeeded);
        }

        REQUIRE(registry.Close(a1) == CloseStatus::ClosedPhysically);

        // Reopen A with the SAME external ProducerHandle{11} while B stays open.
        const SessionKey a2 = OpenReady(registry, 1);
        REQUIRE(a2 != a1);
        const auto sub_a2 = events.SubscribeProducer(
            ProducerHandle{11}, a2, SourceId{3}, EventOriginKind::DeferredContinuation);
        REQUIRE(sub_a2.has_value() && sub_a2->owner == a2);

        // Late continuation carrying old A1 subscription MUST be rejected and restituted once.
        {
            IncomingEventData late_from_a1{};
            late_from_a1.payload_tag = 123;
            late_from_a1.sequence = 1;
            late_from_a1.restitution = PayloadRestitution([&]() {
                ++late_restitutions;
                return true;
            });
            const auto res = events.EmitDeferredContinuation(*sub_a1_re, std::move(late_from_a1));
            REQUIRE(!res.Accepted() && res.restitution_invoked && res.restitution_succeeded);
        }

        // Valid continuation for A2 succeeds and delivers only to A2.
        {
            IncomingEventData cur_a2{};
            cur_a2.payload_tag = 456;
            cur_a2.sequence = 1;
            REQUIRE(events.EmitDeferredContinuation(*sub_a2, std::move(cur_a2)).Accepted());
        }

        mailbox.DeliverOne(a2, [&](const EventEnvelope& env) {
            if (env.payload_tag == 123 || env.payload_tag == 777 || env.payload_tag == 778) {
                ++stale_routed_to_new;
            }
            if (env.target == a2 && env.payload_tag == 456) {
                ++new_delivered;
            }
            return true;
        });

        REQUIRE(registry.IsReady(b));
        REQUIRE(registry.Close(a2) == CloseStatus::ClosedPhysically);
    }

    REQUIRE(stale_routed_to_new == 0);
    REQUIRE(new_delivered == 20);
    REQUIRE(late_restitutions == 60);
    REQUIRE(registry.Close(b) == CloseStatus::ClosedPhysically);
    REQUIRE(events.ActiveProducerCount() == 0);
    REQUIRE(mailbox.HostAccounting().IsDrained());
}

}  // namespace

int main() {
    TestProducerBindingOriginsAndUnknownProducerError();
    TestEightProducersReversedCompletionsAndCancellation();
    TestRetireOldOwnerBeforeOpeningNewGeneration20Cycles();
    TestReservationsSurviveSourceReplacementWithoutAliasing();
    TestBareProducerHandleReuseRejectedAfterClose();
    TestProducerSubscriptionIncarnationAcrossReopenAndSameSessionResubscribe20Cycles();
    std::cout << "PASS: SW-04 Dofus Events adapter tests passed.\n";
    return 0;
}
