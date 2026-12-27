#include "Runtime/Core/Events/SessionMailbox.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace single_window::core::events {

namespace {

class DispatchStackGuard {
public:
    DispatchStackGuard(
        std::vector<sessions::SessionKey>& stack,
        sessions::SessionKey key)
        : stack_(stack) {
        stack_.push_back(key);
    }

    DispatchStackGuard(const DispatchStackGuard&) = delete;
    DispatchStackGuard& operator=(const DispatchStackGuard&) = delete;

    ~DispatchStackGuard() {
        if (!stack_.empty()) {
            stack_.pop_back();
        }
    }

private:
    std::vector<sessions::SessionKey>& stack_;
};

// Reentrancy-safe scratch acquisition: uses the member scratch buffer (zero
// heap allocation after warm-up) on normal calls and falls back to a local
// vector if re-entered while another iteration is already active.
class ScratchVectorBorrow {
public:
    ScratchVectorBorrow(std::vector<sessions::SessionKey>& shared, bool& in_use)
        : in_use_(in_use), owns_shared_(!in_use) {
        if (owns_shared_) {
            in_use_ = true;
            active_ = &shared;
        } else {
            fallback_.emplace();
            active_ = &(*fallback_);
        }
    }

    ScratchVectorBorrow(const ScratchVectorBorrow&) = delete;
    ScratchVectorBorrow& operator=(const ScratchVectorBorrow&) = delete;

    ~ScratchVectorBorrow() {
        if (owns_shared_) {
            in_use_ = false;
        }
    }

    std::vector<sessions::SessionKey>& Get() noexcept { return *active_; }

private:
    bool& in_use_;
    bool owns_shared_ = false;
    // std::optional avoids default-constructing a std::vector (and its debug
    // iterator proxy) on the non-reentrant hot path.
    std::optional<std::vector<sessions::SessionKey>> fallback_{};
    std::vector<sessions::SessionKey>* active_ = nullptr;
};

bool IsStopOutcomeForSession(DeliveryOutcome outcome) noexcept {
    return outcome == DeliveryOutcome::NoReadyEvents ||
           outcome == DeliveryOutcome::DeferredOpening ||
           outcome == DeliveryOutcome::DeferredOutOfOrder ||
           outcome == DeliveryOutcome::RejectedSessionNotReady ||
           outcome == DeliveryOutcome::RejectedUnknownSession ||
           outcome == DeliveryOutcome::RejectedWrongHostIncarnation ||
           outcome == DeliveryOutcome::RejectedMissingHandler ||
           outcome == DeliveryOutcome::RejectedWrongThread ||
           outcome == DeliveryOutcome::RejectedReentrantCycle ||
           outcome == DeliveryOutcome::Cancelled;
}

}  // namespace

std::optional<DeliveryOutcome> SessionMailbox::ValidateRevisionGuard(
    const OwnerQueue& owner,
    const RevisionGuard& guard) const noexcept {
    if (guard.expected_map_revision.has_value() &&
        *guard.expected_map_revision != owner.revision.map_revision) {
        return DeliveryOutcome::RejectedStaleMapRevision;
    }
    if (guard.expected_combat_revision.has_value() &&
        *guard.expected_combat_revision != owner.revision.combat_revision) {
        return DeliveryOutcome::RejectedStaleCombatRevision;
    }
    if (guard.expected_entity.has_value()) {
        const EntityStamp& expected = *guard.expected_entity;
        const auto it = owner.entities.find(expected.entity_id);
        if (it == owner.entities.end() || it->second != expected.incarnation) {
            return DeliveryOutcome::RejectedStaleEntityIncarnation;
        }
    }
    return std::nullopt;
}

DeliveryResult SessionMailbox::DeliverOne(
    sessions::SessionKey target,
    const DeliveryHandler& handler) {
    return DeliverOneAt(target, 0u, handler);
}

DeliveryResult SessionMailbox::DeliverOneAt(
    sessions::SessionKey target,
    std::uint64_t now_ns,
    const DeliveryHandler& handler) {
    if (!IsOnOwnerThread()) {
        return {DeliveryOutcome::RejectedWrongThread, target, 0, false, true};
    }
    if (!handler) {
        return {DeliveryOutcome::RejectedMissingHandler, target, 0, false, true};
    }
    if (!target.IsValid() || target.host != registry_.Host()) {
        return {DeliveryOutcome::RejectedWrongHostIncarnation, target, 0, false, true};
    }
    if (IsOnDispatchStack(target)) {
        return {DeliveryOutcome::RejectedReentrantCycle, target, 0, false, true};
    }

    const auto state = registry_.StateOf(target);
    if (!state.has_value()) {
        return {DeliveryOutcome::RejectedUnknownSession, target, 0, false, true};
    }

    const auto q_it = queues_.find(target);
    if (*state == sessions::SessionState::Opening) {
        if (q_it != queues_.end() && q_it->second.accounting.queued > 0) {
            return {DeliveryOutcome::DeferredOpening, target, 0, false, true};
        }
        return {DeliveryOutcome::NoReadyEvents, target, 0, false, true};
    }

    if (*state != sessions::SessionState::Ready) {
        if (q_it != queues_.end() && q_it->second.accounting.queued > 0) {
            const CancelSummary summary = CancelOwnerQueued(target);
            FinalizeClosedSessionIfDrained(target);
            return {
                DeliveryOutcome::Cancelled,
                target,
                0,
                summary.any_restitution_invoked,
                summary.all_restitutions_succeeded};
        }
        return {DeliveryOutcome::RejectedSessionNotReady, target, 0, false, true};
    }

    if (q_it == queues_.end()) {
        return {DeliveryOutcome::NoReadyEvents, target, 0, false, true};
    }

    OwnerQueue& owner = q_it->second;
    if (owner.ready_queue.empty()) {
        if (owner.accounting.waiting_for_order > 0) {
            ++owner.metrics.missing_predecessor_stalls;
            ++host_metrics_.missing_predecessor_stalls;
            return {DeliveryOutcome::DeferredOutOfOrder, target, 0, false, true};
        }
        return {DeliveryOutcome::NoReadyEvents, target, 0, false, true};
    }

    EventEnvelope env = PopReadyFront(owner);
    const std::size_t bytes = env.payload_bytes;
    if (env.order.sequence != 0) {
        if (const auto s_it = owner.streams.find(env.order.source); s_it != owner.streams.end()) {
            s_it->second.queued_sequences.erase(env.order.sequence);
        }
    }

    --host_accounting_.queued;
    ++host_accounting_.in_progress;
    --owner.accounting.queued;
    ++owner.accounting.in_progress;
    owner.metrics.queued_bytes -= bytes;
    host_metrics_.queued_bytes -= bytes;
    owner.metrics.in_progress_bytes += bytes;
    host_metrics_.in_progress_bytes += bytes;
    UpdateOwnerPeaks(owner);
    UntrackSessionQueued(target, owner);

    const std::uint64_t seq = env.order.sequence;

    if (const auto stale = ValidateRevisionGuard(owner, env.revision_guard); stale.has_value()) {
        const RestitutionOutcome r = ExecuteRestitution(env, target);
        OwnerQueue& post_stale = queues_.at(target);
        --host_accounting_.in_progress;
        ++host_accounting_.cancelled;
        --post_stale.accounting.in_progress;
        ++post_stale.accounting.cancelled;
        post_stale.metrics.in_progress_bytes -= bytes;
        host_metrics_.in_progress_bytes -= bytes;
        UpdateOwnerPeaks(post_stale);
        FinalizeClosedSessionIfDrained(target);
        return {*stale, target, seq, r.invoked, r.succeeded};
    }

    bool handler_ok = false;
    {
        DispatchStackGuard guard(active_dispatch_stack_, target);
        try {
            handler_ok = handler(env);
        } catch (...) {
            handler_ok = false;
        }
    }

    // Run payload restitution BEFORE dropping in_progress so physical closure and
    // host shutdown remain blocked throughout restitution execution.
    const RestitutionOutcome r = ExecuteRestitution(env, target);

    OwnerQueue& post_owner = queues_.at(target);
    --host_accounting_.in_progress;
    --post_owner.accounting.in_progress;
    post_owner.metrics.in_progress_bytes -= bytes;
    host_metrics_.in_progress_bytes -= bytes;
    if (handler_ok) {
        ++host_accounting_.processed;
        ++post_owner.accounting.processed;
        post_owner.metrics.processed_bytes += bytes;
        host_metrics_.processed_bytes += bytes;
        if (now_ns > 0u) {
            if (now_ns >= env.order.monotonic_timestamp) {
                const std::uint64_t age = now_ns - env.order.monotonic_timestamp;
                post_owner.metrics.max_reception_to_apply_age_ns =
                    std::max(post_owner.metrics.max_reception_to_apply_age_ns, age);
                host_metrics_.max_reception_to_apply_age_ns =
                    std::max(host_metrics_.max_reception_to_apply_age_ns, age);
            }
            if (now_ns >= env.ready_timestamp_ns) {
                const std::uint64_t wait = now_ns - env.ready_timestamp_ns;
                post_owner.metrics.max_ready_to_apply_wait_ns =
                    std::max(post_owner.metrics.max_ready_to_apply_wait_ns, wait);
                host_metrics_.max_ready_to_apply_wait_ns =
                    std::max(host_metrics_.max_ready_to_apply_wait_ns, wait);
            }
        }
    } else {
        ++host_accounting_.failed;
        ++post_owner.accounting.failed;
    }
    UpdateOwnerPeaks(post_owner);

    FinalizeClosedSessionIfDrained(target);

    return {
        handler_ok ? DeliveryOutcome::Applied : DeliveryOutcome::FailedHandler,
        target,
        seq,
        r.invoked,
        r.succeeded};
}

std::size_t SessionMailbox::DeliverUpTo(
    sessions::SessionKey target,
    std::size_t max_events,
    const DeliveryHandler& handler,
    DeliveryResult* last_result) {
    if (!IsOnOwnerThread()) {
        if (last_result != nullptr) {
            *last_result = {DeliveryOutcome::RejectedWrongThread, target, 0, false, true};
        }
        return 0;
    }
    if (!handler) {
        if (last_result != nullptr) {
            *last_result = {DeliveryOutcome::RejectedMissingHandler, target, 0, false, true};
        }
        return 0;
    }

    std::size_t delivered = 0;
    while (delivered < max_events) {
        const DeliveryResult res = DeliverOne(target, handler);
        if (last_result != nullptr) {
            *last_result = res;
        }
        if (IsStopOutcomeForSession(res.outcome)) {
            break;
        }
        ++delivered;
    }
    return delivered;
}

std::size_t SessionMailbox::DeliverRoundRobin(
    std::size_t max_total_events,
    std::size_t max_per_session,
    const DeliveryHandler& handler,
    DeliveryResult* last_result) {
    if (!IsOnOwnerThread()) {
        if (last_result != nullptr) {
            *last_result = {DeliveryOutcome::RejectedWrongThread, {}, 0, false, true};
        }
        return 0;
    }
    if (!handler) {
        if (last_result != nullptr) {
            *last_result = {DeliveryOutcome::RejectedMissingHandler, {}, 0, false, true};
        }
        return 0;
    }
    if (max_total_events == 0) {
        return 0;
    }

    ScratchVectorBorrow borrow(round_robin_scratch_, round_robin_scratch_in_use_);
    std::vector<sessions::SessionKey>& snapshot = borrow.Get();

    const std::size_t per_session_slice = max_per_session == 0 ? 1 : max_per_session;
    std::size_t total_delivered = 0;

    while (total_delivered < max_total_events && !queued_sessions_.empty()) {
        snapshot.assign(queued_sessions_.begin(), queued_sessions_.end());
        std::sort(snapshot.begin(), snapshot.end());

        const std::size_t count = snapshot.size();
        const std::size_t start = round_robin_cursor_ % count;
        std::size_t round_progress = 0;

        for (std::size_t offset = 0; offset < count && total_delivered < max_total_events; ++offset) {
            const sessions::SessionKey key = snapshot[(start + offset) % count];
            const std::size_t remaining = max_total_events - total_delivered;
            const std::size_t slice = std::min(per_session_slice, remaining);
            const std::size_t done = DeliverUpTo(key, slice, handler, last_result);
            total_delivered += done;
            round_progress += done;
        }

        round_robin_cursor_ = (start + 1) % count;
        if (round_progress == 0) {
            break;
        }
    }
    return total_delivered;
}

std::vector<DeliveryResult> SessionMailbox::DrainReady(
    sessions::SessionKey target,
    const DeliveryHandler& handler,
    std::size_t max_events) {
    std::vector<DeliveryResult> results;
    if (!IsOnOwnerThread() || !handler) {
        return results;
    }
    const std::size_t cap =
        max_events == 0 ? std::max<std::size_t>(1, config_.max_queued_per_session) : max_events;
    while (results.size() < cap) {
        const DeliveryResult res = DeliverOne(target, handler);
        if (res.outcome == DeliveryOutcome::NoReadyEvents ||
            res.outcome == DeliveryOutcome::DeferredOpening ||
            res.outcome == DeliveryOutcome::DeferredOutOfOrder ||
            res.outcome == DeliveryOutcome::RejectedSessionNotReady ||
            res.outcome == DeliveryOutcome::RejectedUnknownSession ||
            res.outcome == DeliveryOutcome::RejectedWrongHostIncarnation ||
            res.outcome == DeliveryOutcome::RejectedMissingHandler ||
            res.outcome == DeliveryOutcome::RejectedWrongThread) {
            break;
        }
        results.push_back(res);
        if (res.outcome == DeliveryOutcome::RejectedReentrantCycle ||
            res.outcome == DeliveryOutcome::Cancelled) {
            break;
        }
    }
    return results;
}

std::vector<DeliveryResult> SessionMailbox::DrainAllReady(
    const DeliveryHandler& handler,
    std::size_t max_total_events,
    std::size_t max_per_session) {
    std::vector<DeliveryResult> results;
    if (!IsOnOwnerThread() || !handler || queued_sessions_.empty()) {
        return results;
    }

    ScratchVectorBorrow borrow(round_robin_scratch_, round_robin_scratch_in_use_);
    std::vector<sessions::SessionKey>& snapshot = borrow.Get();

    const std::size_t per_session_slice = max_per_session == 0 ? 1 : max_per_session;
    const std::size_t total_cap =
        max_total_events == 0
            ? std::max<std::size_t>(1, queued_sessions_.size()) *
                  std::max<std::size_t>(1, config_.max_queued_per_session)
            : max_total_events;

    while (results.size() < total_cap && !queued_sessions_.empty()) {
        snapshot.assign(queued_sessions_.begin(), queued_sessions_.end());
        std::sort(snapshot.begin(), snapshot.end());

        const std::size_t count = snapshot.size();
        const std::size_t start = round_robin_cursor_ % count;
        std::size_t round_progress = 0;

        for (std::size_t offset = 0; offset < count && results.size() < total_cap; ++offset) {
            const sessions::SessionKey key = snapshot[(start + offset) % count];
            for (std::size_t step = 0; step < per_session_slice && results.size() < total_cap; ++step) {
                const DeliveryResult res = DeliverOne(key, handler);
                if (res.outcome == DeliveryOutcome::NoReadyEvents ||
                    res.outcome == DeliveryOutcome::DeferredOpening ||
                    res.outcome == DeliveryOutcome::DeferredOutOfOrder ||
                    res.outcome == DeliveryOutcome::RejectedSessionNotReady ||
                    res.outcome == DeliveryOutcome::RejectedUnknownSession ||
                    res.outcome == DeliveryOutcome::RejectedWrongHostIncarnation ||
                    res.outcome == DeliveryOutcome::RejectedMissingHandler ||
                    res.outcome == DeliveryOutcome::RejectedWrongThread) {
                    break;
                }
                results.push_back(res);
                ++round_progress;
                if (res.outcome == DeliveryOutcome::RejectedReentrantCycle ||
                    res.outcome == DeliveryOutcome::Cancelled) {
                    break;
                }
            }
        }

        round_robin_cursor_ = (start + 1) % count;
        if (round_progress == 0) {
            break;
        }
    }
    return results;
}

}  // namespace single_window::core::events
