#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "Runtime/Core/Diagnostics/CounterSample.h"
#include "Runtime/Core/Diagnostics/FrameBoundary.h"
#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

namespace single_window::core::diagnostics {

// Functional capabilities required by the host boundary and optional diagnostics.
// Mandatory capabilities block startup when absent; optional counters degrade
// cleanly to CounterAvailability::Unavailable without blocking startup.
enum class CapabilityId : std::uint32_t {
    MainThreadIdentity = 1u << 0,
    StableFrameBoundary = 1u << 1,
    HostShutdownHook = 1u << 2,
    SessionFactory = 1u << 3,
    SessionTeardown = 1u << 4,
    ExclusiveOwnerBinding = 1u << 5,
    // Read-only observation of an existing session's handles without creation/teardown control.
    SessionObservation = 1u << 6,
    // Isolated secondary compositor lifecycle, launcher auth routing, and static UI/options isolation.
    SecondaryCompositorIsolation = 1u << 7,
    // Optional diagnostic counters:
    ProfilerRecorderCounters = 1u << 16,
    PresentMonDisplay = 1u << 17,
    GpuMemoryCounters = 1u << 18,
    ProcessMemoryCounters = 1u << 19,
};

constexpr std::uint32_t kSessionControlCapabilitiesMask =
    static_cast<std::uint32_t>(CapabilityId::MainThreadIdentity) |
    static_cast<std::uint32_t>(CapabilityId::StableFrameBoundary) |
    static_cast<std::uint32_t>(CapabilityId::HostShutdownHook) |
    static_cast<std::uint32_t>(CapabilityId::SessionFactory) |
    static_cast<std::uint32_t>(CapabilityId::SessionTeardown) |
    static_cast<std::uint32_t>(CapabilityId::ExclusiveOwnerBinding);

constexpr std::uint32_t kSessionObservationCapabilitiesMask =
    static_cast<std::uint32_t>(CapabilityId::MainThreadIdentity) |
    static_cast<std::uint32_t>(CapabilityId::StableFrameBoundary) |
    static_cast<std::uint32_t>(CapabilityId::HostShutdownHook) |
    static_cast<std::uint32_t>(CapabilityId::SessionObservation) |
    static_cast<std::uint32_t>(CapabilityId::ExclusiveOwnerBinding);

enum class MainThreadIdentityStatus : std::uint8_t {
    Unverified = 0,
    Verified = 1,
    ConflictDetected = 2,
};

// Distinguishes simple single-thread consistency from independent confirmation
// queried directly from the host engine runtime (for example, the engine's own
// synchronization context main-thread identifier).
enum class MainThreadProofSource : std::uint8_t {
    None = 0,
    OwnerThreadConsistency = 1,
    HostEngineReference = 2,
};

constexpr std::uint32_t kOptionalCountersMask =
    static_cast<std::uint32_t>(CapabilityId::ProfilerRecorderCounters) |
    static_cast<std::uint32_t>(CapabilityId::PresentMonDisplay) |
    static_cast<std::uint32_t>(CapabilityId::GpuMemoryCounters) |
    static_cast<std::uint32_t>(CapabilityId::ProcessMemoryCounters);

constexpr bool HasCapability(std::uint32_t mask, CapabilityId cap) noexcept {
    return (mask & static_cast<std::uint32_t>(cap)) != 0;
}

// Provider-agnostic startup readiness outcomes. Provider-specific failure details
// (for example, external build verification in an adapter) stay inside detail text
// and adapter-local status types.
enum class ReadinessReason : std::uint8_t {
    Admitted = 0,
    ProviderUnavailable = 1,
    MissingMandatoryCapability = 2,
    CompatibilityRejected = 3,
    InvalidConfiguration = 4,
    AmbiguousConfiguration = 5,
    HostShuttingDown = 6,
    AlreadyStarted = 7,
    RegistrationFailed = 8,
};

struct CapabilityCheckResult {
    bool precheck_admitted = false;
    // Static readiness checks alone never prove in-game playability.
    bool runtime_playability_verified = false;
    ReadinessReason reason = ReadinessReason::ProviderUnavailable;
    std::string detail{};
    // Capabilities declared as supported by the host configuration.
    std::uint32_t declared_mask = 0;
    // Capabilities backed by verified static requirements/bindings.
    std::uint32_t static_compatible_mask = 0;
    // Capabilities operationally backed by live runtime providers.
    std::uint32_t available_mask = 0;
    std::uint32_t missing_mandatory_mask = 0;
    std::uint32_t unavailable_optional_mask = 0;
};

struct AuditEntry {
    std::uint64_t timestamp_ns = 0;
    sessions::HostIncarnation host{};
    std::optional<sessions::SessionKey> session{};
    std::string action{};
    std::string detail{};
};

// Opaque handles representing external services bound to a session.
// Core never observes raw engine or client object pointers.
struct SessionServiceHandles {
    std::uint64_t connection_handle = 0;
    std::uint64_t event_bus_handle = 0;
    std::uint64_t mutable_registry_handle = 0;
    std::uint64_t options_store_handle = 0;
    std::vector<std::uint64_t> immutable_resource_handles{};
};

struct SessionEndpointOpenRequest {
    sessions::OwnerTag owner{};
    SessionServiceHandles handles{};
    // Optional diagnostic deadline for asynchronous obligation teardown (manual clock).
    std::uint64_t release_deadline = 0;
};

enum class EndpointOpenStatus : std::uint8_t {
    Published = 0,
    PrecheckRejected = 1,
    DuplicateOrBlockedOwner = 2,
    SharedMutableServiceRejected = 3,
    AcquisitionFailedRolledBack = 4,
    ClosedSynchronouslyDuringOpen = 5,
    HostShuttingDown = 6,
    ProviderUnavailable = 7,
    WrongThread = 8,
};

struct SessionEndpointOpenResult {
    EndpointOpenStatus status = EndpointOpenStatus::ProviderUnavailable;
    sessions::SessionKey key{};
    std::string detail{};

    constexpr bool Published() const noexcept { return status == EndpointOpenStatus::Published; }
};

using FramePassCallback = std::function<void(const FrameObservationInput&)>;
using HostShutdownCallback = std::function<void()>;

// Provider-agnostic lifecycle boundary contract implemented by Adapters/Lifecycle/<provider>/.
class IHostLifecycleProvider {
public:
    virtual ~IHostLifecycleProvider() = default;

    virtual std::string ProviderRevision() const = 0;
    virtual std::uint32_t AvailableCapabilitiesMask() const noexcept = 0;

    // Evaluates whether this lifecycle provider is ready to serve the requested
    // mandatory capabilities. Any build-specific compatibility check stays internal
    // to the concrete adapter and is surfaced only via CapabilityCheckResult.
    virtual CapabilityCheckResult CheckReadiness(
        std::uint32_t required_mandatory_mask) const = 0;

    virtual bool RegisterHost(
        sessions::HostIncarnation host,
        FramePassCallback on_frame_pass,
        HostShutdownCallback on_shutdown) = 0;
    virtual bool UnregisterHost(sessions::HostIncarnation host) = 0;
    virtual bool IsRegistered() const noexcept = 0;
    virtual bool IsOnMainThread() const noexcept = 0;
    // Constructor-thread affinity is not proof of engine main-thread identity.
    // Remains Unverified until confirmed by live engine execution.
    virtual MainThreadIdentityStatus MainThreadStatus() const noexcept {
        return MainThreadIdentityStatus::Unverified;
    }
    virtual MainThreadProofSource MainThreadProof() const noexcept {
        return MainThreadProofSource::None;
    }
};

// Provider-agnostic session endpoint contract implemented by Adapters/Sessions/<provider>/.
class ISessionEndpointProvider {
public:
    virtual ~ISessionEndpointProvider() = default;

    virtual std::string ProviderRevision() const = 0;
    virtual std::uint32_t AvailableCapabilitiesMask() const noexcept = 0;

    virtual SessionEndpointOpenResult OpenSession(
        sessions::SessionRegistry& registry,
        events::SessionMailbox& mailbox,
        const SessionEndpointOpenRequest& request) = 0;

    virtual sessions::CloseStatus CloseSession(
        sessions::SessionRegistry& registry,
        events::SessionMailbox& mailbox,
        sessions::SessionKey key) = 0;

    virtual bool IsSessionBound(sessions::SessionKey key) const noexcept = 0;
    virtual std::size_t ActiveBoundCount() const noexcept = 0;
    virtual std::size_t ImmutableLeaseCount(std::uint64_t resource_handle) const noexcept = 0;
};

// Optional diagnostic counter provider. If absent or unavailable, startup still
// succeeds and sampled counters are reported as CounterAvailability::Unavailable.
// Sample receives the bitmask of validated operational counters that may be collected.
class ICounterProvider {
public:
    virtual ~ICounterProvider() = default;

    virtual std::uint32_t SupportedCounterCapabilitiesMask() const noexcept = 0;
    virtual std::vector<CounterSample> Sample(
        std::uint64_t timestamp_ns,
        std::uint32_t enabled_counter_mask) = 0;
    virtual void Release() = 0;
    virtual bool IsReleased() const noexcept = 0;
};

}  // namespace single_window::core::diagnostics
