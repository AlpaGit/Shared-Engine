#include "Runtime/SharedAssets/Loading/SharedLoad.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace single_window::shared_assets::loading {

namespace {

std::uint64_t SaturatingAdd(std::uint64_t a, std::uint64_t b) noexcept {
    if (a > std::numeric_limits<std::uint64_t>::max() - b) {
        return std::numeric_limits<std::uint64_t>::max();
    }
    return a + b;
}

}  // namespace

bool SharedAssetHost::ReleaseOperationHandleIfUnreferenced(
    LoadOperationId op_id,
    std::optional<core::sessions::SessionKey> attributing_session,
    std::uint64_t now_ns) {
    const auto it = operations_.find(op_id);
    if (it == operations_.end()) {
        return false;
    }
    OperationRecord& op = it->second;
    if (op.state != OperationState::LoadedReady || op.handle_release_initiated ||
        op.dispatch_pin_count > 0 || !op.active_leases.empty() ||
        !op.pending_interests.empty() || op.cache_hold_count > 0) {
        return false;
    }

    op.handle_release_initiated = true;
    op.is_shareable = false;
    op.state = OperationState::Released;

    const auto share_it = shareable_by_key_.find(op.key);
    if (share_it != shareable_by_key_.end() && share_it->second == op_id) {
        shareable_by_key_.erase(share_it);
    }

    const ProviderHandle handle = op.handle;
    operations_.erase(it);

    InitiateProviderRelease(
        retention::ReleaseTargetKind::ProviderAssetHandle,
        op_id,
        handle,
        attributing_session,
        now_ns);
    return true;
}

void SharedAssetHost::InitiateProviderRelease(
    retention::ReleaseTargetKind target_kind,
    LoadOperationId op_id,
    ProviderHandle handle,
    std::optional<core::sessions::SessionKey> attributing_session,
    std::uint64_t now_ns) {
    const bool is_derived = target_kind == retention::ReleaseTargetKind::DerivedMutableInstance;
    bool release_threw = false;
    ProviderReleaseOutcome outcome = ProviderReleaseOutcome::Failed;
    try {
        outcome = provider_.ReleaseHandle(op_id, handle, is_derived);
    } catch (...) {
        release_threw = true;
        outcome = ProviderReleaseOutcome::Failed;
    }

    if (outcome == ProviderReleaseOutcome::Completed) {
        if (is_derived && attributing_session.has_value()) {
            ledger_.RecordDerivedReleaseCompletedSync(*attributing_session);
        } else {
            ledger_.RecordProviderReleaseCompletedSync();
        }
        return;
    }

    const std::uint64_t deadline_ns =
        config_.default_release_deadline_duration_ns > 0
            ? SaturatingAdd(now_ns, config_.default_release_deadline_duration_ns)
            : 0u;

    // A thrown release leaves provider state ambiguous; never auto-retry it as idempotent.
    const bool effectively_idempotent = config_.releases_idempotent && !release_threw;

    retention::ReleaseQueueSpec spec{};
    spec.target_kind = target_kind;
    spec.operation_id = op_id;
    spec.handle = handle;
    spec.attributing_session = attributing_session;
    spec.enqueued_at_ns = now_ns;
    spec.deadline_ns = deadline_ns;
    spec.idempotent = effectively_idempotent;

    if (outcome == ProviderReleaseOutcome::Pending) {
        spec.initial_state = retention::ReleaseObligationState::Pending;
        release_queue_.Add(spec);
        if (is_derived && attributing_session.has_value()) {
            ledger_.RecordDerivedReleaseStartedAsync(*attributing_session);
        } else {
            ledger_.RecordProviderReleaseStartedAsync();
        }
    } else {
        spec.initial_state = retention::ReleaseObligationState::Failed;
        release_queue_.Add(spec);
        if (is_derived && attributing_session.has_value()) {
            ledger_.RecordDerivedReleaseFailedSync(*attributing_session);
        } else {
            ledger_.RecordProviderReleaseFailedSync();
        }
        if (!effectively_idempotent && registry_ != nullptr) {
            registry_->RecordParticipantRestitutionFailure(attributing_session);
        }
    }
}

bool SharedAssetHost::OnReleaseCompleted(retention::ReleaseObligationId obligation_id) {
    if (!IsOnOwnerThread()) {
        return false;
    }
    const auto* existing = release_queue_.Find(obligation_id);
    if (existing == nullptr || existing->state != retention::ReleaseObligationState::Pending) {
        return false;
    }
    const retention::ReleaseTargetKind kind = existing->target_kind;
    const auto owner = existing->attributing_session;

    if (!release_queue_.MarkCompleted(obligation_id)) {
        return false;
    }
    if (kind == retention::ReleaseTargetKind::DerivedMutableInstance) {
        ledger_.RecordDerivedAsyncCompleted(owner);
    } else {
        ledger_.RecordProviderAsyncCompleted();
    }
    MaybeNotifySessionDrained(owner);
    return true;
}

bool SharedAssetHost::OnReleaseFailed(retention::ReleaseObligationId obligation_id) {
    if (!IsOnOwnerThread()) {
        return false;
    }
    const auto* existing = release_queue_.Find(obligation_id);
    if (existing == nullptr || existing->state != retention::ReleaseObligationState::Pending) {
        return false;
    }
    const retention::ReleaseTargetKind kind = existing->target_kind;
    const auto owner = existing->attributing_session;
    const bool idempotent = existing->idempotent;

    if (!release_queue_.MarkFailed(obligation_id)) {
        return false;
    }
    if (kind == retention::ReleaseTargetKind::DerivedMutableInstance) {
        ledger_.RecordDerivedAsyncFailed(owner);
    } else {
        ledger_.RecordProviderAsyncFailed();
    }
    if (!idempotent && registry_ != nullptr) {
        registry_->RecordParticipantRestitutionFailure(owner);
    }
    return true;
}

bool SharedAssetHost::RetryFailedRelease(
    retention::ReleaseObligationId obligation_id,
    std::uint64_t now_ns) {
    if (!IsOnOwnerThread()) {
        return false;
    }
    const auto existing = release_queue_.BeginRetry(obligation_id);
    if (!existing) {
        return false;
    }
    const retention::ReleaseTargetKind kind = existing->target_kind;
    const LoadOperationId op_id = existing->operation_id;
    const ProviderHandle handle = existing->handle;
    const auto owner = existing->attributing_session;
    const bool is_derived = kind == retention::ReleaseTargetKind::DerivedMutableInstance;

    ProviderReleaseOutcome outcome = ProviderReleaseOutcome::Failed;
    try {
        outcome = provider_.ReleaseHandle(op_id, handle, is_derived);
    } catch (...) {
        release_queue_.MarkRetryFailed(obligation_id, /*outcome_unknown=*/true);
        if (registry_ != nullptr) {
            registry_->RecordParticipantRestitutionFailure(owner);
        }
        return false;
    }
    if (outcome == ProviderReleaseOutcome::Completed) {
        if (!release_queue_.MarkRetryCompleted(obligation_id)) return false;
        if (is_derived) {
            ledger_.RecordDerivedRetryCompletedSync(owner);
        } else {
            ledger_.RecordProviderRetryCompletedSync();
        }
        MaybeNotifySessionDrained(owner);
        return true;
    }
    if (outcome == ProviderReleaseOutcome::Pending) {
        const std::uint64_t new_deadline =
            config_.default_release_deadline_duration_ns > 0
                ? SaturatingAdd(now_ns, config_.default_release_deadline_duration_ns)
                : 0u;
        if (!release_queue_.MarkRetrying(obligation_id, now_ns, new_deadline)) return false;
        if (is_derived) {
            ledger_.RecordDerivedRetryStartedAsync(owner);
        } else {
            ledger_.RecordProviderRetryStartedAsync();
        }
        return true;
    }
    release_queue_.MarkRetryFailed(obligation_id, /*outcome_unknown=*/false);
    return false;
}

std::size_t SharedAssetHost::ExpireReleaseDeadlines(std::uint64_t now_ns) {
    if (!IsOnOwnerThread()) {
        return 0;
    }
    const std::vector<retention::ReleaseObligation> expired =
        release_queue_.ExpireDeadlines(now_ns);
    for (const auto& record : expired) {
        if (record.target_kind == retention::ReleaseTargetKind::DerivedMutableInstance) {
            ledger_.RecordDerivedAsyncExpired(record.attributing_session);
        } else {
            ledger_.RecordProviderAsyncExpired();
        }
        if (registry_ != nullptr) {
            // An expired release deadline permanently forbids physical closure and
            // ambiguous owner reuse (per testing/accounting contract).
            registry_->RecordParticipantRestitutionFailure(record.attributing_session);
        }
    }
    return expired.size();
}

}  // namespace single_window::shared_assets::loading
