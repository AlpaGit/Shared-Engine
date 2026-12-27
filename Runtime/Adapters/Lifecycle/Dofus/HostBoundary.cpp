#include "Runtime/Adapters/Lifecycle/Dofus/HostBoundary.h"

#include <utility>

namespace single_window::adapters::lifecycle::dofus {

namespace {

constexpr std::uint32_t kHookBackedLifecycleMask =
    static_cast<std::uint32_t>(core::diagnostics::CapabilityId::MainThreadIdentity) |
    static_cast<std::uint32_t>(core::diagnostics::CapabilityId::StableFrameBoundary) |
    static_cast<std::uint32_t>(core::diagnostics::CapabilityId::HostShutdownHook);

std::uint32_t ComputeEffectiveLifecycleCapabilities(const HostBoundaryConfig& config) noexcept {
    // Lifecycle adapter only owns lifecycle capabilities and requires both hooks.
    const std::uint32_t lifecycle_only = config.available_capabilities_mask & kHookBackedLifecycleMask;
    if (!config.hooks.install_hooks || !config.hooks.uninstall_hooks) {
        return 0u;
    }
    return lifecycle_only;
}

}  // namespace

HostBoundary::HostBoundary(HostBoundaryConfig config)
    : config_(std::move(config)),
      effective_capabilities_mask_(ComputeEffectiveLifecycleCapabilities(config_)),
      owner_thread_id_(std::this_thread::get_id()) {}

HostBoundary::~HostBoundary() {
    if (registered_) {
        UnregisterHost(active_host_);
    }
}

core::diagnostics::CapabilityCheckResult HostBoundary::CheckReadiness(
    std::uint32_t required_mandatory_mask) const {
    using core::diagnostics::CapabilityCheckResult;
    using core::diagnostics::ReadinessReason;

    CapabilityCheckResult out = config_.readiness;
    out.runtime_playability_verified = false;
    out.available_mask = effective_capabilities_mask_;

    const std::uint32_t req_lifecycle = required_mandatory_mask & kHookBackedLifecycleMask;
    out.missing_mandatory_mask = req_lifecycle & ~effective_capabilities_mask_;
    out.unavailable_optional_mask = core::diagnostics::kOptionalCountersMask;

    if (!config_.readiness.precheck_admitted) {
        out.precheck_admitted = false;
        if (out.reason == ReadinessReason::Admitted) {
            out.reason = ReadinessReason::CompatibilityRejected;
        }
        if (out.detail.empty()) {
            out.detail = "Lifecycle provider readiness gate was not admitted.";
        }
        return out;
    }

    if (out.missing_mandatory_mask != 0u) {
        out.precheck_admitted = false;
        out.reason = ReadinessReason::MissingMandatoryCapability;
        out.detail = "Lifecycle provider is missing mandatory capabilities or hook implementations.";
        return out;
    }

    out.precheck_admitted = true;
    out.reason = ReadinessReason::Admitted;
    if (out.detail.empty()) {
        out.detail = "Lifecycle provider readiness admitted.";
    }
    return out;
}

bool HostBoundary::RegisterHost(
    core::sessions::HostIncarnation host,
    core::diagnostics::FramePassCallback on_frame_pass,
    core::diagnostics::HostShutdownCallback on_shutdown) {
    if (!IsOnMainThread() || !host.IsValid() || registered_) {
        return false;
    }

    if (!config_.readiness.precheck_admitted) {
        return false;
    }

    if ((effective_capabilities_mask_ & kHookBackedLifecycleMask) != kHookBackedLifecycleMask) {
        return false;
    }

    if (!config_.hooks.install_hooks || !config_.hooks.uninstall_hooks) {
        return false;
    }

    if (!config_.hooks.install_hooks()) {
        return false;
    }

    // Keep the previous trial's verdict readable through shutdown until a new registration succeeds.
    main_thread_status_ = core::diagnostics::MainThreadIdentityStatus::Unverified;
    main_thread_proof_source_ = core::diagnostics::MainThreadProofSource::None;
    registered_ = true;
    shutdown_signaled_ = false;
    active_host_ = host;
    on_frame_pass_ = std::move(on_frame_pass);
    on_shutdown_ = std::move(on_shutdown);
    ++registration_count_;
    return true;
}

bool HostBoundary::UnregisterHost(core::sessions::HostIncarnation host) {
    if (!registered_ || host != active_host_) {
        return false;
    }

    // Revoke callbacks before uninstalling hooks so reentrant teardown cannot
    // observe a half-unregistered state.
    registered_ = false;
    active_host_ = {};
    on_frame_pass_ = nullptr;
    on_shutdown_ = nullptr;
    observed_engine_thread_id_.reset();
    ++unregistration_count_;

    if (config_.hooks.uninstall_hooks) {
        config_.hooks.uninstall_hooks();
    }
    return true;
}

void HostBoundary::ReportObservedEngineThread(
    std::thread::id observed_thread,
    bool engine_runtime_attached,
    core::diagnostics::MainThreadProofSource proof_source) noexcept {
    using core::diagnostics::MainThreadIdentityStatus;
    using core::diagnostics::MainThreadProofSource;
    if (!registered_ || shutdown_signaled_ || main_thread_status_ == MainThreadIdentityStatus::ConflictDetected) {
        return;
    }
    if (!engine_runtime_attached || proof_source == MainThreadProofSource::None ||
        observed_thread != owner_thread_id_) {
        main_thread_status_ = MainThreadIdentityStatus::ConflictDetected;
        return;
    }
    if (observed_engine_thread_id_.has_value() && *observed_engine_thread_id_ != observed_thread) {
        main_thread_status_ = MainThreadIdentityStatus::ConflictDetected;
        return;
    }
    observed_engine_thread_id_ = observed_thread;
    main_thread_status_ = MainThreadIdentityStatus::Verified;
    if (proof_source == MainThreadProofSource::HostEngineReference ||
        main_thread_proof_source_ == MainThreadProofSource::None) {
        main_thread_proof_source_ = proof_source;
    }
}

bool HostBoundary::DispatchCompositorPass(const core::diagnostics::FrameObservationInput& input) {
    if (!IsOnMainThread() || !registered_ || shutdown_signaled_ || !on_frame_pass_) {
        ++ignored_callbacks_after_unregister_;
        return false;
    }
    auto cb = on_frame_pass_;
    cb(input);
    return true;
}

bool HostBoundary::DispatchClientShutdown() {
    if (!IsOnMainThread() || !registered_ || shutdown_signaled_ || !on_shutdown_) {
        ++ignored_callbacks_after_unregister_;
        return false;
    }
    shutdown_signaled_ = true;
    auto cb = on_shutdown_;
    cb();
    return true;
}

}  // namespace single_window::adapters::lifecycle::dofus
