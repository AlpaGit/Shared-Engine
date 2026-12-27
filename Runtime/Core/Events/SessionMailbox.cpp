#include "Runtime/Core/Events/SessionMailbox.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace single_window::core::events {

SessionMailbox::SessionMailbox(
    sessions::SessionRegistry& registry,
    SessionMailboxConfig config)
    : registry_(registry), config_(config) {
    registry_.AttachCloseParticipant(this);
}

SessionMailbox::~SessionMailbox() {
    if (IsOnOwnerThread()) {
        CancelAll();
    }
    registry_.DetachCloseParticipant(this);
}

void SessionMailbox::OnSessionClosing(sessions::SessionKey key) {
    CancelSession(key);
    ReleaseClosedOwnerStorage(key);
}

void SessionMailbox::OnHostShutdown() {
    CancelAll();
    // Cold path: use a local vector so shutdown never aliases an active hot-path iteration.
    std::vector<sessions::SessionKey> drainable;
    drainable.reserve(queues_.size());
    for (const auto& [key, owner] : queues_) {
        if (owner.accounting.queued == 0 && owner.accounting.in_progress == 0 &&
            owner.restitutions_in_progress == 0 && owner.accounting.restitutions_failed == 0 &&
            !registry_.IsReady(key)) {
            drainable.push_back(key);
        }
    }
    for (const sessions::SessionKey& key : drainable) {
        ReleaseClosedOwnerStorage(key);
    }
}

bool SessionMailbox::HasPendingWork(sessions::SessionKey key) const noexcept {
    const auto it = queues_.find(key);
    if (it == queues_.end()) {
        return false;
    }
    const OwnerQueue& owner = it->second;
    return owner.accounting.queued > 0 || owner.accounting.in_progress > 0 ||
           owner.restitutions_in_progress > 0 || owner.accounting.restitutions_failed > 0;
}

bool SessionMailbox::HasAnyPendingWork() const noexcept {
    return host_accounting_.queued > 0 || host_accounting_.in_progress > 0 ||
           restitutions_in_progress_ > 0 || host_accounting_.restitutions_failed > 0;
}

SessionMailbox::OwnerQueue& SessionMailbox::GetOrCreateQueue(sessions::SessionKey key) {
    return queues_[key];
}

bool SessionMailbox::IsOnDispatchStack(sessions::SessionKey key) const noexcept {
    for (const sessions::SessionKey& active : active_dispatch_stack_) {
        if (active == key) {
            return true;
        }
    }
    return false;
}

void SessionMailbox::TrackSessionQueued(sessions::SessionKey key, OwnerQueue& owner) {
    if (owner.accounting.queued > 0 && !owner.in_queued_list) {
        queued_sessions_.push_back(key);
        owner.in_queued_list = true;
    }
}

void SessionMailbox::UntrackSessionQueued(sessions::SessionKey key, OwnerQueue& owner) noexcept {
    if (owner.accounting.queued == 0 && owner.in_queued_list) {
        const auto it = std::find(queued_sessions_.begin(), queued_sessions_.end(), key);
        if (it != queued_sessions_.end()) {
            queued_sessions_.erase(it);
        }
        owner.in_queued_list = false;
    }
}

void SessionMailbox::ReleaseClosedOwnerStorage(sessions::SessionKey key) {
    const auto it = queues_.find(key);
    if (it == queues_.end()) {
        return;
    }
    OwnerQueue& owner = it->second;
    if (owner.accounting.queued > 0 || owner.accounting.in_progress > 0 ||
        owner.restitutions_in_progress > 0 || owner.accounting.restitutions_failed > 0) {
        return;
    }
    const auto state = registry_.StateOf(key);
    if (state.has_value() &&
        (*state == sessions::SessionState::Opening || *state == sessions::SessionState::Ready)) {
        return;
    }
    owner.ready_queue.clear();
    owner.ready_deadline_min.clear();
    owner.streams.clear();
    owner.entities.clear();
    UntrackSessionQueued(key, owner);

    if (!owner.archived_for_pruning) {
        owner.archived_for_pruning = true;
        closed_queue_archive_order_.push_back(key);
        PruneClosedQueues();
    }
}

void SessionMailbox::FinalizeClosedSessionIfDrained(sessions::SessionKey key) {
    const auto state = registry_.StateOf(key);
    if (!state.has_value() || *state == sessions::SessionState::Opening ||
        *state == sessions::SessionState::Ready) {
        return;
    }
    if (const auto it = queues_.find(key); it != queues_.end()) {
        const OwnerQueue& owner = it->second;
        if (owner.accounting.in_progress > 0 || owner.restitutions_in_progress > 0) {
            return;
        }
        if (owner.accounting.queued > 0) {
            CancelOwnerQueued(key);
        }
    }
    ReleaseClosedOwnerStorage(key);
    if (!HasPendingWork(key)) {
        registry_.NotifyParticipantWorkDrained(key);
    }
}

void SessionMailbox::PruneClosedQueues() {
    while (closed_queue_archive_order_.size() > config_.max_archived_session_queues) {
        const sessions::SessionKey oldest = closed_queue_archive_order_.front();
        closed_queue_archive_order_.pop_front();

        const auto it = queues_.find(oldest);
        if (it == queues_.end()) {
            continue;
        }
        const OwnerQueue& owner = it->second;
        if (owner.accounting.queued > 0 || owner.accounting.in_progress > 0 ||
            owner.restitutions_in_progress > 0 || owner.accounting.restitutions_failed > 0) {
            continue;
        }
        const auto state = registry_.StateOf(oldest);
        if (state.has_value() &&
            (*state == sessions::SessionState::Opening || *state == sessions::SessionState::Ready)) {
            continue;
        }
        queues_.erase(it);
    }
}

SessionMailbox::RestitutionOutcome SessionMailbox::ExecuteRestitution(
    EventEnvelope& envelope,
    std::optional<sessions::SessionKey> owner_key) noexcept {
    if (!envelope.restitution.HasCallback() || envelope.restitution.WasExecuted()) {
        return {false, true};
    }

    // Keep physical closure and host shutdown blocked for the entire duration
    // of the restitution callback, and re-lookup owner_key after execution in
    // case the callback re-entrantly caused queues_ to rehash.
    ++restitutions_in_progress_;
    bool tracked_owner = false;
    if (owner_key.has_value()) {
        if (const auto it = queues_.find(*owner_key); it != queues_.end()) {
            ++it->second.restitutions_in_progress;
            tracked_owner = true;
        }
    }

    const bool ok = envelope.restitution.ExecuteOnce();

    --restitutions_in_progress_;
    ++host_accounting_.restitutions_executed;
    if (!ok) {
        ++host_accounting_.restitutions_failed;
    }
    if (owner_key.has_value()) {
        if (const auto it = queues_.find(*owner_key); it != queues_.end()) {
            if (tracked_owner && it->second.restitutions_in_progress > 0) {
                --it->second.restitutions_in_progress;
            }
            ++it->second.accounting.restitutions_executed;
            if (!ok) {
                ++it->second.accounting.restitutions_failed;
            }
        }
    }
    if (!ok) {
        // Persist the failure in SessionRegistry so protection survives mailbox destruction.
        registry_.RecordParticipantRestitutionFailure(owner_key);
    }
    if (owner_key.has_value()) {
        FinalizeClosedSessionIfDrained(*owner_key);
    }
    return {true, ok};
}

bool SessionMailbox::SetWorldRevision(sessions::SessionKey key, WorldRevision revision) {
    if (!IsOnOwnerThread() || !registry_.IsKnown(key)) {
        return false;
    }
    OwnerQueue& owner = GetOrCreateQueue(key);
    const bool map_changed = owner.revision.map_revision != revision.map_revision;
    owner.revision = revision;
    if (map_changed) {
        // Entity incarnations belong strictly to one map visit; clear them on map transition.
        owner.entities.clear();
    }
    return true;
}

bool SessionMailbox::SetMapRevision(sessions::SessionKey key, std::uint64_t map_revision) {
    if (!IsOnOwnerThread() || !registry_.IsKnown(key)) {
        return false;
    }
    OwnerQueue& owner = GetOrCreateQueue(key);
    if (owner.revision.map_revision != map_revision) {
        owner.revision.map_revision = map_revision;
        owner.entities.clear();
    }
    return true;
}

bool SessionMailbox::SetCombatRevision(sessions::SessionKey key, std::uint64_t combat_revision) {
    if (!IsOnOwnerThread() || !registry_.IsKnown(key)) {
        return false;
    }
    GetOrCreateQueue(key).revision.combat_revision = combat_revision;
    return true;
}

std::optional<WorldRevision> SessionMailbox::WorldRevisionOf(sessions::SessionKey key) const noexcept {
    const auto it = queues_.find(key);
    if (it == queues_.end()) {
        if (registry_.IsKnown(key)) {
            return WorldRevision{};
        }
        return std::nullopt;
    }
    return it->second.revision;
}

std::optional<std::uint64_t> SessionMailbox::AdvanceMapRevision(sessions::SessionKey key) {
    if (!IsOnOwnerThread() || !registry_.IsKnown(key)) {
        return std::nullopt;
    }
    OwnerQueue& owner = GetOrCreateQueue(key);
    ++owner.revision.map_revision;
    owner.entities.clear();
    return owner.revision.map_revision;
}

std::optional<std::uint64_t> SessionMailbox::AdvanceCombatRevision(sessions::SessionKey key) {
    if (!IsOnOwnerThread() || !registry_.IsKnown(key)) {
        return std::nullopt;
    }
    OwnerQueue& owner = GetOrCreateQueue(key);
    ++owner.revision.combat_revision;
    return owner.revision.combat_revision;
}

bool SessionMailbox::SetEntityIncarnation(sessions::SessionKey key, EntityStamp stamp) {
    if (!IsOnOwnerThread() || !stamp.IsValid() || !registry_.IsKnown(key)) {
        return false;
    }
    GetOrCreateQueue(key).entities[stamp.entity_id] = stamp.incarnation;
    return true;
}

bool SessionMailbox::RemoveEntity(sessions::SessionKey key, std::uint64_t entity_id) {
    if (!IsOnOwnerThread()) {
        return false;
    }
    const auto it = queues_.find(key);
    if (it == queues_.end()) {
        return false;
    }
    return it->second.entities.erase(entity_id) > 0;
}

bool SessionMailbox::ClearEntities(sessions::SessionKey key) {
    if (!IsOnOwnerThread() || !registry_.IsKnown(key)) {
        return false;
    }
    const auto it = queues_.find(key);
    if (it != queues_.end()) {
        it->second.entities.clear();
    }
    return true;
}

std::optional<std::uint64_t> SessionMailbox::EntityIncarnationOf(
    sessions::SessionKey key,
    std::uint64_t entity_id) const noexcept {
    const auto q_it = queues_.find(key);
    if (q_it == queues_.end()) {
        return std::nullopt;
    }
    const auto e_it = q_it->second.entities.find(entity_id);
    if (e_it == q_it->second.entities.end()) {
        return std::nullopt;
    }
    return e_it->second;
}

void SessionMailbox::UpdateOwnerPeaks(OwnerQueue& owner) noexcept {
    owner.metrics.queued_units = static_cast<std::size_t>(owner.accounting.queued);
    owner.metrics.waiting_for_order_units = static_cast<std::size_t>(owner.accounting.waiting_for_order);
    owner.metrics.in_progress_units = static_cast<std::size_t>(owner.accounting.in_progress);
    owner.metrics.peak_queued_units = std::max(owner.metrics.peak_queued_units, owner.metrics.queued_units);
    owner.metrics.peak_queued_bytes = std::max(owner.metrics.peak_queued_bytes, owner.metrics.queued_bytes);

    host_metrics_.queued_units = static_cast<std::size_t>(host_accounting_.queued);
    host_metrics_.waiting_for_order_units = static_cast<std::size_t>(host_accounting_.waiting_for_order);
    host_metrics_.in_progress_units = static_cast<std::size_t>(host_accounting_.in_progress);
    host_metrics_.peak_queued_units = std::max(host_metrics_.peak_queued_units, host_metrics_.queued_units);
    host_metrics_.peak_queued_bytes = std::max(host_metrics_.peak_queued_bytes, host_metrics_.queued_bytes);
}

void SessionMailbox::RefreshOldestTimestamps(
    const OwnerQueue& owner,
    QueueMetrics& out) const noexcept {
    auto min_opt = [](std::optional<std::uint64_t>& dst, std::uint64_t ts) {
        if (!dst.has_value() || ts < *dst) {
            dst = ts;
        }
    };
    out.oldest_queued_timestamp_ns.reset();
    out.oldest_ready_timestamp_ns.reset();
    out.oldest_waiting_for_order_timestamp_ns.reset();

    for (const ReadyEntry& entry : owner.ready_queue) {
        min_opt(out.oldest_queued_timestamp_ns, entry.envelope.order.monotonic_timestamp);
        min_opt(out.oldest_ready_timestamp_ns, entry.envelope.ready_timestamp_ns);
    }
    for (const auto& [src, stream] : owner.streams) {
        (void)src;
        for (const auto& [seq, env] : stream.reorder_buffer) {
            (void)seq;
            min_opt(out.oldest_queued_timestamp_ns, env.order.monotonic_timestamp);
            min_opt(out.oldest_waiting_for_order_timestamp_ns, env.order.monotonic_timestamp);
        }
    }
}

SessionMailbox::CancelSummary SessionMailbox::CancelOwnerQueued(sessions::SessionKey key) {
    CancelSummary summary{};
    auto find_owner = [&]() -> OwnerQueue* {
        const auto it = queues_.find(key);
        return it == queues_.end() ? nullptr : &it->second;
    };

    while (true) {
        OwnerQueue* owner = find_owner();
        if (owner == nullptr || owner->ready_queue.empty()) {
            break;
        }
        EventEnvelope env = PopReadyFront(*owner);
        const std::size_t bytes = env.payload_bytes;
        if (env.order.sequence != 0) {
            if (const auto s_it = owner->streams.find(env.order.source); s_it != owner->streams.end()) {
                s_it->second.queued_sequences.erase(env.order.sequence);
            }
        }
        --host_accounting_.queued;
        ++host_accounting_.cancelled;
        --owner->accounting.queued;
        ++owner->accounting.cancelled;
        owner->metrics.queued_bytes -= bytes;
        host_metrics_.queued_bytes -= bytes;
        UpdateOwnerPeaks(*owner);
        ++summary.cancelled_count;
        UntrackSessionQueued(key, *owner);
        const RestitutionOutcome r = ExecuteRestitution(env, key);
        if (r.invoked) {
            summary.any_restitution_invoked = true;
            if (!r.succeeded) {
                summary.all_restitutions_succeeded = false;
            }
        }
    }

    // Extract buffered out-of-order envelopes into a local vector before running
    // restitution callbacks so reentrant map mutations cannot invalidate iterators.
    std::vector<EventEnvelope> buffered_to_restore;
    if (OwnerQueue* owner = find_owner(); owner != nullptr) {
        for (auto& [src, stream] : owner->streams) {
            (void)src;
            std::vector<std::uint64_t> seqs;
            seqs.reserve(stream.reorder_buffer.size());
            for (const auto& [seq, env] : stream.reorder_buffer) {
                (void)env;
                seqs.push_back(seq);
            }
            std::sort(seqs.begin(), seqs.end());
            for (const std::uint64_t seq : seqs) {
                auto it = stream.reorder_buffer.find(seq);
                if (it == stream.reorder_buffer.end()) {
                    continue;
                }
                const std::size_t bytes = it->second.payload_bytes;
                buffered_to_restore.push_back(std::move(it->second));
                stream.reorder_buffer.erase(it);
                --host_accounting_.queued;
                --host_accounting_.waiting_for_order;
                ++host_accounting_.cancelled;
                --owner->accounting.queued;
                --owner->accounting.waiting_for_order;
                ++owner->accounting.cancelled;
                owner->metrics.queued_bytes -= bytes;
                host_metrics_.queued_bytes -= bytes;
                owner->metrics.waiting_for_order_bytes -= bytes;
                host_metrics_.waiting_for_order_bytes -= bytes;
                ++summary.cancelled_count;
            }
            stream.queued_sequences.clear();
        }
        UpdateOwnerPeaks(*owner);
        UntrackSessionQueued(key, *owner);
    }

    for (EventEnvelope& env : buffered_to_restore) {
        const RestitutionOutcome r = ExecuteRestitution(env, key);
        if (r.invoked) {
            summary.any_restitution_invoked = true;
            if (!r.succeeded) {
                summary.all_restitutions_succeeded = false;
            }
        }
    }
    return summary;
}

std::size_t SessionMailbox::CancelSession(sessions::SessionKey key) {
    if (!IsOnOwnerThread()) {
        return 0;
    }
    const auto it = queues_.find(key);
    if (it == queues_.end()) {
        return 0;
    }
    return CancelOwnerQueued(key).cancelled_count;
}

std::size_t SessionMailbox::CancelAll() {
    if (!IsOnOwnerThread()) {
        return 0;
    }
    const std::uint64_t before = host_accounting_.cancelled;
    // Cold path: always use a local snapshot so reentrant calls from DeliverRoundRobin
    // or restitution callbacks never alias round_robin_scratch_.
    std::vector<sessions::SessionKey> keys(queued_sessions_.begin(), queued_sessions_.end());
    std::sort(keys.begin(), keys.end());
    for (const sessions::SessionKey& key : keys) {
        CancelOwnerQueued(key);
    }
    return static_cast<std::size_t>(host_accounting_.cancelled - before);
}

AccountingSummary SessionMailbox::HostAccounting() const noexcept { return host_accounting_; }

std::optional<AccountingSummary> SessionMailbox::SessionAccounting(
    sessions::SessionKey key) const noexcept {
    const auto it = queues_.find(key);
    if (it == queues_.end()) {
        return std::nullopt;
    }
    return it->second.accounting;
}

QueueMetrics SessionMailbox::HostMetrics() const noexcept {
    QueueMetrics out = host_metrics_;
    out.oldest_queued_timestamp_ns.reset();
    out.oldest_ready_timestamp_ns.reset();
    out.oldest_waiting_for_order_timestamp_ns.reset();
    auto min_opt = [](std::optional<std::uint64_t>& dst, std::optional<std::uint64_t> src) {
        if (src.has_value() && (!dst.has_value() || *src < *dst)) {
            dst = *src;
        }
    };
    for (const sessions::SessionKey& key : queued_sessions_) {
        if (const auto it = queues_.find(key); it != queues_.end()) {
            QueueMetrics tmp{};
            RefreshOldestTimestamps(it->second, tmp);
            min_opt(out.oldest_queued_timestamp_ns, tmp.oldest_queued_timestamp_ns);
            min_opt(out.oldest_ready_timestamp_ns, tmp.oldest_ready_timestamp_ns);
            min_opt(out.oldest_waiting_for_order_timestamp_ns, tmp.oldest_waiting_for_order_timestamp_ns);
        }
    }
    return out;
}

std::optional<QueueMetrics> SessionMailbox::SessionMetrics(
    sessions::SessionKey key) const noexcept {
    const auto it = queues_.find(key);
    if (it == queues_.end()) {
        return std::nullopt;
    }
    QueueMetrics out = it->second.metrics;
    RefreshOldestTimestamps(it->second, out);
    return out;
}

std::optional<ReadyHeadInfo> SessionMailbox::InspectReadyHead(
    sessions::SessionKey key) const noexcept {
    const auto it = queues_.find(key);
    if (it == queues_.end()) {
        return std::nullopt;
    }
    const OwnerQueue& owner = it->second;
    ReadyHeadInfo info{};
    info.ready_units = owner.ready_queue.size();
    info.waiting_for_order_units = static_cast<std::size_t>(owner.accounting.waiting_for_order);
    info.has_ready = !owner.ready_queue.empty();
    info.has_waiting_for_order = owner.accounting.waiting_for_order > 0;
    if (info.has_ready) {
        const EventEnvelope& head = owner.ready_queue.front().envelope;
        info.head_sequence = head.order.sequence;
        info.head_enqueue_timestamp_ns = head.order.monotonic_timestamp;
        info.head_ready_timestamp_ns = head.ready_timestamp_ns;
        info.head_payload_bytes = head.payload_bytes;
        info.head_origin = head.origin_kind;
        info.head_authority = head.ordering_authority;
        info.head_deadline_ns = head.deadline_ns;
        if (!owner.ready_deadline_min.empty()) {
            info.earliest_ready_deadline_ns = owner.ready_deadline_min.front().deadline_ns;
        }
    }
    return info;
}

void SessionMailbox::SnapshotQueuedSessions(std::vector<sessions::SessionKey>& out) const {
    out.assign(queued_sessions_.begin(), queued_sessions_.end());
    std::sort(out.begin(), out.end());
}

}  // namespace single_window::core::events
