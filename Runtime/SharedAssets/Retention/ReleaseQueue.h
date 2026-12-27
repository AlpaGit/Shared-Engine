#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <unordered_map>
#include <vector>

#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/SharedAssets/Loading/AssetKey.h"

namespace single_window::shared_assets::retention {

struct ReleaseObligationId {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0; }
    constexpr bool operator==(const ReleaseObligationId& other) const noexcept {
        return value == other.value;
    }
    constexpr bool operator!=(const ReleaseObligationId& other) const noexcept {
        return value != other.value;
    }
    constexpr bool operator<(const ReleaseObligationId& other) const noexcept {
        return value < other.value;
    }
};

struct ReleaseObligationIdHash {
    std::size_t operator()(const ReleaseObligationId& id) const noexcept {
        return static_cast<std::size_t>(id.value * 0x9E3779B97F4A7C15ULL);
    }
};

enum class ReleaseObligationState : std::uint8_t {
    Pending = 0,
    Completed = 1,
    Failed = 2,
    Expired = 3,
};

enum class ReleaseTargetKind : std::uint8_t {
    ProviderAssetHandle = 0,
    DerivedMutableInstance = 1,
};

struct ReleaseObligation {
    ReleaseObligationId id{};
    ReleaseTargetKind target_kind = ReleaseTargetKind::ProviderAssetHandle;
    loading::LoadOperationId operation_id{};
    loading::ProviderHandle handle{};
    std::optional<core::sessions::SessionKey> attributing_session{};
    std::uint64_t enqueued_at_ns = 0;
    std::uint64_t deadline_ns = 0;
    bool idempotent = true;
    ReleaseObligationState state = ReleaseObligationState::Pending;
    bool retry_in_progress = false;
};

struct ReleaseQueueSpec {
    ReleaseTargetKind target_kind = ReleaseTargetKind::ProviderAssetHandle;
    loading::LoadOperationId operation_id{};
    loading::ProviderHandle handle{};
    std::optional<core::sessions::SessionKey> attributing_session{};
    std::uint64_t enqueued_at_ns = 0;
    std::uint64_t deadline_ns = 0;
    bool idempotent = true;
    ReleaseObligationState initial_state = ReleaseObligationState::Pending;
};

// Tracks asynchronous, failed, and expired release obligations with manual-clock age
// measurement. Open (Pending/Failed/Expired) obligations are never evicted and remain in
// a dedicated O(open) table, while Completed records are bounded in a FIFO archive.
class ReleaseQueue {
public:
    static constexpr std::size_t kDefaultMaxArchivedCompleted = 256;

    explicit ReleaseQueue(std::size_t max_archived_completed = kDefaultMaxArchivedCompleted) noexcept
        : max_archived_completed_(max_archived_completed) {}

    std::optional<ReleaseObligationId> Add(const ReleaseQueueSpec& spec);
    const ReleaseObligation* Find(ReleaseObligationId id) const noexcept;

    bool MarkCompleted(ReleaseObligationId id) noexcept;
    bool MarkFailed(ReleaseObligationId id) noexcept;
    std::optional<ReleaseObligation> BeginRetry(ReleaseObligationId id) noexcept;
    void MarkRetryFailed(ReleaseObligationId id, bool outcome_unknown) noexcept;
    bool MarkRetrying(ReleaseObligationId id, std::uint64_t now_ns, std::uint64_t new_deadline_ns) noexcept;
    bool MarkRetryCompleted(ReleaseObligationId id) noexcept;

    // Transitions Pending obligations whose non-zero deadline_ns <= now_ns to Expired
    // and returns the expired records so callers can propagate faults to SessionRegistry.
    std::vector<ReleaseObligation> ExpireDeadlines(std::uint64_t now_ns);

    std::uint64_t PendingCount() const noexcept { return pending_count_; }
    std::uint64_t FailedCount() const noexcept { return failed_count_; }
    std::uint64_t ExpiredCount() const noexcept { return expired_count_; }
    std::uint64_t TotalAddedCount() const noexcept { return total_added_; }
    std::uint64_t TotalCompletedCount() const noexcept { return total_completed_; }
    std::size_t OpenCount() const noexcept { return open_obligations_.size(); }
    std::size_t ArchivedCompletedCount() const noexcept { return completed_archive_.size(); }
    std::size_t TrackedRecordCount() const noexcept {
        return open_obligations_.size() + completed_archive_.size();
    }
    std::uint64_t OldestPendingAgeNs(std::uint64_t now_ns) const noexcept;

    bool HasBlockingForSession(core::sessions::SessionKey key) const noexcept;
    bool HasAnyBlocking() const noexcept {
        return pending_count_ > 0 || failed_count_ > 0 || expired_count_ > 0;
    }

private:
    void ArchiveCompleted(ReleaseObligation record);

    std::size_t max_archived_completed_ = kDefaultMaxArchivedCompleted;
    std::uint64_t next_id_ = 1;
    bool id_exhausted_ = false;
    std::uint64_t pending_count_ = 0;
    std::uint64_t failed_count_ = 0;
    std::uint64_t expired_count_ = 0;
    std::uint64_t total_added_ = 0;
    std::uint64_t total_completed_ = 0;
    std::unordered_map<ReleaseObligationId, ReleaseObligation, ReleaseObligationIdHash>
        open_obligations_{};
    std::unordered_map<ReleaseObligationId, ReleaseObligation, ReleaseObligationIdHash>
        completed_archive_{};
    std::deque<ReleaseObligationId> completed_archive_order_{};
};

}  // namespace single_window::shared_assets::retention
