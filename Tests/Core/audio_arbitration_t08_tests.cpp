#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <unordered_map>
#include <vector>

#include "Runtime/Core/Audio/AudioIntent.h"
#include "Runtime/Core/Audio/AudioPolicy.h"
#include "Runtime/Core/Focus/FocusState.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

namespace {

using namespace single_window::core::audio;
using namespace single_window::core::focus;
using namespace single_window::core::sessions;

#define REQUIRE(cond)                                                                             \
    do {                                                                                          \
        if (!(cond)) {                                                                            \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n";          \
            std::exit(1);                                                                         \
        }                                                                                         \
    } while (0)

SessionKey OpenReady(SessionRegistry& reg, std::uint64_t owner_id) {
    const auto opened = reg.BeginOpen(OwnerTag{owner_id});
    REQUIRE(opened.Succeeded());
    REQUIRE(reg.Publish(opened.key) == TransitionStatus::Applied);
    return opened.key;
}

FocusSnapshot MakeFocus(SessionKey active, OsFocusState os = OsFocusState::Focused, std::uint64_t rev = 1) {
    FocusSnapshot snap{};
    snap.revision = FocusRevision{rev};
    snap.active_session = active;
    snap.os_focus = os;
    snap.interactive_input_allowed = active.IsValid() && os == OsFocusState::Focused;
    return snap;
}

class FakeAudioBackend final : public IAudioBackend {
public:
    struct LiveRecord {
        AudioTrackId track{};
        AudioCategory category = AudioCategory::OneShotSfx;
        AudioOwnership ownership = AudioOwnership::SessionOwned;
        SessionKey owner{};
        bool audible = true;
        float volume = 1.0f;
    };

    bool available = true;
    bool fail_next_start = false;
    bool reject_volume = false;
    bool async_release_session_owned = false;
    bool async_release_host_owned = false;
    std::uint64_t next_id = 100;

    std::uint64_t start_calls = 0;
    std::uint64_t stop_release_calls = 0;
    std::uint64_t borrowed_destroy_attempts = 0;
    std::uint64_t borrowed_transition_calls = 0;
    std::unordered_map<std::uint64_t, LiveRecord> live{};
    std::unordered_map<std::uint64_t, bool> borrowed_audible{};
    std::vector<AudioInstanceId> pending_async_ids{};

    bool IsAvailable() const noexcept override { return available; }

    AudioStartResult StartInstance(
        AudioTrackId track,
        AudioCategory category,
        AudioOwnership ownership,
        SessionKey logical_owner) override {
        ++start_calls;
        if (!available || fail_next_start) {
            fail_next_start = false;
            return {false, {}};
        }
        const AudioInstanceId id{next_id++};
        live.emplace(id.value, LiveRecord{track, category, ownership, logical_owner, true});
        return {true, id};
    }

    ReleaseOutcome StopAndReleaseInstance(
        AudioInstanceId instance_id,
        AudioOwnership ownership) override {
        ++stop_release_calls;
        if (ownership == AudioOwnership::ClientBorrowed) {
            ++borrowed_destroy_attempts;
            return ReleaseOutcome::Failed;
        }
        const bool is_async = (ownership == AudioOwnership::SessionOwned && async_release_session_owned) ||
                              (ownership == AudioOwnership::HostOwned && async_release_host_owned);
        if (is_async) {
            pending_async_ids.push_back(instance_id);
            return ReleaseOutcome::Pending;
        }
        live.erase(instance_id.value);
        return ReleaseOutcome::Completed;
    }

    bool SetInstanceAudible(AudioInstanceId instance_id, bool audible) override {
        auto it = live.find(instance_id.value);
        if (it == live.end()) {
            return false;
        }
        it->second.audible = audible;
        return true;
    }

    bool SetInstanceVolume(AudioInstanceId id, float volume) override {
        const auto it = live.find(id.value);
        if (reject_volume || it == live.end()) return false;
        it->second.volume = volume;
        return true;
    }

    bool RequestBorrowedTransition(AudioInstanceId instance_id, bool audible) override {
        ++borrowed_transition_calls;
        borrowed_audible[instance_id.value] = audible;
        return true;
    }

    std::optional<std::size_t> ObservedLiveOwnedInstanceCount() const noexcept override {
        return live.size();
    }

    void FinalizeAsync(AudioInstanceId id) { live.erase(id.value); }
};

void TestRejectedGainKeepsLastAppliedVolume() {
    SessionRegistry reg(HostIncarnation{4});
    FakeAudioBackend backend;
    AudioArbiter arbiter(reg, &backend);
    const auto key = OpenReady(reg, 1);
    REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(key, OsFocusState::Focused, 1)) == AudioActionStatus::Applied);
    SessionAudioIntent intent{};
    intent.owner = key;
    intent.music = AudioTrackId{20};
    intent.volume_scale = 0.7f;
    backend.reject_volume = true;
    REQUIRE(arbiter.SetSessionIntent(intent) == AudioActionStatus::RejectedControl);
    REQUIRE(arbiter.PlayOneShot(key, AudioTrackId{12}) == AudioActionStatus::RejectedControl);
    REQUIRE(backend.live.empty());
    REQUIRE(arbiter.Balance().released_owned == 2u);
    REQUIRE(!arbiter.ActiveMusic());

    backend.reject_volume = false;
    REQUIRE(arbiter.SetSessionIntent(intent) == AudioActionStatus::Applied);
    backend.reject_volume = true;
    intent.volume_scale = 0.3f;
    REQUIRE(arbiter.SetSessionIntent(intent) == AudioActionStatus::RejectedControl);
    REQUIRE(arbiter.ActiveMusic() && arbiter.ActiveMusic()->effective_volume == 0.7f);
    backend.reject_volume = false;
    REQUIRE(arbiter.SetSessionIntent(intent) == AudioActionStatus::Applied);
    REQUIRE(backend.live.size() == 1u && backend.live.begin()->second.volume == 0.3f);
    REQUIRE(backend.start_calls == 3u);
    REQUIRE(reg.Close(key) == CloseStatus::ClosedPhysically);
}

// Same track preserved, different track switched, pre-focus intent arrival,
//    map ambience arbitration, and background SFX suppression without replay.
void TestTrackPreservationPreFocusAmbienceAndBackgroundSfx() {
    SessionRegistry reg(HostIncarnation{1});
    FakeAudioBackend backend;
    AudioArbiter arbiter(reg, &backend);
    REQUIRE(arbiter.ControlStatus() == AudioControlStatus::Available);

    const SessionKey a = OpenReady(reg, 1);
    const SessionKey b = OpenReady(reg, 2);

    // Focus on A and declare A's music (M1) + ambience (AMB1).
    REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(a, OsFocusState::Focused, 1)) == AudioActionStatus::Applied);
    REQUIRE(arbiter.SetSessionIntent({a, AudioTrackId{10}, AudioTrackId{100}, BackgroundAudioRule::MuteAll, false, 1.0f}) ==
            AudioActionStatus::Applied);
    REQUIRE(arbiter.ActiveMusicCount() == 1u && arbiter.ActiveAmbienceCount() == 1u);
    const auto a_music = arbiter.ActiveMusic();
    const auto a_amb = arbiter.ActiveAmbience();
    REQUIRE(a_music.has_value() && a_music->track_id.value == 10u && a_music->ownership == AudioOwnership::HostOwned);
    REQUIRE(a_amb.has_value() && a_amb->track_id.value == 100u && a_amb->ownership == AudioOwnership::HostOwned);

    // B arrives with its own intent BEFORE receiving focus: same music M1, different ambience AMB2.
    // Must NOT disturb A's active playback or mutate A's stored intent!
    const std::uint64_t starts_before_b = backend.start_calls;
    REQUIRE(arbiter.SetSessionIntent({b, AudioTrackId{10}, AudioTrackId{200}, BackgroundAudioRule::MuteAll, false, 1.0f}) ==
            AudioActionStatus::Applied);
    REQUIRE(backend.start_calls == starts_before_b);
    REQUIRE(arbiter.ActiveAmbience()->track_id.value == 100u);
    REQUIRE(arbiter.IntentOf(a)->ambience->value == 100u);

    // Background B triggers one-shot SFX -> suppressed immediately, NOT started.
    REQUIRE(arbiter.PlayOneShot(b, AudioTrackId{501}) == AudioActionStatus::SuppressedBackground);
    REQUIRE(arbiter.Balance().suppressed_background_sfx == 1u);
    REQUIRE(backend.start_calls == starts_before_b);

    // Focused A plays one-shot SFX -> started as SessionOwned.
    REQUIRE(arbiter.PlayOneShot(a, AudioTrackId{502}) == AudioActionStatus::Applied);
    REQUIRE(backend.start_calls == starts_before_b + 1u);

    // Switch validated focus A -> B:
    // - Music M1 is identical -> preserved with exact same instance_id (0 stop, 0 recreate)!
    // - Ambience changes AMB1 -> AMB2 (old stopped, new started).
    // - B's past suppressed SFX is NEVER replayed!
    const std::uint64_t starts_before_switch = backend.start_calls;
    REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(b, OsFocusState::Focused, 2)) == AudioActionStatus::Applied);
    REQUIRE(arbiter.ActiveMusic()->instance_id == a_music->instance_id);
    REQUIRE(arbiter.ActiveAmbience()->track_id.value == 200u);
    REQUIRE(arbiter.ActiveAmbience()->instance_id != a_amb->instance_id);
    // Only 1 new start (AMB2), zero replay of B's suppressed SFX!
    REQUIRE(backend.start_calls == starts_before_switch + 1u);
    REQUIRE(arbiter.ActiveMusicCount() == 1u && arbiter.ActiveAmbienceCount() == 1u);

    // Switch B's music to different track M2 -> stops M1, starts M2.
    REQUIRE(arbiter.SetSessionIntent({b, AudioTrackId{20}, AudioTrackId{200}, BackgroundAudioRule::MuteAll, false, 1.0f}) ==
            AudioActionStatus::Applied);
    REQUIRE(arbiter.ActiveMusic()->track_id.value == 20u);
    REQUIRE(arbiter.ActiveMusic()->instance_id != a_music->instance_id);
    REQUIRE(arbiter.Balance().IsBalanced());
}

// OS focus loss, ClientBorrowed non-destruction, async release gating physical close,
//    start failure, unavailable audio service, and closing first then last account.
void TestOsFocusBorrowedAsyncReleaseFailureUnavailableAndShutdown() {
    SessionRegistry reg(HostIncarnation{1});
    FakeAudioBackend backend;
    AudioArbiter arbiter(reg, &backend);

    const SessionKey a = OpenReady(reg, 1);
    const SessionKey b = OpenReady(reg, 2);

    REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(a, OsFocusState::Focused, 1)) == AudioActionStatus::Applied);
    REQUIRE(arbiter.SetSessionIntent({a, AudioTrackId{10}, AudioTrackId{100}, BackgroundAudioRule::MuteAll, false, 1.0f}) ==
            AudioActionStatus::Applied);
    REQUIRE(arbiter.SetSessionIntent({b, AudioTrackId{10}, AudioTrackId{100}, BackgroundAudioRule::MuteAll, false, 1.0f}) ==
            AudioActionStatus::Applied);

    // Attach a client-controlled track for A -> transitioned audible when A is focused.
    const AudioInstanceId borrowed_a{9001u};
    REQUIRE(arbiter.AttachClientBorrowedTrack(a, borrowed_a, AudioTrackId{777}, AudioCategory::Music) ==
            AudioActionStatus::Applied);
    REQUIRE(backend.borrowed_audible[borrowed_a.value] == true);

    // Play a SessionOwned SFX on A.
    REQUIRE(arbiter.PlayOneShot(a, AudioTrackId{505}) == AudioActionStatus::Applied);

    // OS focus loss -> mutes music, ambience, session SFX, and borrowed track without destroying them.
    REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(a, OsFocusState::Unfocused, 2)) ==
            AudioActionStatus::PreservedExisting);
    REQUIRE(!arbiter.ActiveMusic()->audible && !arbiter.ActiveAmbience()->audible);
    REQUIRE(backend.borrowed_audible[borrowed_a.value] == false);
    REQUIRE(arbiter.PlayOneShot(a, AudioTrackId{506}) == AudioActionStatus::SuppressedBackground);

    // OS focus regain -> restores audibility cleanly without recreating instances.
    REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(a, OsFocusState::Focused, 3)) ==
            AudioActionStatus::PreservedExisting);
    REQUIRE(arbiter.ActiveMusic()->audible && arbiter.ActiveAmbience()->audible);
    REQUIRE(backend.borrowed_audible[borrowed_a.value] == true);

    // Start failure on SFX is reported cleanly without corrupting balance.
    backend.fail_next_start = true;
    REQUIRE(arbiter.PlayOneShot(a, AudioTrackId{507}) == AudioActionStatus::StartFailed);
    REQUIRE(arbiter.Balance().failed_starts == 1u);
    REQUIRE(arbiter.Balance().IsBalanced());

    // Enable async release for SessionOwned instances, then close FIRST account A:
    // - A's ClientBorrowed track is detached (NEVER destroyed!).
    // - A's SessionOwned SFX enters ReleasingAsync, keeping A from physical closure until confirmed!
    // - HostOwned music & ambience stay alive because B is still Ready!
    backend.async_release_session_owned = true;
    const auto close_a = reg.Close(a);
    REQUIRE(close_a == CloseStatus::ClosedLogicallyPendingDrain);
    REQUIRE(!reg.IsPhysicallyClosed(a));
    REQUIRE(arbiter.PendingAsyncReleaseCount() == 1u);
    REQUIRE(backend.borrowed_destroy_attempts == 0u);
    REQUIRE(arbiter.Balance().borrowed_detached == 1u);
    REQUIRE(arbiter.ActiveMusicCount() == 1u && arbiter.ActiveAmbienceCount() == 1u);

    // Confirm async release of A's SFX -> A drains cleanly and reaches physical closure!
    REQUIRE(backend.pending_async_ids.size() == 1u);
    const AudioInstanceId sfx_id = backend.pending_async_ids.front();
    backend.FinalizeAsync(sfx_id);
    REQUIRE(arbiter.CompleteInstanceRelease(sfx_id, true) == AudioActionStatus::Applied);
    REQUIRE(reg.IsPhysicallyClosed(a));
    REQUIRE(arbiter.PendingAsyncReleaseCount() == 0u);

    // Focus moves to remaining account B (same M1+AMB1 preserved without restart); B keeps playing cleanly.
    REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(b, OsFocusState::Focused, 4)) ==
            AudioActionStatus::PreservedExisting);
    REQUIRE(arbiter.ActiveMusicCount() == 1u && arbiter.ActiveAmbienceCount() == 1u);

    // Close LAST account B -> HostOwned music and ambience MUST also be stopped & released!
    backend.async_release_session_owned = false;
    REQUIRE(reg.Close(b) == CloseStatus::ClosedPhysically);
    REQUIRE(arbiter.ActiveMusicCount() == 0u);
    REQUIRE(arbiter.ActiveAmbienceCount() == 0u);
    REQUIRE(arbiter.ActiveOwnedInstanceCount() == 0u);
    REQUIRE(arbiter.PendingAsyncReleaseCount() == 0u);
    REQUIRE(backend.live.empty());
    REQUIRE(arbiter.Balance().IsBalanced());
    REQUIRE(arbiter.Balance().borrowed_destroyed == 0u);
    REQUIRE(reg.CanCompleteHostShutdown());

    // Unavailable audio service reports unavailability explicitly without crashing.
    SessionRegistry reg2(HostIncarnation{2});
    AudioArbiter no_audio(reg2, nullptr);
    const SessionKey s = OpenReady(reg2, 10);
    REQUIRE(no_audio.ControlStatus() == AudioControlStatus::Unavailable);
    REQUIRE(no_audio.ApplyFocusSnapshot(MakeFocus(s)) == AudioActionStatus::UnavailableBackend);
    REQUIRE(no_audio.SetSessionIntent({s, AudioTrackId{1}, std::nullopt, BackgroundAudioRule::MuteAll, false, 1.0f}) ==
            AudioActionStatus::UnavailableBackend);
    REQUIRE(no_audio.PlayOneShot(s, AudioTrackId{2}) == AudioActionStatus::UnavailableBackend);
    REQUIRE(no_audio.Balance().IsBalanced());
}

// Regression (review Dec 18, R4): user_muted and volume_scale apply uniformly across
//    already-playing SFX, newly attached ClientBorrowed tracks, OS focus round-trips, and host slots.
void TestReviewRegressionUniformMuteAndVolumeScale() {
    SessionRegistry reg(HostIncarnation{3});
    FakeAudioBackend backend;
    AudioArbiter arbiter(reg, &backend);
    const SessionKey a = OpenReady(reg, 1);

    REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(a, OsFocusState::Focused, 1)) == AudioActionStatus::Applied);
    REQUIRE(arbiter.PlayOneShot(a, AudioTrackId{55}) == AudioActionStatus::Applied);
    REQUIRE(backend.live.at(100).audible == true);

    // Muting A must immediately silence already-playing SFX AND cause newly attached
    // ClientBorrowed tracks to start inaudible.
    SessionAudioIntent muted{};
    muted.owner = a;
    muted.music = AudioTrackId{10};
    muted.user_muted = true;
    muted.volume_scale = 0.5f;
    arbiter.SetSessionIntent(muted);
    REQUIRE(backend.live.at(100).audible == false);
    REQUIRE(arbiter.ActiveMusic().has_value() && !arbiter.ActiveMusic()->audible);

    const AudioInstanceId borrowed{500u};
    REQUIRE(arbiter.AttachClientBorrowedTrack(a, borrowed, AudioTrackId{44}, AudioCategory::Music) ==
            AudioActionStatus::Applied);
    REQUIRE(backend.borrowed_audible.at(500) == false);

    // OS focus loss + regain must keep muted SFX, music, and borrowed track silent!
    arbiter.ApplyFocusSnapshot(MakeFocus(a, OsFocusState::Unfocused, 2));
    arbiter.ApplyFocusSnapshot(MakeFocus(a, OsFocusState::Focused, 3));
    REQUIRE(backend.live.at(100).audible == false);
    REQUIRE(backend.borrowed_audible.at(500) == false);
    REQUIRE(!arbiter.ActiveMusic()->audible);

    // Zero volume_scale also keeps output silent even when user_muted is false.
    muted.user_muted = false;
    muted.volume_scale = 0.0f;
    arbiter.SetSessionIntent(muted);
    REQUIRE(backend.live.at(100).audible == false);
    REQUIRE(backend.borrowed_audible.at(500) == false);
    REQUIRE(!arbiter.ActiveMusic()->audible);
    REQUIRE(arbiter.PlayOneShot(a, AudioTrackId{56}) == AudioActionStatus::SuppressedBackground);

    // Restoring positive volume_scale unmutes SFX, music, and borrowed track cleanly.
    muted.volume_scale = 0.6f;
    arbiter.SetSessionIntent(muted);
    REQUIRE(backend.live.at(100).audible == true);
    REQUIRE(backend.borrowed_audible.at(500) == true);
    REQUIRE(arbiter.ActiveMusic()->audible == true);

    // EvaluateClientOneShot checks policy without allocating a TrackedInstance, while
    // accurately accounting for suppressed_background_sfx.
    const SessionKey b = OpenReady(reg, 2);
    REQUIRE(arbiter.EvaluateClientOneShot(a) == AudioActionStatus::Applied);
    REQUIRE(arbiter.ActiveOwnedInstanceCount() == 2u);  // Music + earlier PlayOneShot(55) only.
    const std::uint64_t suppressed_before = arbiter.Balance().suppressed_background_sfx;
    REQUIRE(arbiter.EvaluateClientOneShot(b) == AudioActionStatus::SuppressedBackground);
    REQUIRE(arbiter.Balance().suppressed_background_sfx == suppressed_before + 1u);
    REQUIRE(arbiter.ActiveOwnedInstanceCount() == 2u);
    REQUIRE(reg.Close(b) == CloseStatus::ClosedPhysically);

    REQUIRE(reg.Close(a) == CloseStatus::ClosedPhysically);
    REQUIRE(arbiter.Balance().IsBalanced());
    REQUIRE(arbiter.Balance().borrowed_destroyed == 0u);
}

void TestDuplicateInstanceIdRejectedAndStrictShutdownBalance() {
    SessionRegistry reg(HostIncarnation{10});
    FakeAudioBackend backend;
    AudioArbiter arbiter(reg, &backend);

    const SessionKey a = OpenReady(reg, 1);
    const SessionKey b = OpenReady(reg, 2);
    REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(a, OsFocusState::Focused, 1)) ==
            AudioActionStatus::Applied);
    REQUIRE(arbiter.PlayOneShot(a, AudioTrackId{7}) == AudioActionStatus::Applied);
    REQUIRE(backend.live.size() == 1u);
    const AudioInstanceId owned_id{backend.live.begin()->first};

    // Borrowed track colliding with an active SessionOwned ID MUST be rejected BEFORE
    // touching the backend, leaving A's owned instance intact.
    const std::uint64_t borrowed_calls_before = backend.borrowed_transition_calls;
    REQUIRE(arbiter.AttachClientBorrowedTrack(b, owned_id, AudioTrackId{10}, AudioCategory::Music) ==
            AudioActionStatus::RejectedDuplicateInstance);
    REQUIRE(backend.borrowed_transition_calls == borrowed_calls_before);
    REQUIRE(arbiter.Balance().borrowed_attached == 0u);
    REQUIRE(arbiter.Balance().duplicate_id_rejections == 1u);

    // Duplicate borrowed ID on a free ID is also rejected before backend transition.
    const AudioInstanceId borrowed_id{5555};
    REQUIRE(arbiter.AttachClientBorrowedTrack(b, borrowed_id, AudioTrackId{11}, AudioCategory::Music) ==
            AudioActionStatus::Applied);
    const std::uint64_t calls_after_first = backend.borrowed_transition_calls;
    REQUIRE(arbiter.AttachClientBorrowedTrack(a, borrowed_id, AudioTrackId{12}, AudioCategory::Music) ==
            AudioActionStatus::RejectedDuplicateInstance);
    REQUIRE(backend.borrowed_transition_calls == calls_after_first);
    REQUIRE(arbiter.Balance().borrowed_attached == 1u);
    REQUIRE(arbiter.Balance().duplicate_id_rejections == 2u);

    REQUIRE(reg.Close(a) == CloseStatus::ClosedPhysically);
    REQUIRE(reg.Close(b) == CloseStatus::ClosedPhysically);
    reg.BeginHostShutdown();
    REQUIRE(backend.live.empty());
    REQUIRE(arbiter.Balance().IsBalanced());
    REQUIRE(arbiter.Balance().IsCleanlyDrained());
    REQUIRE(reg.CanCompleteHostShutdown());

    // Faulty backend returning a colliding ID on StartInstance MUST be rejected, preserve the
    // existing live instance, and block clean host shutdown.
    {
        SessionRegistry reg2(HostIncarnation{11});
        FakeAudioBackend faulty_backend;
        AudioArbiter arbiter2(reg2, &faulty_backend);
        const SessionKey s = OpenReady(reg2, 1);
        REQUIRE(arbiter2.ApplyFocusSnapshot(MakeFocus(s, OsFocusState::Focused, 1)) ==
                AudioActionStatus::Applied);
        REQUIRE(arbiter2.PlayOneShot(s, AudioTrackId{7}) == AudioActionStatus::Applied);
        const std::uint64_t first_id = faulty_backend.live.begin()->first;
        // Force backend to return the exact same ID on the next StartInstance call.
        faulty_backend.next_id = first_id;
        REQUIRE(arbiter2.PlayOneShot(s, AudioTrackId{8}) ==
                AudioActionStatus::RejectedDuplicateInstance);
        REQUIRE(arbiter2.Balance().duplicate_id_rejections == 1u);
        REQUIRE(arbiter2.Balance().failed_starts == 1u);
        REQUIRE(arbiter2.Balance().active_owned == 1u);
        REQUIRE(reg2.Close(s) == CloseStatus::ClosedWithFault);
        reg2.BeginHostShutdown();
        REQUIRE(!reg2.CanCompleteHostShutdown());
    }

    // Provider reporting a leaked live owned instance at shutdown MUST block CanCompleteHostShutdown.
    {
        SessionRegistry reg3(HostIncarnation{12});
        FakeAudioBackend leaked_backend;
        AudioArbiter arbiter3(reg3, &leaked_backend);
        const SessionKey s = OpenReady(reg3, 1);
        REQUIRE(reg3.Close(s) == CloseStatus::ClosedPhysically);
        leaked_backend.live.emplace(
            9999u, FakeAudioBackend::LiveRecord{AudioTrackId{1}, AudioCategory::Music, AudioOwnership::HostOwned, {}, true, 1.0f});
        reg3.BeginHostShutdown();
        REQUIRE(arbiter3.Balance().IsCleanlyDrained());
        REQUIRE(!reg3.CanCompleteHostShutdown());
        leaked_backend.live.clear();
        REQUIRE(reg3.CanCompleteHostShutdown());
    }

    // Before any session binds, the host can still initialize the audio backend.
    REQUIRE(EvaluateParameterDispatch(true, false, false) == AudioParameterDispatch::StoreAndForward);
    REQUIRE(EvaluateParameterDispatch(true, true, true) == AudioParameterDispatch::Ignore);
    REQUIRE(EvaluateParameterDispatch(false, true, false) == AudioParameterDispatch::StoreOnly);
    REQUIRE(EvaluateParameterDispatch(false, true, true) == AudioParameterDispatch::StoreAndForward);

    // Portable Core mute-scope policy (zero FMOD dependency).
    {
        const auto neu = EvaluateMuteDispatch(true, true, true, false, AudioMuteScope::PerSession);
        REQUIRE(neu.suppress_as_neutral && !neu.store_on_source && !neu.forward_to_backend);

        const auto bg = EvaluateMuteDispatch(true, false, true, false, AudioMuteScope::GlobalHost);
        REQUIRE(bg.store_on_source && bg.suppress_as_background && !bg.forward_to_backend);

        const auto fg_per = EvaluateMuteDispatch(true, false, true, true, AudioMuteScope::PerSession);
        REQUIRE(fg_per.store_on_source && fg_per.forward_to_backend && !fg_per.propagate_to_siblings);

        const auto fg_global = EvaluateMuteDispatch(true, false, true, true, AudioMuteScope::GlobalHost);
        REQUIRE(fg_global.store_on_source && fg_global.forward_to_backend && fg_global.propagate_to_siblings);
    }
}

void TestOsUnfocusedKeepAudiblePolicyKeepsFocusedSessionAudibleAndBackgroundMuted() {
    SessionRegistry reg(HostIncarnation{13});
    FakeAudioBackend backend;
    AudioArbiter arbiter(reg, &backend);
    REQUIRE(arbiter.OsUnfocusedPolicy() == OsUnfocusedAudioPolicy::Mute);

    const SessionKey a = OpenReady(reg, 1);
    const SessionKey b = OpenReady(reg, 2);
    REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(a, OsFocusState::Focused, 1)) == AudioActionStatus::Applied);
    REQUIRE(arbiter.SetSessionIntent({a, AudioTrackId{10}, AudioTrackId{100}, BackgroundAudioRule::MuteAll, false, 1.0f}) ==
            AudioActionStatus::Applied);
    REQUIRE(arbiter.SetSessionIntent({b, AudioTrackId{20}, AudioTrackId{200}, BackgroundAudioRule::MuteAll, false, 1.0f}) ==
            AudioActionStatus::Applied);
    const AudioInstanceId borrowed_a{9101u};
    REQUIRE(arbiter.AttachClientBorrowedTrack(a, borrowed_a, AudioTrackId{777}, AudioCategory::Music) ==
            AudioActionStatus::Applied);

    // Enable KeepAudible policy so OS window focus loss preserves active tab sound.
    REQUIRE(arbiter.SetOsUnfocusedPolicy(OsUnfocusedAudioPolicy::KeepAudible) == AudioActionStatus::Applied);
    REQUIRE(arbiter.ApplyFocusSnapshot(MakeFocus(a, OsFocusState::Unfocused, 2)) ==
            AudioActionStatus::PreservedExisting);
    REQUIRE(arbiter.ActiveMusic()->audible);
    REQUIRE(arbiter.ActiveAmbience()->audible);
    REQUIRE(backend.borrowed_audible[borrowed_a.value] == true);
    REQUIRE(arbiter.EvaluateClientOneShot(a) == AudioActionStatus::Applied);
    REQUIRE(arbiter.PlayOneShot(a, AudioTrackId{505}) == AudioActionStatus::Applied);

    // Background session B remains strictly suppressed even under KeepAudible.
    REQUIRE(arbiter.EvaluateClientOneShot(b) == AudioActionStatus::SuppressedBackground);
    REQUIRE(arbiter.PlayOneShot(b, AudioTrackId{506}) == AudioActionStatus::SuppressedBackground);

    // Explicit user_muted on A still mutes A while unfocused.
    REQUIRE(arbiter.SetSessionIntent({a, AudioTrackId{10}, AudioTrackId{100}, BackgroundAudioRule::MuteAll, true, 1.0f}) ==
            AudioActionStatus::PreservedExisting);
    REQUIRE(!arbiter.ActiveMusic()->audible && !arbiter.ActiveAmbience()->audible);
    REQUIRE(arbiter.SetSessionIntent({a, AudioTrackId{10}, AudioTrackId{100}, BackgroundAudioRule::MuteAll, false, 1.0f}) ==
            AudioActionStatus::PreservedExisting);
    REQUIRE(arbiter.ActiveMusic()->audible && arbiter.ActiveAmbience()->audible);

    // Switching policy back to Mute while still unfocused immediately silences A.
    REQUIRE(arbiter.SetOsUnfocusedPolicy(OsUnfocusedAudioPolicy::Mute) == AudioActionStatus::Applied);
    REQUIRE(!arbiter.ActiveMusic()->audible && !arbiter.ActiveAmbience()->audible);
    REQUIRE(backend.borrowed_audible[borrowed_a.value] == false);
    REQUIRE(arbiter.EvaluateClientOneShot(a) == AudioActionStatus::SuppressedBackground);

    REQUIRE(reg.Close(a) == CloseStatus::ClosedPhysically);
    REQUIRE(reg.Close(b) == CloseStatus::ClosedPhysically);
    REQUIRE(arbiter.Balance().IsBalanced());
}

}  // namespace

int main() {
    TestTrackPreservationPreFocusAmbienceAndBackgroundSfx();
    TestOsFocusBorrowedAsyncReleaseFailureUnavailableAndShutdown();
    TestReviewRegressionUniformMuteAndVolumeScale();
    TestRejectedGainKeepsLastAppliedVolume();
    TestDuplicateInstanceIdRejectedAndStrictShutdownBalance();
    TestOsUnfocusedKeepAudiblePolicyKeepsFocusedSessionAudibleAndBackgroundMuted();

    std::cout << "PASS: All T08 SW-09 host audio arbitration, async release, and borrowed ownership tests passed.\n";
    return 0;
}
