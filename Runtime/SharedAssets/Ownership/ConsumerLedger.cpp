#include "Runtime/SharedAssets/Ownership/ConsumerLedger.h"

namespace single_window::shared_assets::ownership {

void ConsumerLedger::ApplyReleaseSync(AcquisitionBalance& bal) noexcept {
    if (bal.held > 0) {
        --bal.held;
        ++bal.released;
    }
}

void ConsumerLedger::ApplyReleaseAsyncStart(AcquisitionBalance& bal) noexcept {
    if (bal.held > 0) {
        --bal.held;
        ++bal.releasing;
    }
}

void ConsumerLedger::ApplyReleaseFailSync(AcquisitionBalance& bal) noexcept {
    if (bal.held > 0) {
        --bal.held;
        ++bal.failed_release;
    }
}

void ConsumerLedger::ApplyAsyncComplete(AcquisitionBalance& bal) noexcept {
    if (bal.releasing > 0) {
        --bal.releasing;
        ++bal.released;
    }
}

void ConsumerLedger::ApplyAsyncFail(AcquisitionBalance& bal) noexcept {
    if (bal.releasing > 0) {
        --bal.releasing;
        ++bal.failed_release;
    }
}

void ConsumerLedger::ApplyAsyncExpire(AcquisitionBalance& bal) noexcept {
    if (bal.releasing > 0) {
        --bal.releasing;
        ++bal.expired_release;
    }
}

void ConsumerLedger::ApplyRetryAsyncStart(AcquisitionBalance& bal) noexcept {
    if (bal.failed_release > 0) {
        --bal.failed_release;
        ++bal.releasing;
    }
}

void ConsumerLedger::ApplyRetryCompleteSync(AcquisitionBalance& bal) noexcept {
    if (bal.failed_release > 0) {
        --bal.failed_release;
        ++bal.released;
    }
}

void ConsumerLedger::RecordProviderObtained() noexcept {
    ++host_.provider_acquisitions.obtained;
    ++host_.provider_acquisitions.held;
}

void ConsumerLedger::RecordProviderReleaseCompletedSync() noexcept {
    ApplyReleaseSync(host_.provider_acquisitions);
}

void ConsumerLedger::RecordProviderReleaseStartedAsync() noexcept {
    ApplyReleaseAsyncStart(host_.provider_acquisitions);
}

void ConsumerLedger::RecordProviderReleaseFailedSync() noexcept {
    ApplyReleaseFailSync(host_.provider_acquisitions);
}

void ConsumerLedger::RecordProviderAsyncCompleted() noexcept {
    ApplyAsyncComplete(host_.provider_acquisitions);
}

void ConsumerLedger::RecordProviderAsyncFailed() noexcept {
    ApplyAsyncFail(host_.provider_acquisitions);
}

void ConsumerLedger::RecordProviderAsyncExpired() noexcept {
    ApplyAsyncExpire(host_.provider_acquisitions);
}

void ConsumerLedger::RecordProviderRetryStartedAsync() noexcept {
    ApplyRetryAsyncStart(host_.provider_acquisitions);
}

void ConsumerLedger::RecordProviderRetryCompletedSync() noexcept {
    ApplyRetryCompleteSync(host_.provider_acquisitions);
}

void ConsumerLedger::RecordLocalLeaseGranted(core::sessions::SessionKey owner) {
    ++host_.local_leases.obtained;
    ++host_.local_leases.held;
    auto& s = per_session_[owner];
    ++s.local_leases.obtained;
    ++s.local_leases.held;
}

void ConsumerLedger::RecordLocalLeaseReleased(core::sessions::SessionKey owner) noexcept {
    ApplyReleaseSync(host_.local_leases);
    const auto it = per_session_.find(owner);
    if (it != per_session_.end()) {
        ApplyReleaseSync(it->second.local_leases);
    }
}

void ConsumerLedger::RecordDerivedObtained(core::sessions::SessionKey owner) {
    ++host_.derived_instances.obtained;
    ++host_.derived_instances.held;
    auto& s = per_session_[owner];
    ++s.derived_instances.obtained;
    ++s.derived_instances.held;
}

void ConsumerLedger::RecordDerivedReleaseCompletedSync(core::sessions::SessionKey owner) noexcept {
    ApplyReleaseSync(host_.derived_instances);
    const auto it = per_session_.find(owner);
    if (it != per_session_.end()) {
        ApplyReleaseSync(it->second.derived_instances);
    }
}

void ConsumerLedger::RecordDerivedReleaseStartedAsync(core::sessions::SessionKey owner) noexcept {
    ApplyReleaseAsyncStart(host_.derived_instances);
    const auto it = per_session_.find(owner);
    if (it != per_session_.end()) {
        ApplyReleaseAsyncStart(it->second.derived_instances);
    }
}

void ConsumerLedger::RecordDerivedReleaseFailedSync(core::sessions::SessionKey owner) noexcept {
    ApplyReleaseFailSync(host_.derived_instances);
    const auto it = per_session_.find(owner);
    if (it != per_session_.end()) {
        ApplyReleaseFailSync(it->second.derived_instances);
    }
}

void ConsumerLedger::RecordDerivedAsyncCompleted(
    std::optional<core::sessions::SessionKey> owner) noexcept {
    ApplyAsyncComplete(host_.derived_instances);
    if (owner.has_value()) {
        const auto it = per_session_.find(*owner);
        if (it != per_session_.end()) {
            ApplyAsyncComplete(it->second.derived_instances);
        }
    }
}

void ConsumerLedger::RecordDerivedAsyncFailed(
    std::optional<core::sessions::SessionKey> owner) noexcept {
    ApplyAsyncFail(host_.derived_instances);
    if (owner.has_value()) {
        const auto it = per_session_.find(*owner);
        if (it != per_session_.end()) {
            ApplyAsyncFail(it->second.derived_instances);
        }
    }
}

void ConsumerLedger::RecordDerivedAsyncExpired(
    std::optional<core::sessions::SessionKey> owner) noexcept {
    ApplyAsyncExpire(host_.derived_instances);
    if (owner.has_value()) {
        const auto it = per_session_.find(*owner);
        if (it != per_session_.end()) {
            ApplyAsyncExpire(it->second.derived_instances);
        }
    }
}

void ConsumerLedger::RecordDerivedRetryStartedAsync(
    std::optional<core::sessions::SessionKey> owner) noexcept {
    ApplyRetryAsyncStart(host_.derived_instances);
    if (owner.has_value()) {
        const auto it = per_session_.find(*owner);
        if (it != per_session_.end()) {
            ApplyRetryAsyncStart(it->second.derived_instances);
        }
    }
}

void ConsumerLedger::RecordDerivedRetryCompletedSync(
    std::optional<core::sessions::SessionKey> owner) noexcept {
    ApplyRetryCompleteSync(host_.derived_instances);
    if (owner.has_value()) {
        const auto it = per_session_.find(*owner);
        if (it != per_session_.end()) {
            ApplyRetryCompleteSync(it->second.derived_instances);
        }
    }
}

void ConsumerLedger::RecordBorrowedAttached(core::sessions::SessionKey owner) {
    ++host_.borrowed_references.total;
    ++host_.borrowed_references.attached;
    auto& s = per_session_[owner];
    ++s.borrowed_references.total;
    ++s.borrowed_references.attached;
}

void ConsumerLedger::RecordBorrowedDetached(core::sessions::SessionKey owner) noexcept {
    if (host_.borrowed_references.attached > 0) {
        --host_.borrowed_references.attached;
        ++host_.borrowed_references.detached;
    }
    const auto it = per_session_.find(owner);
    if (it != per_session_.end() && it->second.borrowed_references.attached > 0) {
        --it->second.borrowed_references.attached;
        ++it->second.borrowed_references.detached;
    }
}

void ConsumerLedger::RecordCacheHoldAcquired() noexcept { ++host_.cache_held_leases; }

void ConsumerLedger::RecordCacheHoldReleased() noexcept {
    if (host_.cache_held_leases > 0) {
        --host_.cache_held_leases;
    }
}

void ConsumerLedger::RecordDuplicateReleaseAttempt() noexcept {
    ++host_.duplicate_release_attempts;
}

LedgerSummary ConsumerLedger::HostSummary(std::uint64_t external_bundle_references) const noexcept {
    LedgerSummary out = host_;
    out.external_bundle_references = external_bundle_references;
    return out;
}

std::optional<SessionLedgerSummary> ConsumerLedger::SessionSummary(
    core::sessions::SessionKey owner) const noexcept {
    const auto it = per_session_.find(owner);
    if (it == per_session_.end()) {
        return std::nullopt;
    }
    return it->second;
}

}  // namespace single_window::shared_assets::ownership
