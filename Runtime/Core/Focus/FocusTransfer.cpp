#include "Runtime/Core/Focus/FocusTransfer.h"

#include <algorithm>
#include <utility>

namespace single_window::core::focus {

namespace {

struct ReentrancyScope {
    bool& flag;
    explicit ReentrancyScope(bool& target) noexcept : flag(target) { flag = true; }
    ~ReentrancyScope() noexcept { flag = false; }
};

template <typename Fn, typename... Args>
void InvokeObserverSafely(const Fn& fn, Args&&... args) noexcept {
    if (!fn) {
        return;
    }
    try {
        fn(std::forward<Args>(args)...);
    } catch (...) {
    }
}

}  // namespace

FocusController::FocusController(
    sessions::SessionRegistry& registry,
    worlds::WorldRegistry* worlds,
    FocusObserverCallbacks observers,
    FocusControllerConfig config)
    : registry_(&registry),
      worlds_(worlds),
      observers_(std::move(observers)),
      config_(config) {
    registry_->AttachCloseParticipant(this);
}

FocusController::~FocusController() {
    if (registry_ != nullptr) {
        registry_->DetachCloseParticipant(this);
        registry_ = nullptr;
    }
}

bool FocusController::IsOnOwnerThread() const noexcept {
    return registry_ != nullptr && registry_->IsOnOwnerThread();
}

void FocusController::ArchiveRecord(TransferAttemptRecord record) {
    if (config_.max_retained_history == 0u) {
        return;
    }
    while (history_.size() >= config_.max_retained_history) {
        history_.pop_front();
    }
    history_.push_back(record);
}

void FocusController::UpdateArchivedRecord(
    TransferId id,
    const std::function<void(TransferAttemptRecord&)>& mutator) {
    for (auto it = history_.rbegin(); it != history_.rend(); ++it) {
        if (it->id == id) {
            mutator(*it);
            return;
        }
    }
}

bool FocusController::ValidateTargetWorldRevision(
    sessions::SessionKey target,
    std::uint64_t expected_map_revision) const noexcept {
    if (worlds_ == nullptr) {
        return true;
    }
    const auto map = worlds_->MapOf(target);
    if (!map.has_value()) {
        return expected_map_revision == 0u;
    }
    return map->revision.map_revision == expected_map_revision;
}

std::optional<sessions::SessionKey> FocusController::SelectDeterministicFallback(
    sessions::SessionKey excluded_a,
    sessions::SessionKey preferred_restore) const {
    if (registry_ == nullptr || registry_->IsShuttingDown() || !config_.enable_deterministic_fallback) {
        return std::nullopt;
    }
    if (preferred_restore.IsValid() && preferred_restore != excluded_a &&
        registry_->IsReady(preferred_restore)) {
        return preferred_restore;
    }
    auto candidates = registry_->ActiveSessions();
    std::sort(candidates.begin(), candidates.end(), [](const auto& lhs, const auto& rhs) {
        if (lhs.id.value != rhs.id.value) {
            return lhs.id.value < rhs.id.value;
        }
        return lhs.generation.value < rhs.generation.value;
    });
    for (const auto& candidate : candidates) {
        if (candidate != excluded_a && registry_->IsReady(candidate)) {
            return candidate;
        }
    }
    return std::nullopt;
}

void FocusController::NotifyCommit(FocusChangeKind kind) {
    last_change_ = kind;
    const FocusSnapshot snap = Snapshot();
    ReentrancyScope guard(in_observer_callback_);
    if (kind == FocusChangeKind::OsFocusChanged && observers_.on_os_focus_changed) {
        InvokeObserverSafely(observers_.on_os_focus_changed, snap);
        return;
    }
    InvokeObserverSafely(observers_.on_focus_committed, snap);
}

void FocusController::ApplyImmediateRestoreOrFallback(
    sessions::SessionKey excluded_session,
    sessions::SessionKey preferred_restore,
    std::uint64_t /*now_ns*/) {
    neutral_loading_visible_ = false;
    const auto next_session = SelectDeterministicFallback(excluded_session, preferred_restore);
    if (!next_session.has_value()) {
        if (worlds_ != nullptr && active_session_.IsValid()) {
            worlds_->RevokeRenderRight(active_session_);
        }
        active_session_ = {};
        interactive_input_allowed_ = false;
        ++current_revision_.value;
        NotifyCommit(FocusChangeKind::FallbackRestored);
        return;
    }
    active_session_ = *next_session;
    if (worlds_ != nullptr) {
        worlds_->GrantRenderRight(active_session_);
    }
    interactive_input_allowed_ = (os_focus_ == OsFocusState::Focused);
    ++current_revision_.value;
    NotifyCommit(FocusChangeKind::FallbackRestored);
}

FocusTransferRequestResult FocusController::RequestTransfer(
    sessions::SessionKey target_session,
    std::uint64_t now_ns) {
    FocusTransferRequestResult out{};
    if (!IsOnOwnerThread()) {
        out.reason = FocusRejectionReason::WrongThread;
        return out;
    }
    if (in_observer_callback_) {
        out.reason = FocusRejectionReason::ReentrancyBlocked;
        return out;
    }

    auto record_rejected = [&](FocusRejectionReason reason) {
        ++metrics_.total_requests;
        ++metrics_.rejected;
        TransferAttemptRecord rec{};
        rec.id = TransferId{next_transfer_id_++};
        rec.revision = current_revision_;
        rec.source = active_session_;
        rec.target = target_session;
        rec.outcome = TransferOutcome::Rejected;
        rec.reason = reason;
        rec.requested_ns = now_ns;
        rec.completed_ns = now_ns;
        ArchiveRecord(rec);
        out.accepted = false;
        out.transfer_id = rec.id;
        out.revision = current_revision_;
        out.reason = reason;
    };

    if (registry_ == nullptr || registry_->IsShuttingDown()) {
        record_rejected(FocusRejectionReason::HostShuttingDown);
        return out;
    }
    if (!target_session.IsValid()) {
        record_rejected(FocusRejectionReason::InvalidTargetSession);
        return out;
    }
    if (!registry_->IsReady(target_session)) {
        record_rejected(FocusRejectionReason::SessionNotReady);
        return out;
    }
    if (!in_flight_.has_value() && active_session_ == target_session) {
        record_rejected(FocusRejectionReason::AlreadyActive);
        return out;
    }

    sessions::SessionKey source = active_session_;
    // Supersede any in-flight transfer without removing it from TransferMetrics.
    if (in_flight_.has_value()) {
        InFlightTransfer superseded = std::move(*in_flight_);
        in_flight_.reset();
        --metrics_.in_progress;
        ++metrics_.superseded;
        superseded.record.outcome = TransferOutcome::Superseded;
        superseded.record.completed_ns = now_ns;
        source = superseded.record.source;
        ArchiveRecord(superseded.record);
        {
            ReentrancyScope guard(in_observer_callback_);
            InvokeObserverSafely(
                observers_.on_cancel_preparation,
                superseded.record.id,
                superseded.record.target);
        }
        if (registry_ != nullptr) {
            if (superseded.record.target.IsValid() && superseded.record.target != target_session) {
                registry_->NotifyParticipantWorkDrained(superseded.record.target);
            }
        }
    }

    ++current_revision_.value;
    const TransferId new_id{next_transfer_id_++};
    ++metrics_.total_requests;
    ++metrics_.in_progress;

    // Close interactive input immediately before requesting source revocation so any
    // synchronous cancel callbacks cannot route to the upcoming target.
    interactive_input_allowed_ = false;

    InFlightTransfer next{};
    next.record.id = new_id;
    next.record.revision = current_revision_;
    next.record.source = source;
    next.record.target = target_session;
    next.record.outcome = TransferOutcome::InProgress;
    next.record.requested_ns = now_ns;
    next.phase = FocusTransferPhase::RevokingSource;
    in_flight_ = next;

    if (source.IsValid()) {
        ReentrancyScope guard(in_observer_callback_);
        InvokeObserverSafely(observers_.on_revoke_input, source, current_revision_, false);
    }

    out.accepted = true;
    out.transfer_id = new_id;
    out.revision = current_revision_;
    out.reason = FocusRejectionReason::None;
    return out;
}

FocusStepResult FocusController::ConfirmSourceRevoked(TransferId transfer_id, std::uint64_t now_ns) {
    FocusStepResult out{};
    if (!IsOnOwnerThread()) {
        out.reason = FocusRejectionReason::WrongThread;
        return out;
    }
    if (in_observer_callback_) {
        out.reason = FocusRejectionReason::ReentrancyBlocked;
        return out;
    }
    if (!in_flight_.has_value() || in_flight_->record.id != transfer_id ||
        in_flight_->phase != FocusTransferPhase::RevokingSource) {
        out.reason = FocusRejectionReason::StaleTransferId;
        return out;
    }

    in_flight_->record.revoked_ns = now_ns;
    in_flight_->phase = FocusTransferPhase::DetachingSource;

    const sessions::SessionKey src = in_flight_->record.source;
    if (src.IsValid() && worlds_ != nullptr) {
        worlds_->RevokeRenderRight(src);
    }
    {
        ReentrancyScope guard(in_observer_callback_);
        InvokeObserverSafely(observers_.on_detach_source, src, in_flight_->record.revision);
    }

    out.applied = true;
    out.revision = in_flight_->record.revision;
    return out;
}

FocusStepResult FocusController::ConfirmSourceDetached(TransferId transfer_id, std::uint64_t now_ns) {
    FocusStepResult out{};
    if (!IsOnOwnerThread()) {
        out.reason = FocusRejectionReason::WrongThread;
        return out;
    }
    if (in_observer_callback_) {
        out.reason = FocusRejectionReason::ReentrancyBlocked;
        return out;
    }
    if (!in_flight_.has_value() || in_flight_->record.id != transfer_id ||
        in_flight_->phase != FocusTransferPhase::DetachingSource) {
        out.reason = FocusRejectionReason::StaleTransferId;
        return out;
    }
    (void)now_ns;

    // Never present A's stale image under B's identity; show neutral loading state until commit.
    neutral_loading_visible_ = true;
    in_flight_->phase = FocusTransferPhase::PreparingTarget;

    out.applied = true;
    out.revision = in_flight_->record.revision;
    return out;
}

FocusStepResult FocusController::ConfirmTargetPrepared(
    TransferId transfer_id,
    std::uint64_t expected_map_revision,
    std::uint64_t now_ns) {
    FocusStepResult out{};
    if (!IsOnOwnerThread()) {
        out.reason = FocusRejectionReason::WrongThread;
        return out;
    }
    if (in_observer_callback_) {
        out.reason = FocusRejectionReason::ReentrancyBlocked;
        return out;
    }
    if (!in_flight_.has_value() || in_flight_->record.id != transfer_id ||
        in_flight_->phase != FocusTransferPhase::PreparingTarget) {
        out.reason = FocusRejectionReason::StaleTransferId;
        return out;
    }
    const sessions::SessionKey target = in_flight_->record.target;
    if (registry_ == nullptr || !registry_->IsReady(target)) {
        return FailTransfer(transfer_id, FocusRejectionReason::TargetClosedDuringTransfer, now_ns);
    }
    if (!ValidateTargetWorldRevision(target, expected_map_revision)) {
        out.reason = FocusRejectionReason::StaleWorldRevision;
        out.revision = in_flight_->record.revision;
        return out;
    }

    in_flight_->record.prepared_ns = now_ns;
    in_flight_->prepared_map_revision = expected_map_revision;
    in_flight_->has_prepared_map_revision = true;
    in_flight_->phase = FocusTransferPhase::ValidatingGeometry;

    out.applied = true;
    out.revision = in_flight_->record.revision;
    return out;
}

FocusStepResult FocusController::CommitTransfer(
    TransferId transfer_id,
    bool geometry_valid,
    std::uint64_t expected_map_revision,
    std::uint64_t now_ns) {
    FocusStepResult out{};
    if (!IsOnOwnerThread()) {
        out.reason = FocusRejectionReason::WrongThread;
        return out;
    }
    if (in_observer_callback_) {
        out.reason = FocusRejectionReason::ReentrancyBlocked;
        return out;
    }
    if (!in_flight_.has_value() || in_flight_->record.id != transfer_id ||
        in_flight_->phase != FocusTransferPhase::ValidatingGeometry) {
        out.reason = FocusRejectionReason::StaleTransferId;
        return out;
    }
    if (!geometry_valid) {
        out.reason = FocusRejectionReason::GeometryInvalid;
        out.revision = in_flight_->record.revision;
        return out;
    }

    const sessions::SessionKey target = in_flight_->record.target;
    if (registry_ == nullptr || !registry_->IsReady(target)) {
        return FailTransfer(transfer_id, FocusRejectionReason::TargetClosedDuringTransfer, now_ns);
    }
    if (!in_flight_->has_prepared_map_revision ||
        in_flight_->prepared_map_revision != expected_map_revision ||
        !ValidateTargetWorldRevision(target, expected_map_revision)) {
        // World revision drifted after preparation: force re-preparation on the current revision.
        in_flight_->has_prepared_map_revision = false;
        in_flight_->prepared_map_revision = 0;
        in_flight_->phase = FocusTransferPhase::PreparingTarget;
        out.reason = FocusRejectionReason::StaleWorldRevision;
        out.revision = in_flight_->record.revision;
        return out;
    }

    InFlightTransfer committed = std::move(*in_flight_);
    in_flight_.reset();
    --metrics_.in_progress;
    ++metrics_.succeeded;

    committed.record.geometry_valid_ns = now_ns;
    committed.record.outcome = TransferOutcome::Succeeded;
    committed.record.completed_ns = now_ns;

    active_session_ = target;
    neutral_loading_visible_ = false;
    if (worlds_ != nullptr) {
        worlds_->GrantRenderRight(active_session_);
    }

    // Authorize interactive input last, only after view & geometry are bound and OS focus is active.
    interactive_input_allowed_ = (os_focus_ == OsFocusState::Focused);
    if (interactive_input_allowed_) {
        committed.record.input_enabled_ns = now_ns;
    }

    ArchiveRecord(committed.record);
    NotifyCommit(FocusChangeKind::SessionCommitted);

    if (registry_ != nullptr && committed.record.source.IsValid() &&
        committed.record.source != target) {
        registry_->NotifyParticipantWorkDrained(committed.record.source);
    }

    out.applied = true;
    out.revision = committed.record.revision;
    return out;
}

FocusStepResult FocusController::FailTransfer(
    TransferId transfer_id,
    FocusRejectionReason failure_reason,
    std::uint64_t now_ns) {
    FocusStepResult out{};
    if (!IsOnOwnerThread()) {
        out.reason = FocusRejectionReason::WrongThread;
        return out;
    }
    if (in_observer_callback_) {
        out.reason = FocusRejectionReason::ReentrancyBlocked;
        return out;
    }
    if (!in_flight_.has_value() || in_flight_->record.id != transfer_id) {
        out.reason = FocusRejectionReason::StaleTransferId;
        return out;
    }

    InFlightTransfer failed = std::move(*in_flight_);
    in_flight_.reset();
    --metrics_.in_progress;
    ++metrics_.failed;

    failed.record.outcome = TransferOutcome::Failed;
    failed.record.reason = failure_reason;
    failed.record.completed_ns = now_ns;
    ArchiveRecord(failed.record);

    {
        ReentrancyScope guard(in_observer_callback_);
        InvokeObserverSafely(
            observers_.on_cancel_preparation,
            failed.record.id,
            failed.record.target);
    }

    ApplyImmediateRestoreOrFallback(failed.record.target, failed.record.source, now_ns);

    if (registry_ != nullptr) {
        if (failed.record.target.IsValid()) {
            registry_->NotifyParticipantWorkDrained(failed.record.target);
        }
        if (failed.record.source.IsValid() && failed.record.source != failed.record.target) {
            registry_->NotifyParticipantWorkDrained(failed.record.source);
        }
    }

    out.applied = true;
    out.reason = failure_reason;
    out.revision = current_revision_;
    if (active_session_.IsValid()) {
        out.fallback_session = active_session_;
    }
    return out;
}

bool FocusController::RecordFirstCorrectFrame(TransferId transfer_id, std::uint64_t now_ns) {
    if (!IsOnOwnerThread() || !transfer_id.IsValid()) {
        return false;
    }
    bool found = false;
    UpdateArchivedRecord(transfer_id, [&](TransferAttemptRecord& rec) {
        if (rec.outcome == TransferOutcome::Succeeded && !rec.first_correct_frame_ns.has_value()) {
            rec.first_correct_frame_ns = now_ns;
            found = true;
        }
    });
    return found;
}

bool FocusController::RecordFirstVisibleResponse(TransferId transfer_id, std::uint64_t now_ns) {
    if (!IsOnOwnerThread() || !transfer_id.IsValid()) {
        return false;
    }
    bool found = false;
    UpdateArchivedRecord(transfer_id, [&](TransferAttemptRecord& rec) {
        if (rec.outcome == TransferOutcome::Succeeded && !rec.first_visible_response_ns.has_value()) {
            rec.first_visible_response_ns = now_ns;
            found = true;
        }
    });
    return found;
}

FocusStepResult FocusController::SetOsFocusState(OsFocusState new_state, std::uint64_t /*now_ns*/) {
    FocusStepResult out{};
    if (!IsOnOwnerThread()) {
        out.reason = FocusRejectionReason::WrongThread;
        return out;
    }
    if (in_observer_callback_) {
        out.reason = FocusRejectionReason::ReentrancyBlocked;
        return out;
    }
    if (os_focus_ == new_state) {
        out.applied = true;
        out.revision = current_revision_;
        return out;
    }

    const OsFocusState prev = os_focus_;
    os_focus_ = new_state;
    ++current_revision_.value;

    if (new_state != OsFocusState::Focused) {
        interactive_input_allowed_ = false;
        if (prev == OsFocusState::Focused && active_session_.IsValid()) {
            ReentrancyScope guard(in_observer_callback_);
            InvokeObserverSafely(observers_.on_revoke_input, active_session_, current_revision_, true);
        }
    } else {
        // Re-enable input only if no transfer is in flight and active session is still Ready.
        interactive_input_allowed_ =
            !in_flight_.has_value() &&
            active_session_.IsValid() &&
            registry_ != nullptr &&
            registry_->IsReady(active_session_);
    }

    NotifyCommit(FocusChangeKind::OsFocusChanged);
    out.applied = true;
    out.revision = current_revision_;
    return out;
}

FocusSnapshot FocusController::Snapshot() const noexcept {
    FocusSnapshot snap{};
    snap.revision = current_revision_;
    snap.active_session = active_session_;
    snap.os_focus = os_focus_;
    snap.last_change = last_change_;
    snap.phase = in_flight_.has_value() ? in_flight_->phase : FocusTransferPhase::Idle;
    if (in_flight_.has_value()) {
        snap.active_transfer_id = in_flight_->record.id;
        snap.pending_target = in_flight_->record.target;
    }
    snap.interactive_input_allowed = interactive_input_allowed_;
    snap.neutral_loading_visible = neutral_loading_visible_;
    return snap;
}

std::optional<TransferAttemptRecord> FocusController::FindTransfer(TransferId id) const noexcept {
    if (in_flight_.has_value() && in_flight_->record.id == id) {
        return in_flight_->record;
    }
    for (auto it = history_.rbegin(); it != history_.rend(); ++it) {
        if (it->id == id) {
            return *it;
        }
    }
    return std::nullopt;
}

void FocusController::OnSessionClosing(sessions::SessionKey key) {
    if (in_flight_.has_value()) {
        if (in_flight_->record.target == key) {
            InFlightTransfer failed = std::move(*in_flight_);
            in_flight_.reset();
            --metrics_.in_progress;
            ++metrics_.failed;
            failed.record.outcome = TransferOutcome::Failed;
            failed.record.reason = FocusRejectionReason::TargetClosedDuringTransfer;
            ArchiveRecord(failed.record);
            {
                ReentrancyScope guard(in_observer_callback_);
                InvokeObserverSafely(
                    observers_.on_cancel_preparation,
                    failed.record.id,
                    failed.record.target);
            }
            ApplyImmediateRestoreOrFallback(key, failed.record.source, 0u);
            return;
        }

        // Clear the closing source so fallback cannot restore it or keep its work pending.
        // The target must finish preparing before it can accept input.
        if (in_flight_->record.source == key || active_session_ == key) {
            interactive_input_allowed_ = false;
            const bool need_revoke = (in_flight_->phase == FocusTransferPhase::RevokingSource);
            const bool need_detach = (in_flight_->phase <= FocusTransferPhase::DetachingSource);
            if (active_session_ == key) {
                active_session_ = {};
            }
            if (in_flight_->record.source == key) {
                in_flight_->record.source = {};
            }
            if (worlds_ != nullptr) {
                worlds_->RevokeRenderRight(key);
            }
            if (need_revoke) {
                ReentrancyScope guard(in_observer_callback_);
                InvokeObserverSafely(observers_.on_revoke_input, key, current_revision_, false);
            }
            if (need_detach) {
                ReentrancyScope guard(in_observer_callback_);
                InvokeObserverSafely(observers_.on_detach_source, key, current_revision_);
            }
            return;
        }
        return;
    }

    if (active_session_ == key) {
        interactive_input_allowed_ = false;
        {
            ReentrancyScope guard(in_observer_callback_);
            InvokeObserverSafely(observers_.on_revoke_input, key, current_revision_, false);
            InvokeObserverSafely(observers_.on_detach_source, key, current_revision_);
        }
        ApplyImmediateRestoreOrFallback(key, {}, 0u);
    }
}

void FocusController::OnHostShutdown() {
    if (in_flight_.has_value()) {
        InFlightTransfer failed = std::move(*in_flight_);
        in_flight_.reset();
        --metrics_.in_progress;
        ++metrics_.failed;
        failed.record.outcome = TransferOutcome::Failed;
        failed.record.reason = FocusRejectionReason::HostShuttingDown;
        ArchiveRecord(failed.record);
        {
            ReentrancyScope guard(in_observer_callback_);
            InvokeObserverSafely(
                observers_.on_cancel_preparation,
                failed.record.id,
                failed.record.target);
        }
    }
    const sessions::SessionKey prev = active_session_;
    active_session_ = {};
    interactive_input_allowed_ = false;
    neutral_loading_visible_ = false;
    ++current_revision_.value;
    if (prev.IsValid()) {
        ReentrancyScope guard(in_observer_callback_);
        InvokeObserverSafely(observers_.on_revoke_input, prev, current_revision_, false);
        InvokeObserverSafely(observers_.on_detach_source, prev, current_revision_);
    }
    NotifyCommit(FocusChangeKind::HostShutdown);
}

bool FocusController::HasPendingWork(sessions::SessionKey key) const noexcept {
    return in_flight_.has_value() &&
        (in_flight_->record.target == key || in_flight_->record.source == key);
}

bool FocusController::HasAnyPendingWork() const noexcept {
    return in_flight_.has_value();
}

void FocusController::OnRegistryDestroyed(sessions::SessionRegistry* registry) noexcept {
    if (registry_ == registry) {
        registry_ = nullptr;
    }
}

}  // namespace single_window::core::focus
