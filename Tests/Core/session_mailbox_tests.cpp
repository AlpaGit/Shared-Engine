#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <unordered_set>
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

void TestUnknownDestinationObservableErrorNeverFallsBack() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
    REQUIRE(open_a.Succeeded());
    REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);

    int restitutions = 0;

    // Invalid key.
    EventEnvelope invalid_env{};
    invalid_env.payload_tag = 1;
    invalid_env.restitution = PayloadRestitution([&restitutions]() {
        ++restitutions;
        return true;
    });
    const EnqueueResult r_invalid = mailbox.Enqueue(std::move(invalid_env));
    REQUIRE(r_invalid.status == EnqueueStatus::RejectedInvalidKey);
    REQUIRE(r_invalid.restitution_invoked);

    // Unknown session on the same host (must NOT fall back to Ready session A).
    EventEnvelope unknown_env{};
    unknown_env.target = SessionKey{HostIncarnation{1}, SessionId{999}, SessionGeneration{999}};
    unknown_env.payload_tag = 2;
    unknown_env.restitution = PayloadRestitution([&restitutions]() {
        ++restitutions;
        return true;
    });
    const EnqueueResult r_unknown = mailbox.Enqueue(std::move(unknown_env));
    REQUIRE(r_unknown.status == EnqueueStatus::RejectedUnknownSession);
    REQUIRE(r_unknown.restitution_invoked);

    REQUIRE(restitutions == 2);

    // Session A received zero events.
    int a_calls = 0;
    REQUIRE(mailbox.DeliverOne(open_a.key, [&](const EventEnvelope&) {
        ++a_calls;
        return true;
    }).outcome == DeliveryOutcome::NoReadyEvents);
    REQUIRE(a_calls == 0);

    const AccountingSummary acc = mailbox.HostAccounting();
    REQUIRE(acc.IsDrained());
    REQUIRE(acc.proposed == 2 && acc.rejected == 2 && acc.accepted == 0);
}

void TestReversedAndOutOfOrderResultsWithSequenceCancellation() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
    REQUIRE(open_a.Succeeded());
    REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);

    int restitutions = 0;
    auto make_ordered = [&](SourceId src, std::uint64_t seq, std::uint64_t tag) {
        EventEnvelope env{};
        env.target = open_a.key;
        env.order = EventOrder{src, seq, seq * 10};
        env.payload_tag = tag;
        env.restitution = PayloadRestitution([&restitutions]() {
            ++restitutions;
            return true;
        });
        return env;
    };

    // Arrive reversed: 3, then 1, then 2.
    REQUIRE(mailbox.Enqueue(make_ordered(SourceId{1}, 3, 300)).Accepted());
    REQUIRE(mailbox.DeliverOne(open_a.key, [](const EventEnvelope&) { return true; }).outcome ==
            DeliveryOutcome::DeferredOutOfOrder);

    REQUIRE(mailbox.Enqueue(make_ordered(SourceId{1}, 1, 100)).Accepted());
    REQUIRE(mailbox.Enqueue(make_ordered(SourceId{1}, 2, 200)).Accepted());

    std::vector<std::uint64_t> applied_order;
    const auto results = mailbox.DrainReady(open_a.key, [&](const EventEnvelope& env) {
        applied_order.push_back(env.payload_tag);
        return true;
    });
    REQUIRE(results.size() == 3);
    REQUIRE(applied_order.size() == 3);
    REQUIRE(applied_order[0] == 100 && applied_order[1] == 200 && applied_order[2] == 300);
    REQUIRE(restitutions == 3);

    // Duplicate/regressed sequence rejected with restitution once.
    const EnqueueResult dup = mailbox.Enqueue(make_ordered(SourceId{1}, 2, 201));
    REQUIRE(dup.status == EnqueueStatus::RejectedSequenceRegression);
    REQUIRE(restitutions == 4);

    // Sequence 4 is cancelled while sequence 5 is buffered -> cancelling 4 unblocks 5.
    REQUIRE(mailbox.Enqueue(make_ordered(SourceId{1}, 5, 500)).Accepted());
    REQUIRE(mailbox.DeliverOne(open_a.key, [](const EventEnvelope&) { return true; }).outcome ==
            DeliveryOutcome::DeferredOutOfOrder);
    REQUIRE(mailbox.CancelSequence(open_a.key, SourceId{1}, 4));

    const DeliveryResult res5 = mailbox.DeliverOne(open_a.key, [&](const EventEnvelope& env) {
        applied_order.push_back(env.payload_tag);
        return true;
    });
    REQUIRE(res5.outcome == DeliveryOutcome::Applied);
    REQUIRE(applied_order.back() == 500);
    REQUIRE(restitutions == 5);

    // Late arrival of cancelled sequence 4 is rejected and restored once.
    const EnqueueResult late4 = mailbox.Enqueue(make_ordered(SourceId{1}, 4, 400));
    REQUIRE(late4.status == EnqueueStatus::RejectedSequenceRegression);
    REQUIRE(restitutions == 6);

    const AccountingSummary acc = mailbox.HostAccounting();
    REQUIRE(acc.IsDrained());
    REQUIRE(acc.accepted == acc.processed + acc.queued + acc.cancelled);
    REQUIRE(acc.restitutions_expected == acc.restitutions_executed);
}

void TestCloseBeforeDeliveryCancelsQueuedAndBuffered() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
    REQUIRE(open_a.Succeeded());
    REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);

    int restitutions = 0;
    auto make_env = [&](std::uint64_t seq) {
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

    // Seq 1 in ready_queue, seq 3 buffered out-of-order.
    REQUIRE(mailbox.Enqueue(make_env(1)).Accepted());
    REQUIRE(mailbox.Enqueue(make_env(3)).Accepted());

    // Coordinated closure via registry automatically cancels queued & buffered envelopes.
    REQUIRE(registry.Close(open_a.key) == CloseStatus::ClosedPhysically);
    REQUIRE(mailbox.CancelSession(open_a.key) == 0);
    REQUIRE(restitutions == 2);

    int handler_calls = 0;
    REQUIRE(mailbox.DeliverOne(open_a.key, [&](const EventEnvelope&) {
        ++handler_calls;
        return true;
    }).outcome == DeliveryOutcome::RejectedSessionNotReady);

    REQUIRE(handler_calls == 0);
    REQUIRE(restitutions == 2);

    const AccountingSummary acc = mailbox.HostAccounting();
    REQUIRE(acc.IsDrained());
    REQUIRE(acc.accepted == 2 && acc.processed == 0 && acc.queued == 0 && acc.cancelled == 2);
    REQUIRE(acc.accepted == acc.processed + acc.queued + acc.cancelled);
}

void TestCloseDuringDeliveryWithCallbackAlreadyEntered() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
    REQUIRE(open_a.Succeeded());
    REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);

    int restitutions[3] = {0, 0, 0};
    for (int i = 0; i < 3; ++i) {
        EventEnvelope env{};
        env.target = open_a.key;
        env.payload_tag = static_cast<std::uint64_t>(i + 1);
        env.restitution = PayloadRestitution([&restitutions, i]() {
            ++restitutions[i];
            return true;
        });
        REQUIRE(mailbox.Enqueue(std::move(env)).Accepted());
    }

    std::vector<std::uint64_t> applied;
    const auto results = mailbox.DrainReady(open_a.key, [&](const EventEnvelope& env) {
        applied.push_back(env.payload_tag);
        if (env.payload_tag == 1) {
            // Session closes while callback 1 is already entered:
            // remaining queued items (2, 3) are cancelled immediately, while
            // physical closure waits until this active callback returns.
            REQUIRE(registry.Close(open_a.key) == CloseStatus::ClosedLogicallyPendingDrain);
            REQUIRE(!registry.IsPhysicallyClosed(open_a.key));
            REQUIRE(mailbox.CancelSession(open_a.key) == 0);
        }
        return true;
    });

    REQUIRE(registry.IsPhysicallyClosed(open_a.key));

    REQUIRE(results.size() == 1);
    REQUIRE(results[0].outcome == DeliveryOutcome::Applied);
    REQUIRE(applied.size() == 1 && applied[0] == 1);
    REQUIRE(restitutions[0] == 1 && restitutions[1] == 1 && restitutions[2] == 1);

    // Late enqueue after close is rejected and restored once.
    int late_rest = 0;
    EventEnvelope late{};
    late.target = open_a.key;
    late.restitution = PayloadRestitution([&late_rest]() {
        ++late_rest;
        return true;
    });
    REQUIRE(mailbox.Enqueue(std::move(late)).status ==
            EnqueueStatus::RejectedSessionClosingOrClosed);
    REQUIRE(late_rest == 1);

    const AccountingSummary acc = mailbox.HostAccounting();
    REQUIRE(acc.IsDrained());
    REQUIRE(acc.accepted == 3 && acc.processed == 1 && acc.cancelled == 2 && acc.queued == 0);
    REQUIRE(acc.accepted == acc.processed + acc.queued + acc.cancelled);
}

void TestMapAndCombatRevisionReplacedWithoutClosing() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
    REQUIRE(open_a.Succeeded());
    REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);
    REQUIRE(mailbox.SetWorldRevision(open_a.key, WorldRevision{1, 1}));

    int restitutions = 0;
    auto enqueue_guarded = [&](std::uint64_t tag, RevisionGuard guard) {
        EventEnvelope env{};
        env.target = open_a.key;
        env.category = EventCategory::AsyncResult;
        env.revision_guard = guard;
        env.payload_tag = tag;
        env.restitution = PayloadRestitution([&restitutions]() {
            ++restitutions;
            return true;
        });
        REQUIRE(mailbox.Enqueue(std::move(env)).Accepted());
    };

    // Pending results for map 1 and combat 1.
    enqueue_guarded(10, RevisionGuard{1, std::nullopt, std::nullopt});
    enqueue_guarded(20, RevisionGuard{std::nullopt, 1, std::nullopt});

    // Replace map and combat revisions without closing session A.
    REQUIRE(mailbox.AdvanceMapRevision(open_a.key) == 2);
    REQUIRE(mailbox.AdvanceCombatRevision(open_a.key) == 2);
    REQUIRE(registry.IsReady(open_a.key));

    // Pending results for new map 2 and combat 2.
    enqueue_guarded(30, RevisionGuard{2, std::nullopt, std::nullopt});
    enqueue_guarded(40, RevisionGuard{std::nullopt, 2, std::nullopt});

    std::vector<std::uint64_t> applied;
    const auto results = mailbox.DrainReady(open_a.key, [&](const EventEnvelope& env) {
        applied.push_back(env.payload_tag);
        return true;
    });

    REQUIRE(results.size() == 4);
    REQUIRE(results[0].outcome == DeliveryOutcome::RejectedStaleMapRevision);
    REQUIRE(results[1].outcome == DeliveryOutcome::RejectedStaleCombatRevision);
    REQUIRE(results[2].outcome == DeliveryOutcome::Applied);
    REQUIRE(results[3].outcome == DeliveryOutcome::Applied);
    REQUIRE(applied.size() == 2 && applied[0] == 30 && applied[1] == 40);
    REQUIRE(restitutions == 4);

    const AccountingSummary acc = mailbox.HostAccounting();
    REQUIRE(acc.IsDrained());
    REQUIRE(acc.accepted == 4 && acc.processed == 2 && acc.cancelled == 2);
    REQUIRE(acc.accepted == acc.processed + acc.queued + acc.cancelled);
}

void TestEntityRecreatedRejectsOldIncarnation() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
    REQUIRE(open_a.Succeeded());
    REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);
    REQUIRE(mailbox.SetEntityIncarnation(open_a.key, EntityStamp{42, 1}));

    int restitutions = 0;
    EventEnvelope old_entity_res{};
    old_entity_res.target = open_a.key;
    old_entity_res.revision_guard.expected_entity = EntityStamp{42, 1};
    old_entity_res.payload_tag = 1;
    old_entity_res.restitution = PayloadRestitution([&restitutions]() {
        ++restitutions;
        return true;
    });
    REQUIRE(mailbox.Enqueue(std::move(old_entity_res)).Accepted());

    // Destroy and recreate entity 42 with incarnation 2.
    REQUIRE(mailbox.RemoveEntity(open_a.key, 42));
    REQUIRE(mailbox.SetEntityIncarnation(open_a.key, EntityStamp{42, 2}));

    EventEnvelope new_entity_res{};
    new_entity_res.target = open_a.key;
    new_entity_res.revision_guard.expected_entity = EntityStamp{42, 2};
    new_entity_res.payload_tag = 2;
    new_entity_res.restitution = PayloadRestitution([&restitutions]() {
        ++restitutions;
        return true;
    });
    REQUIRE(mailbox.Enqueue(std::move(new_entity_res)).Accepted());

    std::vector<std::uint64_t> applied;
    const auto results = mailbox.DrainReady(open_a.key, [&](const EventEnvelope& env) {
        applied.push_back(env.payload_tag);
        return true;
    });

    REQUIRE(results.size() == 2);
    REQUIRE(results[0].outcome == DeliveryOutcome::RejectedStaleEntityIncarnation);
    REQUIRE(results[1].outcome == DeliveryOutcome::Applied);
    REQUIRE(applied.size() == 1 && applied[0] == 2);
    REQUIRE(restitutions == 2);
    REQUIRE(mailbox.HostAccounting().IsDrained());
}

void TestConcurrentCancellationAndHandlerErrorAndFailedRestitution() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
    REQUIRE(open_a.Succeeded());
    REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);

    int rest1 = 0;
    int rest2 = 0;

    // Envelope 1 will suffer concurrent close + cancel + thrown exception AND failed restitution.
    EventEnvelope env1{};
    env1.target = open_a.key;
    env1.payload_tag = 1;
    env1.restitution = PayloadRestitution([&rest1]() {
        ++rest1;
        return false;  // Simulate restitution failure.
    });
    REQUIRE(mailbox.Enqueue(std::move(env1)).Accepted());

    EventEnvelope env2{};
    env2.target = open_a.key;
    env2.payload_tag = 2;
    env2.restitution = PayloadRestitution([&rest2]() {
        ++rest2;
        return true;
    });
    REQUIRE(mailbox.Enqueue(std::move(env2)).Accepted());

    const DeliveryResult r1 = mailbox.DeliverOne(open_a.key, [&](const EventEnvelope&) -> bool {
        REQUIRE(registry.Close(open_a.key) == CloseStatus::ClosedLogicallyPendingDrain);
        REQUIRE(mailbox.CancelSession(open_a.key) == 0);
        throw std::runtime_error("concurrent handler error");
    });

    // Envelope 1's restitution failed: physical closure and host shutdown MUST stay blocked.
    REQUIRE(!registry.IsPhysicallyClosed(open_a.key));
    REQUIRE(!registry.CanCompleteHostShutdown());

    REQUIRE(r1.outcome == DeliveryOutcome::FailedHandler);
    REQUIRE(r1.restitution_invoked && !r1.restitution_succeeded);
    REQUIRE(rest1 == 1);
    REQUIRE(rest2 == 1);

    const AccountingSummary acc = mailbox.HostAccounting();
    REQUIRE(acc.IsDrained());
    REQUIRE(acc.accepted == 2 && acc.failed == 1 && acc.cancelled == 1 && acc.processed == 0);
    REQUIRE(acc.restitutions_expected == 2 && acc.restitutions_executed == 2);
    REQUIRE(acc.restitutions_failed == 1);
}

void TestTwentyFullCyclesTwoOwnersReferenceScenario() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    std::unordered_set<std::uint64_t> seen_generations;
    int active_subscriptions = 0;
    int cross_mutations = 0;

    auto open_session = [&](OwnerTag owner, std::uint64_t initial_map) -> SessionKey {
        const OpenResult res = registry.BeginOpen(owner);
        REQUIRE(res.Succeeded());
        // Verify generation is strictly never reused.
        REQUIRE(seen_generations.insert(res.key.generation.value).second);

        // Register subscription obligation.
        REQUIRE(registry.AcquireForOpening(
                    res.key,
                    [&active_subscriptions](ObligationId) {
                        ++active_subscriptions;
                        return true;
                    },
                    ObligationSpec{[&active_subscriptions]() {
                        --active_subscriptions;
                        return ReleaseOutcome::Completed;
                    }}) == AcquireStatus::Acquired);

        REQUIRE(registry.Publish(res.key) == TransitionStatus::Applied);
        REQUIRE(mailbox.SetWorldRevision(res.key, WorldRevision{initial_map, 1}));
        REQUIRE(mailbox.SetEntityIncarnation(res.key, EntityStamp{owner.value, 1}));
        return res.key;
    };

    SessionKey key_a = open_session(OwnerTag{1}, 1);
    SessionKey key_b = open_session(OwnerTag{2}, 100);

    std::uint64_t owner1_state = 0;
    std::uint64_t owner2_state = 0;
    std::uint64_t expected_owner1_mutations = 0;
    std::uint64_t expected_owner2_mutations = 0;

    for (int cycle = 0; cycle < 20; ++cycle) {
        // Alternate closing owner A (even cycles) and owner B (odd cycles).
        const bool close_a = (cycle % 2 == 0);
        const OwnerTag closing_owner = close_a ? OwnerTag{1} : OwnerTag{2};
        SessionKey& closing_key = close_a ? key_a : key_b;
        const SessionKey& survivor_key = close_a ? key_b : key_a;

        const std::uint64_t survivor_map = mailbox.WorldRevisionOf(survivor_key)->map_revision;
        const std::uint64_t closing_map = mailbox.WorldRevisionOf(closing_key)->map_revision;

        // Both sessions receive independent mutations; verify zero cross-mutation.
        int cycle_restitutions_expected = 0;
        int cycle_restitutions_done = 0;
        auto track_rest = [&]() {
            ++cycle_restitutions_expected;
            return PayloadRestitution([&cycle_restitutions_done]() {
                ++cycle_restitutions_done;
                return true;
            });
        };

        EventEnvelope mut_survivor{};
        mut_survivor.target = survivor_key;
        mut_survivor.revision_guard.expected_map_revision = survivor_map;
        mut_survivor.payload_tag = close_a ? 2 : 1;
        mut_survivor.restitution = track_rest();
        REQUIRE(mailbox.Enqueue(std::move(mut_survivor)).Accepted());

        EventEnvelope mut_closing{};
        mut_closing.target = closing_key;
        mut_closing.revision_guard.expected_map_revision = closing_map;
        mut_closing.payload_tag = close_a ? 1 : 2;
        mut_closing.restitution = track_rest();
        REQUIRE(mailbox.Enqueue(std::move(mut_closing)).Accepted());

        auto dispatch_handler = [&](const EventEnvelope& env) {
            if (env.target == key_a) {
                if (env.payload_tag != 1) {
                    ++cross_mutations;
                }
                ++owner1_state;
            } else if (env.target == key_b) {
                if (env.payload_tag != 2) {
                    ++cross_mutations;
                }
                ++owner2_state;
            } else {
                ++cross_mutations;
                return false;
            }
            return true;
        };

        const auto step1 = mailbox.DrainAllReady(dispatch_handler);
        REQUIRE(step1.size() == 2);
        ++expected_owner1_mutations;
        ++expected_owner2_mutations;

        // Queue an in-flight async load for the closing session, then close it.
        const SessionKey old_key = closing_key;
        EventEnvelope pending_old{};
        pending_old.target = old_key;
        pending_old.category = EventCategory::AsyncResult;
        pending_old.revision_guard.expected_map_revision = closing_map;
        pending_old.payload_tag = close_a ? 1 : 2;
        pending_old.restitution = track_rest();
        REQUIRE(mailbox.Enqueue(std::move(pending_old)).Accepted());

        REQUIRE(registry.Close(old_key) == CloseStatus::ClosedPhysically);
        REQUIRE(mailbox.CancelSession(old_key) == 0);
        REQUIRE(registry.IsReady(survivor_key));

        // Reopen the closed owner on a new map revision.
        const std::uint64_t next_map = closing_map + 10;
        closing_key = open_session(closing_owner, next_map);
        REQUIRE(closing_key.generation.value > old_key.generation.value);

        // Late result from old generation arrives after reopen -> rejected + restitution once.
        EventEnvelope late_old{};
        late_old.target = old_key;
        late_old.category = EventCategory::AsyncResult;
        late_old.payload_tag = close_a ? 1 : 2;
        late_old.restitution = track_rest();
        const EnqueueResult late_res = mailbox.Enqueue(std::move(late_old));
        REQUIRE(late_res.status == EnqueueStatus::RejectedSessionClosingOrClosed);
        REQUIRE(late_res.restitution_invoked && late_res.restitution_succeeded);

        // New result for reopened session + survivor event both succeed cleanly.
        EventEnvelope fresh_reopened{};
        fresh_reopened.target = closing_key;
        fresh_reopened.category = EventCategory::AsyncResult;
        fresh_reopened.revision_guard.expected_map_revision = next_map;
        fresh_reopened.payload_tag = close_a ? 1 : 2;
        fresh_reopened.restitution = track_rest();
        REQUIRE(mailbox.Enqueue(std::move(fresh_reopened)).Accepted());

        EventEnvelope survivor_check{};
        survivor_check.target = survivor_key;
        survivor_check.revision_guard.expected_map_revision = survivor_map;
        survivor_check.payload_tag = close_a ? 2 : 1;
        survivor_check.restitution = track_rest();
        REQUIRE(mailbox.Enqueue(std::move(survivor_check)).Accepted());

        const auto step2 = mailbox.DrainAllReady(dispatch_handler);
        REQUIRE(step2.size() == 2);
        ++expected_owner1_mutations;
        ++expected_owner2_mutations;

        REQUIRE(cycle_restitutions_done == cycle_restitutions_expected);
        REQUIRE(active_subscriptions == 2);
        REQUIRE(mailbox.HostAccounting().IsDrained());
    }

    // Close host cleanly after 20 full cycles.
    registry.BeginHostShutdown();
    mailbox.CancelAll();

    REQUIRE(cross_mutations == 0);
    REQUIRE(owner1_state == expected_owner1_mutations);
    REQUIRE(owner2_state == expected_owner2_mutations);
    REQUIRE(seen_generations.size() == 22);  // 2 initial + 20 reopens, zero reused.
    REQUIRE(active_subscriptions == 0);
    REQUIRE(registry.CanCompleteHostShutdown());
    REQUIRE(!registry.HasIncompleteShutdown());
    REQUIRE(registry.HostObligationBalance().IsPhysicallyClear());
    REQUIRE(registry.HostObligationBalance().released == 22);

    const AccountingSummary host_acc = mailbox.HostAccounting();
    REQUIRE(host_acc.IsDrained());
    REQUIRE(host_acc.accepted == host_acc.processed + host_acc.queued + host_acc.cancelled);
    REQUIRE(host_acc.restitutions_expected == host_acc.restitutions_executed);
    REQUIRE(host_acc.restitutions_failed == 0);
}

void TestResultArrivingDuringOpeningAndAbort() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    // Case A: Result arrives during Opening, deferred until Publish, then applied.
    const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
    REQUIRE(open_a.Succeeded());
    int rest_a = 0;
    EventEnvelope env_a{};
    env_a.target = open_a.key;
    env_a.category = EventCategory::AsyncResult;
    env_a.payload_tag = 11;
    env_a.restitution = PayloadRestitution([&rest_a]() {
        ++rest_a;
        return true;
    });
    REQUIRE(mailbox.Enqueue(std::move(env_a)).Accepted());

    int applied_a = 0;
    REQUIRE(mailbox.DeliverOne(open_a.key, [&](const EventEnvelope&) {
        ++applied_a;
        return true;
    }).outcome == DeliveryOutcome::DeferredOpening);
    REQUIRE(applied_a == 0 && rest_a == 0);

    REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);
    REQUIRE(mailbox.DeliverOne(open_a.key, [&](const EventEnvelope& env) {
        REQUIRE(env.payload_tag == 11);
        ++applied_a;
        return true;
    }).outcome == DeliveryOutcome::Applied);
    REQUIRE(applied_a == 1 && rest_a == 1);

    // Case B: Result arrives during Opening, then Opening aborts -> cancelled without mutating, restitution once.
    const OpenResult open_b = registry.BeginOpen(OwnerTag{2});
    REQUIRE(open_b.Succeeded());
    int rest_b = 0;
    EventEnvelope env_b{};
    env_b.target = open_b.key;
    env_b.category = EventCategory::AsyncResult;
    env_b.payload_tag = 22;
    env_b.restitution = PayloadRestitution([&rest_b]() {
        ++rest_b;
        return true;
    });
    REQUIRE(mailbox.Enqueue(std::move(env_b)).Accepted());

    // AbortOpening automatically coordinates with mailbox to cancel Opening-buffered items.
    REQUIRE(registry.AbortOpening(open_b.key) == CloseStatus::ClosedPhysically);
    REQUIRE(rest_b == 1);
    int applied_b = 0;
    const DeliveryResult dr_b = mailbox.DeliverOne(open_b.key, [&](const EventEnvelope&) {
        ++applied_b;
        return true;
    });
    REQUIRE(dr_b.outcome == DeliveryOutcome::RejectedSessionNotReady);
    REQUIRE(applied_b == 0 && rest_b == 1);

    const AccountingSummary acc = mailbox.HostAccounting();
    REQUIRE(acc.IsDrained());
    REQUIRE(acc.accepted == acc.processed + acc.queued + acc.cancelled);
}

}  // namespace

int main() {
    TestUnknownDestinationObservableErrorNeverFallsBack();
    TestReversedAndOutOfOrderResultsWithSequenceCancellation();
    TestCloseBeforeDeliveryCancelsQueuedAndBuffered();
    TestCloseDuringDeliveryWithCallbackAlreadyEntered();
    TestMapAndCombatRevisionReplacedWithoutClosing();
    TestEntityRecreatedRejectsOldIncarnation();
    TestConcurrentCancellationAndHandlerErrorAndFailedRestitution();
    TestResultArrivingDuringOpeningAndAbort();
    TestTwentyFullCyclesTwoOwnersReferenceScenario();
    std::cout << "PASS: T04 async mailbox & 20-cycle tests passed (9 scenarios).\n";
    return 0;
}
