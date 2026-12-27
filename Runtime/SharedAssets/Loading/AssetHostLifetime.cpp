#include "Runtime/SharedAssets/Loading/SharedLoad.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace single_window::shared_assets::loading {

void SharedAssetHost::MaybeNotifySessionDrained(std::optional<core::sessions::SessionKey> key) {
    if (registry_ != nullptr && key.has_value() && !HasPendingWork(*key)) {
        registry_->NotifyParticipantWorkDrained(*key);
    }
}

void SharedAssetHost::OnSessionClosing(core::sessions::SessionKey key) {
    // CancelRequest stops the provider only when the last consumer leaves.
    std::vector<ConsumerRequestId> session_requests{};
    for (const auto& [req_id, interest] : interests_) {
        if (interest.consumer == key && interest.state == InterestState::Pending) {
            session_requests.push_back(req_id);
        }
    }
    for (const ConsumerRequestId req_id : session_requests) {
        CancelRequest(req_id, current_clock_ns_);
    }

    // Collect local leases before release mutates the ledger. Other owners keep their leases.
    std::vector<ownership::LeaseId> local_to_release{};
    std::vector<ownership::LeaseId> derived_to_release{};
    for (const auto& [lease_id, lease] : leases_) {
        if (lease.owner != key) {
            continue;
        }
        if (lease.kind == ownership::LeaseKind::LocalConsumer) {
            local_to_release.push_back(lease_id);
        } else if (lease.kind == ownership::LeaseKind::DerivedMutable) {
            derived_to_release.push_back(lease_id);
        }
    }
    for (const ownership::LeaseId id : local_to_release) {
        ReleaseLease(id, current_clock_ns_);
    }
    for (const ownership::LeaseId id : derived_to_release) {
        ReleaseDerivedInstance(id, current_clock_ns_);
    }

    // The client retains ownership of borrowed objects.
    std::vector<BorrowedRefId> borrowed_to_detach{};
    for (const auto& [ref_id, ref] : borrowed_refs_) {
        if (ref.owner == key && ref.attached) {
            borrowed_to_detach.push_back(ref_id);
        }
    }
    for (const BorrowedRefId ref_id : borrowed_to_detach) {
        DetachBorrowedReference(ref_id);
    }

    local_revisions_.erase(key);
}

void SharedAssetHost::OnHostShutdown() {
    // Release any explicit host cache holds first so underlying assets can drain cleanly.
    std::vector<LoadOperationId> cached_ops{};
    for (const auto& [op_id, op] : operations_) {
        if (op.cache_hold_count > 0) {
            cached_ops.push_back(op_id);
        }
    }
    for (const LoadOperationId op_id : cached_ops) {
        while (true) {
            const auto it = operations_.find(op_id);
            if (it == operations_.end() || it->second.cache_hold_count == 0) {
                break;
            }
            ReleaseExplicitCacheHold(op_id, current_clock_ns_);
        }
    }
}

bool SharedAssetHost::HasPendingWork(core::sessions::SessionKey key) const noexcept {
    for (const auto& [req_id, interest] : interests_) {
        if (interest.consumer == key && interest.state == InterestState::Pending) {
            return true;
        }
    }
    for (const auto& [lease_id, lease] : leases_) {
        if (lease.owner == key && lease.active) {
            return true;
        }
    }
    for (const auto& [ref_id, ref] : borrowed_refs_) {
        if (ref.owner == key && ref.attached) {
            return true;
        }
    }
    return release_queue_.HasBlockingForSession(key);
}

bool SharedAssetHost::HasAnyPendingWork() const noexcept {
    if (!operations_.empty() || !leases_.empty() || !borrowed_refs_.empty()) {
        return true;
    }
    for (const auto& [req_id, interest] : interests_) {
        if (interest.state == InterestState::Pending) {
            return true;
        }
    }
    return release_queue_.HasAnyBlocking();
}

void SharedAssetHost::OnRegistryDestroyed(core::sessions::SessionRegistry* registry) noexcept {
    if (registry == registry_) {
        registry_ = nullptr;
    }
}

std::optional<ownership::AssetLease> SharedAssetHost::InspectLease(
    ownership::LeaseId lease_id) const noexcept {
    const auto it = leases_.find(lease_id);
    if (it == leases_.end()) {
        return std::nullopt;
    }
    return it->second;
}

std::optional<ownership::BorrowedReference> SharedAssetHost::InspectBorrowedReference(
    BorrowedRefId ref_id) const noexcept {
    const auto it = borrowed_refs_.find(ref_id);
    if (it == borrowed_refs_.end()) {
        return std::nullopt;
    }
    return it->second;
}

ownership::LedgerSummary SharedAssetHost::HostLedger() const noexcept {
    return ledger_.HostSummary(provider_.ObservedExternalBundleReferenceCount());
}

std::optional<ownership::SessionLedgerSummary> SharedAssetHost::SessionLedger(
    core::sessions::SessionKey key) const noexcept {
    return ledger_.SessionSummary(key);
}

retention::RetentionSample SharedAssetHost::SampleRetention(std::uint64_t now_ns) const noexcept {
    retention::RetentionSample sample{};
    sample.sample_timestamp_ns = now_ns;
    sample.active_operations = operations_.size();
    for (const auto& [op_id, op] : operations_) {
        if (op.state == OperationState::InFlight) {
            ++sample.in_flight_operations;
            if (op.cancellation_requested) {
                ++sample.cancelling_operations;
            }
        } else if (op.state == OperationState::LoadedReady) {
            ++sample.ready_operations;
        }
    }
    for (const auto& [req_id, interest] : interests_) {
        if (interest.state == InterestState::Pending) {
            ++sample.pending_interests;
        }
    }
    sample.pending_release_obligations = release_queue_.PendingCount();
    sample.failed_release_obligations = release_queue_.FailedCount();
    sample.expired_release_obligations = release_queue_.ExpiredCount();
    sample.oldest_pending_release_age_ns = release_queue_.OldestPendingAgeNs(now_ns);
    sample.ledger = HostLedger();
    return sample;
}

}  // namespace single_window::shared_assets::loading
