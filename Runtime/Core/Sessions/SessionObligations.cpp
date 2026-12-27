#include "Runtime/Core/Sessions/SessionRegistry.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace single_window::core::sessions {

std::optional<ObligationId> SessionRegistry::ReserveObligation(SessionKey key, ObligationSpec spec) {
    if (!IsOnOwnerThread() || !key.IsValid() || key.host != host_) {
        return std::nullopt;
    }
    const auto it = sessions_.find(key);
    if (it == sessions_.end()) {
        return std::nullopt;
    }
    SessionRecord& record = it->second;
    if (record.state != SessionState::Opening && record.state != SessionState::Ready) {
        return std::nullopt;
    }

    const auto id = AllocateObligationId();
    if (!id.has_value()) {
        return std::nullopt;
    }

    ObligationRecord obligation{};
    obligation.id = *id;
    obligation.state = ObligationState::Reserved;
    obligation.release = std::move(spec.release);
    obligation.idempotent = spec.idempotent;
    obligation.release_deadline = spec.release_deadline;
    record.obligations.push_back(std::move(obligation));
    return id;
}

TransitionStatus SessionRegistry::CommitObligation(SessionKey key, ObligationId obligation_id) {
    if (!IsOnOwnerThread()) {
        return TransitionStatus::WrongThread;
    }
    if (!key.IsValid()) {
        return TransitionStatus::InvalidKey;
    }
    if (key.host != host_) {
        return TransitionStatus::WrongHostIncarnation;
    }
    const auto it = sessions_.find(key);
    if (it == sessions_.end()) {
        return TransitionStatus::UnknownSession;
    }

    SessionRecord& record = it->second;
    ObligationRecord* obligation = FindObligation(record, obligation_id);
    if (obligation == nullptr) {
        return TransitionStatus::UnknownObligation;
    }
    if (obligation->state != ObligationState::Reserved) {
        return TransitionStatus::ObligationInvalidState;
    }

    if (record.state == SessionState::Opening || record.state == SessionState::Ready) {
        obligation->state = ObligationState::Held;
        return TransitionStatus::Applied;
    }

    obligation->state = ObligationState::Held;
    ExecuteReleaseOnce(record, *obligation);
    RecomputeClosureStatus(record);
    // Close ran while this reservation was outstanding. The final commit
    // can now free an exclusive owner, even with no later drain callback.
    NotifyIfPhysicallyClosed(record);
    if (const auto post = sessions_.find(key); post != sessions_.end()) {
        CompactAndArchiveIfClosed(post->second);
    }
    return TransitionStatus::Applied;
}

TransitionStatus SessionRegistry::CancelReservation(SessionKey key, ObligationId obligation_id) {
    if (!IsOnOwnerThread()) {
        return TransitionStatus::WrongThread;
    }
    if (!key.IsValid()) {
        return TransitionStatus::InvalidKey;
    }
    if (key.host != host_) {
        return TransitionStatus::WrongHostIncarnation;
    }
    const auto it = sessions_.find(key);
    if (it == sessions_.end()) {
        return TransitionStatus::UnknownSession;
    }

    SessionRecord& record = it->second;
    ObligationRecord* obligation = FindObligation(record, obligation_id);
    if (obligation == nullptr) {
        return TransitionStatus::UnknownObligation;
    }
    if (obligation->state != ObligationState::Reserved) {
        return TransitionStatus::ObligationInvalidState;
    }

    obligation->state = ObligationState::Released;
    obligation->release = {};
    RecomputeClosureStatus(record);
    NotifyIfPhysicallyClosed(record);
    if (const auto post = sessions_.find(key); post != sessions_.end()) {
        CompactAndArchiveIfClosed(post->second);
    }
    return TransitionStatus::Applied;
}

AcquireStatus SessionRegistry::AcquireForOpening(
    SessionKey key,
    const std::function<bool(ObligationId)>& acquire_fn,
    ObligationSpec spec) {
    if (!IsOnOwnerThread()) {
        return AcquireStatus::WrongThread;
    }
    if (!key.IsValid() || key.host != host_) {
        return AcquireStatus::InvalidSession;
    }
    const auto pre_it = sessions_.find(key);
    if (pre_it == sessions_.end() || pre_it->second.state != SessionState::Opening) {
        return AcquireStatus::InvalidSession;
    }

    const auto obligation_id = ReserveObligation(key, std::move(spec));
    if (!obligation_id.has_value()) {
        return AcquireStatus::ObligationOverflow;
    }

    bool acquired = false;
    if (acquire_fn) {
        try {
            acquired = acquire_fn(*obligation_id);
        } catch (...) {
            acquired = false;
        }
    }

    const auto post_it = sessions_.find(key);
    if (post_it == sessions_.end()) {
        return AcquireStatus::InvalidSession;
    }
    SessionRecord& record = post_it->second;

    if (!acquired) {
        const bool closed_inline = record.logically_closed;
        CancelReservation(key, *obligation_id);
        if (!closed_inline) {
            AbortOpening(key, FaultReason::OpeningFailed);
        }
        return AcquireStatus::FailedAndRolledBack;
    }

    const bool still_opening = (record.state == SessionState::Opening);
    CommitObligation(key, *obligation_id);
    return still_opening ? AcquireStatus::Acquired : AcquireStatus::AcquiredThenReleasedOnClose;
}

TransitionStatus SessionRegistry::CompletePendingRelease(SessionKey key, ObligationId obligation_id) {
    if (!IsOnOwnerThread()) {
        return TransitionStatus::WrongThread;
    }
    if (!key.IsValid()) {
        return TransitionStatus::InvalidKey;
    }
    if (key.host != host_) {
        return TransitionStatus::WrongHostIncarnation;
    }
    const auto it = sessions_.find(key);
    if (it == sessions_.end()) {
        return TransitionStatus::UnknownSession;
    }

    SessionRecord& record = it->second;
    ObligationRecord* obligation = FindObligation(record, obligation_id);
    if (obligation == nullptr) {
        return TransitionStatus::UnknownObligation;
    }
    if (obligation->state != ObligationState::Releasing) {
        return TransitionStatus::ObligationInvalidState;
    }

    obligation->state = ObligationState::Released;
    obligation->release = {};
    RecomputeClosureStatus(record);
    NotifyIfPhysicallyClosed(record);
    if (const auto post = sessions_.find(key); post != sessions_.end()) {
        CompactAndArchiveIfClosed(post->second);
    }
    return TransitionStatus::Applied;
}

TransitionStatus SessionRegistry::FailPendingRelease(SessionKey key, ObligationId obligation_id) {
    if (!IsOnOwnerThread()) {
        return TransitionStatus::WrongThread;
    }
    if (!key.IsValid()) {
        return TransitionStatus::InvalidKey;
    }
    if (key.host != host_) {
        return TransitionStatus::WrongHostIncarnation;
    }
    const auto it = sessions_.find(key);
    if (it == sessions_.end()) {
        return TransitionStatus::UnknownSession;
    }

    SessionRecord& record = it->second;
    ObligationRecord* obligation = FindObligation(record, obligation_id);
    if (obligation == nullptr) {
        return TransitionStatus::UnknownObligation;
    }
    if (obligation->state != ObligationState::Releasing) {
        return TransitionStatus::ObligationInvalidState;
    }

    obligation->state = ObligationState::Failed;
    if (record.fault == FaultReason::None) {
        record.fault = FaultReason::ObligationReleaseFailed;
    }
    record.state = SessionState::Faulted;
    NotifySessionFaultedOnce(record);
    return TransitionStatus::Applied;
}

TransitionStatus SessionRegistry::RetryFailedObligation(SessionKey key, ObligationId obligation_id) {
    if (!IsOnOwnerThread()) {
        return TransitionStatus::WrongThread;
    }
    if (!key.IsValid()) {
        return TransitionStatus::InvalidKey;
    }
    if (key.host != host_) {
        return TransitionStatus::WrongHostIncarnation;
    }
    const auto it = sessions_.find(key);
    if (it == sessions_.end()) {
        return TransitionStatus::UnknownSession;
    }

    SessionRecord& record = it->second;
    ObligationRecord* obligation = FindObligation(record, obligation_id);
    if (obligation == nullptr) {
        return TransitionStatus::UnknownObligation;
    }
    if (obligation->state != ObligationState::Failed) {
        return TransitionStatus::ObligationInvalidState;
    }
    if (!obligation->idempotent) {
        return TransitionStatus::ObligationNotRetryable;
    }

    // Reentrant callers must not see the same failure as retryable twice.
    obligation->state = ObligationState::Held;
    obligation->release_invoked = false;
    ExecuteReleaseOnce(record, *obligation);
    RecomputeClosureStatus(record);
    NotifyIfPhysicallyClosed(record);
    if (const auto post = sessions_.find(key); post != sessions_.end()) {
        CompactAndArchiveIfClosed(post->second);
    }
    return TransitionStatus::Applied;
}

std::size_t SessionRegistry::ExpireDeadlines(std::uint64_t now) {
    if (!IsOnOwnerThread()) {
        return 0;
    }
    std::size_t expired_count = 0;
    std::vector<SessionKey> newly_faulted;
    for (auto& [key, record] : sessions_) {
        bool session_expired = false;
        for (ObligationRecord& obligation : record.obligations) {
            if (obligation.state == ObligationState::Releasing && obligation.release_deadline != 0 &&
                obligation.release_deadline <= now) {
                obligation.state = ObligationState::Expired;
                session_expired = true;
                ++expired_count;
            }
        }
        if (session_expired) {
            record.fault = FaultReason::ObligationExpired;
            record.state = SessionState::Faulted;
            newly_faulted.push_back(key);
        }
    }
    for (const SessionKey& key : newly_faulted) {
        if (const auto it = sessions_.find(key); it != sessions_.end()) {
            NotifySessionFaultedOnce(it->second);
        }
    }
    return expired_count;
}

SessionRegistry::ObligationRecord* SessionRegistry::FindObligation(
    SessionRecord& record,
    ObligationId id) noexcept {
    for (ObligationRecord& obligation : record.obligations) {
        if (obligation.id == id) {
            return &obligation;
        }
    }
    return nullptr;
}

ObligationBalance SessionRegistry::ComputeBalance(const SessionRecord& record) noexcept {
    if (record.obligations_compacted) {
        return record.compacted_balance;
    }
    ObligationBalance balance{};
    balance.total = static_cast<std::uint64_t>(record.obligations.size());
    for (const ObligationRecord& obligation : record.obligations) {
        switch (obligation.state) {
            case ObligationState::Reserved:
                ++balance.reserved;
                break;
            case ObligationState::Held:
                ++balance.held;
                break;
            case ObligationState::Releasing:
                ++balance.releasing;
                break;
            case ObligationState::Released:
                ++balance.released;
                break;
            case ObligationState::Failed:
                ++balance.failed;
                break;
            case ObligationState::Expired:
                ++balance.expired;
                break;
        }
    }
    return balance;
}

}  // namespace single_window::core::sessions
