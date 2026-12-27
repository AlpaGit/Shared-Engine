#include "Runtime/Bootstrap/Presentation/SessionPresentationCoordinator.h"

#include <vector>

namespace single_window::bootstrap::presentation {

SessionPresentationCoordinator::SessionPresentationCoordinator(
    core::sessions::SessionRegistry& registry,
    core::worlds::WorldRegistry& worlds,
    single_window::presentation::input::InputGate& input_gate,
    single_window::presentation::viewport::ViewAttachment& viewport,
    core::audio::AudioArbiter* audio_arbiter,
    ISessionViewProjector* projector,
    core::focus::FocusControllerConfig focus_config)
    : registry_(registry),
      worlds_(worlds),
      input_gate_(input_gate),
      viewport_(viewport),
      audio_arbiter_(audio_arbiter),
      projector_(projector) {
    core::focus::FocusObserverCallbacks obs{};
    obs.on_revoke_input = [this](core::sessions::SessionKey src, core::focus::FocusRevision, bool) {
        input_gate_.RevokeOwnerInput(src);
    };
    obs.on_detach_source = [this](core::sessions::SessionKey src, core::focus::FocusRevision) {
        // Default to failure before invoking the projector so an exception never looks like success.
        last_detach_projection_ok_ = false;
        presentation_confirmed_ = false;
        viewport_.DetachActiveView(true);
        if (projector_ == nullptr || !src.IsValid()) {
            last_detach_projection_ok_ = true;
            return;
        }
        last_detach_projection_ok_ = HideViewAndTrack(src);
    };
    obs.on_cancel_preparation = [this](core::focus::TransferId tid, core::sessions::SessionKey) {
        viewport_.CancelPreparation(tid);
    };
    obs.on_focus_committed = [this](const core::focus::FocusSnapshot& snap) {
        if (snap.phase == core::focus::FocusTransferPhase::Idle &&
            !snap.neutral_loading_visible &&
            snap.active_session.IsValid()) {
            if (snap.last_change == core::focus::FocusChangeKind::FallbackRestored) {
                RestoreAndConfirmPresentation(snap.active_session);
            } else if (snap.last_change == core::focus::FocusChangeKind::SessionCommitted) {
                const bool exclusive = !HasForeignUnhiddenViews(snap.active_session);
                presentation_confirmed_ = exclusive && (viewport_.AttachedSession() == snap.active_session);
                if (!presentation_confirmed_) {
                    viewport_.DetachActiveView(true);
                    HideViewAndTrack(snap.active_session);
                } else {
                    unhidden_views_.erase(snap.active_session);
                }
            } else {
                presentation_confirmed_ = false;
            }
        } else {
            presentation_confirmed_ = false;
        }

        PublishGuardedSnapshot(snap);
    };
    obs.on_os_focus_changed = [this](const core::focus::FocusSnapshot& snap) {
        PublishGuardedSnapshot(snap);
    };

    focus_ = std::make_unique<core::focus::FocusController>(
        registry_, &worlds_, std::move(obs), focus_config);
    // Let focus revoke the old owner and restore the survivor before discarding the old bindings.
    attached_ = registry_.AttachCloseParticipant(this);
}

SessionPresentationCoordinator::~SessionPresentationCoordinator() {
    if (attached_) {
        registry_.DetachCloseParticipant(this);
    }
}

void SessionPresentationCoordinator::OnSessionClosing(core::sessions::SessionKey key) {
    // A failed projector hide still needs a retry, independent of the saved camera lifetime.
    viewport_.UnregisterSessionView(key);
}

std::uint64_t SessionPresentationCoordinator::CurrentWorldRevision(
    core::sessions::SessionKey key) const noexcept {
    const auto map_opt = worlds_.MapOf(key);
    return map_opt.has_value() ? map_opt->revision.map_revision : 0u;
}

bool SessionPresentationCoordinator::RestoreAndConfirmPresentation(
    core::sessions::SessionKey key,
    core::focus::FocusRejectionReason* out_reason) noexcept {
    if (!key.IsValid() || !registry_.IsReady(key)) {
        presentation_confirmed_ = false;
        viewport_.DetachActiveView(true);
        if (out_reason != nullptr) {
            *out_reason = core::focus::FocusRejectionReason::SessionNotReady;
        }
        return false;
    }
    if (!RetryClearForeignUnhiddenViews(key)) {
        presentation_confirmed_ = false;
        viewport_.DetachActiveView(true);
        if (out_reason != nullptr) {
            *out_reason = core::focus::FocusRejectionReason::PreparationFailed;
        }
        return false;
    }

    // Enforce the exact same layout, camera, panel, and map_revision validation used on
    // normal SwitchToSession transfers.
    const std::uint64_t world_rev = CurrentWorldRevision(key);
    if (!viewport_.RestoreSessionView(key, world_rev)) {
        presentation_confirmed_ = false;
        viewport_.DetachActiveView(true);
        if (out_reason != nullptr) {
            const auto cam = viewport_.SavedCameraOf(key);
            *out_reason = (cam.has_value() && world_rev != 0u && cam->map_revision != world_rev)
                ? core::focus::FocusRejectionReason::StaleWorldRevision
                : core::focus::FocusRejectionReason::GeometryInvalid;
        }
        return false;
    }
    if (!SafeSetViewVisible(key, true)) {
        HideViewAndTrack(key);
        presentation_confirmed_ = false;
        viewport_.DetachActiveView(true);
        if (out_reason != nullptr) {
            *out_reason = core::focus::FocusRejectionReason::PreparationFailed;
        }
        return false;
    }

    unhidden_views_.erase(key);
    presentation_confirmed_ = true;
    return true;
}

bool SessionPresentationCoordinator::SafeSetViewVisible(
    core::sessions::SessionKey key,
    bool visible) noexcept {
    if (projector_ == nullptr || !key.IsValid()) {
        return true;
    }
    try {
        return projector_->SetSessionViewVisible(key, visible);
    } catch (...) {
        return false;
    }
}

bool SessionPresentationCoordinator::HideViewAndTrack(core::sessions::SessionKey key) noexcept {
    if (!key.IsValid()) {
        return true;
    }
    if (SafeSetViewVisible(key, false)) {
        unhidden_views_.erase(key);
        return true;
    }
    unhidden_views_.insert(key);
    return false;
}

bool SessionPresentationCoordinator::RetryClearForeignUnhiddenViews(
    core::sessions::SessionKey allowed_target) noexcept {
    if (unhidden_views_.empty()) {
        return true;
    }
    std::vector<core::sessions::SessionKey> foreign;
    foreign.reserve(unhidden_views_.size());
    for (const auto& k : unhidden_views_) {
        if (k != allowed_target) {
            foreign.push_back(k);
        }
    }
    bool all_cleared = true;
    for (const auto& k : foreign) {
        if (!HideViewAndTrack(k)) {
            all_cleared = false;
        }
    }
    return all_cleared;
}

bool SessionPresentationCoordinator::HasForeignUnhiddenViews(
    core::sessions::SessionKey allowed_target) const noexcept {
    for (const auto& k : unhidden_views_) {
        if (k != allowed_target) {
            return true;
        }
    }
    return false;
}

void SessionPresentationCoordinator::PublishGuardedSnapshot(const core::focus::FocusSnapshot& raw) {
    const auto guarded = ApplyPresentationGuard(raw);
    // Logical fallback can precede projection validation. Rendering must follow the confirmed view.
    if (guarded.active_session.IsValid()) {
        if (worlds_.RenderedSession() != guarded.active_session) {
            worlds_.GrantRenderRight(guarded.active_session);
        }
    } else if (const auto previous = worlds_.RenderedSession()) {
        worlds_.RevokeRenderRight(*previous);
    }
    input_gate_.ApplyFocusSnapshot(guarded);
    last_audio_status_ = core::audio::AudioActionStatus::UnavailableBackend;
    if (audio_arbiter_ != nullptr) {
        last_audio_status_ = audio_arbiter_->ApplyFocusSnapshot(guarded);
    }
}

core::focus::FocusSnapshot SessionPresentationCoordinator::ApplyPresentationGuard(
    const core::focus::FocusSnapshot& raw) const noexcept {
    if (presentation_confirmed_ &&
        raw.active_session.IsValid() &&
        !HasForeignUnhiddenViews(raw.active_session) &&
        viewport_.AttachedSession() == raw.active_session) {
        return raw;
    }
    // Block all interactive input until presentation exclusivity is explicitly confirmed.
    core::focus::FocusSnapshot guarded = raw;
    guarded.interactive_input_allowed = false;
    if (raw.last_change != core::focus::FocusChangeKind::HostShutdown) {
        guarded.active_session = {};
        guarded.neutral_loading_visible = true;
    }
    return guarded;
}

core::focus::FocusSnapshot SessionPresentationCoordinator::Snapshot() const noexcept {
    return ApplyPresentationGuard(focus_->Snapshot());
}

bool SessionPresentationCoordinator::InvalidateProjection(core::sessions::SessionKey owner) {
    if (!registry_.IsOnOwnerThread() || !owner.IsValid() || !presentation_confirmed_) return false;
    const auto raw = focus_->Snapshot();
    if (raw.phase != core::focus::FocusTransferPhase::Idle || raw.active_session != owner) return false;
    presentation_confirmed_ = false;
    viewport_.DetachActiveView(true);
    PublishGuardedSnapshot(raw);
    HideViewAndTrack(owner);
    return true;
}

SwitchSessionResult SessionPresentationCoordinator::SwitchToSession(
    core::sessions::SessionKey target,
    std::uint64_t now_ns) {
    SwitchSessionResult out{};
    if (!registry_.IsOnOwnerThread()) {
        out.reject_reason = core::focus::FocusRejectionReason::WrongThread;
        return out;
    }

    auto confirmed = [&] {
        out.succeeded = true;
        out.active_session = Snapshot().active_session;
        out.audio_status = last_audio_status_;
        const auto revision = CurrentWorldRevision(target);
        const auto camera = viewport_.SavedCameraOf(target);
        if (revision != 0 && camera && camera->map_revision == revision &&
            worlds_.AvailabilityOf(target) == core::worlds::WorldAvailability::Active) {
            out.map_revision = revision;
        }
        out.detail = "Session view confirmed.";
        return out;
    };

    // The logical owner can outlive a failed projection. A normal transfer would reject it as active.
    const auto raw_snap = focus_->Snapshot();
    if (!presentation_confirmed_ &&
        raw_snap.phase == core::focus::FocusTransferPhase::Idle &&
        raw_snap.active_session == target &&
        target.IsValid()) {
        core::focus::FocusRejectionReason reason = core::focus::FocusRejectionReason::None;
        const bool ok = RestoreAndConfirmPresentation(target, &reason);
        PublishGuardedSnapshot(focus_->Snapshot());
        if (ok) {
            return confirmed();
        }
        out.reject_reason = reason;
        out.active_session = Snapshot().active_session;
        out.detail = "Presentation recovery failed camera, world-revision, or exclusivity validation.";
        return out;
    }

    const auto req = focus_->RequestTransfer(target, now_ns);
    if (!req.accepted) {
        out.reject_reason = req.reason;
        out.active_session = Snapshot().active_session;
        out.detail = "FocusController rejected transfer request.";
        return out;
    }
    out.transfer_id = req.transfer_id;

    auto fail_transfer = [&](core::focus::FocusRejectionReason reason, const char* msg) {
        focus_->FailTransfer(req.transfer_id, reason, now_ns);
        out.succeeded = false;
        out.reject_reason = reason;
        out.active_session = Snapshot().active_session;
        out.detail = msg;
        return out;
    };

    const auto rev_step = focus_->ConfirmSourceRevoked(req.transfer_id, now_ns);
    if (!rev_step.applied) {
        return fail_transfer(rev_step.reason, "ConfirmSourceRevoked failed.");
    }
    if (!last_detach_projection_ok_ || !RetryClearForeignUnhiddenViews(target)) {
        return fail_transfer(core::focus::FocusRejectionReason::PreparationFailed,
                             "Projector failed to hide source or foreign session view.");
    }
    const auto detach_step = focus_->ConfirmSourceDetached(req.transfer_id, now_ns);
    if (!detach_step.applied) {
        return fail_transfer(detach_step.reason, "ConfirmSourceDetached failed.");
    }

    const std::uint64_t world_rev = CurrentWorldRevision(target);
    const auto prep_view = viewport_.PrepareTargetView(req.transfer_id, target, world_rev);
    if (!prep_view.geometry_valid) {
        return fail_transfer(core::focus::FocusRejectionReason::GeometryInvalid,
                             "ViewAttachment::PrepareTargetView rejected geometry or camera.");
    }
    const auto prep_step = focus_->ConfirmTargetPrepared(req.transfer_id, world_rev, now_ns);
    if (!prep_step.applied) {
        return fail_transfer(prep_step.reason,
                             "ConfirmTargetPrepared rejected world revision.");
    }

    if (!SafeSetViewVisible(target, true)) {
        // Track target as unhidden if cleanup hide also fails so fallback never creates double visibility.
        HideViewAndTrack(target);
        return fail_transfer(core::focus::FocusRejectionReason::PreparationFailed,
                             "Projector failed to show target session view.");
    }
    if (!viewport_.CommitPreparedView(req.transfer_id, target)) {
        HideViewAndTrack(target);
        return fail_transfer(core::focus::FocusRejectionReason::GeometryInvalid,
                             "ViewAttachment::CommitPreparedView rejected stale layout or camera.");
    }
    const auto commit_step = focus_->CommitTransfer(req.transfer_id, true, world_rev, now_ns);
    if (!commit_step.applied || !presentation_confirmed_) {
        HideViewAndTrack(target);
        viewport_.DetachActiveView(true);
        return fail_transfer(commit_step.applied
                                 ? core::focus::FocusRejectionReason::PreparationFailed
                                 : commit_step.reason,
                             "FocusController::CommitTransfer failed.");
    }

    return confirmed();
}

std::optional<SwitchSessionResult> SessionPresentationCoordinator::PollSelectionTrigger(
    ISessionSelectionTrigger& trigger,
    std::uint64_t now_ns) {
    if (!registry_.IsOnOwnerThread()) {
        SwitchSessionResult rejected{};
        rejected.reject_reason = core::focus::FocusRejectionReason::WrongThread;
        return rejected;
    }
    const auto requested = trigger.PollRequestedSession();
    if (!requested.has_value()) {
        return std::nullopt;
    }
    return SwitchToSession(*requested, now_ns);
}

core::focus::FocusStepResult SessionPresentationCoordinator::SetOsFocusState(
    core::focus::OsFocusState new_state,
    std::uint64_t now_ns) {
    return focus_->SetOsFocusState(new_state, now_ns);
}

}  // namespace single_window::bootstrap::presentation
