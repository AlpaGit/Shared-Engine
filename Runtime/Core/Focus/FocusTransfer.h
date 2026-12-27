#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <vector>

#include "Runtime/Core/Focus/FocusState.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"
#include "Runtime/Core/Worlds/WorldState.h"

namespace single_window::core::focus {

struct FocusTransferRequestResult {
    bool accepted = false;
    TransferId transfer_id{};
    FocusRevision revision{};
    FocusRejectionReason reason = FocusRejectionReason::None;
};

struct FocusStepResult {
    bool applied = false;
    FocusRejectionReason reason = FocusRejectionReason::None;
    FocusRevision revision{};
    std::optional<sessions::SessionKey> fallback_session{};
};

// Host-level callbacks injected by Presentation / Audio / Bootstrap to react to
// authoritative focus transitions without inverting module dependencies.
struct FocusObserverCallbacks {
    // Invoked immediately when interactive input on source must be revoked (gestures,
    // pointer capture, hover, modifiers, IME composition).
    std::function<void(sessions::SessionKey source, FocusRevision revision, bool os_focus_loss)> on_revoke_input{};
    // Invoked when source presentation outputs must be saved and detached.
    std::function<void(sessions::SessionKey source, FocusRevision revision)> on_detach_source{};
    // Invoked when a transfer is cancelled/superseded/failed so pending UI preparation
    // and resume callbacks for that transfer_id can be discarded immediately.
    std::function<void(TransferId transfer_id, sessions::SessionKey target)> on_cancel_preparation{};
    // Invoked when a single common FocusRevision is committed for a session switch,
    // fallback restoration, or host shutdown (never for OS-only Alt+Tab when on_os_focus_changed is set).
    std::function<void(const FocusSnapshot& snapshot)> on_focus_committed{};
    // Optional dedicated callback for OS window focus / minimization transitions so
    // input and audio can suspend/resume without disturbing an in-flight viewport transfer.
    std::function<void(const FocusSnapshot& snapshot)> on_os_focus_changed{};
};

struct FocusControllerConfig {
    // Maximum number of completed transfer records retained for diagnostics.
    std::size_t max_retained_history = 256;
    // When true, closing the active or failing target falls back to the source if still
    // Ready, otherwise deterministically picks the lowest-SessionId Ready session.
    bool enable_deterministic_fallback = true;
};

// Authoritative single-window focus & transfer state machine.
// Invariants:
// - At most one interactive session at any time (and zero while a transfer is in flight
//   or OS focus is lost/minimized).
// - Rapid concurrent requests supersede the prior in-flight transfer without losing it
//   from TransferMetrics; stale transfer callbacks are rejected without mutating state.
// - Closing a target mid-transfer cancels pending preparation and restores the previous
//   valid session (or deterministic Ready fallback) when no newer request supersedes it.
// - Reentrant mutation attempts triggered from synchronous revocation/cancel callbacks
//   are explicitly blocked with ReentrancyBlocked instead of corrupting state.
class FocusController final : private sessions::ISessionCloseParticipant {
public:
    explicit FocusController(
        sessions::SessionRegistry& registry,
        worlds::WorldRegistry* worlds = nullptr,
        FocusObserverCallbacks observers = {},
        FocusControllerConfig config = {});
    ~FocusController() override;

    FocusController(const FocusController&) = delete;
    FocusController& operator=(const FocusController&) = delete;

    bool IsOnOwnerThread() const noexcept;

    // A new request supersedes any pending transfer and advances the focus revision.
    FocusTransferRequestResult RequestTransfer(
        sessions::SessionKey target_session,
        std::uint64_t now_ns);

    // Revoke input and release gestures and capture before detaching the source.
    FocusStepResult ConfirmSourceRevoked(TransferId transfer_id, std::uint64_t now_ns);

    // Once the source state is saved and its outputs detached, show a neutral loading view.
    FocusStepResult ConfirmSourceDetached(TransferId transfer_id, std::uint64_t now_ns);

    // The target may have changed maps while its presentation was being prepared.
    FocusStepResult ConfirmTargetPrepared(
        TransferId transfer_id,
        std::uint64_t expected_map_revision,
        std::uint64_t now_ns);

    // Validate geometry and world revision before publishing the shared focus revision.
    // Input is enabled last, and only while the window has OS focus.
    FocusStepResult CommitTransfer(
        TransferId transfer_id,
        bool geometry_valid,
        std::uint64_t expected_map_revision,
        std::uint64_t now_ns);

    // Explicitly fails an in-flight transfer (e.g. target preparation error) and runs
    // fallback restoration to the prior valid session if no newer request exists.
    FocusStepResult FailTransfer(
        TransferId transfer_id,
        FocusRejectionReason failure_reason,
        std::uint64_t now_ns);

    // Records display/response milestones on an already-committed transfer for B7 metrics.
    bool RecordFirstCorrectFrame(TransferId transfer_id, std::uint64_t now_ns);
    bool RecordFirstVisibleResponse(TransferId transfer_id, std::uint64_t now_ns);

    // OS window focus / minimization transitions.
    // Suspends interactive input and revokes active gestures without changing active_session.
    FocusStepResult SetOsFocusState(OsFocusState new_state, std::uint64_t now_ns);

    FocusSnapshot Snapshot() const noexcept;
    const TransferMetrics& Metrics() const noexcept { return metrics_; }
    const std::deque<TransferAttemptRecord>& TransferHistory() const noexcept { return history_; }
    std::optional<TransferAttemptRecord> FindTransfer(TransferId id) const noexcept;

private:
    struct InFlightTransfer {
        TransferAttemptRecord record{};
        FocusTransferPhase phase = FocusTransferPhase::RevokingSource;
        std::uint64_t prepared_map_revision = 0;
        bool has_prepared_map_revision = false;
    };

    void OnSessionClosing(sessions::SessionKey key) override;
    void OnHostShutdown() override;
    bool HasPendingWork(sessions::SessionKey key) const noexcept override;
    bool HasAnyPendingWork() const noexcept override;
    void OnRegistryDestroyed(sessions::SessionRegistry* registry) noexcept override;

    void ArchiveRecord(TransferAttemptRecord record);
    void UpdateArchivedRecord(TransferId id, const std::function<void(TransferAttemptRecord&)>& mutator);
    bool ValidateTargetWorldRevision(
        sessions::SessionKey target,
        std::uint64_t expected_map_revision) const noexcept;
    std::optional<sessions::SessionKey> SelectDeterministicFallback(
        sessions::SessionKey excluded_a,
        sessions::SessionKey preferred_restore) const;
    void ApplyImmediateRestoreOrFallback(
        sessions::SessionKey excluded_session,
        sessions::SessionKey preferred_restore,
        std::uint64_t now_ns);
    void NotifyCommit(FocusChangeKind kind);

    sessions::SessionRegistry* registry_ = nullptr;
    worlds::WorldRegistry* worlds_ = nullptr;
    FocusObserverCallbacks observers_{};
    FocusControllerConfig config_{};

    FocusRevision current_revision_{};
    std::uint64_t next_transfer_id_ = 1;
    sessions::SessionKey active_session_{};
    OsFocusState os_focus_ = OsFocusState::Focused;
    FocusChangeKind last_change_ = FocusChangeKind::SessionCommitted;
    bool interactive_input_allowed_ = false;
    bool neutral_loading_visible_ = false;
    bool in_observer_callback_ = false;

    std::optional<InFlightTransfer> in_flight_{};
    TransferMetrics metrics_{};
    std::deque<TransferAttemptRecord> history_{};
};

}  // namespace single_window::core::focus
