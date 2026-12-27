#include "Runtime/SharedAssets/Loading/SharedLoad.h"
#include "Runtime/SharedAssets/Loading/CompletionCallback.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace single_window::shared_assets::loading {

CompletionDispatchResult SharedAssetHost::OnLoadCompleted(
    LoadOperationId operation_id,
    ProviderHandle handle,
    std::uint64_t now_ns) {
    CompletionDispatchResult result{};
    if (!IsOnOwnerThread()) {
        return result;
    }
    RecordClock(now_ns);
    const auto op_it = operations_.find(operation_id);
    if (op_it == operations_.end() || op_it->second.state != OperationState::InFlight) {
        return result;
    }
    if (!handle.IsValid()) {
        OnLoadFailed(operation_id, {}, now_ns);
        return result;
    }

    result.accepted = true;
    ledger_.RecordProviderObtained();

    OperationRecord& op = op_it->second;
    op.state = OperationState::LoadedReady;
    op.handle = handle;

    // RAII pin guard guarantees dispatch_pin_count is always decremented on any exit path,
    // protecting the shared handle across the entire fan-out even if a callback releases inline.
    struct DispatchPinGuard {
        std::unordered_map<LoadOperationId, OperationRecord, LoadOperationIdHash>& ops;
        LoadOperationId op_id;
        bool active = true;

        void Release() noexcept {
            if (!active) {
                return;
            }
            active = false;
            const auto it = ops.find(op_id);
            if (it != ops.end() && it->second.dispatch_pin_count > 0) {
                --it->second.dispatch_pin_count;
            }
        }

        ~DispatchPinGuard() noexcept { Release(); }
    };

    ++op.dispatch_pin_count;
    DispatchPinGuard pin_guard{operations_, operation_id};
    const bool op_was_cancelled = op.cancellation_requested;

    // Detach pending list before invoking consumer callbacks so reentrant requests,
    // cancellations, or releases inside callbacks never invalidate iteration.
    const std::vector<ConsumerRequestId> snapshot = std::move(op.pending_interests);
    op.pending_interests.clear();

    std::optional<core::sessions::SessionKey> last_attributing_session{};

    for (const ConsumerRequestId req_id : snapshot) {
        const auto int_it = interests_.find(req_id);
        if (int_it == interests_.end() || int_it->second.state != InterestState::Pending) {
            continue;
        }
        InterestRecord& interest = int_it->second;
        const core::sessions::SessionKey consumer = interest.consumer;
        const core::events::RevisionGuard guard = interest.revision_guard;
        AssetCompletionCallback cb = std::move(interest.on_complete);
        interest.on_complete = {};
        last_attributing_session = consumer;

        if (op_was_cancelled) {
            interest.state = InterestState::Cancelled;
            ++result.rejected_consumers;
            InvokeCallbackSafely(
                cb,
                AssetCompletion{
                    AssetCompletionStatus::Cancelled,
                    operation_id,
                    req_id,
                    ownership::LeaseId{},
                    ProviderHandle{},
                });
            continue;
        }

        const TargetValidation check = ValidateTarget(consumer, guard);
        if (check != TargetValidation::Valid) {
            interest.state = InterestState::RejectedStale;
            ++result.rejected_consumers;
            InvokeCallbackSafely(
                cb,
                AssetCompletion{
                    check == TargetValidation::InvalidSession
                        ? AssetCompletionStatus::RejectedStaleSession
                        : AssetCompletionStatus::RejectedStaleRevision,
                    operation_id,
                    req_id,
                    ownership::LeaseId{},
                    ProviderHandle{},
                });
            continue;
        }

        const auto op_now = operations_.find(operation_id);
        if (op_now == operations_.end() || op_now->second.state != OperationState::LoadedReady) {
            interest.state = InterestState::RejectedStale;
            ++result.rejected_consumers;
            InvokeCallbackSafely(
                cb,
                AssetCompletion{
                    AssetCompletionStatus::RejectedStaleSession,
                    operation_id,
                    req_id,
                    ownership::LeaseId{},
                    ProviderHandle{},
                });
            continue;
        }

        const auto lease_id = GrantLocalLease(op_now->second, consumer);
        if (!lease_id.has_value()) {
            interest.state = InterestState::Failed;
            ++result.rejected_consumers;
            InvokeCallbackSafely(
                cb,
                AssetCompletion{
                    AssetCompletionStatus::LoadFailed,
                    operation_id,
                    req_id,
                    ownership::LeaseId{},
                    ProviderHandle{},
                });
            continue;
        }

        interest.state = InterestState::Delivered;
        interest.delivered_lease_id = *lease_id;
        interest.delivered_handle = handle;
        ++result.delivered_consumers;

        InvokeCallbackSafely(
            cb,
            AssetCompletion{
                AssetCompletionStatus::Delivered,
                operation_id,
                req_id,
                *lease_id,
                handle,
            });
    }

    // Unpin operation now that every consumer in snapshot has been notified, then release
    // once if zero surviving leases/interests/cache holds remain.
    pin_guard.Release();

    result.handle_released_immediately =
        ReleaseOperationHandleIfUnreferenced(operation_id, last_attributing_session, now_ns);
    for (const ConsumerRequestId req_id : snapshot) {
        ArchiveCompletedInterest(req_id);
    }
    return result;
}

bool SharedAssetHost::OnLoadFailed(
    LoadOperationId operation_id,
    const std::vector<ProviderHandle>& partial_sub_handles,
    std::uint64_t now_ns) {
    if (!IsOnOwnerThread()) {
        return false;
    }
    RecordClock(now_ns);
    const auto op_it = operations_.find(operation_id);
    if (op_it == operations_.end() || op_it->second.state != OperationState::InFlight) {
        return false;
    }

    OperationRecord& op = op_it->second;
    op.state = OperationState::Failed;
    op.is_shareable = false;
    const auto share_it = shareable_by_key_.find(op.key);
    if (share_it != shareable_by_key_.end() && share_it->second == operation_id) {
        shareable_by_key_.erase(share_it);
    }

    const std::vector<ConsumerRequestId> snapshot = std::move(op.pending_interests);
    op.pending_interests.clear();

    // Roll back every sub-resource obtained before the partial failure so balances stay exact.
    for (const ProviderHandle sub : partial_sub_handles) {
        if (!sub.IsValid()) {
            continue;
        }
        ledger_.RecordProviderObtained();
        InitiateProviderRelease(
            retention::ReleaseTargetKind::ProviderAssetHandle,
            operation_id,
            sub,
            std::nullopt,
            now_ns);
    }

    for (const ConsumerRequestId req_id : snapshot) {
        const auto int_it = interests_.find(req_id);
        if (int_it == interests_.end() || int_it->second.state != InterestState::Pending) {
            continue;
        }
        int_it->second.state = InterestState::Failed;
        AssetCompletionCallback cb = std::move(int_it->second.on_complete);
        int_it->second.on_complete = {};
        InvokeCallbackSafely(
            cb,
            AssetCompletion{
                AssetCompletionStatus::LoadFailed,
                operation_id,
                req_id,
                ownership::LeaseId{},
                ProviderHandle{},
            });
    }

    operations_.erase(operation_id);
    for (const ConsumerRequestId req_id : snapshot) {
        ArchiveCompletedInterest(req_id);
    }
    return true;
}

}  // namespace single_window::shared_assets::loading
