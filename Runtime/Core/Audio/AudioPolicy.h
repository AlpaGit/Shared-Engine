#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>

#include "Runtime/Core/Audio/AudioIntent.h"
#include "Runtime/Core/Focus/FocusState.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionLifetime.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

namespace single_window::core::audio {

enum class AudioActionStatus : std::uint8_t {
    Applied = 0,
    PreservedExisting = 1,
    SuppressedBackground = 2,
    UnavailableBackend = 3,
    StartFailed = 4,
    RejectedWrongThread = 5,
    RejectedInvalidSession = 6,
    RejectedUnknownInstance = 7,
    RejectedControl = 8,
    RejectedDuplicateInstance = 9,
};

struct ActiveSlotInfo {
    AudioInstanceId instance_id{};
    AudioTrackId track_id{};
    AudioOwnership ownership = AudioOwnership::HostOwned;
    AudioInstanceState state = AudioInstanceState::Playing;
    bool audible = false;
    float effective_volume = 0.0f;
};

// Host-level multi-session audio arbiter independent of any specific audio middleware.
// Invariants:
// - At most one host music and one host ambience active at any time.
// - Identical music/ambience track across focus switch is preserved without restart.
// - Background one-shot SFX are suppressed by default and never replayed upon focus return.
// - ClientBorrowed instances are only transitioned/detached, never destroyed.
// - Closing a session stops & releases its SessionOwned instances and coordinates async
//   drainage with SessionRegistry; closing the last session also releases HostOwned slots.
class AudioArbiter final : private sessions::ISessionCloseParticipant {
public:
    explicit AudioArbiter(
        sessions::SessionRegistry& registry,
        IAudioBackend* backend = nullptr);
    ~AudioArbiter() override;

    AudioArbiter(const AudioArbiter&) = delete;
    AudioArbiter& operator=(const AudioArbiter&) = delete;

    bool IsOnOwnerThread() const noexcept;
    AudioControlStatus ControlStatus() const noexcept;

    // Replaces or clears the audio backend (e.g. unavailable audio service).
    void SetBackend(IAudioBackend* backend) noexcept { backend_ = backend; }

    // Configures whether OS window focus loss forces mute or preserves active session audio.
    AudioActionStatus SetOsUnfocusedPolicy(OsUnfocusedAudioPolicy policy);
    OsUnfocusedAudioPolicy OsUnfocusedPolicy() const noexcept { return os_unfocused_policy_; }

    // Stores or updates a session's desired music/ambience/background rule without mutating
    // other sessions. If the session currently holds validated focus, reconciles immediately;
    // otherwise stores the intent to be applied once focus transfers to that session.
    AudioActionStatus SetSessionIntent(const SessionAudioIntent& intent);

    // Applies a validated common focus/OS-focus snapshot from Core::FocusController.
    AudioActionStatus ApplyFocusSnapshot(const focus::FocusSnapshot& snapshot);

    // Requests a one-shot/UI sound effect for owner. Suppressed if owner is backgrounded
    // (under default MuteAll) or OS focus is lost; never queued for replay on focus return.
    AudioActionStatus PlayOneShot(
        sessions::SessionKey owner,
        AudioTrackId track,
        AudioCategory category = AudioCategory::OneShotSfx);

    // Evaluates whether a client-managed fire-and-forget one-shot SFX (auto-released by
    // the underlying audio engine) is permitted under current focus, OS focus, mute, and
    // background rules. Accounts for suppressed_background_sfx without tracking an instance.
    AudioActionStatus EvaluateClientOneShot(
        sessions::SessionKey owner,
        AudioCategory category = AudioCategory::OneShotSfx);

    // Registers a client-controlled track owned by the game client (AudioOwnership::ClientBorrowed).
    // Transitions audibility on focus/OS changes and detaches on close without destroying it.
    AudioActionStatus AttachClientBorrowedTrack(
        sessions::SessionKey owner,
        AudioInstanceId instance_id,
        AudioTrackId track,
        AudioCategory category);

    // Confirms completion or failure of an asynchronous StopAndReleaseInstance (ReleaseOutcome::Pending).
    AudioActionStatus CompleteInstanceRelease(AudioInstanceId instance_id, bool succeeded);

    // Stops and releases a specific SessionOwned instance early (e.g. one-shot ended naturally).
    AudioActionStatus ReleaseSessionInstance(AudioInstanceId instance_id);

    std::optional<SessionAudioIntent> IntentOf(sessions::SessionKey key) const noexcept;
    std::optional<ActiveSlotInfo> ActiveMusic() const noexcept;
    std::optional<ActiveSlotInfo> ActiveAmbience() const noexcept;
    std::size_t ActiveMusicCount() const noexcept { return host_music_instance_.has_value() ? 1u : 0u; }
    std::size_t ActiveAmbienceCount() const noexcept { return host_ambience_instance_.has_value() ? 1u : 0u; }
    std::size_t ActiveOwnedInstanceCount() const noexcept;
    std::size_t PendingAsyncReleaseCount() const noexcept;
    const AudioBalance& Balance() const noexcept { return balance_; }

private:
    struct TrackedInstance {
        AudioInstanceId id{};
        AudioTrackId track{};
        AudioCategory category = AudioCategory::OneShotSfx;
        AudioOwnership ownership = AudioOwnership::SessionOwned;
        sessions::SessionKey owner{};
        AudioInstanceState state = AudioInstanceState::Playing;
        bool audible = true;
        float effective_volume = 1.0f;
    };

    struct AudioInstanceIdHash {
        std::size_t operator()(AudioInstanceId id) const noexcept {
            return std::hash<std::uint64_t>{}(id.value);
        }
    };

    void OnSessionClosing(sessions::SessionKey key) override;
    void OnHostShutdown() override;
    bool HasPendingWork(sessions::SessionKey key) const noexcept override;
    bool HasAnyPendingWork() const noexcept override;
    void OnRegistryDestroyed(sessions::SessionRegistry* registry) noexcept override;

    bool BackendReady() const noexcept { return backend_ != nullptr && backend_->IsAvailable(); }
    float ComputeEffectiveVolume(
        sessions::SessionKey logical_owner,
        AudioCategory category,
        AudioOwnership ownership) const noexcept;
    AudioActionStatus ReconcileHostSlot(
        std::optional<AudioInstanceId>& slot,
        AudioCategory category,
        std::optional<AudioTrackId> desired_track,
        float effective_volume);
    void StopOwnedInstance(AudioInstanceId id);
    void StopAllHostOwnedSlots();
    bool ApplyInstanceControls(TrackedInstance& instance, float volume, bool initial = false);
    bool ReconcileInstanceAudibility(bool include_host);
    bool HasRemainingReadySessions(sessions::SessionKey excluding) const;

    sessions::SessionRegistry* registry_ = nullptr;
    IAudioBackend* backend_ = nullptr;

    sessions::SessionKey focused_session_{};
    focus::OsFocusState os_focus_ = focus::OsFocusState::Focused;
    OsUnfocusedAudioPolicy os_unfocused_policy_ = OsUnfocusedAudioPolicy::Mute;

    std::unordered_map<sessions::SessionKey, SessionAudioIntent, sessions::SessionKeyHash> intents_{};
    std::unordered_map<AudioInstanceId, TrackedInstance, AudioInstanceIdHash> instances_{};

    std::optional<AudioInstanceId> host_music_instance_{};
    std::optional<AudioInstanceId> host_ambience_instance_{};
    AudioBalance balance_{};
};

}  // namespace single_window::core::audio
