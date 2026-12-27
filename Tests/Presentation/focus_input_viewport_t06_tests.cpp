#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <vector>

#include "Runtime/Core/Focus/FocusState.h"
#include "Runtime/Core/Focus/FocusTransfer.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"
#include "Runtime/Core/Worlds/WorldState.h"
#include "Runtime/Presentation/Input/GestureState.h"
#include "Runtime/Presentation/Input/InputGate.h"
#include "Runtime/Presentation/Viewport/CameraState.h"
#include "Runtime/Presentation/Viewport/LayoutState.h"
#include "Runtime/Presentation/Viewport/ViewAttachment.h"

namespace {

using namespace single_window::core::focus;
using namespace single_window::core::sessions;
using namespace single_window::core::worlds;
using namespace single_window::presentation::input;
using namespace single_window::presentation::viewport;

#define REQUIRE(cond)                                                                             \
    do {                                                                                          \
        if (!(cond)) {                                                                            \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n";          \
            std::exit(1);                                                                         \
        }                                                                                         \
    } while (0)

SessionKey OpenReadySession(SessionRegistry& reg, WorldRegistry& worlds, std::uint64_t owner_id, std::uint64_t map_id) {
    const auto opened = reg.BeginOpen(OwnerTag{owner_id});
    REQUIRE(opened.Succeeded());
    REQUIRE(reg.Publish(opened.key) == TransitionStatus::Applied);
    REQUIRE(worlds.BeginMapLoad(opened.key, map_id) == WorldMutationStatus::Applied);
    const auto map = worlds.MapOf(opened.key);
    REQUIRE(map.has_value());
    REQUIRE(worlds.ActivateMap(opened.key, map_id, map->revision.map_revision) == WorldMutationStatus::Applied);
    return opened.key;
}

CameraState MakeCamera(std::uint64_t handle_base, std::uint64_t map_rev, float zoom = 1.25f) {
    CameraState cam{};
    cam.camera_handle = handle_base;
    cam.panel_handle = handle_base + 1000u;
    cam.map_revision = map_rev;
    cam.zoom = zoom;
    cam.pan_x = 12.5f;
    cam.pan_y = -4.0f;
    cam.ortho_size = 5.4f;
    return cam;
}

// Helper running a complete validated transfer step-by-step through Focus + InputGate + ViewAttachment.
TransferId CompleteFullTransfer(
    FocusController& focus,
    InputGate& gate,
    ViewAttachment& viewport,
    WorldRegistry& worlds,
    SessionKey target,
    std::uint64_t& clock_ns) {
    const auto req = focus.RequestTransfer(target, clock_ns);
    REQUIRE(req.accepted);
    clock_ns += 1000u;
    REQUIRE(focus.ConfirmSourceRevoked(req.transfer_id, clock_ns).applied);
    clock_ns += 1000u;
    REQUIRE(focus.ConfirmSourceDetached(req.transfer_id, clock_ns).applied);
    REQUIRE(viewport.Mode() == AttachmentMode::NeutralLoading);
    REQUIRE(focus.Snapshot().neutral_loading_visible);

    const auto map = worlds.MapOf(target);
    const std::uint64_t map_rev = map.has_value() ? map->revision.map_revision : 0u;
    clock_ns += 1000u;
    REQUIRE(focus.ConfirmTargetPrepared(req.transfer_id, map_rev, clock_ns).applied);

    const auto apply = viewport.PrepareTargetView(req.transfer_id, target, map_rev);
    REQUIRE(apply.geometry_valid);
    REQUIRE(viewport.CommitPreparedView(req.transfer_id, target));

    clock_ns += 1000u;
    REQUIRE(focus.CommitTransfer(req.transfer_id, apply.geometry_valid, map_rev, clock_ns).applied);
    REQUIRE(focus.Snapshot().active_session == target);
    REQUIRE(worlds.RenderRightOf(target) == RenderRight::Granted);
    REQUIRE(viewport.VisiblePanelCount() == 1u);
    REQUIRE(viewport.InteractivePanelCount() == 1u);
    REQUIRE(viewport.HiddenInteractivePanelCount() == 0u);
    REQUIRE(gate.InteractiveOwner() == target);
    return req.transfer_id;
}

// Rapid A->B->A concurrent superseding, stale callbacks, and exact B7 accounting.
void TestRapidSupersedingAndB7Accounting() {
    SessionRegistry registry(HostIncarnation{1});
    WorldRegistry worlds(registry);
    const SessionKey a = OpenReadySession(registry, worlds, 1, 100);
    const SessionKey b = OpenReadySession(registry, worlds, 2, 200);

    std::vector<TransferId> cancelled_preps{};
    ViewAttachment viewport;
    viewport.UpdateHostLayout(1920, 1080, 1.0f, false);
    REQUIRE(viewport.RegisterSessionView(a, MakeCamera(10, worlds.MapOf(a)->revision.map_revision)));
    REQUIRE(viewport.RegisterSessionView(b, MakeCamera(20, worlds.MapOf(b)->revision.map_revision)));

    InputGate gate;
    FocusObserverCallbacks obs{};
    obs.on_revoke_input = [&](SessionKey src, FocusRevision, bool) { gate.RevokeOwnerInput(src); };
    obs.on_detach_source = [&](SessionKey, FocusRevision) { viewport.DetachActiveView(true); };
    obs.on_cancel_preparation = [&](TransferId tid, SessionKey) {
        cancelled_preps.push_back(tid);
        viewport.CancelPreparation(tid);
    };
    obs.on_focus_committed = [&](const FocusSnapshot& snap) { gate.ApplyFocusSnapshot(snap); };

    FocusController focus(registry, &worlds, obs);
    std::uint64_t t = 10000u;

    // Initial focus on A.
    const TransferId t_init = CompleteFullTransfer(focus, gate, viewport, worlds, a, t);
    REQUIRE(focus.RecordFirstCorrectFrame(t_init, t + 500u));
    REQUIRE(focus.RecordFirstVisibleResponse(t_init, t + 2000u));
    const auto rec_init = focus.FindTransfer(t_init);
    REQUIRE(rec_init.has_value() && rec_init->InteractionReadyNs().has_value());
    REQUIRE(*rec_init->InteractionReadyNs() == t + 500u);

    // Start A -> B, advance to PreparingTarget, then rapidly supersede with B -> A!
    const auto t_ab = focus.RequestTransfer(b, t += 1000u);
    REQUIRE(t_ab.accepted);
    REQUIRE(focus.ConfirmSourceRevoked(t_ab.transfer_id, t += 1000u).applied);
    REQUIRE(focus.ConfirmSourceDetached(t_ab.transfer_id, t += 1000u).applied);

    const auto t_ba = focus.RequestTransfer(a, t += 500u);
    REQUIRE(t_ba.accepted);
    REQUIRE(cancelled_preps.size() == 1u && cancelled_preps[0] == t_ab.transfer_id);

    // Stale callback for superseded A -> B must be rejected without mutating state!
    REQUIRE(!focus.ConfirmTargetPrepared(t_ab.transfer_id, worlds.MapOf(b)->revision.map_revision, t += 500u).applied);
    REQUIRE(focus.ConfirmTargetPrepared(t_ab.transfer_id, worlds.MapOf(b)->revision.map_revision, t).reason ==
            FocusRejectionReason::StaleTransferId);

    // Finish A -> A (superseding request back to A).
    REQUIRE(focus.ConfirmSourceRevoked(t_ba.transfer_id, t += 500u).applied);
    REQUIRE(focus.ConfirmSourceDetached(t_ba.transfer_id, t += 500u).applied);
    const std::uint64_t rev_a = worlds.MapOf(a)->revision.map_revision;
    REQUIRE(focus.ConfirmTargetPrepared(t_ba.transfer_id, rev_a, t += 500u).applied);
    REQUIRE(viewport.PrepareTargetView(t_ba.transfer_id, a, rev_a).geometry_valid);
    REQUIRE(viewport.CommitPreparedView(t_ba.transfer_id, a));
    REQUIRE(focus.CommitTransfer(t_ba.transfer_id, true, rev_a, t += 500u).applied);

    // Verify superseded attempt stays in the denominator!
    const auto& m = focus.Metrics();
    REQUIRE(m.IsBalanced());
    REQUIRE(m.total_requests == 3u);
    REQUIRE(m.succeeded == 2u);
    REQUIRE(m.superseded == 1u);
    REQUIRE(m.in_progress == 0u);
    REQUIRE(focus.Snapshot().active_session == a);
    REQUIRE(worlds.RenderRightOf(a) == RenderRight::Granted);
    REQUIRE(worlds.RenderRightOf(b) == RenderRight::Revoked);
}

// Drag, click-hold, context menu, held key/value control physical-rest latch,
//    synchronous cancel attribution, separate wheel, and IME composition cancellation.
void TestInputGestureImeHeldKeyAndWheelIsolation() {
    SessionRegistry registry(HostIncarnation{1});
    WorldRegistry worlds(registry);
    const SessionKey a = OpenReadySession(registry, worlds, 1, 100);
    const SessionKey b = OpenReadySession(registry, worlds, 2, 200);

    ViewAttachment viewport;
    viewport.UpdateHostLayout(1920, 1080, 1.0f, false);
    REQUIRE(viewport.RegisterSessionView(a, MakeCamera(10, worlds.MapOf(a)->revision.map_revision)));
    REQUIRE(viewport.RegisterSessionView(b, MakeCamera(20, worlds.MapOf(b)->revision.map_revision)));

    std::vector<SessionKey> gesture_cancel_owners{};
    std::vector<SessionKey> pointer_release_owners{};
    std::vector<SessionKey> ime_cancel_owners{};
    std::vector<SessionKey> menu_close_owners{};

    InputCancelCallbacks icb{};
    icb.on_gesture_cancelled = [&](SessionKey owner, std::uint32_t, GestureKind) {
        gesture_cancel_owners.push_back(owner);
    };
    icb.on_pointer_released = [&](SessionKey owner, std::uint32_t) {
        pointer_release_owners.push_back(owner);
    };
    icb.on_ime_cancelled = [&](SessionKey owner, std::uint64_t, std::uint64_t) {
        ime_cancel_owners.push_back(owner);
    };
    icb.on_menu_closed = [&](SessionKey owner) { menu_close_owners.push_back(owner); };

    InputGate gate(icb);
    FocusObserverCallbacks obs{};
    obs.on_revoke_input = [&](SessionKey src, FocusRevision, bool) {
        const auto rev = gate.RevokeOwnerInput(src);
        // Simulate InputAction.Disable firing a synchronous cancel callback during revocation:
        // must be attributed to original owner A, NEVER to B!
        const auto sync_cancel = gate.OnSynchronousActionCancel(/*control_code=*/87u);
        if (src == a) {
            REQUIRE(sync_cancel.outcome == InputDeliveryOutcome::CancelledAtOriginalOwner);
            REQUIRE(sync_cancel.destination == a);
            REQUIRE(rev.gestures_cancelled == 2u);
            REQUIRE(rev.pointers_released == 2u);
            REQUIRE(rev.ime_cancelled);
            REQUIRE(rev.menu_closed);
            REQUIRE(rev.modifiers_cleared);
        }
    };
    obs.on_detach_source = [&](SessionKey, FocusRevision) { viewport.DetachActiveView(true); };
    obs.on_focus_committed = [&](const FocusSnapshot& snap) { gate.ApplyFocusSnapshot(snap); };

    FocusController focus(registry, &worlds, obs);
    std::uint64_t t = 1000u;
    CompleteFullTransfer(focus, gate, viewport, worlds, a, t);

    // Engage drag (pointer 1), context menu (pointer 2), held key W (87) with Ctrl modifier,
    // wheel, and active IME composition on A.
    REQUIRE(gate.OnPointerDown(1u, 1u, GestureKind::Drag).destination == a);
    REQUIRE(gate.OnPointerDown(2u, 2u, GestureKind::ContextMenu).destination == a);
    REQUIRE(gate.ActiveCaptureCount() == 2u);
    REQUIRE(gate.HasOpenMenu());
    REQUIRE(gate.OnControlPressed(87u, static_cast<std::uint8_t>(ModifierMask::Ctrl)).destination == a);
    REQUIRE(gate.OnWheel(0.0f, 1.0f).destination == a);
    REQUIRE(gate.BeginTextFocus(501u).destination == a);
    const auto ime_rev = gate.BeginImeComposition("ni");
    REQUIRE(ime_rev.has_value());

    // Begin transfer A -> B: input closes immediately, gestures/captures/IME/menu revoked on A!
    const auto req = focus.RequestTransfer(b, t += 1000u);
    REQUIRE(req.accepted);
    REQUIRE(!gate.HasActivePointerCapture());
    REQUIRE(!gate.HasHoverState());
    REQUIRE(!gate.HasOpenMenu());
    REQUIRE(gate.ActiveModifiers() == 0u);
    REQUIRE(!gate.TextFocus().focused && !gate.TextFocus().ime_composing);
    REQUIRE(gesture_cancel_owners.size() == 2u && gesture_cancel_owners[0] == a && gesture_cancel_owners[1] == a);
    REQUIRE(pointer_release_owners.size() == 2u && pointer_release_owners[0] == a);
    REQUIRE(ime_cancel_owners.size() == 1u && ime_cancel_owners[0] == a);
    REQUIRE(menu_close_owners.size() == 1u && menu_close_owners[0] == a);

    // Wheel during transfer is dropped (never routed to A or B).
    REQUIRE(gate.OnWheel(0.0f, -1.0f).outcome == InputDeliveryOutcome::BlockedNoInteractiveOwner);

    // Commit transfer to B.
    REQUIRE(focus.ConfirmSourceRevoked(req.transfer_id, t += 1000u).applied);
    REQUIRE(focus.ConfirmSourceDetached(req.transfer_id, t += 1000u).applied);
    const std::uint64_t rev_b = worlds.MapOf(b)->revision.map_revision;
    REQUIRE(focus.ConfirmTargetPrepared(req.transfer_id, rev_b, t += 1000u).applied);
    REQUIRE(viewport.PrepareTargetView(req.transfer_id, b, rev_b).geometry_valid);
    REQUIRE(viewport.CommitPreparedView(req.transfer_id, b));
    REQUIRE(focus.CommitTransfer(req.transfer_id, true, rev_b, t += 1000u).applied);

    // Late move & up for revoked drag pointer 1 must NOT reach B!
    REQUIRE(gate.OnPointerMove(1u, 100.0f, 200.0f).outcome == InputDeliveryOutcome::BlockedRevokedGestureTail);
    REQUIRE(gate.OnPointerUp(1u, 1u).outcome == InputDeliveryOutcome::BlockedRevokedGestureTail);
    REQUIRE(gate.OnPointerUp(2u, 2u).outcome == InputDeliveryOutcome::BlockedRevokedGestureTail);

    // Late IME commit from A's cancelled composition must NOT reach B!
    REQUIRE(gate.CommitImeComposition(*ime_rev, "nihao").outcome == InputDeliveryOutcome::BlockedStaleComposition);

    // Held key 87 (W) still physically down -> repeat and value-action reads MUST stay blocked on B!
    REQUIRE(gate.OnControlPressed(87u, 0u, /*is_repeat=*/true).outcome ==
            InputDeliveryOutcome::BlockedHeldControlUntilRest);
    REQUIRE(gate.OnControlValueSampled(87u, 1.0f).outcome ==
            InputDeliveryOutcome::BlockedHeldControlUntilRest);

    // Physical release of key 87 is absorbed (not forwarded as orphan key-up to B),
    // and THEN a fresh press of key 87 routes cleanly to B!
    REQUIRE(gate.OnControlReleased(87u, 0u).outcome == InputDeliveryOutcome::BlockedRevokedGestureTail);
    const auto fresh_b = gate.OnControlPressed(87u, 0u, false);
    REQUIRE(fresh_b.outcome == InputDeliveryOutcome::RoutedToActive && fresh_b.destination == b);
    REQUIRE(gate.OnWheel(0.0f, 1.0f).destination == b);
}

// OS focus loss / minimization, target close mid-transfer fallback, DPI/narrow/maximize layout
//    validation, and synchronous reentrancy guard.
void TestOsFocusFallbackLayoutDpiAndReentrancy() {
    SessionRegistry registry(HostIncarnation{1});
    WorldRegistry worlds(registry);
    const SessionKey a = OpenReadySession(registry, worlds, 1, 100);
    const SessionKey b = OpenReadySession(registry, worlds, 2, 200);
    const SessionKey c = OpenReadySession(registry, worlds, 3, 300);

    ViewAttachment viewport;
    const auto lay1 = viewport.UpdateHostLayout(1920, 1080, 1.0f, false);
    REQUIRE(lay1.IsValid() && !lay1.narrow_screen && !lay1.maximized);
    REQUIRE(viewport.UpdateHostLayout(1920, 1080, 1.0f, false).layout_revision == lay1.layout_revision);
    const auto full = viewport.UpdateHostLayout(1920, 1080, 1.0f, false, 0);
    REQUIRE(full.layout_revision != lay1.layout_revision && full.world_rect.height == 1080);
    REQUIRE(viewport.UpdateHostLayout(1600, 900, 1.0f, false, 0).world_rect.width == 1600);
    REQUIRE(!viewport.UpdateHostLayout(0, 0, 1.0f, false, 0).IsValid());
    REQUIRE(viewport.UpdateHostLayout(1920, 1080, 1.0f, false).IsValid());
    REQUIRE(viewport.RegisterSessionView(a, MakeCamera(10, worlds.MapOf(a)->revision.map_revision)));
    REQUIRE(viewport.RegisterSessionView(b, MakeCamera(20, worlds.MapOf(b)->revision.map_revision)));
    REQUIRE(viewport.RegisterSessionView(c, MakeCamera(30, worlds.MapOf(c)->revision.map_revision)));

    InputGate gate;
    FocusController* focus_ptr = nullptr;
    bool attempt_reentrant_transfer = false;
    bool saw_reentrancy_blocked = false;

    FocusObserverCallbacks obs{};
    obs.on_revoke_input = [&](SessionKey src, FocusRevision, bool) {
        gate.RevokeOwnerInput(src);
        if (attempt_reentrant_transfer && focus_ptr != nullptr) {
            attempt_reentrant_transfer = false;
            const auto re = focus_ptr->RequestTransfer(c, 99999u);
            REQUIRE(!re.accepted && re.reason == FocusRejectionReason::ReentrancyBlocked);
            saw_reentrancy_blocked = true;
        }
    };
    obs.on_detach_source = [&](SessionKey, FocusRevision) { viewport.DetachActiveView(true); };
    obs.on_cancel_preparation = [&](TransferId tid, SessionKey) { viewport.CancelPreparation(tid); };
    obs.on_focus_committed = [&](const FocusSnapshot& snap) {
        if (snap.last_change == FocusChangeKind::FallbackRestored &&
            snap.phase == FocusTransferPhase::Idle && !snap.neutral_loading_visible &&
            snap.active_session.IsValid() && viewport.AttachedSession() != snap.active_session) {
            viewport.RestoreSessionView(snap.active_session);
        }
        gate.ApplyFocusSnapshot(snap);
    };
    obs.on_os_focus_changed = [&](const FocusSnapshot& snap) { gate.ApplyFocusSnapshot(snap); };

    FocusController focus(registry, &worlds, obs);
    focus_ptr = &focus;
    std::uint64_t t = 5000u;
    CompleteFullTransfer(focus, gate, viewport, worlds, a, t);

    // OS focus loss & minimization: suspends input without changing active_session.
    REQUIRE(gate.OnPointerDown(1u, 1u, GestureKind::ClickHold).destination == a);
    REQUIRE(focus.SetOsFocusState(OsFocusState::Unfocused, t += 1000u).applied);
    REQUIRE(focus.Snapshot().active_session == a);
    REQUIRE(!focus.Snapshot().interactive_input_allowed);
    REQUIRE(!gate.HasActivePointerCapture());
    REQUIRE(focus.SetOsFocusState(OsFocusState::Minimized, t += 1000u).applied);
    REQUIRE(!focus.Snapshot().interactive_input_allowed);
    REQUIRE(focus.SetOsFocusState(OsFocusState::Focused, t += 1000u).applied);
    REQUIRE(focus.Snapshot().interactive_input_allowed && gate.InteractiveOwner() == a);

    // Mid-transfer DPI + narrow screen + maximize change invalidates stale prepared geometry!
    const auto req_b = focus.RequestTransfer(b, t += 1000u);
    REQUIRE(req_b.accepted);
    REQUIRE(focus.ConfirmSourceRevoked(req_b.transfer_id, t += 1000u).applied);
    REQUIRE(focus.ConfirmSourceDetached(req_b.transfer_id, t += 1000u).applied);
    const std::uint64_t rev_b = worlds.MapOf(b)->revision.map_revision;
    REQUIRE(focus.ConfirmTargetPrepared(req_b.transfer_id, rev_b, t += 1000u).applied);
    REQUIRE(viewport.PrepareTargetView(req_b.transfer_id, b, rev_b).geometry_valid);

    // DPI changes to 1.5x on a narrow screen (1280 / 1.5 = 853 < 1024) before commit!
    const auto lay_narrow = viewport.UpdateHostLayout(1280, 720, 1.5f, false);
    REQUIRE(lay_narrow.IsValid() && lay_narrow.narrow_screen);
    // Stale preparation must be refused by CommitPreparedView and FocusController!
    REQUIRE(!viewport.CommitPreparedView(req_b.transfer_id, b));
    REQUIRE(!focus.CommitTransfer(req_b.transfer_id, /*geometry_valid=*/false, rev_b, t += 500u).applied);

    // Target B closes mid-transfer -> transfer fails, A is restored automatically!
    REQUIRE(registry.Close(b) == CloseStatus::ClosedPhysically);
    viewport.UnregisterSessionView(b);
    REQUIRE(focus.Snapshot().active_session == a);
    REQUIRE(worlds.RenderRightOf(a) == RenderRight::Granted);
    REQUIRE(viewport.AttachedSession() == a);
    REQUIRE(gate.InteractiveOwner() == a);

    // Maximized high-DPI layout + reentrancy guard on transfer A -> C.
    const auto lay_max = viewport.UpdateHostLayout(2560, 1440, 1.25f, true);
    REQUIRE(lay_max.IsValid() && lay_max.maximized && !lay_max.narrow_screen);
    attempt_reentrant_transfer = true;
    CompleteFullTransfer(focus, gate, viewport, worlds, c, t);
    REQUIRE(saw_reentrancy_blocked);

    // Closing C (currently active) falls back deterministically to remaining Ready session A.
    REQUIRE(registry.Close(c) == CloseStatus::ClosedPhysically);
    viewport.UnregisterSessionView(c);
    REQUIRE(focus.Snapshot().active_session == a);
    REQUIRE(viewport.AttachedSession() == a);

    // Closing last session A leaves host cleanly unfocused with zero active panels/captures.
    REQUIRE(registry.Close(a) == CloseStatus::ClosedPhysically);
    viewport.UnregisterSessionView(a);
    REQUIRE(!focus.Snapshot().active_session.IsValid());
    REQUIRE(!focus.Snapshot().interactive_input_allowed);
    REQUIRE(viewport.VisiblePanelCount() == 0u);
    REQUIRE(viewport.HiddenInteractivePanelCount() == 0u);
    REQUIRE(focus.Metrics().IsBalanced());
}

// 20-cycle endurance switching A <-> B with active gestures, held keys, IME, and DPI changes.
void TestTwentyCycleFocusTransferEndurance() {
    SessionRegistry registry(HostIncarnation{1});
    WorldRegistry worlds(registry);
    const SessionKey a = OpenReadySession(registry, worlds, 1, 100);
    const SessionKey b = OpenReadySession(registry, worlds, 2, 200);

    ViewAttachment viewport;
    viewport.UpdateHostLayout(1920, 1080, 1.0f, false);
    REQUIRE(viewport.RegisterSessionView(a, MakeCamera(10, worlds.MapOf(a)->revision.map_revision)));
    REQUIRE(viewport.RegisterSessionView(b, MakeCamera(20, worlds.MapOf(b)->revision.map_revision)));

    InputGate gate;
    FocusObserverCallbacks obs{};
    obs.on_revoke_input = [&](SessionKey src, FocusRevision, bool) { gate.RevokeOwnerInput(src); };
    obs.on_detach_source = [&](SessionKey, FocusRevision) { viewport.DetachActiveView(true); };
    obs.on_cancel_preparation = [&](TransferId tid, SessionKey) { viewport.CancelPreparation(tid); };
    obs.on_focus_committed = [&](const FocusSnapshot& snap) { gate.ApplyFocusSnapshot(snap); };

    FocusController focus(registry, &worlds, obs);
    std::uint64_t t = 100000u;
    CompleteFullTransfer(focus, gate, viewport, worlds, a, t);

    for (int cycle = 1; cycle <= 20; ++cycle) {
        const SessionKey cur = (cycle % 2 == 1) ? a : b;
        const SessionKey nxt = (cycle % 2 == 1) ? b : a;
        REQUIRE(gate.InteractiveOwner() == cur);

        // Start a drag + held key + IME composition on current session before switching.
        REQUIRE(gate.OnPointerDown(1u, 1u, GestureKind::Drag).destination == cur);
        REQUIRE(gate.OnControlPressed(65u, static_cast<std::uint8_t>(ModifierMask::Shift)).destination == cur);
        REQUIRE(gate.BeginTextFocus(static_cast<std::uint64_t>(cycle)).destination == cur);
        const auto ime = gate.BeginImeComposition("abc");
        REQUIRE(ime.has_value());

        if (cycle % 5 == 0) {
            viewport.UpdateHostLayout(2560, 1440, 1.25f, (cycle % 10 == 0));
        }

        CompleteFullTransfer(focus, gate, viewport, worlds, nxt, t);
        REQUIRE(!gate.HasActivePointerCapture());
        REQUIRE(viewport.VisiblePanelCount() == 1u);
        REQUIRE(viewport.HiddenInteractivePanelCount() == 0u);

        // Late drag release, held key repeat, and stale IME must never leak to nxt!
        REQUIRE(gate.OnPointerUp(1u, 1u).outcome == InputDeliveryOutcome::BlockedRevokedGestureTail);
        REQUIRE(gate.OnControlPressed(65u, 0u, true).outcome == InputDeliveryOutcome::BlockedHeldControlUntilRest);
        REQUIRE(gate.OnControlReleased(65u, 0u).outcome == InputDeliveryOutcome::BlockedRevokedGestureTail);
        REQUIRE(gate.CommitImeComposition(*ime, "xyz").outcome == InputDeliveryOutcome::BlockedStaleComposition);
    }

    REQUIRE(focus.Metrics().IsBalanced());
    REQUIRE(focus.Metrics().succeeded == 21u);
    REQUIRE(focus.Metrics().failed == 0u);
    REQUIRE(focus.Metrics().in_progress == 0u);
    REQUIRE(!gate.HasActivePointerCapture());
}

// Regressions (review Dec 18):
//    - R1: Closing source A mid-transfer must NOT prematurely enable inputs on B before B's
//      panel commits, and MUST deliver OnSessionPhysicallyClosed(A) exactly once.
//    - R2: Multi-button pointer press across focus transfer must stay revoked until ALL held
//      buttons are physically released (zero leak of second release to B).
//    - R3: Changing B's map/camera/panel after PrepareTargetView/ConfirmTargetPrepared must
//      invalidate the stale preparation so CommitPreparedView and CommitTransfer refuse it
//      until re-prepared on the new revision.
void TestReviewRegressionsSourceCloseMultiButtonAndStalePrep() {
    struct CloseWatcher final : ISessionCloseParticipant {
        std::vector<SessionKey> physically_closed{};
        void OnSessionClosing(SessionKey) override {}
        void OnSessionPhysicallyClosed(SessionKey key) override { physically_closed.push_back(key); }
        void OnHostShutdown() override {}
        bool HasPendingWork(SessionKey) const noexcept override { return false; }
        bool HasAnyPendingWork() const noexcept override { return false; }
    };

    // R1: Source A closes while transfer A -> B is in ValidatingGeometry.
    {
        SessionRegistry registry(HostIncarnation{1});
        WorldRegistry worlds(registry);
        CloseWatcher watcher;
        registry.AttachCloseParticipant(&watcher);

        const SessionKey a = OpenReadySession(registry, worlds, 1, 100);
        const SessionKey b = OpenReadySession(registry, worlds, 2, 200);

        ViewAttachment viewport;
        viewport.UpdateHostLayout(1920, 1080, 1.0f, false);
        const std::uint64_t rev_b = worlds.MapOf(b)->revision.map_revision;
        REQUIRE(viewport.RegisterSessionView(a, MakeCamera(10, worlds.MapOf(a)->revision.map_revision)));
        REQUIRE(viewport.RegisterSessionView(b, MakeCamera(20, rev_b)));

        InputGate gate;
        FocusObserverCallbacks obs{};
        obs.on_revoke_input = [&](SessionKey src, FocusRevision, bool) { gate.RevokeOwnerInput(src); };
        obs.on_detach_source = [&](SessionKey, FocusRevision) { viewport.DetachActiveView(true); };
        obs.on_focus_committed = [&](const FocusSnapshot& snap) { gate.ApplyFocusSnapshot(snap); };

        FocusController focus(registry, &worlds, obs);
        std::uint64_t t = 10u;
        CompleteFullTransfer(focus, gate, viewport, worlds, a, t);

        const TransferId tid = focus.RequestTransfer(b, ++t).transfer_id;
        REQUIRE(focus.ConfirmSourceRevoked(tid, ++t).applied);
        REQUIRE(focus.ConfirmSourceDetached(tid, ++t).applied);
        REQUIRE(focus.ConfirmTargetPrepared(tid, rev_b, ++t).applied);
        REQUIRE(viewport.PrepareTargetView(tid, b, rev_b).geometry_valid);

        // Close source A before B commits: B MUST NOT receive inputs yet (still 0 visible panels),
        // transfer stays in flight, and A closes cleanly with OnSessionPhysicallyClosed delivered once.
        REQUIRE(registry.Close(a) == CloseStatus::ClosedPhysically);
        viewport.UnregisterSessionView(a);
        REQUIRE(gate.InteractiveOwner() != b);
        REQUIRE(viewport.VisiblePanelCount() == 0u);
        REQUIRE(focus.Snapshot().phase == FocusTransferPhase::ValidatingGeometry);
        REQUIRE(registry.IsPhysicallyClosed(a));
        REQUIRE(watcher.physically_closed.size() == 1u && watcher.physically_closed[0] == a);

        // Completing B's transfer now makes B visible & interactive, without double-notifying A.
        REQUIRE(viewport.CommitPreparedView(tid, b));
        REQUIRE(focus.CommitTransfer(tid, true, rev_b, ++t).applied);
        REQUIRE(gate.InteractiveOwner() == b);
        REQUIRE(viewport.VisiblePanelCount() == 1u);
        REQUIRE(watcher.physically_closed.size() == 1u);

        registry.DetachCloseParticipant(&watcher);
    }

    // R2: Two mouse buttons pressed on same pointer before transfer -> neither release leaks to B.
    {
        SessionRegistry registry(HostIncarnation{2});
        const SessionKey a = registry.BeginOpen(OwnerTag{1}).key;
        REQUIRE(registry.Publish(a) == TransitionStatus::Applied);
        const SessionKey b = registry.BeginOpen(OwnerTag{2}).key;
        REQUIRE(registry.Publish(b) == TransitionStatus::Applied);

        FocusSnapshot snap_a{};
        snap_a.revision = FocusRevision{1};
        snap_a.active_session = a;
        snap_a.interactive_input_allowed = true;

        FocusSnapshot snap_b{};
        snap_b.revision = FocusRevision{2};
        snap_b.active_session = b;
        snap_b.interactive_input_allowed = true;

        // Remaining-button-mask convention: Down(1), Down(3) -> Up(1), Up(0).
        InputGate gate;
        gate.ApplyFocusSnapshot(snap_a);
        REQUIRE(gate.OnPointerDown(1u, 1u, GestureKind::Drag).destination == a);
        REQUIRE(gate.OnPointerDown(1u, 3u, GestureKind::ContextMenu).destination == a);
        gate.ApplyFocusSnapshot(snap_b);
        REQUIRE(gate.OnPointerUp(1u, 1u).outcome == InputDeliveryOutcome::BlockedRevokedGestureTail);
        const auto second_up = gate.OnPointerUp(1u, 0u);
        REQUIRE(second_up.outcome == InputDeliveryOutcome::BlockedRevokedGestureTail);
        REQUIRE(second_up.destination != b);
        // After all buttons are physically up, a fresh press routes cleanly to B.
        REQUIRE(gate.OnPointerDown(1u, 1u, GestureKind::ClickHold).destination == b);

        // Per-button-bit convention: Down(1), Down(2) -> Up(1), Up(2).
        InputGate gate2;
        gate2.ApplyFocusSnapshot(snap_a);
        REQUIRE(gate2.OnPointerDown(1u, 1u, GestureKind::Drag).destination == a);
        REQUIRE(gate2.OnPointerDown(1u, 2u, GestureKind::ContextMenu).destination == a);
        gate2.ApplyFocusSnapshot(snap_b);
        REQUIRE(gate2.OnPointerUp(1u, 1u).outcome == InputDeliveryOutcome::BlockedRevokedGestureTail);
        const auto bit_second_up = gate2.OnPointerUp(1u, 2u);
        REQUIRE(bit_second_up.outcome == InputDeliveryOutcome::BlockedRevokedGestureTail);
        REQUIRE(bit_second_up.destination != b);
        REQUIRE(gate2.OnPointerDown(1u, 1u, GestureKind::ClickHold).destination == b);
    }

    // R3: Map/camera change after preparation invalidates both ViewAttachment and FocusController.
    {
        SessionRegistry registry(HostIncarnation{3});
        WorldRegistry worlds(registry);
        const SessionKey a = OpenReadySession(registry, worlds, 1, 100);
        const SessionKey b = OpenReadySession(registry, worlds, 2, 200);

        ViewAttachment viewport;
        viewport.UpdateHostLayout(1920, 1080, 1.0f, false);
        const std::uint64_t old_rev = worlds.MapOf(b)->revision.map_revision;
        REQUIRE(viewport.RegisterSessionView(a, MakeCamera(10, worlds.MapOf(a)->revision.map_revision)));
        REQUIRE(viewport.RegisterSessionView(b, MakeCamera(20, old_rev)));

        InputGate gate;
        FocusObserverCallbacks obs{};
        obs.on_revoke_input = [&](SessionKey src, FocusRevision, bool) { gate.RevokeOwnerInput(src); };
        obs.on_detach_source = [&](SessionKey, FocusRevision) { viewport.DetachActiveView(true); };
        obs.on_focus_committed = [&](const FocusSnapshot& snap) { gate.ApplyFocusSnapshot(snap); };

        FocusController focus(registry, &worlds, obs);
        std::uint64_t t = 10u;
        CompleteFullTransfer(focus, gate, viewport, worlds, a, t);

        const TransferId tid = focus.RequestTransfer(b, ++t).transfer_id;
        REQUIRE(focus.ConfirmSourceRevoked(tid, ++t).applied);
        REQUIRE(focus.ConfirmSourceDetached(tid, ++t).applied);
        REQUIRE(focus.ConfirmTargetPrepared(tid, old_rev, ++t).applied);
        REQUIRE(viewport.PrepareTargetView(tid, b, old_rev).geometry_valid);

        // Map and camera change on B before commit!
        REQUIRE(worlds.BeginMapLoad(b, 201) == WorldMutationStatus::Applied);
        const std::uint64_t new_rev = worlds.MapOf(b)->revision.map_revision;
        REQUIRE(new_rev != old_rev);
        REQUIRE(worlds.ActivateMap(b, 201, new_rev) == WorldMutationStatus::Applied);
        REQUIRE(viewport.RegisterSessionView(b, MakeCamera(30, new_rev)));

        // Both CommitPreparedView and CommitTransfer MUST refuse the stale preparation!
        REQUIRE(!viewport.CommitPreparedView(tid, b));
        const auto bad_commit = focus.CommitTransfer(tid, true, new_rev, ++t);
        REQUIRE(!bad_commit.applied && bad_commit.reason == FocusRejectionReason::StaleWorldRevision);
        REQUIRE(focus.Snapshot().phase == FocusTransferPhase::PreparingTarget);

        // Re-preparing on new_rev succeeds and commits cleanly!
        REQUIRE(focus.ConfirmTargetPrepared(tid, new_rev, ++t).applied);
        REQUIRE(viewport.PrepareTargetView(tid, b, new_rev).geometry_valid);
        REQUIRE(viewport.CommitPreparedView(tid, b));
        REQUIRE(focus.CommitTransfer(tid, true, new_rev, ++t).applied);
        REQUIRE(focus.Snapshot().active_session == b);
    }
}

}  // namespace

int main() {
    TestRapidSupersedingAndB7Accounting();
    TestInputGestureImeHeldKeyAndWheelIsolation();
    TestOsFocusFallbackLayoutDpiAndReentrancy();
    TestTwentyCycleFocusTransferEndurance();
    TestReviewRegressionsSourceCloseMultiButtonAndStalePrep();

    std::cout << "PASS: All T06 SW-08 focus transfer, input/capture/IME revocation, viewport layout, and 20-cycle endurance tests passed.\n";
    return 0;
}
