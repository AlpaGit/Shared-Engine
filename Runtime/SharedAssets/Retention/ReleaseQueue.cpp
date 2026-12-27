#include "Runtime/SharedAssets/Retention/ReleaseQueue.h"

#include <algorithm>
#include <limits>

namespace single_window::shared_assets::retention {

void ReleaseQueue::ArchiveCompleted(ReleaseObligation record) {
    record.state = ReleaseObligationState::Completed;
    ++total_completed_;
    if (max_archived_completed_ == 0u) {
        return;
    }
    const ReleaseObligationId id = record.id;
    const auto [it, inserted] = completed_archive_.insert_or_assign(id, std::move(record));
    (void)it;
    if (inserted) {
        completed_archive_order_.push_back(id);
    }
    while (completed_archive_.size() > max_archived_completed_ && !completed_archive_order_.empty()) {
        const ReleaseObligationId oldest = completed_archive_order_.front();
        completed_archive_order_.pop_front();
        completed_archive_.erase(oldest);
    }
}

std::optional<ReleaseObligationId> ReleaseQueue::Add(const ReleaseQueueSpec& spec) {
    if (id_exhausted_ || next_id_ == 0) {
        return std::nullopt;
    }
    const ReleaseObligationId allocated{next_id_};
    if (next_id_ == std::numeric_limits<std::uint64_t>::max()) {
        id_exhausted_ = true;
    } else {
        ++next_id_;
    }

    ReleaseObligation record{};
    record.id = allocated;
    record.target_kind = spec.target_kind;
    record.operation_id = spec.operation_id;
    record.handle = spec.handle;
    record.attributing_session = spec.attributing_session;
    record.enqueued_at_ns = spec.enqueued_at_ns;
    record.deadline_ns = spec.deadline_ns;
    record.idempotent = spec.idempotent;
    record.state = spec.initial_state;

    ++total_added_;
    if (record.state == ReleaseObligationState::Completed) {
        ArchiveCompleted(std::move(record));
        return allocated;
    }
    if (record.state == ReleaseObligationState::Pending) {
        ++pending_count_;
    } else if (record.state == ReleaseObligationState::Failed) {
        ++failed_count_;
    } else if (record.state == ReleaseObligationState::Expired) {
        ++expired_count_;
    }

    open_obligations_.emplace(allocated, record);
    return allocated;
}

const ReleaseObligation* ReleaseQueue::Find(ReleaseObligationId id) const noexcept {
    const auto open_it = open_obligations_.find(id);
    if (open_it != open_obligations_.end()) {
        return &open_it->second;
    }
    const auto arch_it = completed_archive_.find(id);
    if (arch_it != completed_archive_.end()) {
        return &arch_it->second;
    }
    return nullptr;
}

bool ReleaseQueue::MarkCompleted(ReleaseObligationId id) noexcept {
    const auto it = open_obligations_.find(id);
    if (it == open_obligations_.end() || it->second.state != ReleaseObligationState::Pending) {
        return false;
    }
    ReleaseObligation completed = std::move(it->second);
    open_obligations_.erase(it);
    if (pending_count_ > 0) {
        --pending_count_;
    }
    try {
        ArchiveCompleted(std::move(completed));
    } catch (...) {
        // Counter already reflects completion; archive retention is best-effort on OOM.
    }
    return true;
}

bool ReleaseQueue::MarkFailed(ReleaseObligationId id) noexcept {
    const auto it = open_obligations_.find(id);
    if (it == open_obligations_.end() || it->second.state != ReleaseObligationState::Pending) {
        return false;
    }
    it->second.state = ReleaseObligationState::Failed;
    if (pending_count_ > 0) {
        --pending_count_;
    }
    ++failed_count_;
    return true;
}

std::optional<ReleaseObligation> ReleaseQueue::BeginRetry(ReleaseObligationId id) noexcept {
    const auto it = open_obligations_.find(id);
    if (it == open_obligations_.end() || it->second.state != ReleaseObligationState::Failed ||
        !it->second.idempotent || it->second.retry_in_progress) {
        return std::nullopt;
    }
    // Keep the failure charged until the provider returns. A synchronous callback
    // must not start another release or complete a still unconfirmed async retry.
    it->second.retry_in_progress = true;
    return it->second;
}

void ReleaseQueue::MarkRetryFailed(ReleaseObligationId id, bool outcome_unknown) noexcept {
    const auto it = open_obligations_.find(id);
    if (it == open_obligations_.end() || !it->second.retry_in_progress) return;
    it->second.retry_in_progress = false;
    if (outcome_unknown) it->second.idempotent = false;
}

bool ReleaseQueue::MarkRetrying(
    ReleaseObligationId id,
    std::uint64_t now_ns,
    std::uint64_t new_deadline_ns) noexcept {
    const auto it = open_obligations_.find(id);
    if (it == open_obligations_.end() ||
        it->second.state != ReleaseObligationState::Failed ||
        !it->second.retry_in_progress) {
        return false;
    }
    it->second.retry_in_progress = false;
    it->second.state = ReleaseObligationState::Pending;
    it->second.enqueued_at_ns = now_ns;
    it->second.deadline_ns = new_deadline_ns;
    if (failed_count_ > 0) {
        --failed_count_;
    }
    ++pending_count_;
    return true;
}

bool ReleaseQueue::MarkRetryCompleted(ReleaseObligationId id) noexcept {
    const auto it = open_obligations_.find(id);
    if (it == open_obligations_.end() ||
        it->second.state != ReleaseObligationState::Failed ||
        !it->second.retry_in_progress) {
        return false;
    }
    it->second.retry_in_progress = false;
    ReleaseObligation completed = std::move(it->second);
    open_obligations_.erase(it);
    if (failed_count_ > 0) {
        --failed_count_;
    }
    try {
        ArchiveCompleted(std::move(completed));
    } catch (...) {
    }
    return true;
}

std::vector<ReleaseObligation> ReleaseQueue::ExpireDeadlines(std::uint64_t now_ns) {
    std::vector<ReleaseObligation> expired{};
    for (auto& [id, record] : open_obligations_) {
        if (record.state == ReleaseObligationState::Pending &&
            record.deadline_ns > 0 &&
            record.deadline_ns <= now_ns) {
            record.state = ReleaseObligationState::Expired;
            if (pending_count_ > 0) {
                --pending_count_;
            }
            ++expired_count_;
            expired.push_back(record);
        }
    }
    return expired;
}

std::uint64_t ReleaseQueue::OldestPendingAgeNs(std::uint64_t now_ns) const noexcept {
    std::uint64_t oldest_age = 0;
    for (const auto& [id, record] : open_obligations_) {
        if (record.state == ReleaseObligationState::Pending && now_ns >= record.enqueued_at_ns) {
            oldest_age = std::max(oldest_age, now_ns - record.enqueued_at_ns);
        }
    }
    return oldest_age;
}

bool ReleaseQueue::HasBlockingForSession(core::sessions::SessionKey key) const noexcept {
    for (const auto& [id, record] : open_obligations_) {
        if (record.state != ReleaseObligationState::Completed &&
            record.attributing_session.has_value() &&
            *record.attributing_session == key) {
            return true;
        }
    }
    return false;
}

}  // namespace single_window::shared_assets::retention
