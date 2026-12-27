#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <thread>

#include "Runtime/Core/Diagnostics/CapabilityContract.h"

namespace single_window::adapters::lifecycle::dofus {

// Low-level hook installation contract confined strictly to the Dofus Lifecycle
// adapter. Real builds bind IL2CPP entry points here; offline tests inject doubles.
struct DofusLifecycleHooks {
    std::function<bool()> install_hooks{};
    std::function<void()> uninstall_hooks{};
};

struct HostBoundaryConfig {
    // Populated explicitly by Bootstrap (never hardcoded to a client version).
    std::string provider_revision{};
    // Pre-validated readiness gate supplied by Bootstrap (fail-closed by default).
    core::diagnostics::CapabilityCheckResult readiness{};
    // Lifecycle capabilities supported by this adapter instance.
    std::uint32_t available_capabilities_mask = 0;
    DofusLifecycleHooks hooks{};
};

// Dofus lifecycle boundary adapter implementing IHostLifecycleProvider.
// Responsibilities:
// - Surface its readiness gate and hook-backed lifecycle capabilities.
// - Capture main-thread identity and enforce single registration per host.
// - Forward compositor passes and shutdown signals while registered; guarantee
//   zero callback delivery after unregistration or shutdown.
class HostBoundary final : public core::diagnostics::IHostLifecycleProvider {
public:
    explicit HostBoundary(HostBoundaryConfig config);
    ~HostBoundary() override;

    HostBoundary(const HostBoundary&) = delete;
    HostBoundary& operator=(const HostBoundary&) = delete;

    std::string ProviderRevision() const override { return config_.provider_revision; }
    std::uint32_t AvailableCapabilitiesMask() const noexcept override {
        return effective_capabilities_mask_;
    }

    core::diagnostics::CapabilityCheckResult CheckReadiness(
        std::uint32_t required_mandatory_mask) const override;

    bool RegisterHost(
        core::sessions::HostIncarnation host,
        core::diagnostics::FramePassCallback on_frame_pass,
        core::diagnostics::HostShutdownCallback on_shutdown) override;

    bool UnregisterHost(core::sessions::HostIncarnation host) override;
    bool IsRegistered() const noexcept override { return registered_; }
    bool IsOnMainThread() const noexcept override {
        return std::this_thread::get_id() == owner_thread_id_;
    }
    core::diagnostics::MainThreadIdentityStatus MainThreadStatus() const noexcept override {
        return main_thread_status_;
    }
    core::diagnostics::MainThreadProofSource MainThreadProof() const noexcept override {
        return main_thread_proof_source_;
    }

    // Records the actual OS thread observed inside the live engine hook along with
    // the provenance of the check. Constructor-thread affinity never promotes
    // MainThreadStatus to Verified on its own.
    void ReportObservedEngineThread(
        std::thread::id observed_thread,
        bool engine_runtime_attached,
        core::diagnostics::MainThreadProofSource proof_source =
            core::diagnostics::MainThreadProofSource::OwnerThreadConsistency) noexcept;

    // Late compositor and quit callbacks are ignored after unregistration.
    bool DispatchCompositorPass(const core::diagnostics::FrameObservationInput& input);
    bool DispatchClientShutdown();

    std::uint64_t RegistrationCount() const noexcept { return registration_count_; }
    std::uint64_t UnregistrationCount() const noexcept { return unregistration_count_; }
    std::uint64_t IgnoredCallbacksAfterUnregister() const noexcept {
        return ignored_callbacks_after_unregister_;
    }

private:
    HostBoundaryConfig config_{};
    std::uint32_t effective_capabilities_mask_ = 0;
    std::thread::id owner_thread_id_{};
    std::optional<std::thread::id> observed_engine_thread_id_{};
    core::diagnostics::MainThreadIdentityStatus main_thread_status_ =
        core::diagnostics::MainThreadIdentityStatus::Unverified;
    core::diagnostics::MainThreadProofSource main_thread_proof_source_ =
        core::diagnostics::MainThreadProofSource::None;
    bool registered_ = false;
    bool shutdown_signaled_ = false;
    core::sessions::HostIncarnation active_host_{};
    core::diagnostics::FramePassCallback on_frame_pass_{};
    core::diagnostics::HostShutdownCallback on_shutdown_{};
    std::uint64_t registration_count_ = 0;
    std::uint64_t unregistration_count_ = 0;
    std::uint64_t ignored_callbacks_after_unregister_ = 0;
};

}  // namespace single_window::adapters::lifecycle::dofus
