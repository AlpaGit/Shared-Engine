#include "Runtime/Adapters/Sessions/Dofus/SessionController.h"

#include <utility>
#include <vector>

namespace single_window::adapters::sessions::dofus {

namespace {

std::uint64_t AsHandle(const void* ptr) noexcept {
    return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(ptr));
}

}  // namespace

DofusSessionController::DofusSessionController(
    SessionObjectBindings object_bindings,
    SessionControlBindings control_bindings,
    SessionRetireCallback on_retire)
    : owner_thread_id_(std::this_thread::get_id()),
      object_bindings_(object_bindings),
      control_bindings_(control_bindings),
      on_retire_(std::move(on_retire)) {}

bool DofusSessionController::HasObjectConflict(
    const OwnedSessionObjects& candidate) const noexcept {
    for (void* ptr : candidate.Identities()) {
        if (ptr == nullptr) {
            return true;
        }
        if (claimed_object_ptrs_.find(reinterpret_cast<std::uintptr_t>(ptr)) !=
            claimed_object_ptrs_.end()) {
            return true;
        }
    }
    return false;
}

void DofusSessionController::TrackObjectPointers(const OwnedSessionObjects& objects) {
    for (void* ptr : objects.Identities()) {
        if (ptr != nullptr) {
            claimed_object_ptrs_.insert(reinterpret_cast<std::uintptr_t>(ptr));
        }
    }
}

void DofusSessionController::UntrackObjectPointers(const OwnedSessionObjects& objects) noexcept {
    for (void* ptr : objects.Identities()) {
        if (ptr != nullptr) {
            claimed_object_ptrs_.erase(reinterpret_cast<std::uintptr_t>(ptr));
        }
    }
}

StageDelegationStatus DofusSessionController::StageDelegatedSession(
    core::sessions::OwnerTag owner,
    OwnedSessionObjects raw_objects) {
    if (!IsReady()) {
        return StageDelegationStatus::RejectedControllerNotReady;
    }
    if (!IsOnOwnerThread()) {
        return StageDelegationStatus::RejectedWrongThread;
    }
    if (!owner.IsValid()) {
        return StageDelegationStatus::RejectedInvalidOwner;
    }
    if (staged_.find(owner) != staged_.end()) {
        return StageDelegationStatus::RejectedDuplicateOwner;
    }
    for (const auto& [key, active] : sessions_) {
        if (active.objects.owner == owner) {
            return StageDelegationStatus::RejectedDuplicateOwner;
        }
    }

    raw_objects.owner = owner;
    raw_objects.key = {};
    raw_objects.lease.reset();

    if (!object_bindings_.Matches(raw_objects)) {
        return StageDelegationStatus::RejectedInvalidObjects;
    }
    if (HasObjectConflict(raw_objects)) {
        return StageDelegationStatus::RejectedSharedObjectConflict;
    }

    auto lease = control_bindings_.CreateRootedLease(raw_objects);
    if (!lease) {
        return StageDelegationStatus::RejectedGcRootFailed;
    }
    raw_objects.lease = std::move(lease);

    TrackObjectPointers(raw_objects);
    staged_.emplace(owner, std::move(raw_objects));
    return StageDelegationStatus::Staged;
}

bool DofusSessionController::CancelStagedSession(core::sessions::OwnerTag owner) {
    if (!IsOnOwnerThread()) {
        return false;
    }
    const auto it = staged_.find(owner);
    if (it == staged_.end()) {
        return false;
    }
    UntrackObjectPointers(it->second);
    staged_.erase(it);
    return true;
}

void DofusSessionController::RetireAndEraseSession(
    core::sessions::SessionKey key,
    bool published) {
    const auto it = sessions_.find(key);
    if (it == sessions_.end()) {
        return;
    }
    ControlledSession dying = std::move(it->second);
    sessions_.erase(it);
    UntrackObjectPointers(dying.objects);
    if (published && on_retire_) {
        try {
            on_retire_(key, dying.objects);
        } catch (...) {
        }
    }
    // dying.objects.lease drops here, releasing all 9 IL2CPP GC handles in LIFO order.
}

DofusSessionHooks DofusSessionController::BuildHooks() {
    using core::diagnostics::SessionEndpointOpenRequest;
    using core::diagnostics::SessionServiceHandles;
    using core::sessions::ObligationId;
    using core::sessions::ReleaseOutcome;
    using core::sessions::SessionKey;

    DofusSessionHooks hooks{};

    hooks.open_session = [this](SessionKey key, ObligationId oid,
                                const SessionEndpointOpenRequest& req)
        -> std::optional<SessionServiceHandles> {
        if (!IsReady() || !IsOnOwnerThread()) {
            return std::nullopt;
        }
        const auto it = staged_.find(req.owner);
        if (it == staged_.end()) {
            return std::nullopt;
        }

        ControlledSession session{};
        session.objects = std::move(it->second);
        staged_.erase(it);

        session.objects.key = key;
        session.objects.owner = req.owner;
        session.open_obligation = oid;

        session.handles.connection_handle = AsHandle(session.objects.connection);
        session.handles.event_bus_handle = AsHandle(session.objects.event_bus);
        session.handles.mutable_registry_handle = AsHandle(session.objects.registry);
        session.handles.options_store_handle = AsHandle(session.objects.options);

        const SessionServiceHandles out = session.handles;
        sessions_.emplace(key, std::move(session));
        return out;
    };

    hooks.confirm_ready = [this](SessionKey key, const SessionServiceHandles& handles) -> bool {
        if (!IsReady() || !IsOnOwnerThread()) {
            return false;
        }
        const auto it = sessions_.find(key);
        if (it == sessions_.end()) {
            return false;
        }
        const ControlledSession& s = it->second;
        if (s.handles.connection_handle != handles.connection_handle ||
            s.handles.event_bus_handle != handles.event_bus_handle ||
            s.handles.mutable_registry_handle != handles.mutable_registry_handle ||
            s.handles.options_store_handle != handles.options_store_handle) {
            return false;
        }
        if (!s.objects.lease || !object_bindings_.Matches(s.objects)) {
            return false;
        }
        const auto connected = control_bindings_.IsTransportConnected(s.objects.transport);
        return connected.has_value() && *connected;
    };

    hooks.acquire_connection = [this](SessionKey key, ObligationId oid, std::uint64_t handle) -> bool {
        if (!IsOnOwnerThread()) {
            return false;
        }
        const auto it = sessions_.find(key);
        if (it == sessions_.end() || it->second.handles.connection_handle != handle) {
            return false;
        }
        it->second.connection_obligation = oid;
        return true;
    };

    hooks.release_connection = [this](SessionKey key, std::uint64_t handle) -> ReleaseOutcome {
        if (!IsReady() || !IsOnOwnerThread()) {
            return ReleaseOutcome::Failed;
        }
        const auto it = sessions_.find(key);
        if (it == sessions_.end() || it->second.handles.connection_handle != handle) {
            return ReleaseOutcome::Completed;
        }
        ControlledSession& s = it->second;
        // On rollback before publication, return only the provisional delegation without
        // disconnecting a transport that was never published to this generation.
        if (!s.was_published) {
            s.connection_failed = false;
            s.disconnect_pending = false;
            return ReleaseOutcome::Completed;
        }
        const auto connected_before = control_bindings_.IsTransportConnected(s.objects.transport);
        if (!connected_before.has_value()) {
            s.connection_failed = true;
            return ReleaseOutcome::Failed;
        }
        if (!*connected_before) {
            s.connection_failed = false;
            s.disconnect_pending = false;
            return ReleaseOutcome::Completed;
        }
        if (!control_bindings_.RequestTransportDisconnect(s.objects.transport)) {
            s.connection_failed = true;
            return ReleaseOutcome::Failed;
        }
        const auto connected_after = control_bindings_.IsTransportConnected(s.objects.transport);
        if (connected_after.has_value() && !*connected_after) {
            s.connection_failed = false;
            s.disconnect_pending = false;
            return ReleaseOutcome::Completed;
        }
        s.connection_failed = false;
        s.disconnect_pending = true;
        return ReleaseOutcome::Pending;
    };

    hooks.attach_mutable_registry = [this](SessionKey key, ObligationId /*oid*/,
                                           std::uint64_t handle) -> bool {
        if (!IsOnOwnerThread()) {
            return false;
        }
        const auto it = sessions_.find(key);
        return it != sessions_.end() && it->second.handles.mutable_registry_handle == handle;
    };

    hooks.detach_mutable_registry = [this](SessionKey /*key*/,
                                           std::uint64_t /*handle*/) -> ReleaseOutcome {
        return IsOnOwnerThread() ? ReleaseOutcome::Completed : ReleaseOutcome::Failed;
    };

    hooks.subscribe_event_bus = [this](SessionKey key, ObligationId /*oid*/,
                                       std::uint64_t handle) -> bool {
        if (!IsOnOwnerThread()) {
            return false;
        }
        const auto it = sessions_.find(key);
        return it != sessions_.end() && it->second.handles.event_bus_handle == handle;
    };

    hooks.unsubscribe_event_bus = [this](SessionKey /*key*/,
                                         std::uint64_t /*handle*/) -> ReleaseOutcome {
        return IsOnOwnerThread() ? ReleaseOutcome::Completed : ReleaseOutcome::Failed;
    };

    hooks.acquire_options = [this](SessionKey key, ObligationId oid, std::uint64_t handle) -> bool {
        if (!IsOnOwnerThread()) {
            return false;
        }
        const auto it = sessions_.find(key);
        if (it == sessions_.end() || it->second.handles.options_store_handle != handle) {
            return false;
        }
        it->second.options_obligation = oid;
        return true;
    };

    hooks.release_options = [this](SessionKey key, std::uint64_t handle,
                                   bool published) -> ReleaseOutcome {
        if (!IsReady() || !IsOnOwnerThread()) {
            return ReleaseOutcome::Failed;
        }
        const auto it = sessions_.find(key);
        if (it == sessions_.end() || it->second.handles.options_store_handle != handle) {
            return ReleaseOutcome::Completed;
        }
        it->second.was_published = published;
        // Only persist options for a published generation; rollbacks discard temporary state.
        if (!published) {
            it->second.options_failed = false;
            return ReleaseOutcome::Completed;
        }
        if (!control_bindings_.SaveOptions(it->second.objects.options, /*create_backup=*/false)) {
            it->second.options_failed = true;
            return ReleaseOutcome::Failed;
        }
        it->second.options_failed = false;
        return ReleaseOutcome::Completed;
    };

    hooks.close_session = [this](SessionKey key, bool published) -> ReleaseOutcome {
        if (!IsOnOwnerThread()) {
            return ReleaseOutcome::Failed;
        }
        const auto it = sessions_.find(key);
        if (it == sessions_.end()) {
            return ReleaseOutcome::Completed;
        }
        // Keep GC roots alive while an asynchronous disconnect is in flight or a
        // retryable options/connection failure is still unresolved.
        if (it->second.disconnect_pending || it->second.options_failed ||
            it->second.connection_failed) {
            it->second.close_pending = true;
            return ReleaseOutcome::Pending;
        }
        RetireAndEraseSession(key, published);
        return ReleaseOutcome::Completed;
    };

    return hooks;
}

ResolveOwnedObjects DofusSessionController::BuildObjectResolver() {
    return [this](core::sessions::SessionKey key,
                  const core::diagnostics::SessionServiceHandles& handles) -> OwnedSessionObjects {
        if (!IsOnOwnerThread()) {
            return {};
        }
        const auto it = sessions_.find(key);
        if (it == sessions_.end()) {
            return {};
        }
        const ControlledSession& s = it->second;
        if (s.handles.connection_handle != handles.connection_handle ||
            s.handles.event_bus_handle != handles.event_bus_handle ||
            s.handles.mutable_registry_handle != handles.mutable_registry_handle ||
            s.handles.options_store_handle != handles.options_store_handle) {
            return {};
        }
        return s.objects;
    };
}

std::size_t DofusSessionController::PollPendingReleases(
    const ReleaseFinishedCallback& on_finished) {
    if (!IsReady() || !IsOnOwnerThread() || !on_finished) {
        return 0;
    }

    struct ReadyCompletion {
        core::sessions::SessionKey key{};
        core::sessions::ObligationId connection_oid{};
        core::sessions::ObligationId open_oid{};
        bool finish_connection = false;
        bool finish_close = false;
        bool was_published = false;
    };

    std::vector<ReadyCompletion> ready{};
    for (auto& [key, s] : sessions_) {
        ReadyCompletion item{};
        item.key = key;
        item.was_published = s.was_published;

        if (s.disconnect_pending) {
            const auto connected = control_bindings_.IsTransportConnected(s.objects.transport);
            if (connected.has_value() && !*connected) {
                s.disconnect_pending = false;
                item.finish_connection = true;
                item.connection_oid = s.connection_obligation;
            }
        }

        if (s.close_pending && !s.disconnect_pending && !s.options_failed && !s.connection_failed) {
            s.close_pending = false;
            item.finish_close = true;
            item.open_oid = s.open_obligation;
        }

        if (item.finish_connection || item.finish_close) {
            ready.push_back(item);
        }
    }

    std::size_t completed_count = 0;
    for (const auto& item : ready) {
        if (item.finish_connection && item.connection_oid.IsValid()) {
            on_finished(item.key, item.connection_oid, true);
            ++completed_count;
        }
        if (item.finish_close && item.open_oid.IsValid()) {
            RetireAndEraseSession(item.key, item.was_published);
            on_finished(item.key, item.open_oid, true);
            ++completed_count;
        }
    }
    return completed_count;
}

std::size_t DofusSessionController::PendingDisconnectCount() const noexcept {
    std::size_t count = 0;
    for (const auto& [key, s] : sessions_) {
        if (s.disconnect_pending) {
            ++count;
        }
    }
    return count;
}

}  // namespace single_window::adapters::sessions::dofus
