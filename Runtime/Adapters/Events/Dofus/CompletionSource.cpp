#include "Runtime/Adapters/Events/Dofus/CompletionSource.h"

#include <utility>

namespace single_window::adapters::events::dofus {

CompletionSource::CompletionSource(
    core::sessions::SessionRegistry& registry,
    core::events::SessionMailbox& mailbox)
    : registry_(&registry), mailbox_(mailbox) {
    registry_->AttachCloseParticipant(this);
}

CompletionSource::~CompletionSource() {
    if (registry_ != nullptr) {
        registry_->DetachCloseParticipant(this);
        registry_ = nullptr;
    }
}

void CompletionSource::OnSessionClosing(core::sessions::SessionKey key) {
    RevokeSessionOperations(key);
}

void CompletionSource::OnHostShutdown() {
    pending_.clear();
}

void CompletionSource::OnRegistryDestroyed(core::sessions::SessionRegistry* registry) noexcept {
    if (registry_ == registry) {
        registry_ = nullptr;
    }
}

std::optional<OperationToken> CompletionSource::ReserveOperation(
    const OperationReserveRequest& request) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread() ||
        !request.owner.IsValid() || !request.source.IsValid()) {
        return std::nullopt;
    }
    if (request.sequence != 0u) {
        for (const auto& [tok, op] : pending_) {
            (void)tok;
            if (op.request.owner == request.owner &&
                op.request.source == request.source &&
                op.request.sequence == request.sequence) {
                return std::nullopt;
            }
        }
    }
    const auto binding = registry_->ReserveBinding(request.owner);
    if (!binding) return std::nullopt;
    const OperationToken token{binding->incarnation, binding->owner};
    pending_.emplace(token, PendingOp{request});
    return token;
}

core::events::EnqueueResult CompletionSource::CompleteOperation(
    OperationToken token,
    OperationCompletionData&& data) {
    using core::events::EnqueueStatus;

    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        bool invoked = false;
        bool ok = true;
        if (data.restitution.HasCallback() && !data.restitution.WasExecuted()) {
            invoked = true;
            ok = data.restitution.ExecuteOnce();
        }
        return {EnqueueStatus::RejectedWrongThread, invoked, ok};
    }

    const auto it = pending_.find(token);
    if (it == pending_.end()) {
        ++late_completion_rejections_;
        core::events::EventEnvelope late_env{};
        late_env.target = {};
        late_env.order.monotonic_timestamp = data.timestamp_ns;
        late_env.origin_kind = core::events::EventOriginKind::OperationResult;
        late_env.payload_tag = data.payload_tag;
        late_env.payload_bytes = data.payload_bytes;
        late_env.restitution = std::move(data.restitution);
        const auto res = mailbox_.EnqueueAt(std::move(late_env), data.timestamp_ns);
        return {EnqueueStatus::RejectedSequenceCancelled, res.restitution_invoked, res.restitution_succeeded};
    }

    const OperationReserveRequest req = it->second.request;
    pending_.erase(it);

    core::events::EventEnvelope env{};
    env.target = req.owner;
    env.order.source = req.source;
    env.order.sequence = req.sequence;
    env.order.monotonic_timestamp = data.timestamp_ns;
    env.category = req.category;
    env.origin_kind = core::events::EventOriginKind::OperationResult;
    env.ordering_authority = req.ordering_authority;
    env.revision_guard = req.revision_guard;
    env.payload_tag = data.payload_tag;
    env.payload_bytes = data.payload_bytes;
    env.deadline_ns = data.deadline_ns;
    env.restitution = std::move(data.restitution);

    return mailbox_.EnqueueAt(std::move(env), data.timestamp_ns);
}

bool CompletionSource::CancelOperation(OperationToken token) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return false;
    }
    const auto it = pending_.find(token);
    if (it == pending_.end()) {
        return false;
    }
    const OperationReserveRequest req = it->second.request;
    pending_.erase(it);
    if (req.sequence != 0u) {
        mailbox_.CancelSequence(req.owner, req.source, req.sequence);
    }
    return true;
}

std::size_t CompletionSource::RevokeSessionOperations(core::sessions::SessionKey owner) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return 0u;
    }
    std::size_t removed = 0u;
    for (auto it = pending_.begin(); it != pending_.end();) {
        if (it->second.request.owner == owner) {
            it = pending_.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    return removed;
}

bool CompletionSource::IsPending(OperationToken token) const noexcept {
    return pending_.find(token) != pending_.end();
}

std::size_t CompletionSource::PendingOperationCountFor(
    core::sessions::SessionKey owner) const noexcept {
    std::size_t count = 0u;
    for (const auto& [tok, op] : pending_) {
        (void)tok;
        if (op.request.owner == owner) {
            ++count;
        }
    }
    return count;
}

}  // namespace single_window::adapters::events::dofus
