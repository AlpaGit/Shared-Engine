#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "Runtime/Adapters/Sessions/Dofus/OwnerBinding.h"
#include "Runtime/Core/Diagnostics/CapabilityContract.h"
#include "Runtime/Core/Sessions/SessionLifetime.h"

namespace single_window::adapters::sessions::dofus {

// Low-level Dofus session hooks confined strictly to Runtime/Adapters/Sessions/Dofus/.
// Each acquire hook is invoked ONLY AFTER its inverse release obligation has been
// reserved in SessionRegistry.
struct DofusSessionHooks {
    std::uint32_t MissingControlCapabilities() const noexcept;

    // Transfer a new or explicitly delegated session to this key. An empty result
    // leaves ownership with the caller. Only the factory can supply service identities.
    std::function<std::optional<core::diagnostics::SessionServiceHandles>(
        core::sessions::SessionKey, core::sessions::ObligationId,
        const core::diagnostics::SessionEndpointOpenRequest&)> open_session{};
    std::function<bool(core::sessions::SessionKey, const core::diagnostics::SessionServiceHandles&)>
        confirm_ready{};
    // On rollback return only the provisional delegation. A rejected alias
    // must never retire another owner's session. Pending uses the opening ID.
    std::function<core::sessions::ReleaseOutcome(core::sessions::SessionKey, bool published)> close_session{};

    // Returns true if the step succeeded. Receives (SessionKey, ObligationId, handle).
    std::function<bool(core::sessions::SessionKey, core::sessions::ObligationId, std::uint64_t)>
        acquire_connection{};
    std::function<core::sessions::ReleaseOutcome(core::sessions::SessionKey, std::uint64_t)>
        release_connection{};

    std::function<bool(core::sessions::SessionKey, core::sessions::ObligationId, std::uint64_t)>
        subscribe_event_bus{};
    std::function<core::sessions::ReleaseOutcome(core::sessions::SessionKey, std::uint64_t)>
        unsubscribe_event_bus{};

    std::function<bool(core::sessions::SessionKey, core::sessions::ObligationId, std::uint64_t)>
        attach_mutable_registry{};
    std::function<core::sessions::ReleaseOutcome(core::sessions::SessionKey, std::uint64_t)>
        detach_mutable_registry{};

    // The Boolean permits saving only a published generation. A rollback must
    // discard its temporary changes without overwriting persisted options.
    std::function<bool(core::sessions::SessionKey, core::sessions::ObligationId, std::uint64_t)>
        acquire_options{};
    std::function<core::sessions::ReleaseOutcome(core::sessions::SessionKey, std::uint64_t, bool)>
        release_options{};

    std::function<bool(core::sessions::SessionKey, core::sessions::ObligationId, std::uint64_t)>
        acquire_immutable_resource{};
    std::function<core::sessions::ReleaseOutcome(core::sessions::SessionKey, std::uint64_t)>
        release_immutable_resource{};
};

struct SessionEndpointConfig {
    // Populated explicitly from the validated compatibility profile (never hardcoded).
    std::string provider_revision{};
    std::uint32_t available_capabilities_mask = 0;
    DofusSessionHooks hooks{};
    std::function<OwnedSessionObjects(const core::sessions::SessionRegistry&, core::sessions::SessionKey,
        core::sessions::OwnerTag, const core::diagnostics::SessionServiceHandles&)> resolve_objects{};
};

// Dofus session endpoint adapter implementing ISessionEndpointProvider.
// Translates external session open/subscribe/close operations into Core
// SessionRegistry reservations, LIFO rollback on partial failure, exclusive
// OwnerBinding (retained until confirmed physical release), and explicit
// SessionKey-addressed event delivery.
class SessionEndpoint final : public core::diagnostics::ISessionEndpointProvider,
                              private core::sessions::ISessionCloseParticipant {
public:
    explicit SessionEndpoint(SessionEndpointConfig config);
    ~SessionEndpoint() override;

    SessionEndpoint(const SessionEndpoint&) = delete;
    SessionEndpoint& operator=(const SessionEndpoint&) = delete;

    std::string ProviderRevision() const override { return config_.provider_revision; }
    std::uint32_t AvailableCapabilitiesMask() const noexcept override {
        return effective_capabilities_mask_;
    }

    core::diagnostics::SessionEndpointOpenResult OpenSession(
        core::sessions::SessionRegistry& registry,
        core::events::SessionMailbox& mailbox,
        const core::diagnostics::SessionEndpointOpenRequest& request) override;

    core::sessions::CloseStatus CloseSession(
        core::sessions::SessionRegistry& registry,
        core::events::SessionMailbox& mailbox,
        core::sessions::SessionKey key) override;

    bool IsSessionBound(core::sessions::SessionKey key) const noexcept override {
        return binding_table_.IsBound(key);
    }

    std::size_t ActiveBoundCount() const noexcept override {
        return binding_table_.ActiveBoundCount();
    }

    std::size_t ImmutableLeaseCount(std::uint64_t resource_handle) const noexcept override {
        return binding_table_.ImmutableLeaseCount(resource_handle);
    }

    // Forwards an external event already tagged with its originating SessionKey
    // into SessionMailbox (never falls back to any global/current session).
    core::events::EnqueueResult ForwardEvent(
        core::events::SessionMailbox& mailbox,
        core::events::EventEnvelope envelope) const;

private:
    // ISessionCloseParticipant: keeps mutable handle exclusivity locked until
    // SessionRegistry confirms full physical closure (zero releasing/failed/expired obligations).
    void OnSessionClosing(core::sessions::SessionKey /*key*/) override {}
    void OnHostShutdown() override {}
    bool HasPendingWork(core::sessions::SessionKey /*key*/) const noexcept override { return false; }
    bool HasAnyPendingWork() const noexcept override { return false; }
    void OnSessionPhysicallyClosed(core::sessions::SessionKey key) override;
    void OnRegistryDestroyed(core::sessions::SessionRegistry* registry) noexcept override;

    void EnsureAttached(core::sessions::SessionRegistry& registry);

    SessionEndpointConfig config_{};
    std::uint32_t effective_capabilities_mask_ = 0;
    OwnerBindingTable binding_table_{};
    std::vector<core::sessions::SessionRegistry*> attached_registries_{};
};

}  // namespace single_window::adapters::sessions::dofus
