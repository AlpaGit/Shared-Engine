#include "Runtime/Adapters/Events/Dofus/EventSource.h"

#include <utility>

namespace single_window::adapters::events::dofus {

EventSource::EventSource(
    core::sessions::SessionRegistry& registry,
    core::events::SessionMailbox& mailbox)
    : registry_(&registry), mailbox_(mailbox) {
    registry_->AttachCloseParticipant(this);
}

EventSource::~EventSource() {
    if (registry_ != nullptr) {
        registry_->DetachCloseParticipant(this);
        registry_ = nullptr;
    }
}

void EventSource::OnSessionClosing(core::sessions::SessionKey key) {
    RevokeSessionProducers(key);
}

void EventSource::OnHostShutdown() {
    bindings_.clear();
}

void EventSource::OnRegistryDestroyed(core::sessions::SessionRegistry* registry) noexcept {
    if (registry_ == registry) {
        registry_ = nullptr;
    }
}

bool EventSource::RegisterProducer(
    ProducerHandle producer,
    core::sessions::SessionKey owner,
    core::events::SourceId source,
    core::events::EventOriginKind origin_kind,
    core::events::OrderingAuthority ordering_authority) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread() ||
        !producer.IsValid() || !owner.IsValid() || !source.IsValid()) {
        return false;
    }
    if (owner.host != registry_->Host()) {
        return false;
    }
    const auto state = registry_->StateOf(owner);
    if (!state.has_value() ||
        (*state != core::sessions::SessionState::Opening &&
         *state != core::sessions::SessionState::Ready)) {
        return false;
    }
    // Bare ProducerHandles carry no binding incarnation, so reusing a retired bare handle
    // would alias stale continuations onto the new owner. Require SubscribeProducer for reuse.
    if (bindings_.find(producer) != bindings_.end() ||
        used_bare_producers_.find(producer) != used_bare_producers_.end()) {
        return false;
    }
    bindings_.emplace(producer, Binding{{owner}, source, origin_kind, ordering_authority});
    used_bare_producers_.insert(producer);
    return true;
}

std::optional<ProducerSubscription> EventSource::SubscribeProducer(
    ProducerHandle producer,
    core::sessions::SessionKey owner,
    core::events::SourceId source,
    core::events::EventOriginKind origin_kind,
    core::events::OrderingAuthority ordering_authority) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread() ||
        !producer.IsValid() || !owner.IsValid() || !source.IsValid()) {
        return std::nullopt;
    }
    if (bindings_.find(producer) != bindings_.end()) {
        return std::nullopt;
    }
    const auto binding = registry_->ReserveBinding(owner);
    if (!binding) return std::nullopt;
    bindings_.emplace(producer, Binding{*binding, source, origin_kind, ordering_authority});
    return ProducerSubscription{producer, owner, binding->incarnation};
}

bool EventSource::RevokeProducer(ProducerHandle producer) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return false;
    }
    const auto it = bindings_.find(producer);
    if (it == bindings_.end() || !it->second.identity.IsBare()) return false;
    bindings_.erase(it);
    return true;
}

bool EventSource::RevokeSubscription(const ProducerSubscription& subscription) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return false;
    }
    const auto it = bindings_.find(subscription.producer);
    if (it == bindings_.end() || !it->second.identity.Accepts(&subscription)) {
        return false;
    }
    bindings_.erase(it);
    return true;
}

std::size_t EventSource::RevokeSessionProducers(core::sessions::SessionKey owner) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return 0u;
    }
    std::size_t removed = 0u;
    for (auto it = bindings_.begin(); it != bindings_.end();) {
        if (it->second.identity.owner == owner) {
            it = bindings_.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    return removed;
}

bool EventSource::IsProducerBound(ProducerHandle producer) const noexcept {
    return bindings_.find(producer) != bindings_.end();
}

bool EventSource::IsSubscriptionActive(const ProducerSubscription& subscription) const noexcept {
    const auto it = bindings_.find(subscription.producer);
    return it != bindings_.end() && it->second.identity.Accepts(&subscription);
}

std::optional<core::sessions::SessionKey> EventSource::OwnerOf(
    ProducerHandle producer) const noexcept {
    const auto it = bindings_.find(producer);
    if (it == bindings_.end()) {
        return std::nullopt;
    }
    return it->second.identity.owner;
}

std::size_t EventSource::ActiveProducerCountFor(
    core::sessions::SessionKey owner) const noexcept {
    std::size_t count = 0u;
    for (const auto& [handle, binding] : bindings_) {
        (void)handle;
        if (binding.identity.owner == owner) {
            ++count;
        }
    }
    return count;
}

core::events::EnqueueResult EventSource::Emit(
    ProducerHandle producer,
    IncomingEventData&& data) {
    return EmitChecked(producer, nullptr, std::nullopt, std::move(data));
}

core::events::EnqueueResult EventSource::Emit(
    const ProducerSubscription& subscription,
    IncomingEventData&& data) {
    return EmitChecked(subscription.producer, &subscription, std::nullopt, std::move(data));
}

core::events::EnqueueResult EventSource::EmitSynchronous(
    ProducerHandle producer,
    IncomingEventData&& data) {
    return EmitChecked(
        producer, nullptr, core::events::EventOriginKind::SynchronousEvent, std::move(data));
}

core::events::EnqueueResult EventSource::EmitSynchronous(
    const ProducerSubscription& subscription,
    IncomingEventData&& data) {
    return EmitChecked(
        subscription.producer,
        &subscription,
        core::events::EventOriginKind::SynchronousEvent,
        std::move(data));
}

core::events::EnqueueResult EventSource::EmitDeferredContinuation(
    ProducerHandle producer,
    IncomingEventData&& data) {
    return EmitChecked(
        producer, nullptr, core::events::EventOriginKind::DeferredContinuation, std::move(data));
}

core::events::EnqueueResult EventSource::EmitDeferredContinuation(
    const ProducerSubscription& subscription,
    IncomingEventData&& data) {
    return EmitChecked(
        subscription.producer,
        &subscription,
        core::events::EventOriginKind::DeferredContinuation,
        std::move(data));
}

core::events::EnqueueResult EventSource::EmitChecked(
    ProducerHandle producer,
    const ProducerSubscription* expected_subscription,
    std::optional<core::events::EventOriginKind> expected_origin,
    IncomingEventData&& data) {
    using core::events::EnqueueStatus;

    auto reject_local = [&](EnqueueStatus status) -> core::events::EnqueueResult {
        bool invoked = false;
        bool ok = true;
        if (data.restitution.HasCallback() && !data.restitution.WasExecuted()) {
            invoked = true;
            ok = data.restitution.ExecuteOnce();
        }
        return {status, invoked, ok};
    };

    auto reject_unknown = [&]() -> core::events::EnqueueResult {
        ++unknown_producer_rejections_;
        // Forward an invalid-key envelope so host mailbox accounting observes the rejection too.
        core::events::EventEnvelope unknown_env{};
        unknown_env.target = {};
        unknown_env.order.monotonic_timestamp = data.timestamp_ns;
        unknown_env.payload_tag = data.payload_tag;
        unknown_env.payload_bytes = data.payload_bytes;
        unknown_env.restitution = std::move(data.restitution);
        const auto res = mailbox_.EnqueueAt(std::move(unknown_env), data.timestamp_ns);
        return {EnqueueStatus::RejectedUnknownSession, res.restitution_invoked, res.restitution_succeeded};
    };

    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return reject_local(EnqueueStatus::RejectedWrongThread);
    }

    const auto it = bindings_.find(producer);
    if (it == bindings_.end()) {
        return reject_unknown();
    }

    const Binding& binding = it->second;
    if (!binding.identity.Accepts(expected_subscription)) {
        return reject_unknown();
    }

    if (expected_origin.has_value() && binding.origin_kind != *expected_origin) {
        ++unknown_producer_rejections_;
        return reject_local(EnqueueStatus::RejectedInvalidKey);
    }

    core::events::EventEnvelope env{};
    env.target = binding.identity.owner;
    env.order.source = binding.source;
    env.order.sequence = data.sequence;
    env.order.monotonic_timestamp = data.timestamp_ns;
    env.category = data.category;
    env.origin_kind = binding.origin_kind;
    env.ordering_authority = binding.ordering_authority;
    env.revision_guard = data.revision_guard;
    env.payload_tag = data.payload_tag;
    env.payload_bytes = data.payload_bytes;
    env.deadline_ns = data.deadline_ns;
    env.replaceable_projection = data.replaceable_projection;
    env.projection_key = data.projection_key;
    env.restitution = std::move(data.restitution);

    return mailbox_.EnqueueAt(std::move(env), data.timestamp_ns);
}

}  // namespace single_window::adapters::events::dofus
