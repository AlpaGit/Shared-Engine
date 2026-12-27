#pragma once

#include <cstdint>
#include <vector>

#include "Runtime/Bootstrap/Host/HostComposition.h"
#include "Runtime/Core/Diagnostics/CapabilityContract.h"

namespace single_window::bootstrap::host {

// Coordinates startup readiness checks, provider registration, session open/close
// accounting, ordered host shutdown, and provider replacement for one host incarnation.
// Independent of any external profile, binary hash, or symbol catalog mechanism.
class HostLifetime {
public:
    explicit HostLifetime(HostComposition& composition) noexcept;
    ~HostLifetime();

    HostLifetime(const HostLifetime&) = delete;
    HostLifetime& operator=(const HostLifetime&) = delete;

    // Runs provider readiness and capability checks before registering lifecycle hooks.
    // Missing optional counters never block startup.
    core::diagnostics::CapabilityCheckResult Start(
        std::uint32_t required_mandatory_mask = core::diagnostics::kSessionControlCapabilitiesMask,
        std::uint64_t now_ns = 0);

    core::diagnostics::SessionEndpointOpenResult OpenSession(
        const core::diagnostics::SessionEndpointOpenRequest& request,
        std::uint64_t now_ns = 0);

    core::sessions::CloseStatus CloseSession(
        core::sessions::SessionKey key,
        std::uint64_t now_ns = 0);

    core::sessions::TransitionStatus FinishRelease(
        core::sessions::SessionKey key, core::sessions::ObligationId obligation, bool succeeded);
    core::sessions::TransitionStatus RetryFailedRelease(
        core::sessions::SessionKey key, core::sessions::ObligationId obligation);

    // Ordered host shutdown: close sessions & drain -> release optional counters ->
    // unregister lifecycle boundary -> stop frame tracker.
    void BeginShutdown(std::uint64_t now_ns = 0);

    std::size_t ExpireDeadlines(std::uint64_t now_ns);

    // Closes/unregisters current providers, installs replacements, and re-runs
    // the full readiness check before admitting any new work.
    core::diagnostics::CapabilityCheckResult ReplaceProviders(
        core::diagnostics::IHostLifecycleProvider* new_lifecycle,
        core::diagnostics::ISessionEndpointProvider* new_sessions,
        core::diagnostics::ICounterProvider* new_optional_counters,
        std::uint32_t required_mandatory_mask = core::diagnostics::kSessionControlCapabilitiesMask,
        std::uint64_t now_ns = 0);

    bool IsStarted() const noexcept { return started_; }
    bool IsShuttingDown() const noexcept { return composition_.Registry().IsShuttingDown(); }
    bool CanCompleteShutdown() const noexcept {
        return active_session_calls_ == 0 && composition_.Registry().CanCompleteHostShutdown();
    }
    bool HasIncompleteShutdown() const noexcept {
        return composition_.Registry().HasIncompleteShutdown();
    }

    const core::diagnostics::CapabilityCheckResult& LastPrecheck() const noexcept {
        return last_precheck_;
    }

    const std::vector<core::diagnostics::AuditEntry>& AuditLog() const noexcept {
        return audit_log_;
    }

private:
    void AppendAudit(
        std::uint64_t timestamp_ns,
        std::optional<core::sessions::SessionKey> session,
        std::string action,
        std::string detail);

    HostComposition& composition_;
    std::size_t active_session_calls_ = 0;
    bool started_ = false;
    core::diagnostics::CapabilityCheckResult last_precheck_{};
    std::vector<core::diagnostics::AuditEntry> audit_log_{};
};

}  // namespace single_window::bootstrap::host
