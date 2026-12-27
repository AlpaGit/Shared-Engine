#include "Runtime/SharedAssets/Loading/SharedLoad.h"
#include "Runtime/SharedAssets/Loading/CompletionCallback.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace single_window::shared_assets::loading {

namespace {

template <typename T>
void EraseValue(std::vector<T>& vec, const T& value) {
    vec.erase(std::remove(vec.begin(), vec.end(), value), vec.end());
}
}  // namespace

SharedAssetHost::SharedAssetHost(
    core::sessions::SessionRegistry& registry,
    IAssetProvider& provider,
    const core::events::SessionMailbox* mailbox,
    SharedAssetHostConfig config)
    : registry_(&registry),
      provider_(provider),
      mailbox_(mailbox),
      config_(config),
      release_queue_(config.max_archived_tombstones) {
    registry_->AttachCloseParticipant(this);
}

SharedAssetHost::~SharedAssetHost() {
    if (registry_ != nullptr) {
        registry_->DetachCloseParticipant(this);
        registry_ = nullptr;
    }
}

bool SharedAssetHost::IsOnOwnerThread() const noexcept {
    return registry_ != nullptr && registry_->IsOnOwnerThread();
}

void SharedAssetHost::SetClockNs(std::uint64_t now_ns) noexcept {
    if (IsOnOwnerThread()) {
        RecordClock(now_ns);
    }
}

void SharedAssetHost::RecordClock(std::uint64_t now_ns) noexcept {
    if (now_ns > current_clock_ns_) {
        current_clock_ns_ = now_ns;
    }
}

void SharedAssetHost::ArchiveCompletedInterest(ConsumerRequestId req_id) {
    archived_interest_order_.push_back(req_id);
    if (config_.max_archived_tombstones > 0 &&
        archived_interest_order_.size() > config_.max_archived_tombstones) {
        const std::size_t excess =
            archived_interest_order_.size() - config_.max_archived_tombstones;
        for (std::size_t i = 0; i < excess; ++i) {
            interests_.erase(archived_interest_order_[i]);
        }
        archived_interest_order_.erase(
            archived_interest_order_.begin(),
            archived_interest_order_.begin() + static_cast<std::ptrdiff_t>(excess));
    }
}

void SharedAssetHost::RecordReleasedLeaseTombstone(ownership::LeaseId lease_id) {
    if (released_lease_ids_.insert(lease_id).second) {
        released_lease_order_.push_back(lease_id);
        if (config_.max_archived_tombstones > 0 &&
            released_lease_order_.size() > config_.max_archived_tombstones) {
            const std::size_t excess =
                released_lease_order_.size() - config_.max_archived_tombstones;
            for (std::size_t i = 0; i < excess; ++i) {
                released_lease_ids_.erase(released_lease_order_[i]);
            }
            released_lease_order_.erase(
                released_lease_order_.begin(),
                released_lease_order_.begin() + static_cast<std::ptrdiff_t>(excess));
        }
    }
}

std::optional<LoadOperationId> SharedAssetHost::AllocateOperationId() noexcept {
    if (operation_id_exhausted_ || next_operation_id_ == 0) {
        return std::nullopt;
    }
    const LoadOperationId id{next_operation_id_};
    if (next_operation_id_ == std::numeric_limits<std::uint64_t>::max()) {
        operation_id_exhausted_ = true;
    } else {
        ++next_operation_id_;
    }
    return id;
}

std::optional<ConsumerRequestId> SharedAssetHost::AllocateRequestId() noexcept {
    if (request_id_exhausted_ || next_request_id_ == 0) {
        return std::nullopt;
    }
    const ConsumerRequestId id{next_request_id_};
    if (next_request_id_ == std::numeric_limits<std::uint64_t>::max()) {
        request_id_exhausted_ = true;
    } else {
        ++next_request_id_;
    }
    return id;
}

std::optional<ownership::LeaseId> SharedAssetHost::AllocateLeaseId() noexcept {
    if (lease_id_exhausted_ || next_lease_id_ == 0) {
        return std::nullopt;
    }
    const ownership::LeaseId id{next_lease_id_};
    if (next_lease_id_ == std::numeric_limits<std::uint64_t>::max()) {
        lease_id_exhausted_ = true;
    } else {
        ++next_lease_id_;
    }
    return id;
}

std::optional<BorrowedRefId> SharedAssetHost::AllocateBorrowedRefId() noexcept {
    if (borrowed_id_exhausted_ || next_borrowed_id_ == 0) {
        return std::nullopt;
    }
    const BorrowedRefId id{next_borrowed_id_};
    if (next_borrowed_id_ == std::numeric_limits<std::uint64_t>::max()) {
        borrowed_id_exhausted_ = true;
    } else {
        ++next_borrowed_id_;
    }
    return id;
}

std::optional<ownership::LeaseId> SharedAssetHost::GrantLocalLease(
    OperationRecord& op,
    core::sessions::SessionKey owner) {
    const auto lease_id = AllocateLeaseId();
    if (!lease_id.has_value()) {
        return std::nullopt;
    }

    ownership::AssetLease lease{};
    lease.id = *lease_id;
    lease.owner = owner;
    lease.key = op.key;
    lease.operation_id = op.id;
    lease.handle = op.handle;
    lease.kind = ownership::LeaseKind::LocalConsumer;
    lease.active = true;

    leases_.emplace(*lease_id, lease);
    op.active_leases.push_back(*lease_id);
    ledger_.RecordLocalLeaseGranted(owner);
    return lease_id;
}

AssetRequestResult SharedAssetHost::RequestAsset(
    const AssetRequest& request,
    std::uint64_t now_ns) {
    AssetRequestResult out{};
    if (!IsOnOwnerThread()) {
        out.status = AssetRequestStatus::RejectedWrongThread;
        return out;
    }
    RecordClock(now_ns);
    if (registry_->IsShuttingDown()) {
        out.status = AssetRequestStatus::RejectedHostShuttingDown;
        return out;
    }
    if (request.key.ownership_kind == AssetOwnershipKind::Unknown) {
        out.status = AssetRequestStatus::RejectedUnknownOwnership;
        return out;
    }
    if (request.key.ownership_kind == AssetOwnershipKind::ClientBorrowed) {
        out.status = AssetRequestStatus::RejectedBorrowedMustUseAttach;
        return out;
    }
    if (!request.key.IsValid()) {
        out.status = AssetRequestStatus::RejectedInvalidKey;
        return out;
    }

    const TargetValidation target_check = ValidateTarget(request.consumer, request.revision_guard);
    if (target_check == TargetValidation::InvalidSession) {
        out.status = AssetRequestStatus::RejectedInvalidSession;
        return out;
    }
    if (target_check == TargetValidation::StaleRevision) {
        out.status = AssetRequestStatus::RejectedStaleRevision;
        return out;
    }

    // Deduplicate concurrent equivalent requests only for host-managed shareable assets
    // whose active operation is still shareable (not irreversibly cancelled).
    if (request.key.IsShareable()) {
        const auto share_it = shareable_by_key_.find(request.key);
        if (share_it != shareable_by_key_.end()) {
            const auto op_it = operations_.find(share_it->second);
            if (op_it != operations_.end() && op_it->second.is_shareable) {
                OperationRecord& existing = op_it->second;
                if (existing.state == OperationState::LoadedReady) {
                    const auto lease_id = GrantLocalLease(existing, request.consumer);
                    if (!lease_id.has_value()) {
                        out.status = AssetRequestStatus::RejectedIdOverflow;
                        return out;
                    }
                    out.status = AssetRequestStatus::DeliveredImmediately;
                    out.operation_id = existing.id;
                    out.lease_id = *lease_id;
                    out.handle = existing.handle;
                    out.deduplicated = true;

                    InvokeCallbackSafely(
                        request.on_complete,
                        AssetCompletion{
                            AssetCompletionStatus::Delivered,
                            existing.id,
                            ConsumerRequestId{},
                            *lease_id,
                            existing.handle,
                        });
                    return out;
                }
                if (existing.state == OperationState::InFlight) {
                    const auto req_id = AllocateRequestId();
                    if (!req_id.has_value()) {
                        out.status = AssetRequestStatus::RejectedIdOverflow;
                        return out;
                    }
                    InterestRecord interest{};
                    interest.id = *req_id;
                    interest.operation_id = existing.id;
                    interest.consumer = request.consumer;
                    interest.revision_guard = request.revision_guard;
                    interest.on_complete = request.on_complete;
                    interest.state = InterestState::Pending;

                    interests_.emplace(*req_id, std::move(interest));
                    existing.pending_interests.push_back(*req_id);

                    out.status = AssetRequestStatus::Pending;
                    out.operation_id = existing.id;
                    out.request_id = *req_id;
                    out.deduplicated = true;
                    return out;
                }
            }
        }
    }

    const auto op_id = AllocateOperationId();
    const auto req_id = AllocateRequestId();
    if (!op_id.has_value() || !req_id.has_value()) {
        out.status = AssetRequestStatus::RejectedIdOverflow;
        return out;
    }

    // Register operation and consumer interest BEFORE calling provider_.StartLoad so
    // synchronous completion or failure during registration transitions state cleanly.
    OperationRecord op{};
    op.id = *op_id;
    op.key = request.key;
    op.state = OperationState::InFlight;
    op.is_shareable = request.key.IsShareable();
    op.pending_interests.push_back(*req_id);

    InterestRecord interest{};
    interest.id = *req_id;
    interest.operation_id = *op_id;
    interest.consumer = request.consumer;
    interest.revision_guard = request.revision_guard;
    interest.on_complete = request.on_complete;
    interest.state = InterestState::Pending;

    operations_.emplace(*op_id, std::move(op));
    interests_.emplace(*req_id, std::move(interest));
    if (request.key.IsShareable()) {
        shareable_by_key_[request.key] = *op_id;
    }

    ProviderStartResult start_res{};
    bool start_threw = false;
    try {
        start_res = provider_.StartLoad(*op_id, request.key);
    } catch (...) {
        start_threw = true;
    }

    // Re-lookup by id after external provider call (provider may have called back inline).
    const auto op_after = operations_.find(*op_id);
    if (op_after != operations_.end() && op_after->second.state == OperationState::InFlight) {
        if (start_threw) {
            OnLoadFailed(*op_id, {}, now_ns);
        } else if (start_res.status == ProviderStartStatus::CompletedSynchronously) {
            OnLoadCompleted(*op_id, start_res.immediate_handle, now_ns);
        } else if (start_res.status == ProviderStartStatus::FailedSynchronously) {
            OnLoadFailed(*op_id, start_res.partial_sub_handles, now_ns);
        }
    }

    out.operation_id = *op_id;
    out.request_id = *req_id;
    out.deduplicated = false;

    const auto int_after = interests_.find(*req_id);
    if (int_after == interests_.end()) {
        out.status = AssetRequestStatus::FailedSynchronously;
        return out;
    }

    switch (int_after->second.state) {
        case InterestState::Pending:
            out.status = AssetRequestStatus::Pending;
            break;
        case InterestState::Delivered:
            out.status = AssetRequestStatus::DeliveredImmediately;
            out.lease_id = int_after->second.delivered_lease_id;
            out.handle = int_after->second.delivered_handle;
            break;
        case InterestState::Cancelled:
            out.status = AssetRequestStatus::CancelledSynchronously;
            break;
        case InterestState::RejectedStale:
            out.status = AssetRequestStatus::RejectedStaleRevision;
            break;
        case InterestState::Failed:
            out.status = AssetRequestStatus::FailedSynchronously;
            break;
    }
    return out;
}

CancelRequestStatus SharedAssetHost::CancelRequest(
    ConsumerRequestId request_id,
    std::uint64_t now_ns) {
    if (!IsOnOwnerThread()) {
        return CancelRequestStatus::WrongThread;
    }
    RecordClock(now_ns);
    const auto it = interests_.find(request_id);
    if (it == interests_.end()) {
        return CancelRequestStatus::UnknownRequest;
    }
    InterestRecord& interest = it->second;
    if (interest.state == InterestState::Cancelled) {
        return CancelRequestStatus::AlreadyCancelled;
    }
    if (interest.state != InterestState::Pending) {
        return CancelRequestStatus::AlreadyCompleted;
    }

    const LoadOperationId op_id = interest.operation_id;
    interest.state = InterestState::Cancelled;
    AssetCompletionCallback cb = std::move(interest.on_complete);
    interest.on_complete = {};

    bool should_cancel_provider = false;
    const auto op_it = operations_.find(op_id);
    if (op_it != operations_.end()) {
        OperationRecord& op = op_it->second;
        EraseValue(op.pending_interests, request_id);
        if (op.state == OperationState::InFlight && op.pending_interests.empty() &&
            !op.cancellation_requested && provider_.SupportsCancellation()) {
            // Once provider cancellation is requested, this operation is irreversibly
            // non-reusable so any subsequent request receives a distinct operation identity.
            op.cancellation_requested = true;
            op.is_shareable = false;
            const auto share_it = shareable_by_key_.find(op.key);
            if (share_it != shareable_by_key_.end() && share_it->second == op_id) {
                shareable_by_key_.erase(share_it);
            }
            should_cancel_provider = true;
        }
    }

    InvokeCallbackSafely(
        cb,
        AssetCompletion{
            AssetCompletionStatus::Cancelled,
            op_id,
            request_id,
            ownership::LeaseId{},
            ProviderHandle{},
        });

    if (should_cancel_provider) {
        try {
            provider_.CancelLoad(op_id);
        } catch (...) {
            // Operation remains tracked as non-shareable and cancellation_requested so any
            // late provider completion still releases the handle and shutdown stays safe.
        }
    }

    ArchiveCompletedInterest(request_id);
    return CancelRequestStatus::Cancelled;
}

ownership::LeaseReleaseStatus SharedAssetHost::ReleaseLease(
    ownership::LeaseId lease_id,
    std::uint64_t now_ns) {
    if (!IsOnOwnerThread()) {
        return ownership::LeaseReleaseStatus::WrongThread;
    }
    RecordClock(now_ns);
    if (released_lease_ids_.find(lease_id) != released_lease_ids_.end()) {
        ledger_.RecordDuplicateReleaseAttempt();
        return ownership::LeaseReleaseStatus::RejectedDuplicateRelease;
    }

    const auto it = leases_.find(lease_id);
    if (it == leases_.end() || it->second.kind != ownership::LeaseKind::LocalConsumer) {
        return ownership::LeaseReleaseStatus::UnknownLease;
    }

    const ownership::AssetLease copy = it->second;
    leases_.erase(it);
    RecordReleasedLeaseTombstone(lease_id);
    ledger_.RecordLocalLeaseReleased(copy.owner);

    const auto op_it = operations_.find(copy.operation_id);
    if (op_it != operations_.end()) {
        EraseValue(op_it->second.active_leases, lease_id);
        ReleaseOperationHandleIfUnreferenced(copy.operation_id, copy.owner, now_ns);
    }

    MaybeNotifySessionDrained(copy.owner);
    return ownership::LeaseReleaseStatus::Released;
}

std::optional<ownership::LeaseId> SharedAssetHost::RegisterDerivedMutableInstance(
    core::sessions::SessionKey owner,
    const AssetKey& key,
    ProviderHandle derived_handle,
    std::uint64_t /*now_ns*/) {
    if (!IsOnOwnerThread() || !derived_handle.IsValid() || !key.IsValid() ||
        key.ownership_kind == AssetOwnershipKind::ClientBorrowed) {
        return std::nullopt;
    }
    if (ValidateTarget(owner, {}) != TargetValidation::Valid) {
        return std::nullopt;
    }

    const auto lease_id = AllocateLeaseId();
    if (!lease_id.has_value()) {
        return std::nullopt;
    }

    ownership::AssetLease lease{};
    lease.id = *lease_id;
    lease.owner = owner;
    lease.key = key;
    lease.handle = derived_handle;
    lease.kind = ownership::LeaseKind::DerivedMutable;
    lease.active = true;

    leases_.emplace(*lease_id, lease);
    ledger_.RecordDerivedObtained(owner);
    return lease_id;
}

ownership::LeaseReleaseStatus SharedAssetHost::ReleaseDerivedInstance(
    ownership::LeaseId lease_id,
    std::uint64_t now_ns) {
    if (!IsOnOwnerThread()) {
        return ownership::LeaseReleaseStatus::WrongThread;
    }
    RecordClock(now_ns);
    if (released_lease_ids_.find(lease_id) != released_lease_ids_.end()) {
        ledger_.RecordDuplicateReleaseAttempt();
        return ownership::LeaseReleaseStatus::RejectedDuplicateRelease;
    }

    const auto it = leases_.find(lease_id);
    if (it == leases_.end() || it->second.kind != ownership::LeaseKind::DerivedMutable) {
        return ownership::LeaseReleaseStatus::UnknownLease;
    }

    const ownership::AssetLease copy = it->second;
    leases_.erase(it);
    RecordReleasedLeaseTombstone(lease_id);

    InitiateProviderRelease(
        retention::ReleaseTargetKind::DerivedMutableInstance,
        copy.operation_id,
        copy.handle,
        copy.owner,
        now_ns);

    MaybeNotifySessionDrained(copy.owner);
    return ownership::LeaseReleaseStatus::Released;
}

std::optional<BorrowedRefId> SharedAssetHost::AttachBorrowedReference(
    core::sessions::SessionKey owner,
    const AssetKey& key,
    ProviderHandle external_handle) {
    if (!IsOnOwnerThread() || !external_handle.IsValid() ||
        key.ownership_kind != AssetOwnershipKind::ClientBorrowed || !key.IsValid()) {
        return std::nullopt;
    }
    if (ValidateTarget(owner, {}) != TargetValidation::Valid) {
        return std::nullopt;
    }

    const auto ref_id = AllocateBorrowedRefId();
    if (!ref_id.has_value()) {
        return std::nullopt;
    }

    ownership::BorrowedReference ref{};
    ref.id = *ref_id;
    ref.owner = owner;
    ref.key = key;
    ref.external_handle = external_handle;
    ref.attached = true;

    borrowed_refs_.emplace(*ref_id, ref);
    ledger_.RecordBorrowedAttached(owner);
    return ref_id;
}

bool SharedAssetHost::DetachBorrowedReference(BorrowedRefId ref_id) {
    if (!IsOnOwnerThread()) {
        return false;
    }
    const auto it = borrowed_refs_.find(ref_id);
    if (it == borrowed_refs_.end() || !it->second.attached) {
        return false;
    }
    const core::sessions::SessionKey owner = it->second.owner;
    it->second.attached = false;
    borrowed_refs_.erase(it);
    // Only the client can release the underlying handle.
    ledger_.RecordBorrowedDetached(owner);
    MaybeNotifySessionDrained(owner);
    return true;
}

bool SharedAssetHost::AcquireExplicitCacheHold(LoadOperationId operation_id) {
    if (!IsOnOwnerThread() || registry_->IsShuttingDown()) {
        return false;
    }
    const auto it = operations_.find(operation_id);
    if (it == operations_.end() || it->second.state != OperationState::LoadedReady ||
        !it->second.is_shareable) {
        return false;
    }
    ++it->second.cache_hold_count;
    ledger_.RecordCacheHoldAcquired();
    return true;
}

bool SharedAssetHost::ReleaseExplicitCacheHold(
    LoadOperationId operation_id,
    std::uint64_t now_ns) {
    if (!IsOnOwnerThread()) {
        return false;
    }
    const auto it = operations_.find(operation_id);
    if (it == operations_.end() || it->second.cache_hold_count == 0) {
        return false;
    }
    --it->second.cache_hold_count;
    ledger_.RecordCacheHoldReleased();
    ReleaseOperationHandleIfUnreferenced(operation_id, std::nullopt, now_ns);
    return true;
}

}  // namespace single_window::shared_assets::loading
