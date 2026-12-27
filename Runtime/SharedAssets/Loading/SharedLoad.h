#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Runtime/Core/Events/EventOrder.h"
#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionLifetime.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"
#include "Runtime/SharedAssets/Loading/AssetKey.h"
#include "Runtime/SharedAssets/Loading/AssetProvider.h"
#include "Runtime/SharedAssets/Ownership/AssetLease.h"
#include "Runtime/SharedAssets/Ownership/ConsumerLedger.h"
#include "Runtime/SharedAssets/Retention/ReleaseQueue.h"
#include "Runtime/SharedAssets/Retention/RetentionSample.h"

namespace single_window::shared_assets::loading {

enum class AssetRequestStatus : std::uint8_t {
    Pending = 0,
    DeliveredImmediately = 1,
    RejectedWrongThread = 2,
    RejectedHostShuttingDown = 3,
    RejectedUnknownOwnership = 4,
    RejectedInvalidKey = 5,
    RejectedBorrowedMustUseAttach = 6,
    RejectedInvalidSession = 7,
    RejectedStaleRevision = 8,
    RejectedIdOverflow = 9,
    FailedSynchronously = 10,
    CancelledSynchronously = 11,
};

enum class AssetCompletionStatus : std::uint8_t {
    Delivered = 0,
    Cancelled = 1,
    LoadFailed = 2,
    RejectedStaleSession = 3,
    RejectedStaleRevision = 4,
};

struct AssetCompletion {
    AssetCompletionStatus status = AssetCompletionStatus::LoadFailed;
    LoadOperationId operation_id{};
    ConsumerRequestId request_id{};
    ownership::LeaseId lease_id{};
    ProviderHandle handle{};
};

using AssetCompletionCallback = std::function<void(const AssetCompletion&)>;

struct AssetRequest {
    core::sessions::SessionKey consumer{};
    AssetKey key{};
    core::events::RevisionGuard revision_guard{};
    AssetCompletionCallback on_complete{};
};

struct AssetRequestResult {
    AssetRequestStatus status = AssetRequestStatus::RejectedInvalidKey;
    LoadOperationId operation_id{};
    ConsumerRequestId request_id{};
    ownership::LeaseId lease_id{};
    ProviderHandle handle{};
    bool deduplicated = false;
};

enum class CancelRequestStatus : std::uint8_t {
    Cancelled = 0,
    AlreadyCancelled = 1,
    AlreadyCompleted = 2,
    UnknownRequest = 3,
    WrongThread = 4,
};

struct CompletionDispatchResult {
    bool accepted = false;
    std::size_t delivered_consumers = 0;
    std::size_t rejected_consumers = 0;
    bool handle_released_immediately = false;
};

struct SharedAssetHostConfig {
    // Non-zero diagnostic deadline duration added to now_ns for asynchronous releases.
    std::uint64_t default_release_deadline_duration_ns = 0;
    bool releases_idempotent = true;
    // Bounds retained completed interest and release tombstones during long endurance runs.
    std::size_t max_archived_tombstones = 256;
};

// Operation identity is independent of consumer leases. A request after irreversible
// cancellation needs a fresh operation even if the previous release is still pending.
// Session closure waits for its own releases and preserves other consumers' leases.
// Unknown ownership prevents sharing. Borrowed objects always remain client-owned.
class SharedAssetHost final : private core::sessions::ISessionCloseParticipant {
public:
    SharedAssetHost(
        core::sessions::SessionRegistry& registry,
        IAssetProvider& provider,
        const core::events::SessionMailbox* mailbox = nullptr,
        SharedAssetHostConfig config = {});
    ~SharedAssetHost() override;

    SharedAssetHost(const SharedAssetHost&) = delete;
    SharedAssetHost& operator=(const SharedAssetHost&) = delete;
    SharedAssetHost(SharedAssetHost&&) = delete;
    SharedAssetHost& operator=(SharedAssetHost&&) = delete;

    bool IsOnOwnerThread() const noexcept;
    void SetClockNs(std::uint64_t now_ns) noexcept;

    // Optional standalone revision/entity state used only when no SessionMailbox is attached.
    bool SetLocalWorldRevision(
        core::sessions::SessionKey key,
        core::events::WorldRevision revision);
    bool SetLocalEntityIncarnation(
        core::sessions::SessionKey key,
        core::events::EntityStamp stamp);
    bool RemoveLocalEntity(core::sessions::SessionKey key, std::uint64_t entity_id);

    // Consumer loading & cancellation API.
    AssetRequestResult RequestAsset(const AssetRequest& request, std::uint64_t now_ns);
    CancelRequestStatus CancelRequest(ConsumerRequestId request_id, std::uint64_t now_ns);

    // Provider completion callbacks (must execute on host owner thread).
    CompletionDispatchResult OnLoadCompleted(
        LoadOperationId operation_id,
        ProviderHandle handle,
        std::uint64_t now_ns);
    bool OnLoadFailed(
        LoadOperationId operation_id,
        const std::vector<ProviderHandle>& partial_sub_handles,
        std::uint64_t now_ns);

    // Local consumer lease release (idempotent; never double-decrements).
    ownership::LeaseReleaseStatus ReleaseLease(ownership::LeaseId lease_id, std::uint64_t now_ns);

    // Independent tracking for derived mutable instances (own release obligation).
    std::optional<ownership::LeaseId> RegisterDerivedMutableInstance(
        core::sessions::SessionKey owner,
        const AssetKey& key,
        ProviderHandle derived_handle,
        std::uint64_t now_ns);
    ownership::LeaseReleaseStatus ReleaseDerivedInstance(
        ownership::LeaseId lease_id,
        std::uint64_t now_ns);

    // Client-borrowed references (detach-only; never passed to provider ReleaseHandle).
    std::optional<BorrowedRefId> AttachBorrowedReference(
        core::sessions::SessionKey owner,
        const AssetKey& key,
        ProviderHandle external_handle);
    bool DetachBorrowedReference(BorrowedRefId ref_id);

    // Optional explicit host cache hold (0 by default; always visible in ledger and
    // released automatically on host shutdown).
    bool AcquireExplicitCacheHold(LoadOperationId operation_id);
    bool ReleaseExplicitCacheHold(LoadOperationId operation_id, std::uint64_t now_ns);

    // Asynchronous / failed release obligation completion, retry, and deadline expiration.
    bool OnReleaseCompleted(retention::ReleaseObligationId obligation_id);
    bool OnReleaseFailed(retention::ReleaseObligationId obligation_id);
    bool RetryFailedRelease(retention::ReleaseObligationId obligation_id, std::uint64_t now_ns);
    std::size_t ExpireReleaseDeadlines(std::uint64_t now_ns);

    // Inspection & accounting.
    std::optional<ownership::AssetLease> InspectLease(ownership::LeaseId lease_id) const noexcept;
    std::optional<ownership::BorrowedReference> InspectBorrowedReference(
        BorrowedRefId ref_id) const noexcept;
    const retention::ReleaseQueue& Releases() const noexcept { return release_queue_; }
    ownership::LedgerSummary HostLedger() const noexcept;
    std::optional<ownership::SessionLedgerSummary> SessionLedger(
        core::sessions::SessionKey key) const noexcept;
    retention::RetentionSample SampleRetention(std::uint64_t now_ns) const noexcept;
    std::size_t TrackedOperationCount() const noexcept { return operations_.size(); }
    std::size_t TrackedInterestCount() const noexcept { return interests_.size(); }
    std::size_t TrackedLeaseCount() const noexcept { return leases_.size(); }

private:
    // ISessionCloseParticipant
    void OnSessionClosing(core::sessions::SessionKey key) override;
    void OnHostShutdown() override;
    bool HasPendingWork(core::sessions::SessionKey key) const noexcept override;
    bool HasAnyPendingWork() const noexcept override;
    void OnRegistryDestroyed(core::sessions::SessionRegistry* registry) noexcept override;

    enum class TargetValidation : std::uint8_t {
        Valid = 0,
        InvalidSession = 1,
        StaleRevision = 2,
    };

    enum class OperationState : std::uint8_t {
        InFlight = 0,
        LoadedReady = 1,
        Released = 2,
        Failed = 3,
    };

    enum class InterestState : std::uint8_t {
        Pending = 0,
        Delivered = 1,
        Cancelled = 2,
        Failed = 3,
        RejectedStale = 4,
    };

    struct InterestRecord {
        ConsumerRequestId id{};
        LoadOperationId operation_id{};
        core::sessions::SessionKey consumer{};
        core::events::RevisionGuard revision_guard{};
        AssetCompletionCallback on_complete{};
        InterestState state = InterestState::Pending;
        ownership::LeaseId delivered_lease_id{};
        ProviderHandle delivered_handle{};
    };

    struct OperationRecord {
        LoadOperationId id{};
        AssetKey key{};
        OperationState state = OperationState::InFlight;
        bool is_shareable = false;
        bool cancellation_requested = false;
        bool handle_release_initiated = false;
        ProviderHandle handle{};
        std::size_t cache_hold_count = 0;
        // Pins the operation while OnLoadCompleted is fanning out to pending consumers so an
        // inline ReleaseLease inside an early callback cannot prematurely free the handle.
        std::size_t dispatch_pin_count = 0;
        std::vector<ConsumerRequestId> pending_interests{};
        std::vector<ownership::LeaseId> active_leases{};
    };

    struct LocalSessionRevisions {
        core::events::WorldRevision revision{};
        std::unordered_map<std::uint64_t, std::uint64_t> entities{};
    };

    TargetValidation ValidateTarget(
        core::sessions::SessionKey session,
        const core::events::RevisionGuard& guard) const noexcept;

    std::optional<LoadOperationId> AllocateOperationId() noexcept;
    std::optional<ConsumerRequestId> AllocateRequestId() noexcept;
    std::optional<ownership::LeaseId> AllocateLeaseId() noexcept;
    std::optional<BorrowedRefId> AllocateBorrowedRefId() noexcept;

    std::optional<ownership::LeaseId> GrantLocalLease(
        OperationRecord& op,
        core::sessions::SessionKey owner);

    bool ReleaseOperationHandleIfUnreferenced(
        LoadOperationId op_id,
        std::optional<core::sessions::SessionKey> attributing_session,
        std::uint64_t now_ns);

    void InitiateProviderRelease(
        retention::ReleaseTargetKind target_kind,
        LoadOperationId op_id,
        ProviderHandle handle,
        std::optional<core::sessions::SessionKey> attributing_session,
        std::uint64_t now_ns);

    void MaybeNotifySessionDrained(std::optional<core::sessions::SessionKey> key);
    void RecordClock(std::uint64_t now_ns) noexcept;
    void ArchiveCompletedInterest(ConsumerRequestId req_id);
    void RecordReleasedLeaseTombstone(ownership::LeaseId lease_id);

    core::sessions::SessionRegistry* registry_ = nullptr;
    IAssetProvider& provider_;
    const core::events::SessionMailbox* mailbox_ = nullptr;
    SharedAssetHostConfig config_{};
    std::uint64_t current_clock_ns_ = 0;

    std::uint64_t next_operation_id_ = 1;
    bool operation_id_exhausted_ = false;
    std::uint64_t next_request_id_ = 1;
    bool request_id_exhausted_ = false;
    std::uint64_t next_lease_id_ = 1;
    bool lease_id_exhausted_ = false;
    std::uint64_t next_borrowed_id_ = 1;
    bool borrowed_id_exhausted_ = false;

    ownership::ConsumerLedger ledger_{};
    retention::ReleaseQueue release_queue_{};

    std::unordered_map<LoadOperationId, OperationRecord, LoadOperationIdHash> operations_{};
    std::unordered_map<AssetKey, LoadOperationId, AssetKeyHash> shareable_by_key_{};
    std::unordered_map<ConsumerRequestId, InterestRecord, ConsumerRequestIdHash> interests_{};
    std::vector<ConsumerRequestId> archived_interest_order_{};
    std::unordered_map<ownership::LeaseId, ownership::AssetLease, ownership::LeaseIdHash> leases_{};
    std::unordered_set<ownership::LeaseId, ownership::LeaseIdHash> released_lease_ids_{};
    std::vector<ownership::LeaseId> released_lease_order_{};
    std::unordered_map<BorrowedRefId, ownership::BorrowedReference, BorrowedRefIdHash>
        borrowed_refs_{};
    std::unordered_map<
        core::sessions::SessionKey,
        LocalSessionRevisions,
        core::sessions::SessionKeyHash>
        local_revisions_{};
};

}  // namespace single_window::shared_assets::loading
