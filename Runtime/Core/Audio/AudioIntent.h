#pragma once

#include <cstdint>
#include <optional>

#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionLifetime.h"

namespace single_window::core::audio {

struct AudioTrackId {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0u; }
    constexpr bool operator==(const AudioTrackId& other) const noexcept { return value == other.value; }
    constexpr bool operator!=(const AudioTrackId& other) const noexcept { return value != other.value; }
};

struct AudioInstanceId {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0u; }
    constexpr bool operator==(const AudioInstanceId& other) const noexcept { return value == other.value; }
    constexpr bool operator!=(const AudioInstanceId& other) const noexcept { return value != other.value; }
};

enum class AudioCategory : std::uint8_t {
    Music = 0,
    Ambience = 1,
    OneShotSfx = 2,
    UiSfx = 3,
};

enum class BackgroundAudioRule : std::uint8_t {
    MuteAll = 0,
    MusicOnly = 1,
    KeepAmbience = 2,
    Audible = 3,
};

// Controls whether the host audio arbiter mutes the active session when the OS window
// loses focus, or leaves OS-unfocused muting to the client's own audio settings.
enum class OsUnfocusedAudioPolicy : std::uint8_t {
    Mute = 0,
    KeepAudible = 1,
};

// Governs whether a user mute toggle applies strictly to the issuing session or
// propagates across all hosted sessions (provider-agnostic rule consumed by audio adapters).
enum class AudioMuteScope : std::uint8_t {
    PerSession = 0,
    GlobalHost = 1,
};

enum class AudioParameterDispatch { Ignore, StoreOnly, StoreAndForward };

constexpr AudioParameterDispatch EvaluateParameterDispatch(
    bool neutral_source, bool any_session_bound, bool focused_source) noexcept {
    if (any_session_bound && neutral_source) return AudioParameterDispatch::Ignore;
    if (any_session_bound && !focused_source) return AudioParameterDispatch::StoreOnly;
    return AudioParameterDispatch::StoreAndForward;
}

struct MuteDispatchDecision {
    bool store_on_source = false;
    bool propagate_to_siblings = false;
    bool forward_to_backend = false;
    bool suppress_as_neutral = false;
    bool suppress_as_background = false;
};

constexpr MuteDispatchDecision EvaluateMuteDispatch(
    bool neutral_host_mode,
    bool is_neutral_slot,
    bool any_session_bound,
    bool is_focused_slot,
    AudioMuteScope scope) noexcept {
    MuteDispatchDecision out{};
    const auto dispatch = EvaluateParameterDispatch(
        neutral_host_mode && is_neutral_slot, any_session_bound, is_focused_slot);
    if (dispatch == AudioParameterDispatch::Ignore) {
        out.suppress_as_neutral = true;
        return out;
    }
    out.store_on_source = true;
    if (dispatch == AudioParameterDispatch::StoreOnly) {
        out.suppress_as_background = true;
        return out;
    }
    out.propagate_to_siblings =
        any_session_bound && is_focused_slot && (scope == AudioMuteScope::GlobalHost);
    out.forward_to_backend = true;
    return out;
}

// Distinguishes host-owned shared music/ambience (survives focus switch when track matches),
// session-owned instances (stopped and released by that session), and client-controlled
// borrowed tracks (transitioned through client service, never destroyed by our layer).
enum class AudioOwnership : std::uint8_t {
    HostOwned = 0,
    SessionOwned = 1,
    ClientBorrowed = 2,
};

enum class AudioControlStatus : std::uint8_t {
    Available = 0,
    Unavailable = 1,
};

enum class AudioInstanceState : std::uint8_t {
    Playing = 0,
    PausedForOsFocus = 1,
    ReleasingAsync = 2,
    Released = 3,
    FailedRelease = 4,
    DetachedBorrowed = 5,
};

// Per-session declared audio desire. Updating one session's intent never mutates another's.
struct SessionAudioIntent {
    sessions::SessionKey owner{};
    std::optional<AudioTrackId> music{};
    std::optional<AudioTrackId> ambience{};
    BackgroundAudioRule background_rule = BackgroundAudioRule::MuteAll;
    bool user_muted = false;
    float volume_scale = 1.0f;
};

struct AudioStartResult {
    bool ok = false;
    AudioInstanceId instance_id{};
};

// Provider-agnostic audio backend contract implemented by Adapters/Audio/Fmod or Ankama C#.
class IAudioBackend {
public:
    virtual ~IAudioBackend() = default;

    virtual bool IsAvailable() const noexcept = 0;

    virtual AudioStartResult StartInstance(
        AudioTrackId track,
        AudioCategory category,
        AudioOwnership ownership,
        sessions::SessionKey logical_owner) = 0;

    // Stops and requests release of an owned instance. May complete synchronously (Completed),
    // asynchronously (Pending, requiring CompleteInstanceRelease/FailInstanceRelease), or fail.
    virtual sessions::ReleaseOutcome StopAndReleaseInstance(
        AudioInstanceId instance_id,
        AudioOwnership ownership) = 0;

    // Suspends or resumes audible output on OS focus loss/regain without destroying instances.
    virtual bool SetInstanceAudible(AudioInstanceId instance_id, bool audible) = 0;

    // Providers with a binary mixer reject intermediate gain before an intent is stored.
    virtual bool SupportsVolumeScale(float scale) const noexcept {
        return scale >= 0.0f && scale <= 1.0f;
    }

    // A provider must acknowledge actual application or explicitly reject the gain.
    virtual bool SetInstanceVolume(AudioInstanceId instance_id, float volume) = 0;

    // Requests a transition on a client-controlled track without taking destruction ownership.
    virtual bool RequestBorrowedTransition(AudioInstanceId instance_id, bool audible) = 0;

    // Optional provider-side count of still-live owned instances for shutdown verification.
    virtual std::optional<std::size_t> ObservedLiveOwnedInstanceCount() const noexcept {
        return std::nullopt;
    }
};

// Exact cumulative accounting for audio instances.
// Invariant: started_owned == released_owned + active_owned + releasing_owned + failed_release_owned.
struct AudioBalance {
    std::uint64_t started_owned = 0;
    std::uint64_t failed_starts = 0;
    std::uint64_t duplicate_id_rejections = 0;
    std::uint64_t released_owned = 0;
    std::uint64_t active_owned = 0;
    std::uint64_t releasing_owned = 0;
    std::uint64_t failed_release_owned = 0;
    std::uint64_t suppressed_background_sfx = 0;
    std::uint64_t borrowed_attached = 0;
    std::uint64_t borrowed_detached = 0;
    std::uint64_t borrowed_destroyed = 0;  // Must remain strictly 0.

    bool IsBalanced() const noexcept {
        return started_owned == (released_owned + active_owned + releasing_owned + failed_release_owned) &&
            borrowed_destroyed == 0u;
    }

    // Strict shutdown check: balanced AND zero live/pending/failed owned or attached borrowed tracks.
    bool IsCleanlyDrained() const noexcept {
        return IsBalanced() &&
            active_owned == 0u &&
            releasing_owned == 0u &&
            failed_release_owned == 0u &&
            borrowed_attached == borrowed_detached;
    }
};

}  // namespace single_window::core::audio
