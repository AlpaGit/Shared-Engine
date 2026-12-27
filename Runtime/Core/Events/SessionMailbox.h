#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Runtime/Core/Events/DeliveryResult.h"
#include "Runtime/Core/Events/EventOrder.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionLifetime.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

namespace single_window::core::events {

struct SessionMailboxConfig {
    // Upper bound on simultaneously queued envelopes per session (ready + reorder buffer).
    // At least one slot is always reserved for head-of-line expected sequences so
    // out-of-order arrivals can never starve the sequence needed to make progress.
    std::size_t max_queued_per_session = 1024;
    // Upper bound on simultaneously queued payload bytes per session (ready + reorder buffer).
    std::size_t max_queued_bytes_per_session = 16u * 1024u * 1024u;
    // Byte headroom reserved so out-of-order arrivals cannot starve the expected head sequence.
    std::size_t reorder_reserved_headroom_bytes = 0;
    // When true, saturation of a non-replaceable business event faults the session
    // explicitly via SessionRegistry instead of silently losing state.
    bool fault_session_on_business_saturation = false;
    // Upper bound on closed, drained session queue records retained for inspection.
    // Cumulative host accounting remains exact even after old records are pruned.
    std::size_t max_archived_session_queues = 64;
};

// Handler invoked on the serialized mutation path for a validated Ready session.
// Returning false (or throwing) records a handler failure while still running
// payload restitution exactly once. Empty handlers are explicitly rejected with
// DeliveryOutcome::RejectedMissingHandler and never consume events.
using DeliveryHandler = std::function<bool(const EventEnvelope&)>;

// Owner-keyed ordered mailbox coordinated with one host's SessionRegistry.
// Threading contract:
//   - Strictly single-threaded, affine to registry.IsOnOwnerThread().
//   - Cross-thread producers must hand off envelopes onto the host owner thread
//     before calling Enqueue or Deliver*. Off-thread calls return WrongThread
//     without mutating mailbox state (executing payload restitution on Enqueue).
// Lifetime & failed-restitution contract:
//   - Automatically attaches as an ISessionCloseParticipant on construction and
//     detaches on destruction (registry must outlive the mailbox).
//   - Physical session closure and clean host shutdown remain blocked while any
//     restitution callback is actively executing, and remain blocked permanently
//     for a session/host if any payload restitution fails (returns false or throws).
class SessionMailbox final : private sessions::ISessionCloseParticipant {
public:
    explicit SessionMailbox(
        sessions::SessionRegistry& registry,
        SessionMailboxConfig config = {});
    ~SessionMailbox() override;

    SessionMailbox(const SessionMailbox&) = delete;
    SessionMailbox& operator=(const SessionMailbox&) = delete;
    SessionMailbox(SessionMailbox&&) = delete;
    SessionMailbox& operator=(SessionMailbox&&) = delete;

    bool IsOnOwnerThread() const noexcept { return registry_.IsOnOwnerThread(); }

    // World revision and entity incarnation state per session.
    bool SetWorldRevision(sessions::SessionKey key, WorldRevision revision);
    bool SetMapRevision(sessions::SessionKey key, std::uint64_t map_revision);
    bool SetCombatRevision(sessions::SessionKey key, std::uint64_t combat_revision);
    std::optional<WorldRevision> WorldRevisionOf(sessions::SessionKey key) const noexcept;
    std::optional<std::uint64_t> AdvanceMapRevision(sessions::SessionKey key);
    std::optional<std::uint64_t> AdvanceCombatRevision(sessions::SessionKey key);

    bool SetEntityIncarnation(sessions::SessionKey key, EntityStamp stamp);
    bool RemoveEntity(sessions::SessionKey key, std::uint64_t entity_id);
    bool ClearEntities(sessions::SessionKey key);
    std::optional<std::uint64_t> EntityIncarnationOf(
        sessions::SessionKey key,
        std::uint64_t entity_id) const noexcept;

    // Enqueues an envelope for its explicit target SessionKey. Never invokes a
    // mutation handler synchronously. If rejected, invokes restitution once.
    EnqueueResult Enqueue(EventEnvelope&& envelope);
    EnqueueResult EnqueueAt(EventEnvelope&& envelope, std::uint64_t now_ns);

    // Cancels a specific sequence position on a source stream so a missing or
    // cancelled operation unblocks subsequent buffered sequences.
    bool CancelSequence(sessions::SessionKey key, SourceId source, std::uint64_t sequence);

    // Cancels all queued and reorder-buffered envelopes for a session, invoking
    // every restitution callback exactly once. Safe to call while a delivery is
    // currently in progress for that session.
    std::size_t CancelSession(sessions::SessionKey key);

    // Cancels all queued envelopes across all sessions (for host shutdown drain).
    std::size_t CancelAll();

    // Delivers at most one ready envelope for target.
    // Returns RejectedMissingHandler if handler is empty (without consuming the event),
    // RejectedWrongThread if called off the owner thread, or RejectedReentrantCycle
    // if target is already mid-mutation on the current call stack.
    DeliveryResult DeliverOne(sessions::SessionKey target, const DeliveryHandler& handler);
    DeliveryResult DeliverOneAt(
        sessions::SessionKey target,
        std::uint64_t now_ns,
        const DeliveryHandler& handler);

    // Bounded, zero-allocation hot-path delivery for one session (at most max_events).
    std::size_t DeliverUpTo(
        sessions::SessionKey target,
        std::size_t max_events,
        const DeliveryHandler& handler,
        DeliveryResult* last_result = nullptr);

    // Bounded, zero-allocation round-robin delivery across active queued sessions only.
    // Prevents any single continuous producer from starving other sessions or hanging the loop.
    std::size_t DeliverRoundRobin(
        std::size_t max_total_events,
        std::size_t max_per_session,
        const DeliveryHandler& handler,
        DeliveryResult* last_result = nullptr);

    // Bounded convenience drain helpers returning per-event DeliveryResult traces.
    // When max_events == 0, defaults to config_.max_queued_per_session.
    std::vector<DeliveryResult> DrainReady(
        sessions::SessionKey target,
        const DeliveryHandler& handler,
        std::size_t max_events = 0);

    // Bounded round-robin convenience drain across active queued sessions.
    // Defaults to max_per_session = 1 so no single session can monopolize dispatch.
    std::vector<DeliveryResult> DrainAllReady(
        const DeliveryHandler& handler,
        std::size_t max_total_events = 0,
        std::size_t max_per_session = 1);

    // Accounting, operational metrics, and scheduler inspection.
    AccountingSummary HostAccounting() const noexcept;
    std::optional<AccountingSummary> SessionAccounting(sessions::SessionKey key) const noexcept;
    QueueMetrics HostMetrics() const noexcept;
    std::optional<QueueMetrics> SessionMetrics(sessions::SessionKey key) const noexcept;
    std::optional<ReadyHeadInfo> InspectReadyHead(sessions::SessionKey key) const noexcept;
    void SnapshotQueuedSessions(std::vector<sessions::SessionKey>& out) const;
    std::size_t TrackedQueueCount() const noexcept { return queues_.size(); }
    std::size_t ActiveQueuedSessionCount() const noexcept { return queued_sessions_.size(); }
    const sessions::SessionRegistry& Registry() const noexcept { return registry_; }

private:
    // ISessionCloseParticipant
    void OnSessionClosing(sessions::SessionKey key) override;
    void OnHostShutdown() override;
    bool HasPendingWork(sessions::SessionKey key) const noexcept override;
    bool HasAnyPendingWork() const noexcept override;

    struct SourceStream {
        std::uint64_t next_expected = 1;
        bool sequence_exhausted = false;
        std::unordered_map<std::uint64_t, EventEnvelope> reorder_buffer{};
        std::unordered_set<std::uint64_t> cancelled_future_sequences{};
        std::unordered_set<std::uint64_t> queued_sequences{};
    };

    struct ReadyEntry {
        EventEnvelope envelope{};
        std::uint64_t entry_id = 0;
    };

    struct DeadlineEntry {
        std::uint64_t entry_id = 0;
        std::uint64_t deadline_ns = 0;
    };

    struct OwnerQueue {
        WorldRevision revision{};
        std::unordered_map<std::uint64_t, std::uint64_t> entities{};
        std::deque<ReadyEntry> ready_queue{};
        // Monotone min-deque mirroring ready_queue deadlines for O(1) lookup and O(1) amortized push/pop.
        std::deque<DeadlineEntry> ready_deadline_min{};
        std::uint64_t next_ready_entry_id = 1;
        std::unordered_map<SourceId, SourceStream, SourceIdHash> streams{};
        AccountingSummary accounting{};
        QueueMetrics metrics{};
        std::uint64_t restitutions_in_progress = 0;
        bool in_queued_list = false;
        bool archived_for_pruning = false;
    };

    struct RestitutionOutcome {
        bool invoked = false;
        bool succeeded = true;
    };

    struct CancelSummary {
        std::size_t cancelled_count = 0;
        bool any_restitution_invoked = false;
        bool all_restitutions_succeeded = true;
    };

    OwnerQueue& GetOrCreateQueue(sessions::SessionKey key);
    bool IsOnDispatchStack(sessions::SessionKey key) const noexcept;
    RestitutionOutcome ExecuteRestitution(
        EventEnvelope& envelope,
        std::optional<sessions::SessionKey> owner_key) noexcept;
    static void AdvanceExpectedSequence(SourceStream& stream) noexcept;
    static void PushReadyEntry(OwnerQueue& owner, EventEnvelope&& env);
    static EventEnvelope PopReadyFront(OwnerQueue& owner);
    static void RebuildReadyDeadlineMin(OwnerQueue& owner);
    void PromoteReadyOrdered(OwnerQueue& owner, SourceStream& stream, std::uint64_t ready_time_ns);
    void UpdateOwnerPeaks(OwnerQueue& owner) noexcept;
    void RefreshOldestTimestamps(const OwnerQueue& owner, QueueMetrics& out) const noexcept;
    CancelSummary CancelOwnerQueued(sessions::SessionKey key);
    void TrackSessionQueued(sessions::SessionKey key, OwnerQueue& owner);
    void UntrackSessionQueued(sessions::SessionKey key, OwnerQueue& owner) noexcept;
    void ReleaseClosedOwnerStorage(sessions::SessionKey key);
    void FinalizeClosedSessionIfDrained(sessions::SessionKey key);
    void PruneClosedQueues();
    std::optional<DeliveryOutcome> ValidateRevisionGuard(
        const OwnerQueue& owner,
        const RevisionGuard& guard) const noexcept;

    sessions::SessionRegistry& registry_;
    SessionMailboxConfig config_{};
    AccountingSummary host_accounting_{};
    QueueMetrics host_metrics_{};
    std::uint64_t restitutions_in_progress_ = 0;
    std::unordered_map<sessions::SessionKey, OwnerQueue, sessions::SessionKeyHash> queues_{};
    // Only sessions with queued > 0 are listed here so hot-path dispatch is O(active).
    std::vector<sessions::SessionKey> queued_sessions_{};
    std::size_t round_robin_cursor_ = 0;
    // Reusable scratch buffer guarded against reentrant aliasing.
    std::vector<sessions::SessionKey> round_robin_scratch_{};
    bool round_robin_scratch_in_use_ = false;
    std::vector<sessions::SessionKey> active_dispatch_stack_{};
    std::deque<sessions::SessionKey> closed_queue_archive_order_{};
};

}  // namespace single_window::core::events
