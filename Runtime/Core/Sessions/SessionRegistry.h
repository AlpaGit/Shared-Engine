#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <thread>
#include <unordered_map>
#include <vector>

#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionLifetime.h"

namespace single_window::core::sessions {

enum class OpenStatus : std::uint8_t {
    Opened = 0,
    InvalidOwner = 1,
    HostShuttingDown = 2,
    DuplicateActiveOwner = 3,
    OwnerReuseBlocked = 4,
    SessionIdOverflow = 5,
    GenerationOverflow = 6,
    InvalidHostIncarnation = 7,
    WrongThread = 8,
};

struct OpenResult {
    OpenStatus status = OpenStatus::InvalidOwner;
    SessionKey key{};

    constexpr bool Succeeded() const noexcept { return status == OpenStatus::Opened; }
};

enum class TransitionStatus : std::uint8_t {
    Applied = 0,
    InvalidKey = 1,
    WrongHostIncarnation = 2,
    UnknownSession = 3,
    InvalidState = 4,
    UncommittedReservations = 5,
    AlreadyClosing = 6,
    AlreadyClosed = 7,
    HostShuttingDown = 8,
    ObligationOverflow = 9,
    UnknownObligation = 10,
    ObligationNotRetryable = 11,
    ObligationInvalidState = 12,
    WrongThread = 13,
};

enum class CloseStatus : std::uint8_t {
    ClosedPhysically = 0,
    ClosedLogicallyPendingDrain = 1,
    ClosedWithFault = 2,
    AlreadyClosing = 3,
    AlreadyClosed = 4,
    InvalidKey = 5,
    WrongHostIncarnation = 6,
    UnknownSession = 7,
    WrongThread = 8,
};

enum class AcquireStatus : std::uint8_t {
    Acquired = 0,
    FailedAndRolledBack = 1,
    AcquiredThenReleasedOnClose = 2,
    InvalidSession = 3,
    ObligationOverflow = 4,
    WrongThread = 5,
};

struct SessionRegistryConfig {
    std::uint64_t initial_session_id = 1;
    std::uint64_t initial_generation = 1;
    std::uint64_t initial_obligation_id = 1;
    // Bounds the number of physically closed session records retained for inspection.
    // Cumulative host obligation balances remain exact even after old records are pruned.
    std::size_t max_archived_closed_sessions = 64;
};

// Host-scoped registry owning session lifetimes and explicit restitution ledgers.
// Threading contract:
//   - Strictly single-threaded, affine to the constructing host main thread.
//   - Cross-thread producers must serialize onto the owner thread before calling
//     mutating APIs; off-thread calls return WrongThread without mutating state.
//   - No mutable static state; each host incarnation creates a distinct instance.
class SessionRegistry {
public:
    explicit SessionRegistry(HostIncarnation host, SessionRegistryConfig config = {}) noexcept;
    ~SessionRegistry();

    SessionRegistry(const SessionRegistry&) = delete;
    SessionRegistry& operator=(const SessionRegistry&) = delete;

    HostIncarnation Host() const noexcept { return host_; }
    bool IsShuttingDown() const noexcept { return shutting_down_; }
    bool IsOnOwnerThread() const noexcept { return std::this_thread::get_id() == owner_thread_id_; }

    // Registers/unregisters a non-owning participant coordinated on session close
    // and host shutdown (for example, SessionMailbox). Must be called on the owner thread.
    bool AttachCloseParticipant(ISessionCloseParticipant* participant);
    void DetachCloseParticipant(ISessionCloseParticipant* participant) noexcept;

    // Notifies the registry that a close participant finished draining pending work
    // for key (for example, after an in-flight callback exited), allowing deferred
    // physical closure compaction and archive pruning to complete.
    void NotifyParticipantWorkDrained(SessionKey key);

    // Records a critical restitution failure reported by a participant so physical
    // closure, owner reuse, and clean host shutdown remain blocked even after the
    // participant itself is detached or destroyed.
    void RecordParticipantRestitutionFailure(std::optional<SessionKey> key);

    // Reserves a fresh SessionKey in Opening state. Fails if the host is
    // shutting down, the owner already has an active or unclosed generation,
    // or monotonic counters would overflow.
    OpenResult BeginOpen(OwnerTag owner);

    // Replacing a source must not restart its identity sequence in a live host.
    std::optional<SessionBinding> ReserveBinding(SessionKey owner) noexcept;

    // Reserves an obligation BEFORE invoking an external call that may finish
    // synchronously. Returns std::nullopt on invalid state or counter overflow.
    std::optional<ObligationId> ReserveObligation(SessionKey key, ObligationSpec spec);

    // Marks a reserved obligation as actively Held. If the session transitioned
    // to Closing/Closed/Faulted synchronously before commit, immediately runs
    // the restitution callback once so nothing leaks.
    TransitionStatus CommitObligation(SessionKey key, ObligationId obligation_id);

    // Cancels a Reserved obligation when the external call failed before
    // acquiring any resource (does not run the inverse callback).
    TransitionStatus CancelReservation(SessionKey key, ObligationId obligation_id);

    // Helper enforcing reservation-before-call: reserves restitution, invokes
    // acquire_fn(obligation_id), commits on success (or immediately releases if
    // the session closed synchronously during acquire_fn), and on failure rolls
    // back the session's prior acquisitions in reverse (LIFO) order.
    AcquireStatus AcquireForOpening(
        SessionKey key,
        const std::function<bool(ObligationId)>& acquire_fn,
        ObligationSpec spec);

    // Transitions Opening -> Ready only if all reserved obligations have been
    // committed (no partial reservations) and the host is not shutting down.
    TransitionStatus Publish(SessionKey key);

    // Aborts an Opening session, rolling back all Held/Reserved obligations in
    // reverse (LIFO) order without ever publishing the session.
    CloseStatus AbortOpening(SessionKey key, FaultReason reason = FaultReason::OpeningFailed);

    // Idempotent close. Removes key from valid destinations immediately,
    // executes Held obligation restitutions in reverse (LIFO) order, and detaches
    // live state while keeping any async/failed/expired obligations tracked in
    // the closure ledger.
    CloseStatus Close(SessionKey key);

    // Marks a session Faulted (cutting mutations immediately) and runs teardown.
    CloseStatus Fault(SessionKey key, FaultReason reason);

    // Confirms physical completion of an asynchronous (Releasing) obligation.
    TransitionStatus CompletePendingRelease(SessionKey key, ObligationId obligation_id);

    // Reports failure of an asynchronous (Releasing) obligation.
    TransitionStatus FailPendingRelease(SessionKey key, ObligationId obligation_id);

    // Retries a Failed obligation if and only if it was declared idempotent.
    TransitionStatus RetryFailedObligation(SessionKey key, ObligationId obligation_id);

    // Advances the manual diagnostic clock: any Releasing obligation whose
    // non-zero release_deadline <= now moves to Expired (without freeing it),
    // transitions its session to Faulted, and blocks owner reuse.
    std::size_t ExpireDeadlines(std::uint64_t now);

    // Refuses new opens and initiates Close on all non-closed sessions.
    void BeginHostShutdown();

    // True iff all sessions have zero outstanding (reserved/held/releasing/failed/expired)
    // obligations and the host can shut down cleanly.
    bool CanCompleteHostShutdown() const noexcept;

    // True iff any session has failed or expired obligations blocking clean shutdown.
    bool HasIncompleteShutdown() const noexcept;

    // Inspection helpers (never fall back to a default/current session).
    bool IsKnown(SessionKey key) const noexcept;
    bool IsReady(SessionKey key) const noexcept;
    bool IsPhysicallyClosed(SessionKey key) const noexcept;
    std::optional<SessionState> StateOf(SessionKey key) const noexcept;
    std::optional<SessionLifetimeSnapshot> SnapshotOf(SessionKey key) const noexcept;
    ObligationBalance HostObligationBalance() const noexcept;

    // Active sessions currently in Opening or Ready state.
    std::vector<SessionKey> ActiveSessions() const;

    // Allocation-free count of active sessions in Opening or Ready state (hot-path safe).
    std::size_t ActiveSessionCount() const noexcept;

    // Number of session records currently retained in memory (active + bounded closed archive).
    std::size_t TrackedSessionCount() const noexcept { return sessions_.size(); }

private:
    struct ObligationRecord {
        ObligationId id{};
        ObligationState state = ObligationState::Reserved;
        ReleaseCallback release{};
        bool idempotent = true;
        std::uint64_t release_deadline = 0;
        bool release_invoked = false;
    };

    struct SessionRecord {
        SessionKey key{};
        OwnerTag owner{};
        SessionState state = SessionState::Opening;
        FaultReason fault = FaultReason::None;
        bool logically_closed = false;
        bool was_published = false;
        bool close_notified = false;
        bool physical_close_notified = false;
        bool fault_notified = false;
        bool in_teardown = false;
        bool obligations_compacted = false;
        bool archived_for_pruning = false;
        std::uint64_t participant_restitution_failures = 0;
        ObligationBalance compacted_balance{};
        std::vector<ObligationRecord> obligations{};
    };

    std::optional<SessionId> AllocateSessionId() noexcept;
    std::optional<SessionGeneration> AllocateGeneration() noexcept;
    std::optional<ObligationId> AllocateObligationId() noexcept;

    ObligationRecord* FindObligation(SessionRecord& record, ObligationId id) noexcept;
    CloseStatus RunTeardown(SessionRecord& record, FaultReason fault_if_unclean);
    void ExecuteReleaseOnce(SessionRecord& record, ObligationRecord& obligation);
    void RecomputeClosureStatus(SessionRecord& record) noexcept;
    bool AnyParticipantHasPendingWork(SessionKey key) const noexcept;
    bool AnyParticipantHasAnyPendingWork() const noexcept;
    void NotifySessionFaultedOnce(SessionRecord& record);
    void NotifyIfPhysicallyClosed(SessionRecord& record);
    void CompactAndArchiveIfClosed(SessionRecord& record);
    void PruneClosedArchive();
    static ObligationBalance ComputeBalance(const SessionRecord& record) noexcept;

    HostIncarnation host_{};
    std::thread::id owner_thread_id_{};
    std::size_t max_archived_closed_sessions_ = 64;
    std::uint64_t next_session_id_ = 1;
    bool session_id_exhausted_ = false;
    std::uint64_t next_generation_ = 1;
    bool generation_exhausted_ = false;
    std::uint64_t next_obligation_id_ = 1;
    bool obligation_id_exhausted_ = false;
    std::uint64_t next_binding_incarnation_ = 1;
    bool shutting_down_ = false;
    std::uint64_t host_participant_restitution_failures_ = 0;

    ObligationBalance pruned_host_balance_{};
    std::vector<ISessionCloseParticipant*> close_participants_{};
    std::deque<SessionKey> closed_archive_order_{};
    std::unordered_map<SessionKey, SessionRecord, SessionKeyHash> sessions_{};
    // Tracks the most recent key allocated per OwnerTag to enforce uniqueness
    // and prevent premature reuse before physical closure.
    std::unordered_map<OwnerTag, SessionKey, OwnerTagHash> latest_by_owner_{};
};

}  // namespace single_window::core::sessions
