#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include "Runtime/Adapters/Sessions/Dofus/SessionBindings.h"
#include "Runtime/Adapters/Sessions/Dofus/OwnerBinding.h"
#include "Runtime/Adapters/Sessions/Dofus/SessionEndpoint.h"
#include "Runtime/Core/Diagnostics/CapabilityContract.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionLifetime.h"

namespace single_window::adapters::sessions::dofus {

enum class StageDelegationStatus : std::uint8_t {
    Staged = 0,
    RejectedControllerNotReady = 1,
    RejectedWrongThread = 2,
    RejectedInvalidOwner = 3,
    RejectedDuplicateOwner = 4,
    RejectedInvalidObjects = 5,
    RejectedSharedObjectConflict = 6,
    RejectedGcRootFailed = 7,
};

// Optional callback invoked when a published session has finished saving options and
// disconnecting its transport and is retiring its rooted objects (never quits Unity).
using SessionRetireCallback =
    std::function<void(core::sessions::SessionKey, const OwnedSessionObjects&)>;

// Callback delivered by PollPendingReleases to forward physical release completion to
// HostLifetime::FinishRelease / SessionRegistry::CompletePendingRelease.
using ReleaseFinishedCallback = std::function<void(
    core::sessions::SessionKey,
    core::sessions::ObligationId,
    bool succeeded)>;

// Concrete session lifecycle controller backed by validated SessionObjectBindings
// and SessionControlBindings. Translates delegated/discovered Dofus session
// objects into DofusSessionHooks + ResolveOwnedObjects with:
//   - strong IL2CPP GC rooting across the full lifetime (including async teardown & retries),
//   - exclusive mutable object tracking (zero cross-session aliasing),
//   - published-only SaveAllOptionsManager(false) with managed exception isolation,
//   - synchronous or asynchronous DisconnectAsync polling via IsTransportConnected,
//   - zero secondary OS windows and zero UnityPlayer.dll internals.
class DofusSessionController {
public:
    DofusSessionController(
        SessionObjectBindings object_bindings,
        SessionControlBindings control_bindings,
        SessionRetireCallback on_retire = {});

    DofusSessionController(const DofusSessionController&) = delete;
    DofusSessionController& operator=(const DofusSessionController&) = delete;

    bool IsReady() const noexcept {
        return object_bindings_.Complete() && control_bindings_.Complete();
    }
    bool IsOnOwnerThread() const noexcept {
        return std::this_thread::get_id() == owner_thread_id_;
    }

    // Validates all 9 objects via SessionObjectBindings::Matches, verifies exclusivity
    // against all staged/active sessions, roots them via IL2CPP GC handles, and stages
    // the delegation for the next SessionEndpoint::OpenSession(owner).
    StageDelegationStatus StageDelegatedSession(
        core::sessions::OwnerTag owner,
        OwnedSessionObjects raw_objects);

    bool CancelStagedSession(core::sessions::OwnerTag owner);

    // Produces concrete hooks and resolver ready for BuildControlledSessionConfig.
    DofusSessionHooks BuildHooks();
    ResolveOwnedObjects BuildObjectResolver();

    // Polls asynchronous disconnects and deferred closes on the engine main thread.
    // Returns the number of obligations transitioned to completed/failed in this poll.
    std::size_t PollPendingReleases(const ReleaseFinishedCallback& on_finished);

    std::size_t StagedSessionCount() const noexcept { return staged_.size(); }
    std::size_t ActiveSessionCount() const noexcept { return sessions_.size(); }
    std::size_t PendingDisconnectCount() const noexcept;

private:
    struct ControlledSession {
        OwnedSessionObjects objects{};
        core::diagnostics::SessionServiceHandles handles{};
        core::sessions::ObligationId open_obligation{};
        core::sessions::ObligationId connection_obligation{};
        core::sessions::ObligationId options_obligation{};
        bool was_published = false;
        bool options_failed = false;
        bool connection_failed = false;
        bool disconnect_pending = false;
        bool close_pending = false;
    };

    bool HasObjectConflict(const OwnedSessionObjects& candidate) const noexcept;
    void TrackObjectPointers(const OwnedSessionObjects& objects);
    void UntrackObjectPointers(const OwnedSessionObjects& objects) noexcept;
    void RetireAndEraseSession(core::sessions::SessionKey key, bool published);

    std::thread::id owner_thread_id_{};
    SessionObjectBindings object_bindings_{};
    SessionControlBindings control_bindings_{};
    SessionRetireCallback on_retire_{};

    std::unordered_map<core::sessions::OwnerTag, OwnedSessionObjects, core::sessions::OwnerTagHash>
        staged_{};
    std::unordered_map<core::sessions::SessionKey, ControlledSession, core::sessions::SessionKeyHash>
        sessions_{};
    std::unordered_set<std::uintptr_t> claimed_object_ptrs_{};
};

}  // namespace single_window::adapters::sessions::dofus
