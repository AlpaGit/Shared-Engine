#include "Runtime/Bootstrap/Host/HostComposition.h"

namespace single_window::bootstrap::host {

HostComposition::HostComposition(
    core::sessions::HostIncarnation incarnation,
    core::diagnostics::IHostLifecycleProvider* lifecycle_provider,
    core::diagnostics::ISessionEndpointProvider* session_provider,
    core::diagnostics::ICounterProvider* optional_counter_provider,
    HostWiringConfig config)
    : registry_(incarnation, config.registry_config),
      mailbox_(registry_, config.mailbox_config),
      worlds_(registry_, config.physics_config, &mailbox_),
      combat_(registry_, &worlds_, &mailbox_, config.combat_config),
      tracker_(incarnation, config.tracker_config),
      lifecycle_provider_(lifecycle_provider),
      session_provider_(session_provider),
      optional_counter_provider_(optional_counter_provider),
      coordinator_(registry_, mailbox_, tracker_, optional_counter_provider_, config.frame_config) {
    if (config.asset_provider) {
        assets_ = std::make_unique<shared_assets::loading::SharedAssetHost>(
            registry_, *config.asset_provider, &mailbox_, config.asset_config);
    }
    tracker_.AttachToRegistry(registry_);
}

void HostComposition::SetProviders(
    core::diagnostics::IHostLifecycleProvider* lifecycle_provider,
    core::diagnostics::ISessionEndpointProvider* session_provider,
    core::diagnostics::ICounterProvider* optional_counter_provider) noexcept {
    lifecycle_provider_ = lifecycle_provider;
    session_provider_ = session_provider;
    optional_counter_provider_ = optional_counter_provider;
    coordinator_.SetOptionalCounterProvider(optional_counter_provider_);
    coordinator_.SetEnabledCounterCapabilitiesMask(0u);
}

}  // namespace single_window::bootstrap::host
