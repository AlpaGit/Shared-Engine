#include "Runtime/Bootstrap/Host/HostLifetime.h"

#include <utility>

namespace single_window::bootstrap::host {

namespace {

// A synchronous callback may close the last session and request detach while
// the outer operation still needs its provider and host to return safely.
struct SessionCall {
    explicit SessionCall(std::size_t& depth) : depth_(depth) { ++depth_; }
    ~SessionCall() { --depth_; }
    SessionCall(const SessionCall&) = delete;
    SessionCall& operator=(const SessionCall&) = delete;
    std::size_t& depth_;
};

core::diagnostics::CapabilityCheckResult RejectForeignThread() {
    core::diagnostics::CapabilityCheckResult result{};
    result.reason = core::diagnostics::ReadinessReason::RegistrationFailed;
    result.detail = "Provider registration requires the host owner thread.";
    return result;
}

constexpr std::uint32_t kLifecycleMandatoryMask =
    static_cast<std::uint32_t>(core::diagnostics::CapabilityId::MainThreadIdentity) |
    static_cast<std::uint32_t>(core::diagnostics::CapabilityId::StableFrameBoundary) |
    static_cast<std::uint32_t>(core::diagnostics::CapabilityId::HostShutdownHook);

constexpr std::uint32_t kSessionsMandatoryMask =
    static_cast<std::uint32_t>(core::diagnostics::CapabilityId::SessionFactory) |
    static_cast<std::uint32_t>(core::diagnostics::CapabilityId::SessionTeardown) |
    static_cast<std::uint32_t>(core::diagnostics::CapabilityId::ExclusiveOwnerBinding) |
    static_cast<std::uint32_t>(core::diagnostics::CapabilityId::SessionObservation);

}  // namespace

HostLifetime::HostLifetime(HostComposition& composition) noexcept
    : composition_(composition) {}

HostLifetime::~HostLifetime() {
    if (started_) {
        BeginShutdown(0);
    }
}

void HostLifetime::AppendAudit(
    std::uint64_t timestamp_ns,
    std::optional<core::sessions::SessionKey> session,
    std::string action,
    std::string detail) {
    core::diagnostics::AuditEntry entry{};
    entry.timestamp_ns = timestamp_ns;
    entry.host = composition_.Incarnation();
    entry.session = session;
    entry.action = std::move(action);
    entry.detail = std::move(detail);
    audit_log_.push_back(std::move(entry));
}

core::diagnostics::CapabilityCheckResult HostLifetime::Start(
    std::uint32_t required_mandatory_mask,
    std::uint64_t now_ns) {
    using core::diagnostics::CapabilityCheckResult;
    using core::diagnostics::ReadinessReason;

    if (!composition_.Registry().IsOnOwnerThread()) return RejectForeignThread();
    CapabilityCheckResult result{};
    result.runtime_playability_verified = false;

    if (started_) {
        result.precheck_admitted = false;
        result.reason = ReadinessReason::AlreadyStarted;
        result.detail = "HostLifetime is already started; detach or replace providers first.";
        AppendAudit(now_ns, std::nullopt, "host.start_rejected", result.detail);
        return result;
    }

    if (composition_.Registry().IsShuttingDown()) {
        result.precheck_admitted = false;
        result.reason = ReadinessReason::HostShuttingDown;
        result.detail = "Host incarnation is already shutting down.";
        last_precheck_ = result;
        AppendAudit(now_ns, std::nullopt, "host.start_rejected", result.detail);
        return result;
    }

    auto* lifecycle = composition_.LifecycleProvider();
    auto* sessions = composition_.SessionProvider();
    auto* counters = composition_.OptionalCounterProvider();

    const std::uint32_t req_lifecycle = required_mandatory_mask & kLifecycleMandatoryMask;
    const std::uint32_t req_sessions = required_mandatory_mask & kSessionsMandatoryMask;

    if (lifecycle == nullptr) {
        result.precheck_admitted = false;
        result.reason = ReadinessReason::ProviderUnavailable;
        result.missing_mandatory_mask = req_lifecycle;
        result.unavailable_optional_mask = core::diagnostics::kOptionalCountersMask;
        result.detail = "Mandatory Lifecycle provider is absent.";
        last_precheck_ = result;
        AppendAudit(now_ns, std::nullopt, "host.start_rejected", result.detail);
        return result;
    }

    if (sessions == nullptr) {
        result.precheck_admitted = false;
        result.reason = ReadinessReason::ProviderUnavailable;
        result.available_mask = lifecycle->AvailableCapabilitiesMask() & kLifecycleMandatoryMask;
        result.missing_mandatory_mask = req_sessions;
        result.unavailable_optional_mask = core::diagnostics::kOptionalCountersMask;
        result.detail = "Mandatory Sessions provider is absent.";
        last_precheck_ = result;
        AppendAudit(now_ns, std::nullopt, "host.start_rejected", result.detail);
        return result;
    }

    result = lifecycle->CheckReadiness(req_lifecycle);

    const std::uint32_t lifecycle_caps =
        lifecycle->AvailableCapabilitiesMask() & kLifecycleMandatoryMask;
    const std::uint32_t session_caps =
        sessions->AvailableCapabilitiesMask() & kSessionsMandatoryMask;
    const std::uint32_t live_counter_caps =
        (counters != nullptr && !counters->IsReleased())
            ? (counters->SupportedCounterCapabilitiesMask() & core::diagnostics::kOptionalCountersMask)
            : 0u;

    // Optional counters explicitly declared but marked statically incompatible by the
    // lifecycle readiness check stay blocked even if a counter provider advertises them.
    const std::uint32_t statically_blocked_optional =
        (result.declared_mask & ~result.static_compatible_mask) &
        core::diagnostics::kOptionalCountersMask;
    const std::uint32_t operational_counter_caps =
        live_counter_caps & ~statically_blocked_optional;

    const std::uint32_t combined_available =
        lifecycle_caps | session_caps | operational_counter_caps;

    result.declared_mask |= session_caps | live_counter_caps;
    result.static_compatible_mask |= session_caps | operational_counter_caps;
    result.available_mask = combined_available;
    result.missing_mandatory_mask = required_mandatory_mask & ~combined_available;
    result.unavailable_optional_mask =
        core::diagnostics::kOptionalCountersMask & ~combined_available;

    if (!result.precheck_admitted) {
        last_precheck_ = result;
        AppendAudit(now_ns, std::nullopt, "host.precheck_failed", result.detail);
        return result;
    }

    if (result.missing_mandatory_mask != 0u) {
        result.precheck_admitted = false;
        result.reason = ReadinessReason::MissingMandatoryCapability;
        result.detail = "One or more mandatory capabilities are absent from the attached providers.";
        last_precheck_ = result;
        AppendAudit(now_ns, std::nullopt, "host.precheck_failed", result.detail);
        return result;
    }

    const bool registered = lifecycle->RegisterHost(
        composition_.Incarnation(),
        [this](const core::diagnostics::FrameObservationInput& input) {
            composition_.FrameCoordinator().OnCompositorPass(input);
        },
        [this]() {
            BeginShutdown(0);
        });

    if (!registered) {
        result.precheck_admitted = false;
        result.reason = ReadinessReason::RegistrationFailed;
        result.detail = "Lifecycle provider refused host registration.";
        last_precheck_ = result;
        AppendAudit(now_ns, std::nullopt, "host.register_failed", result.detail);
        return result;
    }

    composition_.FrameTracker().SetCapabilityMasks(
        result.available_mask,
        result.unavailable_optional_mask);
    composition_.FrameCoordinator().SetEnabledCounterCapabilitiesMask(operational_counter_caps);
    started_ = true;
    last_precheck_ = result;
    AppendAudit(now_ns, std::nullopt, "host.started", result.detail);
    return result;
}

core::diagnostics::SessionEndpointOpenResult HostLifetime::OpenSession(
    const core::diagnostics::SessionEndpointOpenRequest& request,
    std::uint64_t now_ns) {
    using core::diagnostics::EndpointOpenStatus;
    using core::diagnostics::SessionEndpointOpenResult;

    SessionEndpointOpenResult out{};
    // Providers can mutate their bindings before the registry sees the call.
    // Reject foreign threads before touching providers, call depth or audit state.
    if (!composition_.Registry().IsOnOwnerThread()) {
        out.status = EndpointOpenStatus::WrongThread;
        out.detail = "Opening a session requires the host owner thread.";
        return out;
    }
    if (!started_) {
        out.status = EndpointOpenStatus::PrecheckRejected;
        out.detail = "HostLifetime has not passed readiness check and started.";
        AppendAudit(now_ns, std::nullopt, "session.open_rejected", out.detail);
        return out;
    }
    if (composition_.Registry().IsShuttingDown()) {
        out.status = EndpointOpenStatus::HostShuttingDown;
        out.detail = "Host is shutting down; session opening refused.";
        AppendAudit(now_ns, std::nullopt, "session.open_rejected", out.detail);
        return out;
    }

    auto* sessions = composition_.SessionProvider();
    if (sessions == nullptr) {
        out.status = EndpointOpenStatus::ProviderUnavailable;
        out.detail = "Sessions provider is unavailable.";
        AppendAudit(now_ns, std::nullopt, "session.open_rejected", out.detail);
        return out;
    }

    SessionCall call(active_session_calls_);
    out = sessions->OpenSession(composition_.Registry(), composition_.Mailbox(), request);
    if (out.Published()) {
        AppendAudit(now_ns, out.key, "session.published", out.detail);
    } else {
        const std::optional<core::sessions::SessionKey> opt_key =
            out.key.IsValid() ? std::optional<core::sessions::SessionKey>(out.key) : std::nullopt;
        AppendAudit(now_ns, opt_key, "session.open_aborted", out.detail);
    }
    return out;
}

core::sessions::CloseStatus HostLifetime::CloseSession(
    core::sessions::SessionKey key,
    std::uint64_t now_ns) {
    using core::sessions::CloseStatus;

    if (!composition_.Registry().IsOnOwnerThread()) return CloseStatus::WrongThread;
    auto* sessions = composition_.SessionProvider();
    SessionCall call(active_session_calls_);
    const CloseStatus status = sessions != nullptr
        ? sessions->CloseSession(composition_.Registry(), composition_.Mailbox(), key)
        : composition_.Registry().Close(key);

    if (status == CloseStatus::ClosedPhysically ||
        status == CloseStatus::ClosedLogicallyPendingDrain ||
        status == CloseStatus::ClosedWithFault) {
        AppendAudit(now_ns, key, "session.closed", "Session closed.");
    } else {
        AppendAudit(now_ns, key, "session.close_noop", "Repeated or non-active close.");
    }
    return status;
}

core::sessions::TransitionStatus HostLifetime::FinishRelease(
    core::sessions::SessionKey key, core::sessions::ObligationId obligation, bool succeeded) {
    auto& registry = composition_.Registry();
    if (!registry.IsOnOwnerThread()) {
        return core::sessions::TransitionStatus::WrongThread;
    }
    SessionCall call(active_session_calls_);
    return succeeded ? registry.CompletePendingRelease(key, obligation) : registry.FailPendingRelease(key, obligation);
}

core::sessions::TransitionStatus HostLifetime::RetryFailedRelease(
    core::sessions::SessionKey key, core::sessions::ObligationId obligation) {
    auto& registry = composition_.Registry();
    if (!registry.IsOnOwnerThread()) {
        return core::sessions::TransitionStatus::WrongThread;
    }
    SessionCall call(active_session_calls_);
    return registry.RetryFailedObligation(key, obligation);
}

void HostLifetime::BeginShutdown(std::uint64_t now_ns) {
    if (!composition_.Registry().IsOnOwnerThread()) return;
    // Ordered teardown: close sessions and drain, release counters, unregister hooks, stop tracker.
    if (!IsShuttingDown()) {
        composition_.Registry().BeginHostShutdown();
    }

    if (auto* counters = composition_.OptionalCounterProvider();
        counters != nullptr && !counters->IsReleased()) {
        counters->Release();
    }

    if (auto* lifecycle = composition_.LifecycleProvider();
        lifecycle != nullptr && lifecycle->IsRegistered()) {
        lifecycle->UnregisterHost(composition_.Incarnation());
    }

    composition_.FrameCoordinator().SetEnabledCounterCapabilitiesMask(0u);
    composition_.FrameTracker().Stop();
    started_ = false;
    AppendAudit(now_ns, std::nullopt, "host.shutdown_requested", "Ordered host shutdown initiated.");
}

std::size_t HostLifetime::ExpireDeadlines(std::uint64_t now_ns) {
    if (!composition_.Registry().IsOnOwnerThread()) return 0u;
    const std::size_t expired = composition_.Registry().ExpireDeadlines(now_ns);
    if (expired > 0) {
        AppendAudit(
            now_ns,
            std::nullopt,
            "host.obligations_expired",
            "Pending physical release deadline expired; owner reuse remains blocked.");
    }
    return expired;
}

core::diagnostics::CapabilityCheckResult HostLifetime::ReplaceProviders(
    core::diagnostics::IHostLifecycleProvider* new_lifecycle,
    core::diagnostics::ISessionEndpointProvider* new_sessions,
    core::diagnostics::ICounterProvider* new_optional_counters,
    std::uint32_t required_mandatory_mask,
    std::uint64_t now_ns) {
    if (!composition_.Registry().IsOnOwnerThread()) return RejectForeignThread();
    const auto active = composition_.Registry().ActiveSessions();
    for (const auto& key : active) {
        CloseSession(key, now_ns);
    }

    if (!CanCompleteShutdown()) {
        core::diagnostics::CapabilityCheckResult blocked{};
        blocked.precheck_admitted = false;
        blocked.runtime_playability_verified = false;
        blocked.reason = core::diagnostics::ReadinessReason::ProviderUnavailable;
        blocked.detail = "Cannot replace providers while prior obligations remain outstanding.";
        last_precheck_ = blocked;
        AppendAudit(now_ns, std::nullopt, "host.replace_blocked", blocked.detail);
        return blocked;
    }

    if (auto* old_counters = composition_.OptionalCounterProvider();
        old_counters != nullptr && !old_counters->IsReleased()) {
        old_counters->Release();
    }
    if (auto* old_lifecycle = composition_.LifecycleProvider();
        old_lifecycle != nullptr && old_lifecycle->IsRegistered()) {
        old_lifecycle->UnregisterHost(composition_.Incarnation());
    }
    started_ = false;
    AppendAudit(now_ns, std::nullopt, "host.providers_detached", "Prior providers detached.");

    composition_.SetProviders(new_lifecycle, new_sessions, new_optional_counters);
    return Start(required_mandatory_mask, now_ns);
}

}  // namespace single_window::bootstrap::host
