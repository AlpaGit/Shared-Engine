#include "Runtime/Core/Sessions/SessionRegistry.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace single_window::core::sessions {

CloseStatus SessionRegistry::AbortOpening(SessionKey key, FaultReason reason) {
    if (!IsOnOwnerThread()) {
        return CloseStatus::WrongThread;
    }
    if (!key.IsValid()) {
        return CloseStatus::InvalidKey;
    }
    if (key.host != host_) {
        return CloseStatus::WrongHostIncarnation;
    }
    const auto it = sessions_.find(key);
    if (it == sessions_.end()) {
        return CloseStatus::UnknownSession;
    }

    SessionRecord& record = it->second;
    if (record.state == SessionState::Closed) {
        return CloseStatus::AlreadyClosed;
    }
    if (record.in_teardown) {
        return CloseStatus::AlreadyClosing;
    }
    if (record.fault == FaultReason::None) {
        record.fault = reason;
    }
    return RunTeardown(record, reason);
}

CloseStatus SessionRegistry::Close(SessionKey key) {
    if (!IsOnOwnerThread()) {
        return CloseStatus::WrongThread;
    }
    if (!key.IsValid()) {
        return CloseStatus::InvalidKey;
    }
    if (key.host != host_) {
        return CloseStatus::WrongHostIncarnation;
    }
    const auto it = sessions_.find(key);
    if (it == sessions_.end()) {
        return CloseStatus::UnknownSession;
    }

    SessionRecord& record = it->second;
    if (record.in_teardown) {
        return CloseStatus::AlreadyClosing;
    }
    if (record.state == SessionState::Closed) {
        return CloseStatus::AlreadyClosed;
    }
    if (record.state == SessionState::Closing) {
        return CloseStatus::AlreadyClosing;
    }
    if (record.state == SessionState::Faulted && record.logically_closed) {
        return CloseStatus::ClosedWithFault;
    }
    return RunTeardown(record, record.fault);
}

CloseStatus SessionRegistry::Fault(SessionKey key, FaultReason reason) {
    if (!IsOnOwnerThread()) {
        return CloseStatus::WrongThread;
    }
    if (!key.IsValid()) {
        return CloseStatus::InvalidKey;
    }
    if (key.host != host_) {
        return CloseStatus::WrongHostIncarnation;
    }
    const auto it = sessions_.find(key);
    if (it == sessions_.end()) {
        return CloseStatus::UnknownSession;
    }

    SessionRecord& record = it->second;
    if (record.fault == FaultReason::None) {
        record.fault = (reason == FaultReason::None) ? FaultReason::ExternalFault : reason;
    }
    if (record.in_teardown) {
        return CloseStatus::AlreadyClosing;
    }
    if (record.logically_closed) {
        record.state = SessionState::Faulted;
        NotifySessionFaultedOnce(record);
        return CloseStatus::ClosedWithFault;
    }
    return RunTeardown(record, record.fault);
}

CloseStatus SessionRegistry::RunTeardown(SessionRecord& record, FaultReason fault_if_unclean) {
    const SessionKey closing_key = record.key;

    record.state = SessionState::Closing;
    record.in_teardown = true;

    struct InTeardownGuard {
        SessionRegistry* self;
        SessionKey key;
        bool active = true;
        void Release() noexcept {
            if (!active) return;
            active = false;
            if (const auto it = self->sessions_.find(key); it != self->sessions_.end()) {
                it->second.in_teardown = false;
            }
        }
        ~InTeardownGuard() noexcept { Release(); }
    } teardown_guard{this, closing_key};

    bool participant_closing_threw = false;
    const std::vector<ISessionCloseParticipant*> participants = close_participants_;
    for (ISessionCloseParticipant* participant : participants) {
        if (participant != nullptr) {
            try {
                participant->OnSessionClosing(closing_key);
            } catch (...) {
                participant_closing_threw = true;
            }
        }
    }
    if (participant_closing_threw) {
        RecordParticipantRestitutionFailure(closing_key);
    }

    SessionRecord& post_record = sessions_.at(closing_key);

    for (std::size_t idx = post_record.obligations.size(); idx > 0; --idx) {
        ObligationRecord& obligation = post_record.obligations[idx - 1];
        if (obligation.state == ObligationState::Held) {
            ExecuteReleaseOnce(post_record, obligation);
        }
    }

    teardown_guard.Release();
    post_record.logically_closed = true;

    if (fault_if_unclean != FaultReason::None && post_record.fault == FaultReason::None) {
        post_record.fault = fault_if_unclean;
    }

    RecomputeClosureStatus(post_record);

    if (!post_record.close_notified) {
        post_record.close_notified = true;
        const bool was_published = post_record.was_published;
        bool notify_threw = false;
        const std::vector<ISessionCloseParticipant*> close_listeners = close_participants_;
        for (ISessionCloseParticipant* participant : close_listeners) {
            if (participant != nullptr) {
                try {
                    if (was_published) {
                        participant->OnSessionClosed(closing_key);
                    } else {
                        participant->OnSessionAborted(closing_key);
                    }
                } catch (...) {
                    notify_threw = true;
                }
            }
        }
        if (notify_threw) {
            RecordParticipantRestitutionFailure(closing_key);
            RecomputeClosureStatus(sessions_.at(closing_key));
        }
    }

    SessionRecord& final_record = sessions_.at(closing_key);
    if (final_record.state == SessionState::Faulted) {
        NotifySessionFaultedOnce(final_record);
    }

    const bool participant_pending = AnyParticipantHasPendingWork(closing_key);
    const SessionState final_state = final_record.state;
    const ObligationBalance balance = ComputeBalance(final_record);

    if (!participant_pending) {
        NotifyIfPhysicallyClosed(final_record);
        if (const auto it = sessions_.find(closing_key); it != sessions_.end()) {
            CompactAndArchiveIfClosed(it->second);
        }
    }

    if (final_state == SessionState::Faulted) {
        return CloseStatus::ClosedWithFault;
    }
    if (balance.IsPhysicallyClear() && !participant_pending) {
        return CloseStatus::ClosedPhysically;
    }
    return CloseStatus::ClosedLogicallyPendingDrain;
}

void SessionRegistry::ExecuteReleaseOnce(SessionRecord& record, ObligationRecord& obligation) {
    if (obligation.release_invoked) {
        return;
    }
    obligation.release_invoked = true;

    if (!obligation.release) {
        obligation.state = ObligationState::Released;
        return;
    }

    ReleaseOutcome outcome = ReleaseOutcome::Failed;
    try {
        outcome = obligation.release();
    } catch (...) {
        outcome = ReleaseOutcome::Failed;
    }

    switch (outcome) {
        case ReleaseOutcome::Completed:
            obligation.state = ObligationState::Released;
            obligation.release = {};
            break;
        case ReleaseOutcome::Pending:
            obligation.state = ObligationState::Releasing;
            break;
        case ReleaseOutcome::Failed:
            obligation.state = ObligationState::Failed;
            if (record.fault == FaultReason::None) {
                record.fault = FaultReason::ObligationReleaseFailed;
            }
            break;
    }
}

void SessionRegistry::RecomputeClosureStatus(SessionRecord& record) noexcept {
    if (!record.logically_closed) {
        return;
    }
    const ObligationBalance balance = ComputeBalance(record);
    if (balance.failed > 0 || balance.expired > 0 || record.participant_restitution_failures > 0) {
        record.state = SessionState::Faulted;
        return;
    }
    if (record.fault != FaultReason::None && record.fault != FaultReason::OpeningFailed) {
        if (record.fault == FaultReason::ObligationReleaseFailed && balance.IsPhysicallyClear()) {
            record.fault = FaultReason::None;
            record.state = SessionState::Closed;
            return;
        }
        record.state = SessionState::Faulted;
        return;
    }
    if (balance.IsPhysicallyClear()) {
        record.state = SessionState::Closed;
    } else {
        record.state = SessionState::Closing;
    }
}

void SessionRegistry::NotifySessionFaultedOnce(SessionRecord& record) {
    if (record.fault_notified || record.state != SessionState::Faulted) {
        return;
    }
    record.fault_notified = true;
    const SessionKey key = record.key;
    const std::vector<ISessionCloseParticipant*> participants = close_participants_;
    for (ISessionCloseParticipant* participant : participants) {
        if (participant != nullptr) {
            try {
                participant->OnSessionFaulted(key);
            } catch (...) {
                // Keep notifying remaining independent close participants.
            }
        }
    }
}

void SessionRegistry::NotifyIfPhysicallyClosed(SessionRecord& record) {
    if (record.physical_close_notified || !record.logically_closed ||
        record.participant_restitution_failures > 0) {
        return;
    }
    const ObligationBalance balance = ComputeBalance(record);
    if (!balance.IsPhysicallyClear() || AnyParticipantHasPendingWork(record.key)) {
        return;
    }
    record.physical_close_notified = true;
    const SessionKey key = record.key;
    const std::vector<ISessionCloseParticipant*> participants = close_participants_;
    for (ISessionCloseParticipant* participant : participants) {
        if (participant != nullptr) {
            try {
                participant->OnSessionPhysicallyClosed(key);
            } catch (...) {
                // Keep notifying remaining independent close participants.
            }
        }
    }
}

void SessionRegistry::CompactAndArchiveIfClosed(SessionRecord& record) {
    if (!record.logically_closed || record.state != SessionState::Closed ||
        record.participant_restitution_failures > 0) {
        return;
    }
    const ObligationBalance balance = ComputeBalance(record);
    if (!balance.IsPhysicallyClear() || AnyParticipantHasPendingWork(record.key)) {
        return;
    }
    if (!record.obligations_compacted) {
        record.compacted_balance = balance;
        record.obligations.clear();
        record.obligations.shrink_to_fit();
        record.obligations_compacted = true;
    }
    if (!record.archived_for_pruning) {
        record.archived_for_pruning = true;
        closed_archive_order_.push_back(record.key);
        PruneClosedArchive();
    }
}

void SessionRegistry::PruneClosedArchive() {
    while (closed_archive_order_.size() > max_archived_closed_sessions_) {
        const SessionKey oldest = closed_archive_order_.front();
        closed_archive_order_.pop_front();

        const auto it = sessions_.find(oldest);
        if (it == sessions_.end()) {
            continue;
        }
        const SessionRecord& rec = it->second;
        if (!rec.logically_closed || rec.state != SessionState::Closed ||
            rec.participant_restitution_failures > 0 || !ComputeBalance(rec).IsPhysicallyClear() ||
            AnyParticipantHasPendingWork(oldest)) {
            continue;
        }

        const ObligationBalance b = ComputeBalance(rec);
        pruned_host_balance_.total += b.total;
        pruned_host_balance_.reserved += b.reserved;
        pruned_host_balance_.held += b.held;
        pruned_host_balance_.releasing += b.releasing;
        pruned_host_balance_.released += b.released;
        pruned_host_balance_.failed += b.failed;
        pruned_host_balance_.expired += b.expired;

        const auto owner_it = latest_by_owner_.find(rec.owner);
        if (owner_it != latest_by_owner_.end() && owner_it->second == oldest) {
            latest_by_owner_.erase(owner_it);
        }
        sessions_.erase(it);
    }
}

}  // namespace single_window::core::sessions
