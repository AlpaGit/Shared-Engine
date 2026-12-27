#pragma once

#include <memory>

#include "Runtime/Bootstrap/Frame/FrameCoordinator.h"
#include "Runtime/Core/Combat/SequenceProgress.h"
#include "Runtime/Core/Diagnostics/CapabilityContract.h"
#include "Runtime/Core/Diagnostics/FrameBoundary.h"
#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"
#include "Runtime/Core/Worlds/WorldState.h"
#include "Runtime/SharedAssets/Loading/SharedLoad.h"

namespace single_window::bootstrap::host {

struct HostWiringConfig {
    core::sessions::SessionRegistryConfig registry_config{};
    core::events::SessionMailboxConfig mailbox_config{};
    core::worlds::PhysicsStepConfig physics_config{};
    core::combat::CombatTrackerConfig combat_config{};
    core::diagnostics::FrameTrackerConfig tracker_config{};
    frame::FrameCoordinatorConfig frame_config{};
    // The provider outlives the host, including outstanding release callbacks.
    shared_assets::loading::IAssetProvider* asset_provider = nullptr;
    shared_assets::loading::SharedAssetHostConfig asset_config{};
};

// Explicit dependency wiring container for a single host incarnation.
// Contains zero business rules and zero global service locators.
class HostComposition {
public:
    HostComposition(
        core::sessions::HostIncarnation incarnation,
        core::diagnostics::IHostLifecycleProvider* lifecycle_provider,
        core::diagnostics::ISessionEndpointProvider* session_provider,
        core::diagnostics::ICounterProvider* optional_counter_provider,
        HostWiringConfig config = {});

    HostComposition(const HostComposition&) = delete;
    HostComposition& operator=(const HostComposition&) = delete;

    core::sessions::HostIncarnation Incarnation() const noexcept { return registry_.Host(); }

    core::sessions::SessionRegistry& Registry() noexcept { return registry_; }
    const core::sessions::SessionRegistry& Registry() const noexcept { return registry_; }

    core::events::SessionMailbox& Mailbox() noexcept { return mailbox_; }
    const core::events::SessionMailbox& Mailbox() const noexcept { return mailbox_; }

    core::worlds::WorldRegistry& Worlds() noexcept { return worlds_; }
    const core::worlds::WorldRegistry& Worlds() const noexcept { return worlds_; }

    core::combat::CombatSequenceTracker& Combat() noexcept { return combat_; }
    const core::combat::CombatSequenceTracker& Combat() const noexcept { return combat_; }

    shared_assets::loading::SharedAssetHost* Assets() noexcept { return assets_.get(); }
    const shared_assets::loading::SharedAssetHost* Assets() const noexcept { return assets_.get(); }

    core::diagnostics::FrameBoundaryTracker& FrameTracker() noexcept { return tracker_; }
    const core::diagnostics::FrameBoundaryTracker& FrameTracker() const noexcept { return tracker_; }

    frame::FrameCoordinator& FrameCoordinator() noexcept { return coordinator_; }
    const frame::FrameCoordinator& FrameCoordinator() const noexcept { return coordinator_; }

    core::diagnostics::IHostLifecycleProvider* LifecycleProvider() const noexcept {
        return lifecycle_provider_;
    }
    core::diagnostics::ISessionEndpointProvider* SessionProvider() const noexcept {
        return session_provider_;
    }
    core::diagnostics::ICounterProvider* OptionalCounterProvider() const noexcept {
        return optional_counter_provider_;
    }

    void SetProviders(
        core::diagnostics::IHostLifecycleProvider* lifecycle_provider,
        core::diagnostics::ISessionEndpointProvider* session_provider,
        core::diagnostics::ICounterProvider* optional_counter_provider) noexcept;

private:
    core::sessions::SessionRegistry registry_;
    core::events::SessionMailbox mailbox_;
    core::worlds::WorldRegistry worlds_;
    core::combat::CombatSequenceTracker combat_;
    std::unique_ptr<shared_assets::loading::SharedAssetHost> assets_;
    core::diagnostics::FrameBoundaryTracker tracker_;
    core::diagnostics::IHostLifecycleProvider* lifecycle_provider_ = nullptr;
    core::diagnostics::ISessionEndpointProvider* session_provider_ = nullptr;
    core::diagnostics::ICounterProvider* optional_counter_provider_ = nullptr;
    frame::FrameCoordinator coordinator_;
};

}  // namespace single_window::bootstrap::host
