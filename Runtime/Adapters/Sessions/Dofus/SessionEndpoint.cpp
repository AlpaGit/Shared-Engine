#include "Runtime/Adapters/Sessions/Dofus/SessionEndpoint.h"

#include <algorithm>
#include <utility>

namespace single_window::adapters::sessions::dofus {

std::uint32_t DofusSessionHooks::MissingControlCapabilities() const noexcept {
    using core::diagnostics::CapabilityId;

    std::uint32_t mask = 0;
    if (!open_session || !confirm_ready || !acquire_connection || !attach_mutable_registry || !subscribe_event_bus ||
        !acquire_options) {
        mask |= static_cast<std::uint32_t>(CapabilityId::SessionFactory);
    }
    if (!close_session || !release_connection || !detach_mutable_registry || !unsubscribe_event_bus ||
        !release_options) {
        mask |= static_cast<std::uint32_t>(CapabilityId::SessionTeardown);
    }

    return mask;
}

namespace {

bool HasAnyNonZeroHandle(const std::vector<std::uint64_t>& handles) noexcept {
    for (std::uint64_t h : handles) {
        if (h != 0) {
            return true;
        }
    }
    return false;
}

}  // namespace

SessionEndpoint::SessionEndpoint(SessionEndpointConfig config)
    : config_(std::move(config)),
      effective_capabilities_mask_(config_.available_capabilities_mask & ~config_.hooks.MissingControlCapabilities()) {}

SessionEndpoint::~SessionEndpoint() {
    const std::vector<core::sessions::SessionRegistry*> registries = attached_registries_;
    attached_registries_.clear();
    for (core::sessions::SessionRegistry* registry : registries) {
        if (registry != nullptr) {
            registry->DetachCloseParticipant(this);
        }
    }
}

void SessionEndpoint::EnsureAttached(core::sessions::SessionRegistry& registry) {
    if (std::find(attached_registries_.begin(), attached_registries_.end(), &registry) !=
        attached_registries_.end()) {
        return;
    }
    if (registry.AttachCloseParticipant(this)) {
        attached_registries_.push_back(&registry);
    }
}

void SessionEndpoint::OnSessionPhysicallyClosed(core::sessions::SessionKey key) {
    // Release exclusive mutable ownership and immutable leases ONLY once
    // SessionRegistry confirms physical closure (zero Releasing/Failed/Expired
    // obligations and zero pending mailbox work).
    binding_table_.Unbind(key);
}

void SessionEndpoint::OnRegistryDestroyed(core::sessions::SessionRegistry* registry) noexcept {
    const auto it = std::find(attached_registries_.begin(), attached_registries_.end(), registry);
    if (it != attached_registries_.end()) {
        attached_registries_.erase(it);
    }
}

core::diagnostics::SessionEndpointOpenResult SessionEndpoint::OpenSession(
    core::sessions::SessionRegistry& registry,
    core::events::SessionMailbox& /*mailbox*/,
    const core::diagnostics::SessionEndpointOpenRequest& request) {
    using core::diagnostics::CapabilityId;
    using core::diagnostics::EndpointOpenStatus;
    using core::diagnostics::SessionEndpointOpenResult;
    using core::sessions::AcquireStatus;
    using core::sessions::ObligationId;
    using core::sessions::ObligationSpec;
    using core::sessions::OpenStatus;
    using core::sessions::ReleaseOutcome;
    using core::sessions::TransitionStatus;

    SessionEndpointOpenResult out{};

    if (!registry.IsOnOwnerThread()) {
        out.status = EndpointOpenStatus::WrongThread;
        out.detail = "SessionEndpoint::OpenSession must execute on the host owner thread.";
        return out;
    }

    const std::uint32_t required_session_caps =
        static_cast<std::uint32_t>(CapabilityId::SessionFactory) |
        static_cast<std::uint32_t>(CapabilityId::SessionTeardown) |
        static_cast<std::uint32_t>(CapabilityId::ExclusiveOwnerBinding);
    if ((effective_capabilities_mask_ & required_session_caps) != required_session_caps) {
        out.status = EndpointOpenStatus::PrecheckRejected;
        out.detail = "SessionEndpoint missing mandatory session capability or hook implementation.";
        return out;
    }

    if (HasAnyNonZeroHandle(request.handles.immutable_resource_handles) &&
        (!config_.hooks.acquire_immutable_resource || !config_.hooks.release_immutable_resource)) {
        out.status = EndpointOpenStatus::PrecheckRejected;
        out.detail = "Immutable resource handles requested without acquire/release hook bindings.";
        return out;
    }

    EnsureAttached(registry);

    const auto open_res = registry.BeginOpen(request.owner);
    if (!open_res.Succeeded()) {
        if (open_res.status == OpenStatus::HostShuttingDown) {
            out.status = EndpointOpenStatus::HostShuttingDown;
            out.detail = "Host is shutting down; new session openings are refused.";
        } else if (open_res.status == OpenStatus::WrongThread) {
            out.status = EndpointOpenStatus::WrongThread;
            out.detail = "BeginOpen called off owner thread.";
        } else {
            out.status = EndpointOpenStatus::DuplicateOrBlockedOwner;
            out.detail = "Owner already active or blocked pending physical closure.";
        }
        return out;
    }

    const core::sessions::SessionKey key = open_res.key;
    out.key = key;

    // Helper mapping AcquireForOpening outcomes into explicit endpoint failures.
    auto run_step = [&](const std::function<bool(ObligationId)>& acquire_fn,
                        ObligationSpec spec,
                        const char* step_name) -> bool {
        const AcquireStatus st = registry.AcquireForOpening(key, acquire_fn, std::move(spec));
        if (st == AcquireStatus::Acquired) {
            return true;
        }
        if (st == AcquireStatus::AcquiredThenReleasedOnClose) {
            out.status = EndpointOpenStatus::ClosedSynchronouslyDuringOpen;
            out.detail = std::string("Session closed synchronously during ") + step_name + ".";
            return false;
        }
        // Reservation exhaustion occurs before AcquireForOpening can roll back.
        if (registry.StateOf(key) == core::sessions::SessionState::Opening) {
            registry.AbortOpening(key);
        }
        out.status = EndpointOpenStatus::AcquisitionFailedRolledBack;
        out.detail = std::string("Acquisition failed during ") + step_name + "; rolled back.";
        return false;
    };

    // Reserve the session itself first so even immediate shutdown retires an
    // accepted transfer. Service cleanup runs before the final close request.
    std::optional<core::diagnostics::SessionServiceHandles> owned;
    ObligationSpec session{};
    session.release_deadline = request.release_deadline;
    session.release = [this, key]() { return config_.hooks.close_session(key, binding_table_.WasPublished(key)); };
    if (!run_step([&](ObligationId id) {
            owned = config_.hooks.open_session(key, id, request);
            return owned.has_value();
        }, std::move(session), "session open")) {
        return out;
    }

    const auto& handles = *owned;
    if (HasAnyNonZeroHandle(handles.immutable_resource_handles) &&
        (!config_.hooks.acquire_immutable_resource || !config_.hooks.release_immutable_resource)) {
        registry.AbortOpening(key);
        out.status = EndpointOpenStatus::AcquisitionFailedRolledBack;
        out.detail = "Factory returned unsupported immutable leases.";
        return out;
    }
    // Reject a foreign delegation before touching any of its services.
    OwnedSessionObjects objects{};
    if (config_.resolve_objects) {
        try {
            objects = config_.resolve_objects(registry, key, request.owner, handles);
        } catch (...) {
            objects = {};
        }
        if (registry.StateOf(key) != core::sessions::SessionState::Opening) {
            out.status = EndpointOpenStatus::ClosedSynchronouslyDuringOpen;
            out.detail = "Session closed during ownership verification.";
            return out;
        }
        if (!objects.lease) {
            registry.AbortOpening(key);
            out.status = EndpointOpenStatus::AcquisitionFailedRolledBack;
            out.detail = "Missing or inconsistent client delegation.";
            return out;
        }
    }
    const auto bind_status = binding_table_.Bind(key, handles, objects);
    if (bind_status != BindingStatus::Bound) {
        registry.AbortOpening(key);
        if (bind_status == BindingStatus::SharedMutableHandleConflict) {
            out.status = EndpointOpenStatus::SharedMutableServiceRejected;
            out.detail = "Mutable client service handle already owned or awaiting physical release.";
        } else {
            out.status = EndpointOpenStatus::AcquisitionFailedRolledBack;
            out.detail = "Invalid or missing mutable client service handles.";
        }
        return out;
    }

    {
        const std::uint64_t handle = handles.connection_handle;
        ObligationSpec spec{};
        spec.idempotent = true;
        spec.release_deadline = request.release_deadline;
        spec.release = [this, key, handle]() -> ReleaseOutcome {
            return config_.hooks.release_connection(key, handle);
        };
        if (!run_step(
                [&](ObligationId oid) {
                    return config_.hooks.acquire_connection(key, oid, handle);
                },
                std::move(spec),
                "connection acquisition")) {
            return out;
        }
    }

    {
        const std::uint64_t handle = handles.mutable_registry_handle;
        ObligationSpec spec{};
        spec.idempotent = true;
        spec.release_deadline = request.release_deadline;
        spec.release = [this, key, handle]() -> ReleaseOutcome {
            return config_.hooks.detach_mutable_registry(key, handle);
        };
        if (!run_step(
                [&](ObligationId oid) {
                    return config_.hooks.attach_mutable_registry(key, oid, handle);
                },
                std::move(spec),
                "mutable registry attachment")) {
            return out;
        }
    }

    {
        const std::uint64_t handle = handles.event_bus_handle;
        ObligationSpec spec{};
        spec.idempotent = true;
        spec.release_deadline = request.release_deadline;
        spec.release = [this, key, handle]() -> ReleaseOutcome {
            return config_.hooks.unsubscribe_event_bus(key, handle);
        };
        if (!run_step(
                [&](ObligationId oid) {
                    return config_.hooks.subscribe_event_bus(key, oid, handle);
                },
                std::move(spec),
                "event bus subscription")) {
            return out;
        }
    }

    for (std::uint64_t imm_handle : handles.immutable_resource_handles) {
        if (imm_handle == 0) {
            continue;
        }
        ObligationSpec spec{};
        spec.idempotent = true;
        spec.release_deadline = request.release_deadline;
        spec.release = [this, key, imm_handle]() -> ReleaseOutcome {
            return config_.hooks.release_immutable_resource(key, imm_handle);
        };
        if (!run_step(
                [&](ObligationId oid) {
                    return config_.hooks.acquire_immutable_resource(key, oid, imm_handle);
                },
                std::move(spec),
                "immutable resource lease")) {
            return out;
        }
    }

    // Acquire last so closing can save while the registry and bus are still attached.
    {
        const auto handle = handles.options_store_handle;
        ObligationSpec spec{};
        spec.release_deadline = request.release_deadline;
        spec.release = [this, key, handle]() {
            return config_.hooks.release_options(key, handle, binding_table_.WasPublished(key));
        };
        if (!run_step([&](ObligationId id) {
                return config_.hooks.acquire_options(key, id, handle);
            }, std::move(spec), "session options")) {
            return out;
        }
    }

    // Subscriptions may synchronously invalidate or replace client services.
    bool ready = false;
    try {
        ready = config_.hooks.confirm_ready(key, handles);
        if (ready && config_.resolve_objects && registry.StateOf(key) == core::sessions::SessionState::Opening) {
            const auto current = config_.resolve_objects(registry, key, request.owner, handles);
            ready = current.lease && !current.lease.owner_before(objects.lease) &&
                !objects.lease.owner_before(current.lease) && current.Identities() == objects.Identities();
        }
    } catch (...) {
        ready = false;
    }
    if (registry.StateOf(key) != core::sessions::SessionState::Opening) {
        out.status = EndpointOpenStatus::ClosedSynchronouslyDuringOpen;
        out.detail = "Session closed during readiness confirmation.";
        return out;
    }
    if (!ready) {
        registry.AbortOpening(key);
        out.status = EndpointOpenStatus::AcquisitionFailedRolledBack;
        out.detail = "Client did not confirm the owned session and its services.";
        return out;
    }
    const TransitionStatus pub = registry.Publish(key);
    if (pub != TransitionStatus::Applied) {
        registry.AbortOpening(key, core::sessions::FaultReason::OpeningFailed);
        if (pub == TransitionStatus::HostShuttingDown) {
            out.status = EndpointOpenStatus::HostShuttingDown;
            out.detail = "Host entered shutdown before session publication; rolled back.";
        } else {
            out.status = EndpointOpenStatus::ClosedSynchronouslyDuringOpen;
            out.detail = "Session could not publish (closed or invalid state); rolled back.";
        }
        return out;
    }

    // Publication listeners can synchronously close this generation.
    if (!registry.IsReady(key)) {
        out.status = EndpointOpenStatus::ClosedSynchronouslyDuringOpen;
        out.detail = "Session closed during publication.";
        return out;
    }
    binding_table_.MarkPublished(key);
    out.status = EndpointOpenStatus::Published;
    out.detail = "Session verified, exclusively bound, and published.";
    return out;
}

core::sessions::CloseStatus SessionEndpoint::CloseSession(
    core::sessions::SessionRegistry& registry,
    core::events::SessionMailbox& /*mailbox*/,
    core::sessions::SessionKey key) {
    // SessionRegistry coordinates LIFO restitution, attached SessionMailbox draining,
    // and OnSessionPhysicallyClosed (releasing OwnerBinding only upon physical completion).
    return registry.Close(key);
}

core::events::EnqueueResult SessionEndpoint::ForwardEvent(
    core::events::SessionMailbox& mailbox,
    core::events::EventEnvelope envelope) const {
    return mailbox.Enqueue(std::move(envelope));
}

}  // namespace single_window::adapters::sessions::dofus
