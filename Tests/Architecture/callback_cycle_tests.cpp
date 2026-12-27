// T01 runtime check: detects synchronous callback cycles masked behind contracts.

#include <cstdlib>
#include <iostream>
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

// Abstract contract masking a hidden synchronous callback back into the mailbox.
class IBoundarySink {
public:
    virtual ~IBoundarySink() = default;
    virtual void OnSessionMutated(SessionKey source_session) = 0;
};

class SynchronousCycleSink final : public IBoundarySink {
public:
    SynchronousCycleSink(SessionMailbox& mailbox, SessionKey target, DeliveryHandler handler)
        : mailbox_(mailbox), target_(target), handler_(std::move(handler)) {}

    void OnSessionMutated(SessionKey /*source_session*/) override {
        last_result_ = mailbox_.DeliverOne(target_, handler_);
    }

    const DeliveryResult& LastResult() const noexcept { return last_result_; }

private:
    SessionMailbox& mailbox_;
    SessionKey target_;
    DeliveryHandler handler_;
    DeliveryResult last_result_{};
};

void TestDirectSelfReentrantCycleBlocked() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
    REQUIRE(open_a.Succeeded());
    REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);

    int restitutions = 0;
    for (std::uint64_t tag = 1; tag <= 2; ++tag) {
        EventEnvelope env{};
        env.target = open_a.key;
        env.payload_tag = tag;
        env.restitution = PayloadRestitution([&restitutions]() {
            ++restitutions;
            return true;
        });
        REQUIRE(mailbox.Enqueue(std::move(env)).Accepted());
    }

    DeliveryOutcome inner_outcome = DeliveryOutcome::Applied;
    int mutation_depth = 0;
    int max_observed_depth = 0;
    std::vector<std::uint64_t> applied;

    DeliveryHandler handler;
    handler = [&](const EventEnvelope& env) {
        ++mutation_depth;
        if (mutation_depth > max_observed_depth) {
            max_observed_depth = mutation_depth;
        }
        applied.push_back(env.payload_tag);
        if (env.payload_tag == 1) {
            // Attempt illegal synchronous self-reentry into A's mailbox.
            const DeliveryResult reentrant = mailbox.DeliverOne(open_a.key, handler);
            inner_outcome = reentrant.outcome;
        }
        --mutation_depth;
        return true;
    };

    const DeliveryResult first = mailbox.DeliverOne(open_a.key, handler);
    REQUIRE(first.outcome == DeliveryOutcome::Applied);
    REQUIRE(inner_outcome == DeliveryOutcome::RejectedReentrantCycle);
    REQUIRE(max_observed_depth == 1);
    REQUIRE(applied.size() == 1 && applied[0] == 1);

    // Second event remains intact and delivers cleanly once the first mutation exits.
    const DeliveryResult second = mailbox.DeliverOne(open_a.key, handler);
    REQUIRE(second.outcome == DeliveryOutcome::Applied);
    REQUIRE(applied.size() == 2 && applied[1] == 2);
    REQUIRE(restitutions == 2);
    REQUIRE(mailbox.HostAccounting().IsDrained());
}

void TestIndirectCrossSessionCallbackCycleBlocked() {
    // Hidden cycle behind contracts: A mutation -> Sink -> B mutation -> Sink -> synchronous DeliverOne(A).
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    const OpenResult open_a = registry.BeginOpen(OwnerTag{1});
    const OpenResult open_b = registry.BeginOpen(OwnerTag{2});
    REQUIRE(open_a.Succeeded() && open_b.Succeeded());
    REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);
    REQUIRE(registry.Publish(open_b.key) == TransitionStatus::Applied);

    int restitutions = 0;
    auto enqueue_tag = [&](SessionKey target, std::uint64_t tag) {
        EventEnvelope env{};
        env.target = target;
        env.payload_tag = tag;
        env.restitution = PayloadRestitution([&restitutions]() {
            ++restitutions;
            return true;
        });
        REQUIRE(mailbox.Enqueue(std::move(env)).Accepted());
    };

    enqueue_tag(open_a.key, 10);
    enqueue_tag(open_a.key, 11);
    enqueue_tag(open_b.key, 20);

    bool a_mid_mutation = false;
    bool a_corrupted = false;
    std::vector<std::uint64_t> applied_a;
    std::vector<std::uint64_t> applied_b;

    DeliveryHandler handler_a;
    DeliveryHandler handler_b;

    // Sink B tries to synchronously re-enter A while A is still on the dispatch stack.
    SynchronousCycleSink sink_b_to_a(mailbox, open_a.key, [&](const EventEnvelope& env) {
        if (a_mid_mutation) {
            a_corrupted = true;
        }
        applied_a.push_back(env.payload_tag);
        return true;
    });

    handler_b = [&](const EventEnvelope& env) {
        applied_b.push_back(env.payload_tag);
        IBoundarySink& abstract_sink = sink_b_to_a;
        abstract_sink.OnSessionMutated(open_b.key);
        return true;
    };

    // Sink A synchronously dispatches B.
    SynchronousCycleSink sink_a_to_b(mailbox, open_b.key, handler_b);

    handler_a = [&](const EventEnvelope& env) {
        REQUIRE(!a_mid_mutation);
        a_mid_mutation = true;
        applied_a.push_back(env.payload_tag);
        if (env.payload_tag == 10) {
            IBoundarySink& abstract_sink = sink_a_to_b;
            abstract_sink.OnSessionMutated(open_a.key);
        }
        a_mid_mutation = false;
        return true;
    };

    const DeliveryResult res_a1 = mailbox.DeliverOne(open_a.key, handler_a);
    REQUIRE(res_a1.outcome == DeliveryOutcome::Applied);
    REQUIRE(sink_a_to_b.LastResult().outcome == DeliveryOutcome::Applied);
    REQUIRE(sink_b_to_a.LastResult().outcome == DeliveryOutcome::RejectedReentrantCycle);
    REQUIRE(!a_corrupted);
    REQUIRE(applied_a.size() == 1 && applied_a[0] == 10);
    REQUIRE(applied_b.size() == 1 && applied_b[0] == 20);

    // Event 11 for A was not corrupted or lost; it delivers cleanly afterward.
    const DeliveryResult res_a2 = mailbox.DeliverOne(open_a.key, handler_a);
    REQUIRE(res_a2.outcome == DeliveryOutcome::Applied);
    REQUIRE(applied_a.size() == 2 && applied_a[1] == 11);
    REQUIRE(restitutions == 3);
    REQUIRE(mailbox.HostAccounting().IsDrained());
}

}  // namespace

int main() {
    TestDirectSelfReentrantCycleBlocked();
    TestIndirectCrossSessionCallbackCycleBlocked();
    std::cout << "PASS: T01 runtime callback cycle tests passed.\n";
    return 0;
}
