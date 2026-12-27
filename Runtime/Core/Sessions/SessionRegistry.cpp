#include "Runtime/Core/Sessions/SessionRegistry.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace single_window::core::sessions {

SessionRegistry::SessionRegistry(HostIncarnation host, SessionRegistryConfig config) noexcept
    : host_(host),
      owner_thread_id_(std::this_thread::get_id()),
      max_archived_closed_sessions_(config.max_archived_closed_sessions),
      next_session_id_(config.initial_session_id),
      session_id_exhausted_(config.initial_session_id == 0),
      next_generation_(config.initial_generation),
      generation_exhausted_(config.initial_generation == 0),
      next_obligation_id_(config.initial_obligation_id),
      obligation_id_exhausted_(config.initial_obligation_id == 0) {}

SessionRegistry::~SessionRegistry() {
    const std::vector<ISessionCloseParticipant*> participants = close_participants_;
    close_participants_.clear();
    for (ISessionCloseParticipant* participant : participants) {
        if (participant != nullptr) {
            participant->OnRegistryDestroyed(this);
        }
    }
}

bool SessionRegistry::AttachCloseParticipant(ISessionCloseParticipant* participant) {
    if (!IsOnOwnerThread() || participant == nullptr) {
        return false;
    }
    if (std::find(close_participants_.begin(), close_participants_.end(), participant) ==
        close_participants_.end()) {
        close_participants_.push_back(participant);
    }
    return true;
}

void SessionRegistry::DetachCloseParticipant(ISessionCloseParticipant* participant) noexcept {
    if (participant == nullptr) {
        return;
    }
    const auto it = std::find(close_participants_.begin(), close_participants_.end(), participant);
    if (it != close_participants_.end()) {
        close_participants_.erase(it);
    }
}

void SessionRegistry::NotifyParticipantWorkDrained(SessionKey key) {
    if (!IsOnOwnerThread() || !key.IsValid() || key.host != host_) {
        return;
    }
    const auto it = sessions_.find(key);
    if (it == sessions_.end()) {
        return;
    }
    SessionRecord& record = it->second;
    RecomputeClosureStatus(record);
    NotifyIfPhysicallyClosed(record);
    if (const auto post = sessions_.find(key); post != sessions_.end()) {
        CompactAndArchiveIfClosed(post->second);
    }
}

void SessionRegistry::RecordParticipantRestitutionFailure(std::optional<SessionKey> key) {
    if (!IsOnOwnerThread()) {
        return;
    }
    ++host_participant_restitution_failures_;
    if (!key.has_value() || !key->IsValid() || key->host != host_) {
        return;
    }
    const auto it = sessions_.find(*key);
    if (it == sessions_.end()) {
        return;
    }
    SessionRecord& record = it->second;
    ++record.participant_restitution_failures;
    if (record.fault == FaultReason::None) {
        record.fault = FaultReason::ObligationReleaseFailed;
    }
    if (record.logically_closed) {
        record.state = SessionState::Faulted;
        NotifySessionFaultedOnce(record);
    }
}

std::optional<SessionId> SessionRegistry::AllocateSessionId() noexcept {
    if (session_id_exhausted_) {
        return std::nullopt;
    }
    const SessionId allocated{next_session_id_};
    if (next_session_id_ == std::numeric_limits<std::uint64_t>::max()) {
        session_id_exhausted_ = true;
    } else {
        ++next_session_id_;
    }
    return allocated;
}

std::optional<SessionGeneration> SessionRegistry::AllocateGeneration() noexcept {
    if (generation_exhausted_) {
        return std::nullopt;
    }
    const SessionGeneration allocated{next_generation_};
    if (next_generation_ == std::numeric_limits<std::uint64_t>::max()) {
        generation_exhausted_ = true;
    } else {
        ++next_generation_;
    }
    return allocated;
}

std::optional<ObligationId> SessionRegistry::AllocateObligationId() noexcept {
    if (obligation_id_exhausted_) {
        return std::nullopt;
    }
    const ObligationId allocated{next_obligation_id_};
    if (next_obligation_id_ == std::numeric_limits<std::uint64_t>::max()) {
        obligation_id_exhausted_ = true;
    } else {
        ++next_obligation_id_;
    }
    return allocated;
}

std::optional<SessionBinding> SessionRegistry::ReserveBinding(SessionKey owner) noexcept {
    if (!IsOnOwnerThread() || shutting_down_ || next_binding_incarnation_ == 0) {
        return std::nullopt;
    }
    const auto state = StateOf(owner);
    if (state != SessionState::Opening && state != SessionState::Ready) {
        return std::nullopt;
    }
    // Zero is reserved for bare registrations and permanently marks exhaustion.
    return SessionBinding{owner, next_binding_incarnation_++};
}

OpenResult SessionRegistry::BeginOpen(OwnerTag owner) {
    if (!IsOnOwnerThread()) {
        return {OpenStatus::WrongThread, {}};
    }
    if (!host_.IsValid()) {
        return {OpenStatus::InvalidHostIncarnation, {}};
    }
    if (!owner.IsValid()) {
        return {OpenStatus::InvalidOwner, {}};
    }
    if (shutting_down_) {
        return {OpenStatus::HostShuttingDown, {}};
    }

    const auto existing_owner = latest_by_owner_.find(owner);
    if (existing_owner != latest_by_owner_.end()) {
        const auto existing_session = sessions_.find(existing_owner->second);
        if (existing_session != sessions_.end()) {
            const SessionRecord& prev = existing_session->second;
            if (prev.state == SessionState::Opening || prev.state == SessionState::Ready) {
                return {OpenStatus::DuplicateActiveOwner, {}};
            }
            const ObligationBalance balance = ComputeBalance(prev);
            if (!prev.logically_closed || !balance.IsPhysicallyClear() ||
                prev.state == SessionState::Closing || prev.participant_restitution_failures > 0 ||
                AnyParticipantHasPendingWork(prev.key)) {
                return {OpenStatus::OwnerReuseBlocked, {}};
            }
        }
    }

    if (session_id_exhausted_) {
        return {OpenStatus::SessionIdOverflow, {}};
    }
    if (generation_exhausted_) {
        return {OpenStatus::GenerationOverflow, {}};
    }

    const auto session_id = AllocateSessionId();
    const auto generation = AllocateGeneration();
    if (!session_id.has_value()) {
        return {OpenStatus::SessionIdOverflow, {}};
    }
    if (!generation.has_value()) {
        return {OpenStatus::GenerationOverflow, {}};
    }

    const SessionKey key{host_, *session_id, *generation};
    SessionRecord record{};
    record.key = key;
    record.owner = owner;
    record.state = SessionState::Opening;
    record.fault = FaultReason::None;
    record.logically_closed = false;

    sessions_.emplace(key, std::move(record));
    latest_by_owner_[owner] = key;
    return {OpenStatus::Opened, key};
}

TransitionStatus SessionRegistry::Publish(SessionKey key) {
    if (!IsOnOwnerThread()) {
        return TransitionStatus::WrongThread;
    }
    if (!key.IsValid()) {
        return TransitionStatus::InvalidKey;
    }
    if (key.host != host_) {
        return TransitionStatus::WrongHostIncarnation;
    }
    if (shutting_down_) {
        return TransitionStatus::HostShuttingDown;
    }
    const auto it = sessions_.find(key);
    if (it == sessions_.end()) {
        return TransitionStatus::UnknownSession;
    }

    SessionRecord& record = it->second;
    if (record.state != SessionState::Opening) {
        return TransitionStatus::InvalidState;
    }

    for (const ObligationRecord& obligation : record.obligations) {
        if (obligation.state == ObligationState::Reserved) {
            return TransitionStatus::UncommittedReservations;
        }
    }

    record.state = SessionState::Ready;
    record.was_published = true;
    const std::vector<ISessionCloseParticipant*> participants = close_participants_;
    for (ISessionCloseParticipant* participant : participants) {
        if (participant != nullptr) {
            participant->OnSessionPublished(key);
        }
    }
    return TransitionStatus::Applied;
}

void SessionRegistry::BeginHostShutdown() {
    if (!IsOnOwnerThread()) {
        return;
    }
    shutting_down_ = true;
    std::vector<SessionKey> to_close;
    to_close.reserve(sessions_.size());
    for (const auto& [key, record] : sessions_) {
        if (!record.logically_closed) {
            to_close.push_back(key);
        }
    }
    for (const SessionKey& key : to_close) {
        Close(key);
    }

    bool shutdown_participant_threw = false;
    const std::vector<ISessionCloseParticipant*> participants = close_participants_;
    for (ISessionCloseParticipant* participant : participants) {
        if (participant != nullptr) {
            try {
                participant->OnHostShutdown();
            } catch (...) {
                shutdown_participant_threw = true;
            }
        }
    }
    if (shutdown_participant_threw) {
        RecordParticipantRestitutionFailure(std::nullopt);
    }
}

bool SessionRegistry::AnyParticipantHasPendingWork(SessionKey key) const noexcept {
    for (const ISessionCloseParticipant* participant : close_participants_) {
        if (participant != nullptr && participant->HasPendingWork(key)) {
            return true;
        }
    }
    return false;
}

bool SessionRegistry::AnyParticipantHasAnyPendingWork() const noexcept {
    for (const ISessionCloseParticipant* participant : close_participants_) {
        if (participant != nullptr && participant->HasAnyPendingWork()) {
            return true;
        }
    }
    return false;
}

bool SessionRegistry::CanCompleteHostShutdown() const noexcept {
    if (host_participant_restitution_failures_ > 0 || AnyParticipantHasAnyPendingWork()) {
        return false;
    }
    for (const auto& [key, record] : sessions_) {
        (void)key;
        const ObligationBalance balance = ComputeBalance(record);
        if (!record.logically_closed || !balance.IsPhysicallyClear() ||
            record.participant_restitution_failures > 0) {
            return false;
        }
    }
    return true;
}

bool SessionRegistry::HasIncompleteShutdown() const noexcept {
    if (host_participant_restitution_failures_ > 0 ||
        (shutting_down_ && AnyParticipantHasAnyPendingWork())) {
        return true;
    }
    for (const auto& [key, record] : sessions_) {
        (void)key;
        const ObligationBalance balance = ComputeBalance(record);
        if (balance.failed > 0 || balance.expired > 0 ||
            record.participant_restitution_failures > 0 ||
            (shutting_down_ && (!record.logically_closed || !balance.IsPhysicallyClear()))) {
            return true;
        }
    }
    return false;
}

bool SessionRegistry::IsKnown(SessionKey key) const noexcept {
    return key.IsValid() && key.host == host_ && sessions_.find(key) != sessions_.end();
}

bool SessionRegistry::IsReady(SessionKey key) const noexcept {
    if (!key.IsValid() || key.host != host_) {
        return false;
    }
    const auto it = sessions_.find(key);
    return it != sessions_.end() && it->second.state == SessionState::Ready;
}

bool SessionRegistry::IsPhysicallyClosed(SessionKey key) const noexcept {
    if (!key.IsValid() || key.host != host_) {
        return false;
    }
    if (AnyParticipantHasPendingWork(key)) {
        return false;
    }
    const auto it = sessions_.find(key);
    if (it == sessions_.end()) {
        return false;
    }
    const SessionRecord& record = it->second;
    return record.logically_closed && record.state == SessionState::Closed &&
           record.participant_restitution_failures == 0 && ComputeBalance(record).IsPhysicallyClear();
}

std::optional<SessionState> SessionRegistry::StateOf(SessionKey key) const noexcept {
    if (!key.IsValid() || key.host != host_) {
        return std::nullopt;
    }
    const auto it = sessions_.find(key);
    if (it == sessions_.end()) {
        return std::nullopt;
    }
    return it->second.state;
}

std::optional<SessionLifetimeSnapshot> SessionRegistry::SnapshotOf(SessionKey key) const noexcept {
    if (!key.IsValid() || key.host != host_) {
        return std::nullopt;
    }
    const auto it = sessions_.find(key);
    if (it == sessions_.end()) {
        return std::nullopt;
    }
    const SessionRecord& record = it->second;
    const ObligationBalance balance = ComputeBalance(record);
    SessionLifetimeSnapshot snapshot{};
    snapshot.key = record.key;
    snapshot.owner = record.owner;
    snapshot.state = record.state;
    snapshot.fault = record.fault;
    snapshot.logically_closed = record.logically_closed;
    snapshot.physically_closed = record.logically_closed && record.state == SessionState::Closed &&
                                 record.participant_restitution_failures == 0 &&
                                 balance.IsPhysicallyClear() &&
                                 !AnyParticipantHasPendingWork(record.key);
    snapshot.obligations = balance;
    return snapshot;
}

ObligationBalance SessionRegistry::HostObligationBalance() const noexcept {
    ObligationBalance total = pruned_host_balance_;
    for (const auto& [key, record] : sessions_) {
        (void)key;
        const ObligationBalance b = ComputeBalance(record);
        total.total += b.total;
        total.reserved += b.reserved;
        total.held += b.held;
        total.releasing += b.releasing;
        total.released += b.released;
        total.failed += b.failed;
        total.expired += b.expired;
    }
    return total;
}

std::vector<SessionKey> SessionRegistry::ActiveSessions() const {
    std::vector<SessionKey> active;
    for (const auto& [key, record] : sessions_) {
        if (record.state == SessionState::Opening || record.state == SessionState::Ready) {
            active.push_back(key);
        }
    }
    return active;
}

std::size_t SessionRegistry::ActiveSessionCount() const noexcept {
    std::size_t count = 0u;
    for (const auto& [key, record] : sessions_) {
        (void)key;
        if (record.state == SessionState::Opening || record.state == SessionState::Ready) {
            ++count;
        }
    }
    return count;
}

}  // namespace single_window::core::sessions
