#pragma once

#include <cstdint>
#include <vector>

#include "Runtime/SharedAssets/Loading/AssetKey.h"

namespace single_window::shared_assets::loading {

enum class ProviderStartStatus : std::uint8_t {
    StartedAsync = 0,
    CompletedSynchronously = 1,
    FailedSynchronously = 2,
};

struct ProviderStartResult {
    ProviderStartStatus status = ProviderStartStatus::FailedSynchronously;
    ProviderHandle immediate_handle{};
    // Any sub-resources acquired before a synchronous partial failure; SharedLoad rolls them back.
    std::vector<ProviderHandle> partial_sub_handles{};
};

enum class ProviderReleaseOutcome : std::uint8_t {
    Completed = 0,  // Synchronous physical release succeeded.
    Pending = 1,    // Asynchronous release started; provider will confirm later.
    Failed = 2,     // Release failed; remains visible in ReleaseQueue.
};

// Provider-agnostic asset loading and release contract.
// Concrete providers live under Runtime/Adapters/Loading/<provider>/; SharedAssets
// stays completely independent of Unity, Addressables, or client internals.
class IAssetProvider {
public:
    virtual ~IAssetProvider() = default;

    // True iff the provider supports explicit cancellation of an in-flight load.
    virtual bool SupportsCancellation() const noexcept = 0;

    // Starts a real load for key under monotonic operation_id.
    // Implementations may invoke SharedAssetHost::OnLoadCompleted / OnLoadFailed
    // synchronously before returning, or return CompletedSynchronously / FailedSynchronously.
    virtual ProviderStartResult StartLoad(LoadOperationId operation_id, const AssetKey& key) = 0;

    // Requests cancellation of an in-flight load when its last consumer interest leaves.
    // Invoked at most once per operation and ONLY when SupportsCancellation() is true.
    virtual void CancelLoad(LoadOperationId operation_id) = 0;

    // Releases a previously obtained host-managed handle (at most once unless retried
    // after a failed idempotent release). Never invoked for ClientBorrowed references.
    virtual ProviderReleaseOutcome ReleaseHandle(
        LoadOperationId operation_id,
        ProviderHandle handle,
        bool is_derived_instance) = 0;

    // Optional external bundle retention counter observed from the backend.
    // Reported strictly separately from local consumer leases.
    virtual std::uint64_t ObservedExternalBundleReferenceCount() const noexcept { return 0; }
};

}  // namespace single_window::shared_assets::loading
