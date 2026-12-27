#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <unordered_map>
#include <vector>

#include "Runtime/Core/Audio/AudioIntent.h"
#include "Runtime/Core/Audio/AudioPolicy.h"
#include "Runtime/Core/Focus/FocusState.h"
#include "Runtime/Core/Focus/FocusTransfer.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"
#include "Runtime/Core/Worlds/WorldState.h"
#include "Runtime/Presentation/Input/GestureState.h"
#include "Runtime/Presentation/Input/InputGate.h"
#include "Runtime/Presentation/Viewport/CameraState.h"
#include "Runtime/Presentation/Viewport/ViewAttachment.h"

namespace {

using namespace single_window::core::audio;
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

class IntegrationAudioBackend final : public IAudioBackend {
public:
    struct Entry {
        AudioTrackId track{};
        AudioOwnership ownership = AudioOwnership::SessionOwned;
        bool audible = true;
        float volume = 1.0f;
    };

    std::uint64_t next_id = 1000;
    std::unordered_map<std::uint64_t, Entry> live{};
    std::unordered_map<std::uint64_t, bool> borrowed_audible{};
    std::uint64_t borrowed_destroy_attempts = 0;

    bool IsAvailable() const noexcept override { return true; }

    AudioStartResult StartInstance(
        AudioTrackId track,
        AudioCategory,
        AudioOwnership ownership,
        SessionKey) override {
        const AudioInstanceId id{next_id++};
        live.emplace(id.value, Entry{track, ownership, true, 1.0f});
        return {true, id};
    }

    ReleaseOutcome StopAndReleaseInstance(AudioInstanceId id, AudioOwnership ownership) override {
        if (ownership == AudioOwnership::ClientBorrowed) {
            ++borrowed_destroy_attempts;
            return ReleaseOutcome::Failed;
        }
        live.erase(id.value);
        return ReleaseOutcome::Completed;
    }

    bool SetInstanceAudible(AudioInstanceId id, bool audible) override {
        auto it = live.find(id.value);
        if (it == live.end()) {
            return false;
        }
        it->second.audible = audible;
        return true;
    }

    bool SetInstanceVolume(AudioInstanceId id, float volume) override {
        auto it = live.find(id.value);
        if (it == live.end()) {
            return false;
        }
        it->second.volume = volume;
        return true;
    }

    bool RequestBorrowedTransition(AudioInstanceId id, bool audible) override {
        borrowed_audible[id.value] = audible;
        return true;
    }
};

struct CloseCounter final : ISessionCloseParticipant {
    std::unordered_map<std::uint64_t, int> physical_close_counts{};
    void OnSessionClosing(SessionKey) override {}
    void OnSessionPhysicallyClosed(SessionKey key) override {
        ++physical_close_counts[key.id.value];
    }
    void OnHostShutdown() override {}
    bool HasPendingWork(SessionKey) const noexcept override { return false; }
    bool HasAnyPendingWork() const noexcept override { return false; }
};

CameraState MakeCam(std::uint64_t base, std::uint64_t map_rev) {
    CameraState cam{};
    cam.camera_handle = base;
    cam.panel_handle = base + 100u;
    cam.map_revision = map_rev;
    cam.zoom = 1.0f;
    cam.ortho_size = 5.4f;
    return cam;
}

SessionKey OpenSessionWithMap(
    SessionRegistry& reg,
    WorldRegistry& worlds,
    ViewAttachment& viewport,
    std::uint64_t owner_id,
    std::uint64_t map_id) {
    const auto opened = reg.BeginOpen(OwnerTag{owner_id});
    REQUIRE(opened.Succeeded());
    REQUIRE(reg.Publish(opened.key) == TransitionStatus::Applied);
    REQUIRE(worlds.BeginMapLoad(opened.key, map_id) == WorldMutationStatus::Applied);
    const std::uint64_t rev = worlds.MapOf(opened.key)->revision.map_revision;
    REQUIRE(worlds.ActivateMap(opened.key, map_id, rev) == WorldMutationStatus::Applied);
    REQUIRE(viewport.RegisterSessionView(opened.key, MakeCam(owner_id * 10u, rev)));
    return opened.key;
}

void TestIntegratedFocusInputViewportAudioCoordination() {
    SessionRegistry registry(HostIncarnation{1});
    WorldRegistry worlds(registry);
    IntegrationAudioBackend audio_backend;
    AudioArbiter audio(registry, &audio_backend);
    CloseCounter close_counter;
    registry.AttachCloseParticipant(&close_counter);

    InputGate input_gate;
    ViewAttachment viewport;
    viewport.UpdateHostLayout(1920, 1080, 1.0f, false);

    // Wire FocusController -> InputGate + ViewAttachment + AudioArbiter on a single common revision.
    FocusObserverCallbacks obs{};
    obs.on_revoke_input = [&](SessionKey src, FocusRevision, bool) {
        input_gate.RevokeOwnerInput(src);
    };
    obs.on_detach_source = [&](SessionKey, FocusRevision) {
        viewport.DetachActiveView(true);
    };
    obs.on_cancel_preparation = [&](TransferId tid, SessionKey) {
        viewport.CancelPreparation(tid);
    };
    obs.on_focus_committed = [&](const FocusSnapshot& snap) {
        if (snap.last_change == FocusChangeKind::FallbackRestored &&
            snap.phase == FocusTransferPhase::Idle && !snap.neutral_loading_visible &&
            snap.active_session.IsValid() && viewport.AttachedSession() != snap.active_session) {
            viewport.RestoreSessionView(snap.active_session);
        }
        input_gate.ApplyFocusSnapshot(snap);
        audio.ApplyFocusSnapshot(snap);
    };
    obs.on_os_focus_changed = [&](const FocusSnapshot& snap) {
        input_gate.ApplyFocusSnapshot(snap);
        audio.ApplyFocusSnapshot(snap);
    };

    FocusController focus(registry, &worlds, obs);

    const SessionKey a = OpenSessionWithMap(registry, worlds, viewport, 1, 100);
    const SessionKey b = OpenSessionWithMap(registry, worlds, viewport, 2, 200);
    const SessionKey c = OpenSessionWithMap(registry, worlds, viewport, 3, 300);

    // Declare audio intents for A, B (shared music, different ambience, custom volume), and C (muted).
    REQUIRE(audio.SetSessionIntent({a, AudioTrackId{10}, AudioTrackId{101}, BackgroundAudioRule::MuteAll, false, 0.8f}) ==
            AudioActionStatus::Applied);
    REQUIRE(audio.SetSessionIntent({b, AudioTrackId{10}, AudioTrackId{202}, BackgroundAudioRule::MuteAll, false, 0.5f}) ==
            AudioActionStatus::Applied);
    REQUIRE(audio.SetSessionIntent({c, AudioTrackId{30}, AudioTrackId{303}, BackgroundAudioRule::MuteAll, true, 0.4f}) ==
            AudioActionStatus::Applied);

    std::uint64_t t = 1000u;
    auto run_transfer = [&](SessionKey target) {
        const auto req = focus.RequestTransfer(target, t += 100u);
        REQUIRE(req.accepted);
        REQUIRE(focus.ConfirmSourceRevoked(req.transfer_id, t += 100u).applied);
        REQUIRE(focus.ConfirmSourceDetached(req.transfer_id, t += 100u).applied);
        const std::uint64_t rev = worlds.MapOf(target)->revision.map_revision;
        REQUIRE(focus.ConfirmTargetPrepared(req.transfer_id, rev, t += 100u).applied);
        REQUIRE(viewport.PrepareTargetView(req.transfer_id, target, rev).geometry_valid);
        REQUIRE(viewport.CommitPreparedView(req.transfer_id, target));
        REQUIRE(focus.CommitTransfer(req.transfer_id, true, rev, t += 100u).applied);
    };

    // Focus A: music 10 @ 0.8 volume, ambience 101 @ 0.8 volume, SFX + borrowed track audible.
    run_transfer(a);
    REQUIRE(input_gate.InteractiveOwner() == a);
    REQUIRE(viewport.AttachedSession() == a && viewport.VisiblePanelCount() == 1u);
    REQUIRE(audio.ActiveMusic().has_value() && std::fabs(audio.ActiveMusic()->effective_volume - 0.8f) < 1e-5f);
    const AudioInstanceId music_id_a = audio.ActiveMusic()->instance_id;
    REQUIRE(audio.PlayOneShot(a, AudioTrackId{701}) == AudioActionStatus::Applied);
    REQUIRE(audio.AttachClientBorrowedTrack(a, AudioInstanceId{9001}, AudioTrackId{702}, AudioCategory::Music) ==
            AudioActionStatus::Applied);
    REQUIRE(audio_backend.borrowed_audible.at(9001) == true);

    // Engage 2-button drag on A, start transfer A -> B, then CLOSE source A mid-transfer!
    REQUIRE(input_gate.OnPointerDown(1u, 1u, GestureKind::Drag).destination == a);
    REQUIRE(input_gate.OnPointerDown(1u, 3u, GestureKind::ContextMenu).destination == a);

    const auto tid_ab = focus.RequestTransfer(b, t += 100u).transfer_id;
    REQUIRE(focus.ConfirmSourceRevoked(tid_ab, t += 100u).applied);
    REQUIRE(focus.ConfirmSourceDetached(tid_ab, t += 100u).applied);
    const std::uint64_t rev_b1 = worlds.MapOf(b)->revision.map_revision;
    REQUIRE(focus.ConfirmTargetPrepared(tid_ab, rev_b1, t += 100u).applied);
    REQUIRE(viewport.PrepareTargetView(tid_ab, b, rev_b1).geometry_valid);

    // Source A closes mid-transfer: A closes physically with exact-once notification,
    // B stays non-interactive (0 visible panels), and A's borrowed track is detached (never destroyed).
    REQUIRE(registry.Close(a) == CloseStatus::ClosedPhysically);
    viewport.UnregisterSessionView(a);
    REQUIRE(close_counter.physical_close_counts[a.id.value] == 1);
    REQUIRE(input_gate.InteractiveOwner() != b);
    REQUIRE(viewport.VisiblePanelCount() == 0u);
    REQUIRE(audio_backend.borrowed_destroy_attempts == 0u);

    // B changes map mid-transfer -> stale prep rejected, re-prepared, then committed cleanly!
    REQUIRE(worlds.BeginMapLoad(b, 201) == WorldMutationStatus::Applied);
    const std::uint64_t rev_b2 = worlds.MapOf(b)->revision.map_revision;
    REQUIRE(worlds.ActivateMap(b, 201, rev_b2) == WorldMutationStatus::Applied);
    REQUIRE(viewport.RegisterSessionView(b, MakeCam(220u, rev_b2)));
    REQUIRE(!viewport.CommitPreparedView(tid_ab, b));
    REQUIRE(focus.CommitTransfer(tid_ab, true, rev_b2, t += 100u).reason == FocusRejectionReason::StaleWorldRevision);

    REQUIRE(focus.ConfirmTargetPrepared(tid_ab, rev_b2, t += 100u).applied);
    REQUIRE(viewport.PrepareTargetView(tid_ab, b, rev_b2).geometry_valid);
    REQUIRE(viewport.CommitPreparedView(tid_ab, b));
    REQUIRE(focus.CommitTransfer(tid_ab, true, rev_b2, t += 100u).applied);

    // B is now active: shared music preserved at B's 0.5 volume, ambience switched to 202,
    // both button releases of A's revoked drag are absorbed without leaking to B!
    REQUIRE(input_gate.InteractiveOwner() == b);
    REQUIRE(viewport.AttachedSession() == b && viewport.HiddenInteractivePanelCount() == 0u);
    REQUIRE(audio.ActiveMusic()->instance_id == music_id_a);
    REQUIRE(std::fabs(audio.ActiveMusic()->effective_volume - 0.5f) < 1e-5f);
    REQUIRE(audio.ActiveAmbience()->track_id.value == 202u);
    REQUIRE(input_gate.OnPointerUp(1u, 1u).outcome == InputDeliveryOutcome::BlockedRevokedGestureTail);
    REQUIRE(input_gate.OnPointerUp(1u, 0u).outcome == InputDeliveryOutcome::BlockedRevokedGestureTail);
    REQUIRE(close_counter.physical_close_counts[a.id.value] == 1);

    // Transfer to muted session C + OS focus round-trip -> C stays muted across refocus.
    run_transfer(c);
    REQUIRE(!audio.ActiveMusic()->audible && !audio.ActiveAmbience()->audible);
    REQUIRE(audio.AttachClientBorrowedTrack(c, AudioInstanceId{9002}, AudioTrackId{703}, AudioCategory::Music) ==
            AudioActionStatus::Applied);
    REQUIRE(audio_backend.borrowed_audible.at(9002) == false);
    REQUIRE(focus.SetOsFocusState(OsFocusState::Unfocused, t += 100u).applied);
    REQUIRE(focus.SetOsFocusState(OsFocusState::Focused, t += 100u).applied);
    REQUIRE(!audio.ActiveMusic()->audible && audio_backend.borrowed_audible.at(9002) == false);

    // Close remaining sessions -> clean zero balance across Focus, Viewport, Audio, and Registry.
    REQUIRE(registry.Close(b) == CloseStatus::ClosedPhysically);
    viewport.UnregisterSessionView(b);
    REQUIRE(registry.Close(c) == CloseStatus::ClosedPhysically);
    viewport.UnregisterSessionView(c);

    REQUIRE(close_counter.physical_close_counts[b.id.value] == 1);
    REQUIRE(close_counter.physical_close_counts[c.id.value] == 1);
    REQUIRE(!focus.Snapshot().active_session.IsValid());
    REQUIRE(viewport.VisiblePanelCount() == 0u && viewport.HiddenInteractivePanelCount() == 0u);
    REQUIRE(audio.ActiveOwnedInstanceCount() == 0u && audio_backend.live.empty());
    REQUIRE(audio.Balance().IsBalanced() && audio_backend.borrowed_destroy_attempts == 0u);
    REQUIRE(focus.Metrics().IsBalanced());
    REQUIRE(registry.CanCompleteHostShutdown());

    registry.DetachCloseParticipant(&close_counter);
}

// Regression: Alt+Tab (OS focus loss + regain) during an in-flight transfer after B is prepared
// must keep NeutralLoading active, never re-attach A, preserve B's prepared view, and allow B
// to commit cleanly once the transfer completes.
void TestAltTabDuringInFlightTransferPreservesNeutralAndPreparedTarget() {
    SessionRegistry registry(HostIncarnation{2});
    WorldRegistry worlds(registry);
    IntegrationAudioBackend audio_backend;
    AudioArbiter audio(registry, &audio_backend);

    InputGate input_gate;
    ViewAttachment viewport;
    viewport.UpdateHostLayout(1920, 1080, 1.0f, false);

    FocusObserverCallbacks obs{};
    obs.on_revoke_input = [&](SessionKey src, FocusRevision, bool) {
        input_gate.RevokeOwnerInput(src);
    };
    obs.on_detach_source = [&](SessionKey, FocusRevision) {
        viewport.DetachActiveView(true);
    };
    obs.on_cancel_preparation = [&](TransferId tid, SessionKey) {
        viewport.CancelPreparation(tid);
    };
    obs.on_focus_committed = [&](const FocusSnapshot& snap) {
        if (snap.last_change == FocusChangeKind::FallbackRestored &&
            snap.phase == FocusTransferPhase::Idle && !snap.neutral_loading_visible &&
            snap.active_session.IsValid() && viewport.AttachedSession() != snap.active_session) {
            viewport.RestoreSessionView(snap.active_session);
        }
        input_gate.ApplyFocusSnapshot(snap);
        audio.ApplyFocusSnapshot(snap);
    };
    obs.on_os_focus_changed = [&](const FocusSnapshot& snap) {
        input_gate.ApplyFocusSnapshot(snap);
        audio.ApplyFocusSnapshot(snap);
    };

    FocusController focus(registry, &worlds, obs);
    const SessionKey a = OpenSessionWithMap(registry, worlds, viewport, 1, 100);
    const SessionKey b = OpenSessionWithMap(registry, worlds, viewport, 2, 200);

    std::uint64_t t = 5000u;
    const auto init = focus.RequestTransfer(a, t += 100u);
    REQUIRE(init.accepted);
    REQUIRE(focus.ConfirmSourceRevoked(init.transfer_id, t += 100u).applied);
    REQUIRE(focus.ConfirmSourceDetached(init.transfer_id, t += 100u).applied);
    const std::uint64_t rev_a = worlds.MapOf(a)->revision.map_revision;
    REQUIRE(focus.ConfirmTargetPrepared(init.transfer_id, rev_a, t += 100u).applied);
    REQUIRE(viewport.PrepareTargetView(init.transfer_id, a, rev_a).geometry_valid);
    REQUIRE(viewport.CommitPreparedView(init.transfer_id, a));
    REQUIRE(focus.CommitTransfer(init.transfer_id, true, rev_a, t += 100u).applied);
    REQUIRE(viewport.AttachedSession() == a && viewport.VisiblePanelCount() == 1u);

    // Begin transfer A -> B and prepare B.
    const auto req_b = focus.RequestTransfer(b, t += 100u);
    REQUIRE(req_b.accepted);
    REQUIRE(focus.ConfirmSourceRevoked(req_b.transfer_id, t += 100u).applied);
    REQUIRE(focus.ConfirmSourceDetached(req_b.transfer_id, t += 100u).applied);
    const std::uint64_t rev_b = worlds.MapOf(b)->revision.map_revision;
    REQUIRE(focus.ConfirmTargetPrepared(req_b.transfer_id, rev_b, t += 100u).applied);
    REQUIRE(viewport.PrepareTargetView(req_b.transfer_id, b, rev_b).geometry_valid);
    REQUIRE(viewport.Mode() == AttachmentMode::NeutralLoading);

    // Alt+Tab out and back in while transfer A -> B is in ValidatingGeometry!
    REQUIRE(focus.SetOsFocusState(OsFocusState::Unfocused, t += 100u).applied);
    REQUIRE(focus.Snapshot().neutral_loading_visible);
    REQUIRE(viewport.Mode() == AttachmentMode::NeutralLoading);
    REQUIRE(viewport.VisiblePanelCount() == 0u);
    REQUIRE(!input_gate.InteractiveOwner().IsValid());

    REQUIRE(focus.SetOsFocusState(OsFocusState::Focused, t += 100u).applied);
    REQUIRE(focus.Snapshot().neutral_loading_visible);
    REQUIRE(viewport.Mode() == AttachmentMode::NeutralLoading);
    REQUIRE(viewport.VisiblePanelCount() == 0u);
    REQUIRE(!input_gate.InteractiveOwner().IsValid());

    // B's prepared view MUST still be intact and commit cleanly!
    REQUIRE(viewport.CommitPreparedView(req_b.transfer_id, b));
    REQUIRE(focus.CommitTransfer(req_b.transfer_id, true, rev_b, t += 100u).applied);
    REQUIRE(viewport.Mode() == AttachmentMode::AttachedSession);
    REQUIRE(viewport.AttachedSession() == b && viewport.VisiblePanelCount() == 1u);
    REQUIRE(input_gate.InteractiveOwner() == b);

    // Also test committing a transfer while OS focus is still Unfocused, then regaining OS focus:
    // view commits cleanly without enabling inputs until OS focus returns.
    const auto req_a = focus.RequestTransfer(a, t += 100u);
    REQUIRE(req_a.accepted);
    REQUIRE(focus.ConfirmSourceRevoked(req_a.transfer_id, t += 100u).applied);
    REQUIRE(focus.ConfirmSourceDetached(req_a.transfer_id, t += 100u).applied);
    REQUIRE(focus.ConfirmTargetPrepared(req_a.transfer_id, rev_a, t += 100u).applied);
    REQUIRE(viewport.PrepareTargetView(req_a.transfer_id, a, rev_a).geometry_valid);
    REQUIRE(focus.SetOsFocusState(OsFocusState::Unfocused, t += 100u).applied);
    REQUIRE(viewport.Mode() == AttachmentMode::NeutralLoading && viewport.VisiblePanelCount() == 0u);
    REQUIRE(viewport.CommitPreparedView(req_a.transfer_id, a));
    REQUIRE(focus.CommitTransfer(req_a.transfer_id, true, rev_a, t += 100u).applied);
    REQUIRE(viewport.AttachedSession() == a && viewport.VisiblePanelCount() == 1u);
    REQUIRE(!focus.Snapshot().neutral_loading_visible);
    REQUIRE(!input_gate.InteractiveOwner().IsValid());
    REQUIRE(focus.SetOsFocusState(OsFocusState::Focused, t += 100u).applied);
    REQUIRE(viewport.AttachedSession() == a && input_gate.InteractiveOwner() == a);

    REQUIRE(registry.Close(a) == CloseStatus::ClosedPhysically);
    viewport.UnregisterSessionView(a);
    REQUIRE(registry.Close(b) == CloseStatus::ClosedPhysically);
    viewport.UnregisterSessionView(b);
    REQUIRE(registry.CanCompleteHostShutdown());
}

}  // namespace

int main() {
    TestIntegratedFocusInputViewportAudioCoordination();
    TestAltTabDuringInFlightTransferPreservesNeutralAndPreparedTarget();
    std::cout << "PASS: Integrated Focus + Input + Viewport + Audio coordination tests passed.\n";
    return 0;
}
