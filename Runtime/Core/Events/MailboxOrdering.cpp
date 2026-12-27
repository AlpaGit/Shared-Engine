#include "Runtime/Core/Events/SessionMailbox.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace single_window::core::events {

void SessionMailbox::PushReadyEntry(OwnerQueue& owner, EventEnvelope&& env) {
    const std::uint64_t id = owner.next_ready_entry_id++;
    const std::optional<std::uint64_t> deadline = env.deadline_ns;
    owner.ready_queue.push_back(ReadyEntry{std::move(env), id});
    if (deadline.has_value()) {
        while (!owner.ready_deadline_min.empty() &&
               owner.ready_deadline_min.back().deadline_ns >= *deadline) {
            owner.ready_deadline_min.pop_back();
        }
        owner.ready_deadline_min.push_back(DeadlineEntry{id, *deadline});
    }
}

EventEnvelope SessionMailbox::PopReadyFront(OwnerQueue& owner) {
    ReadyEntry front = std::move(owner.ready_queue.front());
    owner.ready_queue.pop_front();
    if (!owner.ready_deadline_min.empty() &&
        owner.ready_deadline_min.front().entry_id == front.entry_id) {
        owner.ready_deadline_min.pop_front();
    }
    return std::move(front.envelope);
}

void SessionMailbox::RebuildReadyDeadlineMin(OwnerQueue& owner) {
    owner.ready_deadline_min.clear();
    for (const ReadyEntry& entry : owner.ready_queue) {
        if (entry.envelope.deadline_ns.has_value()) {
            const std::uint64_t d = *entry.envelope.deadline_ns;
            while (!owner.ready_deadline_min.empty() &&
                   owner.ready_deadline_min.back().deadline_ns >= d) {
                owner.ready_deadline_min.pop_back();
            }
            owner.ready_deadline_min.push_back(DeadlineEntry{entry.entry_id, d});
        }
    }
}

EnqueueResult SessionMailbox::Enqueue(EventEnvelope&& envelope) {
    const std::uint64_t now_ns = envelope.order.monotonic_timestamp;
    return EnqueueAt(std::move(envelope), now_ns);
}

EnqueueResult SessionMailbox::EnqueueAt(EventEnvelope&& envelope, std::uint64_t now_ns) {
    if (!IsOnOwnerThread()) {
        bool invoked = false;
        bool ok = true;
        if (envelope.restitution.HasCallback() && !envelope.restitution.WasExecuted()) {
            invoked = true;
            ok = envelope.restitution.ExecuteOnce();
        }
        return {EnqueueStatus::RejectedWrongThread, invoked, ok};
    }

    if (envelope.order.monotonic_timestamp == 0u && now_ns > 0u) {
        envelope.order.monotonic_timestamp = now_ns;
    }

    ++host_accounting_.proposed;
    const bool has_restitution = envelope.restitution.HasCallback() && !envelope.restitution.WasExecuted();
    if (has_restitution) {
        ++host_accounting_.restitutions_expected;
    }

    auto record_rejection_kind = [](QueueMetrics& m, EnqueueStatus status) noexcept {
        switch (status) {
            case EnqueueStatus::RejectedQueueFull:
                ++m.rejected_queue_full;
                break;
            case EnqueueStatus::RejectedByteBudgetFull:
                ++m.rejected_byte_budget_full;
                break;
            case EnqueueStatus::RejectedInvalidKey:
            case EnqueueStatus::RejectedWrongHostIncarnation:
            case EnqueueStatus::RejectedUnknownSession:
                ++m.rejected_unknown_target;
                break;
            case EnqueueStatus::RejectedDuplicateSequence:
            case EnqueueStatus::RejectedSequenceRegression:
            case EnqueueStatus::RejectedSequenceCancelled:
            case EnqueueStatus::RejectedInvalidReplacement:
                ++m.rejected_order_violation;
                break;
            default:
                break;
        }
    };

    auto reject = [&](EnqueueStatus status, std::optional<sessions::SessionKey> owner_key) -> EnqueueResult {
        ++host_accounting_.rejected;
        record_rejection_kind(host_metrics_, status);
        if (owner_key.has_value()) {
            if (const auto it = queues_.find(*owner_key); it != queues_.end()) {
                ++it->second.accounting.proposed;
                ++it->second.accounting.rejected;
                record_rejection_kind(it->second.metrics, status);
                if (has_restitution) {
                    ++it->second.accounting.restitutions_expected;
                }
            }
        }
        const RestitutionOutcome r = ExecuteRestitution(envelope, owner_key);
        return {status, r.invoked, r.succeeded};
    };

    if (!envelope.target.IsValid()) {
        return reject(EnqueueStatus::RejectedInvalidKey, std::nullopt);
    }
    if (envelope.target.host != registry_.Host()) {
        return reject(EnqueueStatus::RejectedWrongHostIncarnation, std::nullopt);
    }

    const auto state = registry_.StateOf(envelope.target);
    if (!state.has_value()) {
        return reject(EnqueueStatus::RejectedUnknownSession, std::nullopt);
    }

    const sessions::SessionKey target = envelope.target;
    if (*state == sessions::SessionState::Closing || *state == sessions::SessionState::Closed) {
        const bool has_queue = queues_.find(target) != queues_.end();
        return reject(
            EnqueueStatus::RejectedSessionClosingOrClosed,
            has_queue ? std::optional<sessions::SessionKey>{target} : std::nullopt);
    }
    if (*state == sessions::SessionState::Faulted) {
        const bool has_queue = queues_.find(target) != queues_.end();
        return reject(
            EnqueueStatus::RejectedSessionFaulted,
            has_queue ? std::optional<sessions::SessionKey>{target} : std::nullopt);
    }

    OwnerQueue& owner = GetOrCreateQueue(target);

    if (envelope.replaceable_projection) {
        if (!IsReplaceableProjectionCategory(envelope.category) ||
            envelope.projection_key == 0u ||
            envelope.order.sequence != 0u ||
            envelope.ordering_authority != OrderingAuthority::SchedulerPlanned) {
            return reject(EnqueueStatus::RejectedInvalidReplacement, target);
        }
        for (ReadyEntry& entry : owner.ready_queue) {
            EventEnvelope& existing = entry.envelope;
            if (existing.replaceable_projection &&
                existing.projection_key == envelope.projection_key) {
                const std::size_t old_bytes = existing.payload_bytes;
                const std::size_t new_bytes = envelope.payload_bytes;
                const bool deadline_changed = existing.deadline_ns != envelope.deadline_ns;
                if (new_bytes > old_bytes &&
                    (owner.metrics.queued_bytes - old_bytes) + new_bytes > config_.max_queued_bytes_per_session) {
                    return reject(EnqueueStatus::RejectedByteBudgetFull, target);
                }
                envelope.ready_timestamp_ns = now_ns;
                EventEnvelope superseded = std::move(existing);
                existing = std::move(envelope);
                if (deadline_changed) {
                    RebuildReadyDeadlineMin(owner);
                }

                owner.metrics.queued_bytes = owner.metrics.queued_bytes - old_bytes + new_bytes;
                host_metrics_.queued_bytes = host_metrics_.queued_bytes - old_bytes + new_bytes;
                owner.metrics.accepted_bytes += new_bytes;
                host_metrics_.accepted_bytes += new_bytes;

                ++host_accounting_.accepted;
                ++host_accounting_.replaced;
                ++owner.accounting.proposed;
                ++owner.accounting.accepted;
                ++owner.accounting.replaced;
                if (has_restitution) {
                    ++owner.accounting.restitutions_expected;
                }
                UpdateOwnerPeaks(owner);
                ExecuteRestitution(superseded, target);
                return {EnqueueStatus::Accepted, false, true};
            }
        }
    }

    auto reject_saturation = [&](EnqueueStatus status) -> EnqueueResult {
        const bool fault_business =
            config_.fault_session_on_business_saturation && !envelope.replaceable_projection;
        if (fault_business) {
            owner.metrics.unrecoverable_saturation = true;
            host_metrics_.unrecoverable_saturation = true;
        }
        const EnqueueResult res = reject(status, target);
        if (fault_business) {
            registry_.Fault(target, sessions::FaultReason::UnrecoverableSaturation);
        }
        return res;
    };

    const std::size_t bytes = envelope.payload_bytes;
    if (owner.accounting.queued >= config_.max_queued_per_session) {
        return reject_saturation(EnqueueStatus::RejectedQueueFull);
    }
    if (bytes > config_.max_queued_bytes_per_session ||
        owner.metrics.queued_bytes > (config_.max_queued_bytes_per_session - bytes)) {
        return reject_saturation(EnqueueStatus::RejectedByteBudgetFull);
    }

    if (envelope.order.sequence == 0) {
        envelope.ready_timestamp_ns = now_ns;
        PushReadyEntry(owner, std::move(envelope));
        ++host_accounting_.accepted;
        ++host_accounting_.queued;
        ++owner.accounting.proposed;
        ++owner.accounting.accepted;
        ++owner.accounting.queued;
        owner.metrics.queued_bytes += bytes;
        host_metrics_.queued_bytes += bytes;
        owner.metrics.accepted_bytes += bytes;
        host_metrics_.accepted_bytes += bytes;
        if (has_restitution) {
            ++owner.accounting.restitutions_expected;
        }
        UpdateOwnerPeaks(owner);
        TrackSessionQueued(target, owner);
        return {EnqueueStatus::Accepted, false, true};
    }

    const SourceId source = envelope.order.source.IsValid() ? envelope.order.source : SourceId{1};
    envelope.order.source = source;
    SourceStream& stream = owner.streams[source];
    const std::uint64_t seq = envelope.order.sequence;

    if (stream.cancelled_future_sequences.find(seq) != stream.cancelled_future_sequences.end()) {
        return reject(EnqueueStatus::RejectedSequenceCancelled, target);
    }
    if (stream.queued_sequences.find(seq) != stream.queued_sequences.end() ||
        stream.reorder_buffer.find(seq) != stream.reorder_buffer.end()) {
        return reject(EnqueueStatus::RejectedDuplicateSequence, target);
    }
    if (stream.sequence_exhausted || seq < stream.next_expected) {
        return reject(EnqueueStatus::RejectedSequenceRegression, target);
    }

    if (seq > stream.next_expected) {
        if (config_.max_queued_per_session < 2 ||
            (owner.accounting.waiting_for_order + 1) >= config_.max_queued_per_session) {
            return reject_saturation(EnqueueStatus::RejectedQueueFull);
        }
        const std::size_t reorder_byte_limit =
            config_.reorder_reserved_headroom_bytes < config_.max_queued_bytes_per_session
                ? (config_.max_queued_bytes_per_session - config_.reorder_reserved_headroom_bytes)
                : 0u;
        if (config_.reorder_reserved_headroom_bytes > 0u &&
            (bytes > reorder_byte_limit || owner.metrics.queued_bytes > (reorder_byte_limit - bytes))) {
            return reject_saturation(EnqueueStatus::RejectedByteBudgetFull);
        }
    }

    ++host_accounting_.accepted;
    ++host_accounting_.queued;
    ++owner.accounting.proposed;
    ++owner.accounting.accepted;
    ++owner.accounting.queued;
    owner.metrics.queued_bytes += bytes;
    host_metrics_.queued_bytes += bytes;
    owner.metrics.accepted_bytes += bytes;
    host_metrics_.accepted_bytes += bytes;
    if (has_restitution) {
        ++owner.accounting.restitutions_expected;
    }

    if (seq == stream.next_expected) {
        envelope.ready_timestamp_ns = now_ns;
        stream.queued_sequences.insert(seq);
        PushReadyEntry(owner, std::move(envelope));
        AdvanceExpectedSequence(stream);
        PromoteReadyOrdered(owner, stream, now_ns);
    } else {
        stream.reorder_buffer.emplace(seq, std::move(envelope));
        ++host_accounting_.waiting_for_order;
        ++owner.accounting.waiting_for_order;
        owner.metrics.waiting_for_order_bytes += bytes;
        host_metrics_.waiting_for_order_bytes += bytes;
    }
    UpdateOwnerPeaks(owner);
    TrackSessionQueued(target, owner);
    return {EnqueueStatus::Accepted, false, true};
}

void SessionMailbox::AdvanceExpectedSequence(SourceStream& stream) noexcept {
    if (stream.next_expected == std::numeric_limits<std::uint64_t>::max()) {
        stream.sequence_exhausted = true;
    } else {
        ++stream.next_expected;
    }
}

void SessionMailbox::PromoteReadyOrdered(
    OwnerQueue& owner,
    SourceStream& stream,
    std::uint64_t ready_time_ns) {
    while (!stream.sequence_exhausted) {
        if (const auto cancel_it = stream.cancelled_future_sequences.find(stream.next_expected);
            cancel_it != stream.cancelled_future_sequences.end()) {
            stream.cancelled_future_sequences.erase(cancel_it);
            AdvanceExpectedSequence(stream);
            continue;
        }
        const auto buf_it = stream.reorder_buffer.find(stream.next_expected);
        if (buf_it == stream.reorder_buffer.end()) {
            break;
        }
        EventEnvelope ready = std::move(buf_it->second);
        const std::size_t bytes = ready.payload_bytes;
        ready.ready_timestamp_ns = ready_time_ns > 0u ? ready_time_ns : ready.order.monotonic_timestamp;
        stream.reorder_buffer.erase(buf_it);
        --host_accounting_.waiting_for_order;
        --owner.accounting.waiting_for_order;
        owner.metrics.waiting_for_order_bytes -= bytes;
        host_metrics_.waiting_for_order_bytes -= bytes;
        stream.queued_sequences.insert(stream.next_expected);
        PushReadyEntry(owner, std::move(ready));
        AdvanceExpectedSequence(stream);
    }
    UpdateOwnerPeaks(owner);
}

bool SessionMailbox::CancelSequence(
    sessions::SessionKey key,
    SourceId source,
    std::uint64_t sequence) {
    if (!IsOnOwnerThread() || sequence == 0 || !registry_.IsKnown(key)) {
        return false;
    }
    OwnerQueue& owner = GetOrCreateQueue(key);
    const SourceId effective_source = source.IsValid() ? source : SourceId{1};
    SourceStream& stream = owner.streams[effective_source];

    if (sequence < stream.next_expected) {
        for (auto it = owner.ready_queue.begin(); it != owner.ready_queue.end(); ++it) {
            if (it->envelope.order.source == effective_source && it->envelope.order.sequence == sequence) {
                const bool had_deadline = it->envelope.deadline_ns.has_value();
                EventEnvelope cancelled = std::move(it->envelope);
                const std::size_t bytes = cancelled.payload_bytes;
                owner.ready_queue.erase(it);
                if (had_deadline) {
                    RebuildReadyDeadlineMin(owner);
                }
                stream.queued_sequences.erase(sequence);
                --host_accounting_.queued;
                ++host_accounting_.cancelled;
                --owner.accounting.queued;
                ++owner.accounting.cancelled;
                owner.metrics.queued_bytes -= bytes;
                host_metrics_.queued_bytes -= bytes;
                UpdateOwnerPeaks(owner);
                UntrackSessionQueued(key, owner);
                ExecuteRestitution(cancelled, key);
                return true;
            }
        }
        return false;
    }

    std::optional<EventEnvelope> buffered_cancelled;
    if (const auto buf_it = stream.reorder_buffer.find(sequence); buf_it != stream.reorder_buffer.end()) {
        buffered_cancelled = std::move(buf_it->second);
        const std::size_t bytes = buffered_cancelled->payload_bytes;
        stream.reorder_buffer.erase(buf_it);
        --host_accounting_.queued;
        --host_accounting_.waiting_for_order;
        ++host_accounting_.cancelled;
        --owner.accounting.queued;
        --owner.accounting.waiting_for_order;
        ++owner.accounting.cancelled;
        owner.metrics.queued_bytes -= bytes;
        host_metrics_.queued_bytes -= bytes;
        owner.metrics.waiting_for_order_bytes -= bytes;
        host_metrics_.waiting_for_order_bytes -= bytes;
        UpdateOwnerPeaks(owner);
        UntrackSessionQueued(key, owner);
    }

    if (!stream.sequence_exhausted && sequence == stream.next_expected) {
        AdvanceExpectedSequence(stream);
        PromoteReadyOrdered(owner, stream, 0u);
    } else if (!stream.sequence_exhausted) {
        stream.cancelled_future_sequences.insert(sequence);
    }

    if (buffered_cancelled.has_value()) {
        ExecuteRestitution(*buffered_cancelled, key);
    }
    return true;
}

}  // namespace single_window::core::events
