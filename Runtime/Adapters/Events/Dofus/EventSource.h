#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#include "Runtime/Core/Events/DeliveryResult.h"
#include "Runtime/Core/Events/EventOrder.h"
#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionLifetime.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

namespace single_window::adapters::events::dofus {

// Opaque handle identifying an external client producer bound to one SessionKey.
struct ProducerHandle {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0; }
    constexpr bool operator==(const ProducerHandle& other) const noexcept { return value == other.value; }
    constexpr bool operator!=(const ProducerHandle& other) const noexcept { return value != other.value; }
};

struct ProducerHandleHash {
    std::size_t operator()(const ProducerHandle& h) const noexcept {
        return static_cast<std::size_t>(h.value * 0x9E3779B97F4A7C15ULL);
    }
};

// Subscription reference captured at registration time, pairing the external producer
// handle with its full SessionKey and a monotonic binding incarnation.
struct ProducerSubscription {
    ProducerHandle producer{};
    core::sessions::SessionKey owner{};
    std::uint64_t binding_incarnation = 0;

    constexpr bool IsValid() const noexcept {
        return producer.IsValid() && owner.IsValid() && binding_incarnation != 0;
    }
    constexpr bool operator==(const ProducerSubscription& other) const noexcept {
        return producer == other.producer && owner == other.owner &&
               binding_incarnation == other.binding_incarnation;
    }
    constexpr bool operator!=(const ProducerSubscription& other) const noexcept {
        return !(*this == other);
    }
};

struct IncomingEventData {
    core::events::EventCategory category = core::events::EventCategory::Network;
    std::uint64_t sequence = 0;
    std::uint64_t timestamp_ns = 0;
    std::uint64_t payload_tag = 0;
    std::size_t payload_bytes = 0;
    std::optional<std::uint64_t> deadline_ns{};
    core::events::RevisionGuard revision_guard{};
    bool replaceable_projection = false;
    std::uint64_t projection_key = 0;
    core::events::PayloadRestitution restitution{};
};

// Dofus event source adapter binding every external producer to a SessionKey at
// registration time. Never resolves event destinations via focus or global state.
// Automatically revokes producer bindings upon session closing or host shutdown.
class EventSource final : private core::sessions::ISessionCloseParticipant {
public:
    EventSource(
        core::sessions::SessionRegistry& registry,
        core::events::SessionMailbox& mailbox);
    ~EventSource() override;

    EventSource(const EventSource&) = delete;
    EventSource& operator=(const EventSource&) = delete;

    // Binds producer exclusively to owner + source stream at subscription time.
    // Bare ProducerHandle registrations enforce permanent handle uniqueness per EventSource
    // instance; callers reusing external IDs across close/reopen or re-subscription MUST use
    // SubscribeProducer and emit via the returned ProducerSubscription token.
    bool RegisterProducer(
        ProducerHandle producer,
        core::sessions::SessionKey owner,
        core::events::SourceId source,
        core::events::EventOriginKind origin_kind = core::events::EventOriginKind::SynchronousEvent,
        core::events::OrderingAuthority ordering_authority = core::events::OrderingAuthority::ClientGuaranteed);

    std::optional<ProducerSubscription> SubscribeProducer(
        ProducerHandle producer,
        core::sessions::SessionKey owner,
        core::events::SourceId source,
        core::events::EventOriginKind origin_kind = core::events::EventOriginKind::SynchronousEvent,
        core::events::OrderingAuthority ordering_authority = core::events::OrderingAuthority::ClientGuaranteed);

    bool RevokeProducer(ProducerHandle producer);
    bool RevokeSubscription(const ProducerSubscription& subscription);
    std::size_t RevokeSessionProducers(core::sessions::SessionKey owner);

    bool IsProducerBound(ProducerHandle producer) const noexcept;
    bool IsSubscriptionActive(const ProducerSubscription& subscription) const noexcept;
    std::optional<core::sessions::SessionKey> OwnerOf(ProducerHandle producer) const noexcept;

    // Forwards an incoming synchronous event or deferred continuation from a bound
    // producer into SessionMailbox. Unknown or revoked producers fail observably
    // and execute payload restitution once.
    core::events::EnqueueResult Emit(
        ProducerHandle producer,
        IncomingEventData&& data);
    core::events::EnqueueResult Emit(
        const ProducerSubscription& subscription,
        IncomingEventData&& data);

    core::events::EnqueueResult EmitSynchronous(
        ProducerHandle producer,
        IncomingEventData&& data);
    core::events::EnqueueResult EmitSynchronous(
        const ProducerSubscription& subscription,
        IncomingEventData&& data);

    core::events::EnqueueResult EmitDeferredContinuation(
        ProducerHandle producer,
        IncomingEventData&& data);
    core::events::EnqueueResult EmitDeferredContinuation(
        const ProducerSubscription& subscription,
        IncomingEventData&& data);

    std::size_t ActiveProducerCount() const noexcept { return bindings_.size(); }
    std::size_t ActiveProducerCountFor(core::sessions::SessionKey owner) const noexcept;
    std::uint64_t UnknownProducerRejectionCount() const noexcept {
        return unknown_producer_rejections_;
    }

private:
    struct Binding {
        core::sessions::SessionBinding identity{};
        core::events::SourceId source{};
        core::events::EventOriginKind origin_kind = core::events::EventOriginKind::SynchronousEvent;
        core::events::OrderingAuthority ordering_authority =
            core::events::OrderingAuthority::ClientGuaranteed;
    };

    void OnSessionClosing(core::sessions::SessionKey key) override;
    void OnHostShutdown() override;
    bool HasPendingWork(core::sessions::SessionKey /*key*/) const noexcept override { return false; }
    bool HasAnyPendingWork() const noexcept override { return false; }
    void OnRegistryDestroyed(core::sessions::SessionRegistry* registry) noexcept override;

    core::events::EnqueueResult EmitChecked(
        ProducerHandle producer,
        const ProducerSubscription* expected_subscription,
        std::optional<core::events::EventOriginKind> expected_origin,
        IncomingEventData&& data);

    core::sessions::SessionRegistry* registry_ = nullptr;
    core::events::SessionMailbox& mailbox_;
    std::unordered_map<ProducerHandle, Binding, ProducerHandleHash> bindings_{};
    std::unordered_set<ProducerHandle, ProducerHandleHash> used_bare_producers_{};
    std::uint64_t unknown_producer_rejections_ = 0;
};

}  // namespace single_window::adapters::events::dofus
