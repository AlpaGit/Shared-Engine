#pragma once

#include <cstdint>
#include <optional>

namespace shared_engine {

enum class MixerFocusAction { None, RestoreForeground, ApplyInactivePreference };

class AudioFocusPolicy {
public:
    MixerFocusAction UpdateMixer(std::optional<int> foreground, std::uint64_t nowMs) noexcept {
        if (foreground) {
            inactiveSince_.reset();
            inactivePreferenceApplied_ = false;
            if (mixerSession_ == foreground) return MixerFocusAction::None;
            mixerSession_ = foreground;
            return MixerFocusAction::RestoreForeground;
        }

        if (!inactiveSince_) inactiveSince_ = nowMs;
        if (inactivePreferenceApplied_ || nowMs - *inactiveSince_ < inactivityGraceMs) {
            return MixerFocusAction::None;
        }
        inactivePreferenceApplied_ = true;
        mixerSession_.reset();
        return MixerFocusAction::ApplyInactivePreference;
    }

    void InvalidateInactivePreference() noexcept { inactivePreferenceApplied_ = false; }

    bool SelectPlaylist(int session, std::uint64_t nowMs) noexcept {
        if (playlistSession_ == session) return false;
        playlistSession_ = session;
        lastPlaylistSwitch_ = nowMs;
        return true;
    }

    [[nodiscard]] std::optional<int> PlaylistSession() const noexcept { return playlistSession_; }

    void ForgetSession(int session) noexcept {
        if (mixerSession_ == session) mixerSession_.reset();
        if (playlistSession_ == session) {
            playlistSession_.reset();
            lastPlaylistSwitch_.reset();
        }
    }

    [[nodiscard]] std::uint64_t DuplicateWindowMs(bool foreground, std::uint64_t nowMs) const noexcept {
        if (!foreground) return backgroundDuplicateMs;
        if (lastPlaylistSwitch_ && nowMs - *lastPlaylistSwitch_ < recentSwitchMs) {
            return switchDuplicateMs;
        }
        return 0;
    }

private:
    // Windows can briefly report another foreground window during an account switch.
    static constexpr std::uint64_t inactivityGraceMs = 250;
    static constexpr std::uint64_t recentSwitchMs = 3500;
    static constexpr std::uint64_t backgroundDuplicateMs = 3000;
    static constexpr std::uint64_t switchDuplicateMs = 60000;

    std::optional<int> mixerSession_;
    std::optional<int> playlistSession_;
    std::optional<std::uint64_t> inactiveSince_;
    std::optional<std::uint64_t> lastPlaylistSwitch_;
    bool inactivePreferenceApplied_ = false;
};

} // namespace shared_engine
