#include <cstdint>
#include <iostream>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

// Intentionally includes ONLY Core and provider-agnostic Bootstrap host headers.
// Zero headers from Runtime/Adapters/ are included or linked, proving that an
// alternative provider (such as direct C# services in Ankama's source tree) can
// satisfy all functional contracts with zero knowledge of JSON profiles, symbol
// catalogs, SHA-256 digests, client versions, IL2CPP, or GameAssembly.dll.
//
// NOTE: This test double proves architectural decoupling only; it never validates
// real in-game execution.
#include "Runtime/Bootstrap/Host/HostComposition.h"
#include "Runtime/Bootstrap/Host/HostLifetime.h"
#include "Runtime/Core/Diagnostics/CapabilityContract.h"
#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

namespace {

using namespace single_window::bootstrap::host;
using namespace single_window::core::diagnostics;
using namespace single_window::core::events;
using namespace single_window::core::sessions;

int g_failures = 0;

void Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "[FAIL] " << message << "\n";
        ++g_failures;
    }
}

constexpr std::uint32_t kLifecycleMask =
    static_cast<std::uint32_t>(CapabilityId::MainThreadIdentity) |
    static_cast<std::uint32_t>(CapabilityId::StableFrameBoundary) |
    static_cast<std::uint32_t>(CapabilityId::HostShutdownHook);

constexpr std::uint32_t kSessionsMask =
    static_cast<std::uint32_t>(CapabilityId::SessionFactory) |
    static_cast<std::uint32_t>(CapabilityId::SessionTeardown) |
    static_cast<std::uint32_t>(CapabilityId::ExclusiveOwnerBinding);

// Alternative lifecycle provider modeling direct managed-source integration
// without any external profile, binary hash, or symbol catalog.
class DirectSourceLifecycleProvider final : public IHostLifecycleProvider {
public:
    explicit DirectSourceLifecycleProvider(
        std::string revision,
        std::uint32_t capabilities = kLifecycleMask)
        : revision_(std::move(revision)),
          capabilities_(capabilities & kLifecycleMask),
          main_thread_(std::this_thread::get_id()) {}

    std::string ProviderRevision() const override { return revision_; }
    std::uint32_t AvailableCapabilitiesMask() const noexcept override { return capabilities_; }

    CapabilityCheckResult CheckReadiness(std::uint32_t required_mandatory_mask) const override {
        CapabilityCheckResult out{};
        out.runtime_playability_verified = false;
        out.declared_mask = capabilities_;
        out.static_compatible_mask = capabilities_;
        out.available_mask = capabilities_;
        const std::uint32_t req = required_mandatory_mask & kLifecycleMask;
        out.missing_mandatory_mask = req & ~capabilities_;
        out.unavailable_optional_mask = kOptionalCountersMask;
        if (out.missing_mandatory_mask != 0u) {
            out.precheck_admitted = false;
            out.reason = ReadinessReason::MissingMandatoryCapability;
            out.detail = "Direct source lifecycle provider is missing mandatory capability.";
            return out;
        }
        out.precheck_admitted = true;
        out.reason = ReadinessReason::Admitted;
        out.detail = "Direct source lifecycle provider ready.";
        return out;
    }

    bool RegisterHost(
        HostIncarnation host,
        FramePassCallback on_frame_pass,
        HostShutdownCallback on_shutdown) override {
        if (!IsOnMainThread() || !host.IsValid() || registered_) {
            return false;
        }
        registered_ = true;
        active_host_ = host;
        on_frame_pass_ = std::move(on_frame_pass);
        on_shutdown_ = std::move(on_shutdown);
        ++registrations;
        return true;
    }

    bool UnregisterHost(HostIncarnation host) override {
        if (!registered_ || host != active_host_) {
            return false;
        }
        registered_ = false;
        active_host_ = {};
        on_frame_pass_ = nullptr;
        on_shutdown_ = nullptr;
        ++unregistrations;
        return true;
    }

    bool IsRegistered() const noexcept override { return registered_; }
    bool IsOnMainThread() const noexcept override {
        return std::this_thread::get_id() == main_thread_;
    }

    bool EmitFramePass(const FrameObservationInput& input) const {
        if (!registered_ || !on_frame_pass_) {
            return false;
        }
        on_frame_pass_(input);
        return true;
    }

    int registrations = 0;
    int unregistrations = 0;

private:
    std::string revision_{};
    std::uint32_t capabilities_ = 0;
    std::thread::id main_thread_{};
    bool registered_ = false;
    HostIncarnation active_host_{};
    FramePassCallback on_frame_pass_{};
    HostShutdownCallback on_shutdown_{};
};

// Alternative session provider backed directly by in-memory service handles.
class DirectSourceSessionProvider final : public ISessionEndpointProvider {
public:
    explicit DirectSourceSessionProvider(
        std::string revision,
        std::uint32_t capabilities = kSessionsMask)
        : revision_(std::move(revision)), capabilities_(capabilities & kSessionsMask) {}

    std::string ProviderRevision() const override { return revision_; }
    std::uint32_t AvailableCapabilitiesMask() const noexcept override { return capabilities_; }

    SessionEndpointOpenResult OpenSession(
        SessionRegistry& registry,
        SessionMailbox& /*mailbox*/,
        const SessionEndpointOpenRequest& request) override {
        SessionEndpointOpenResult out{};
        if ((capabilities_ & kSessionsMask) != kSessionsMask) {
            out.status = EndpointOpenStatus::PrecheckRejected;
            out.detail = "Missing mandatory session capability.";
            return out;
        }

        const auto open = registry.BeginOpen(request.owner);
        if (!open.Succeeded()) {
            out.status = open.status == OpenStatus::HostShuttingDown
                ? EndpointOpenStatus::HostShuttingDown
                : EndpointOpenStatus::DuplicateOrBlockedOwner;
            out.detail = "Registry refused BeginOpen.";
            return out;
        }

        const SessionKey key = open.key;
        out.key = key;

        ObligationSpec spec{};
        spec.idempotent = true;
        spec.release = [this, key]() {
            bound_sessions_.erase(key);
            ++releases;
            return ReleaseOutcome::Completed;
        };

        const auto acq = registry.AcquireForOpening(
            key,
            [this, key](ObligationId) {
                bound_sessions_.insert(key);
                ++acquisitions;
                return true;
            },
            std::move(spec));
        if (acq != AcquireStatus::Acquired) {
            out.status = EndpointOpenStatus::AcquisitionFailedRolledBack;
            out.detail = "Direct session acquisition failed.";
            return out;
        }

        if (registry.Publish(key) != TransitionStatus::Applied) {
            registry.AbortOpening(key, FaultReason::OpeningFailed);
            out.status = EndpointOpenStatus::ClosedSynchronouslyDuringOpen;
            out.detail = "Failed to publish session.";
            return out;
        }

        out.status = EndpointOpenStatus::Published;
        out.detail = "Direct source session published.";
        return out;
    }

    CloseStatus CloseSession(
        SessionRegistry& registry,
        SessionMailbox& /*mailbox*/,
        SessionKey key) override {
        return registry.Close(key);
    }

    bool IsSessionBound(SessionKey key) const noexcept override {
        return bound_sessions_.find(key) != bound_sessions_.end();
    }

    std::size_t ActiveBoundCount() const noexcept override { return bound_sessions_.size(); }
    std::size_t ImmutableLeaseCount(std::uint64_t) const noexcept override { return 0; }

    int acquisitions = 0;
    int releases = 0;

private:
    std::string revision_{};
    std::uint32_t capabilities_ = 0;
    std::unordered_set<SessionKey, SessionKeyHash> bound_sessions_{};
};

class DirectCounterProvider final : public ICounterProvider {
public:
    explicit DirectCounterProvider(std::uint32_t caps) : caps_(caps) {}

    std::uint32_t SupportedCounterCapabilitiesMask() const noexcept override { return caps_; }
    std::vector<CounterSample> Sample(
        std::uint64_t timestamp_ns,
        std::uint32_t enabled_counter_mask) override {
        if (!HasCapability(enabled_counter_mask, CapabilityId::ProcessMemoryCounters)) {
            return {};
        }
        CounterSample s{};
        s.name = "direct.process.private_bytes";
        s.timestamp_ns = timestamp_ns;
        s.availability = CounterAvailability::Available;
        s.unit = CounterUnit::Bytes;
        s.value = 4096.0;
        return {s};
    }
    void Release() override { released_ = true; }
    bool IsReleased() const noexcept override { return released_; }

private:
    std::uint32_t caps_ = 0;
    bool released_ = false;
};

void TestDirectProviderFullLifecycleWithoutProfiles() {
    HostIncarnationSequence hosts;
    DirectSourceLifecycleProvider lifecycle("direct-csharp-lifecycle-v1");
    DirectSourceSessionProvider sessions("direct-csharp-sessions-v1");

    // Start without optional counters: mandatory capabilities operational, optional unavailable.
    HostComposition comp(*hosts.Next(), &lifecycle, &sessions, nullptr);
    HostLifetime lifetime(comp);

    const auto start = lifetime.Start(kSessionControlCapabilitiesMask, 100);
    Expect(start.precheck_admitted && start.reason == ReadinessReason::Admitted,
           "Direct provider starts without any profile, catalog, or hash input");
    Expect(!start.runtime_playability_verified,
           "Architectural decoupling double never claims runtime playability");
    Expect(start.available_mask == kSessionControlCapabilitiesMask,
           "Operational mask exposes only live mandatory capabilities when no counter provider is attached");
    Expect(start.unavailable_optional_mask == kOptionalCountersMask,
           "All optional counters reported unavailable without counter provider");
    Expect(lifecycle.registrations == 1 && lifecycle.IsRegistered(),
           "Lifecycle provider registered once");

    // Open and close a session through standard Core/Bootstrap contracts.
    SessionEndpointOpenRequest req{};
    req.owner = OwnerTag{42};
    req.handles.connection_handle = 1;
    req.handles.event_bus_handle = 2;
    req.handles.mutable_registry_handle = 3;
    const auto opened = lifetime.OpenSession(req, 200);
    Expect(opened.Published() && sessions.IsSessionBound(opened.key),
           "Direct session provider opens and binds session cleanly");

    // HostComposition wires Worlds + Combat + Mailbox in Bootstrap so transitions publish atomically.
    using single_window::core::events::EntityStamp;
    using single_window::core::worlds::WorldEntity;
    using single_window::core::worlds::WorldMutationStatus;
    Expect(comp.Worlds().BeginMapLoad(opened.key, 50) == WorldMutationStatus::Applied,
           "HostComposition world map load applies");
    Expect(comp.Worlds().ActivateMap(opened.key, 50, 1) == WorldMutationStatus::Applied,
           "HostComposition world map activation applies");
    WorldEntity hero{};
    hero.stamp = EntityStamp{7, 1};
    hero.owner = opened.key;
    hero.cell_id = 10;
    hero.target_cell_id = 10;
    Expect(comp.Worlds().UpsertEntity(opened.key, 1, hero) == WorldMutationStatus::Applied,
           "HostComposition world entity upsert applies");
    Expect(comp.Mailbox().EntityIncarnationOf(opened.key, 7) == std::optional<std::uint64_t>{1},
           "HostComposition publishes entity incarnation to SessionMailbox");
    const auto cbt_rev = comp.Combat().BeginCombat(opened.key);
    Expect(cbt_rev.has_value() && comp.Mailbox().WorldRevisionOf(opened.key)->combat_revision == *cbt_rev,
           "HostComposition publishes combat start revision to SessionMailbox");
    Expect(comp.Worlds().BeginMapLoad(opened.key, 51) == WorldMutationStatus::Applied,
           "HostComposition second map load applies");
    Expect(!comp.Mailbox().EntityIncarnationOf(opened.key, 7).has_value(),
           "HostComposition clears prior map entity incarnations in SessionMailbox");
    Expect(comp.Combat().EndCombat(opened.key, *cbt_rev) &&
               comp.Mailbox().WorldRevisionOf(opened.key)->combat_revision == 0u,
           "HostComposition clears combat revision on EndCombat during map load");

    // Emit two compositor passes on the same frame token -> deduplicated to 1 logical frame.
    FrameObservationInput pass{};
    pass.engine_frame_token = 7;
    pass.timestamp_ns = 1000000;
    pass.visible_view_count = 1;
    pass.scheduled_render_count = 1;
    Expect(lifecycle.EmitFramePass(pass) && lifecycle.EmitFramePass(pass),
           "Direct lifecycle provider forwards compositor passes");
    Expect(comp.FrameTracker().LogicalFrameCount() == 1 &&
               comp.FrameTracker().TotalCompositorPassCount() == 2,
           "FrameBoundaryTracker deduplicates passes identically with alternative provider");

    Expect(lifetime.CloseSession(opened.key, 300) == CloseStatus::ClosedPhysically,
           "Direct session closes physically");
    Expect(sessions.acquisitions == 1 && sessions.releases == 1 && sessions.ActiveBoundCount() == 0,
           "Direct session releases obligations exactly once");

    // Replace with live optional counter provider -> optional counter becomes operationally available.
    DirectSourceLifecycleProvider lifecycle_v2("direct-csharp-lifecycle-v2");
    DirectCounterProvider counters(static_cast<std::uint32_t>(CapabilityId::ProcessMemoryCounters));
    const auto rep = lifetime.ReplaceProviders(&lifecycle_v2, &sessions, &counters, kSessionControlCapabilitiesMask, 400);
    Expect(rep.precheck_admitted &&
               HasCapability(rep.available_mask, CapabilityId::ProcessMemoryCounters) &&
               !HasCapability(rep.available_mask, CapabilityId::ProfilerRecorderCounters),
           "Live optional counter provider exposes only its supported counter operationally");

    lifetime.BeginShutdown(500);
    Expect(lifecycle.unregistrations == 1 && lifecycle_v2.unregistrations == 1 &&
               counters.IsReleased() && lifetime.CanCompleteShutdown(),
           "Ordered shutdown releases alternative providers cleanly");
}

void TestDirectProviderMissingMandatoryCapabilityRejected() {
    HostIncarnationSequence hosts;
    DirectSourceLifecycleProvider degraded(
        "direct-csharp-degraded",
        kLifecycleMask & ~static_cast<std::uint32_t>(CapabilityId::StableFrameBoundary));
    DirectSourceSessionProvider sessions("direct-csharp-sessions-v1");

    HostComposition comp(*hosts.Next(), &degraded, &sessions, nullptr);
    HostLifetime lifetime(comp);

    const auto start = lifetime.Start(kSessionControlCapabilitiesMask, 10);
    Expect(!start.precheck_admitted &&
               start.reason == ReadinessReason::MissingMandatoryCapability &&
               HasCapability(start.missing_mandatory_mask, CapabilityId::StableFrameBoundary),
           "Alternative provider missing mandatory capability is rejected cleanly");
    Expect(degraded.registrations == 0 && !degraded.IsRegistered(),
           "Degraded alternative provider is never registered");
}

}  // namespace

int main() {
    TestDirectProviderFullLifecycleWithoutProfiles();
    TestDirectProviderMissingMandatoryCapabilityRejected();

    if (g_failures > 0) {
        std::cerr << "Provider replaceability tests FAILED with " << g_failures << " failure(s).\n";
        return 1;
    }
    std::cout << "PASS: Provider replaceability tests passed (Core + HostLifetime work with zero Dofus/profile/catalog/hash adapters).\n";
    return 0;
}
