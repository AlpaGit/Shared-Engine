#pragma once

#include <cstdint>
#include <optional>
#include <unordered_map>

#include "Runtime/Core/Sessions/SessionKey.h"

namespace single_window::shared_assets::ownership {

// Mutually exclusive cumulative accounting balance for acquisitions.
// Invariant: obtained == released + held + releasing + failed_release + expired_release.
struct AcquisitionBalance {
    std::uint64_t obtained = 0;
    std::uint64_t held = 0;
    std::uint64_t releasing = 0;
    std::uint64_t released = 0;
    std::uint64_t failed_release = 0;
    std::uint64_t expired_release = 0;

    constexpr std::uint64_t Outstanding() const noexcept {
        return held + releasing + failed_release + expired_release;
    }

    constexpr bool IsBalanced() const noexcept {
        return obtained == (released + held + releasing + failed_release + expired_release);
    }

    constexpr bool IsDrained() const noexcept {
        return IsBalanced() && Outstanding() == 0;
    }
};

struct BorrowedBalance {
    std::uint64_t total = 0;
    std::uint64_t attached = 0;
    std::uint64_t detached = 0;

    constexpr bool IsBalanced() const noexcept { return total == (attached + detached); }
    constexpr bool IsDrained() const noexcept { return IsBalanced() && attached == 0; }
};

// Host-wide cumulative accounting separating real provider handles, local consumer
// leases, derived mutable instances, explicit cache holds, borrowed references,
// and externally observed bundle retention.
struct LedgerSummary {
    AcquisitionBalance provider_acquisitions{};
    AcquisitionBalance local_leases{};
    AcquisitionBalance derived_instances{};
    BorrowedBalance borrowed_references{};
    std::uint64_t cache_held_leases = 0;
    std::uint64_t duplicate_release_attempts = 0;
    // External bundle reference count reported by provider; never counted as a local lease.
    std::uint64_t external_bundle_references = 0;

    constexpr bool IsBalanced() const noexcept {
        return provider_acquisitions.IsBalanced() &&
               local_leases.IsBalanced() &&
               derived_instances.IsBalanced() &&
               borrowed_references.IsBalanced();
    }

    constexpr bool IsDrained() const noexcept {
        return provider_acquisitions.IsDrained() &&
               local_leases.IsDrained() &&
               derived_instances.IsDrained() &&
               borrowed_references.IsDrained() &&
               cache_held_leases == 0;
    }
};

// Per-session cumulative balance for local leases, derived mutable objects, and borrowed refs.
struct SessionLedgerSummary {
    AcquisitionBalance local_leases{};
    AcquisitionBalance derived_instances{};
    BorrowedBalance borrowed_references{};

    constexpr bool IsBalanced() const noexcept {
        return local_leases.IsBalanced() &&
               derived_instances.IsBalanced() &&
               borrowed_references.IsBalanced();
    }

    constexpr bool IsDrained() const noexcept {
        return local_leases.IsDrained() &&
               derived_instances.IsDrained() &&
               borrowed_references.IsDrained();
    }
};

// Tracks host-wide and per-session acquisition balances without ever conflating
// local leases, real provider handles, borrowed client refs, or external bundles.
class ConsumerLedger {
public:
    void RecordProviderObtained() noexcept;
    void RecordProviderReleaseCompletedSync() noexcept;
    void RecordProviderReleaseStartedAsync() noexcept;
    void RecordProviderReleaseFailedSync() noexcept;
    void RecordProviderAsyncCompleted() noexcept;
    void RecordProviderAsyncFailed() noexcept;
    void RecordProviderAsyncExpired() noexcept;
    void RecordProviderRetryStartedAsync() noexcept;
    void RecordProviderRetryCompletedSync() noexcept;

    void RecordLocalLeaseGranted(core::sessions::SessionKey owner);
    void RecordLocalLeaseReleased(core::sessions::SessionKey owner) noexcept;

    void RecordDerivedObtained(core::sessions::SessionKey owner);
    void RecordDerivedReleaseCompletedSync(core::sessions::SessionKey owner) noexcept;
    void RecordDerivedReleaseStartedAsync(core::sessions::SessionKey owner) noexcept;
    void RecordDerivedReleaseFailedSync(core::sessions::SessionKey owner) noexcept;
    void RecordDerivedAsyncCompleted(std::optional<core::sessions::SessionKey> owner) noexcept;
    void RecordDerivedAsyncFailed(std::optional<core::sessions::SessionKey> owner) noexcept;
    void RecordDerivedAsyncExpired(std::optional<core::sessions::SessionKey> owner) noexcept;
    void RecordDerivedRetryStartedAsync(std::optional<core::sessions::SessionKey> owner) noexcept;
    void RecordDerivedRetryCompletedSync(std::optional<core::sessions::SessionKey> owner) noexcept;

    void RecordBorrowedAttached(core::sessions::SessionKey owner);
    void RecordBorrowedDetached(core::sessions::SessionKey owner) noexcept;

    void RecordCacheHoldAcquired() noexcept;
    void RecordCacheHoldReleased() noexcept;
    void RecordDuplicateReleaseAttempt() noexcept;

    LedgerSummary HostSummary(std::uint64_t external_bundle_references = 0) const noexcept;
    std::optional<SessionLedgerSummary> SessionSummary(core::sessions::SessionKey owner) const noexcept;

private:
    static void ApplyReleaseSync(AcquisitionBalance& bal) noexcept;
    static void ApplyReleaseAsyncStart(AcquisitionBalance& bal) noexcept;
    static void ApplyReleaseFailSync(AcquisitionBalance& bal) noexcept;
    static void ApplyAsyncComplete(AcquisitionBalance& bal) noexcept;
    static void ApplyAsyncFail(AcquisitionBalance& bal) noexcept;
    static void ApplyAsyncExpire(AcquisitionBalance& bal) noexcept;
    static void ApplyRetryAsyncStart(AcquisitionBalance& bal) noexcept;
    static void ApplyRetryCompleteSync(AcquisitionBalance& bal) noexcept;

    LedgerSummary host_{};
    std::unordered_map<
        core::sessions::SessionKey,
        SessionLedgerSummary,
        core::sessions::SessionKeyHash>
        per_session_{};
};

}  // namespace single_window::shared_assets::ownership
