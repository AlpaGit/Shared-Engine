#include "audio/audio_event_history.h"
#include "audio/audio_focus_policy.h"
#include "test_check.h"

#include <array>
#include <cstdint>
#include <limits>
#include <optional>

using shared_engine::AudioEventHistory;
using shared_engine::AudioFocusPolicy;
using shared_engine::MixerFocusAction;

namespace {

void MixerIgnoresTransientFocusLoss() {
    AudioFocusPolicy focus;
    CHECK(focus.UpdateMixer(1, 0) == MixerFocusAction::RestoreForeground);
    CHECK(focus.UpdateMixer(std::nullopt, 10) == MixerFocusAction::None);
    CHECK(focus.UpdateMixer(std::nullopt, 259) == MixerFocusAction::None);
    CHECK(focus.UpdateMixer(1, 260) == MixerFocusAction::None);
    CHECK(focus.UpdateMixer(2, 261) == MixerFocusAction::RestoreForeground);
    CHECK(focus.UpdateMixer(2, 262) == MixerFocusAction::None);
    CHECK(focus.UpdateMixer(std::nullopt, 300) == MixerFocusAction::None);
    CHECK(focus.UpdateMixer(std::nullopt, 549) == MixerFocusAction::None);
    CHECK(focus.UpdateMixer(std::nullopt, 550) == MixerFocusAction::ApplyInactivePreference);
    CHECK(focus.UpdateMixer(2, 551) == MixerFocusAction::RestoreForeground);
}

void MixerAppliesInactivePreferenceOnceAndHonorsChanges() {
    AudioFocusPolicy focus;
    CHECK(focus.UpdateMixer(std::nullopt, 0) == MixerFocusAction::None);
    CHECK(focus.UpdateMixer(std::nullopt, 249) == MixerFocusAction::None);
    CHECK(focus.UpdateMixer(std::nullopt, 250) == MixerFocusAction::ApplyInactivePreference);
    for (std::uint64_t tick = 251; tick < 10000; ++tick) {
        CHECK(focus.UpdateMixer(std::nullopt, tick) == MixerFocusAction::None);
    }
    focus.InvalidateInactivePreference();
    CHECK(focus.UpdateMixer(std::nullopt, 10000) == MixerFocusAction::ApplyInactivePreference);
    CHECK(focus.UpdateMixer(std::nullopt, 10001) == MixerFocusAction::None);
    CHECK(focus.UpdateMixer(1, 10002) == MixerFocusAction::RestoreForeground);
    focus.ForgetSession(1);
    CHECK(focus.UpdateMixer(1, 10003) == MixerFocusAction::RestoreForeground);
}

void PlaylistSelectionIsScopedToTheAccountLifetime() {
    AudioFocusPolicy focus;
    CHECK(!focus.PlaylistSession());
    CHECK(focus.DuplicateWindowMs(true, 0) == 0);
    CHECK(focus.DuplicateWindowMs(false, 0) == 3000);
    CHECK(focus.SelectPlaylist(1, 0));
    CHECK(focus.PlaylistSession() == 1);
    CHECK(!focus.SelectPlaylist(1, 100));
    CHECK(focus.DuplicateWindowMs(true, 3499) == 60000);
    CHECK(focus.DuplicateWindowMs(true, 3500) == 0);
    CHECK(focus.SelectPlaylist(2, 4000));
    focus.ForgetSession(1);
    CHECK(focus.PlaylistSession() == 2);
    CHECK(focus.DuplicateWindowMs(true, 4000) == 60000);
    focus.ForgetSession(2);
    CHECK(!focus.PlaylistSession());
    CHECK(focus.DuplicateWindowMs(true, 4001) == 0);
    CHECK(focus.SelectPlaylist(2, 4002));
}

void DuplicateEventsRefreshOnlyMatchingCrossAccountSounds() {
    AudioEventHistory history;
    int music = 0;
    int other = 0;
    const auto matchesMusic = [&](void* guid) { return guid == &music; };
    const auto matchesOther = [&](void* guid) { return guid == &other; };
    CHECK(history.Remember(1, 0, &music) == nullptr);
    CHECK(!history.SuppressDuplicate(1, 1000, 3000, matchesMusic));
    CHECK(!history.SuppressDuplicate(2, 2000, 3000, matchesOther));
    CHECK(history.SuppressDuplicate(2, 2999, 3000, matchesMusic));
    CHECK(history.SuppressDuplicate(3, 5998, 3000, matchesMusic));
    CHECK(!history.SuppressDuplicate(4, 8998, 3000, matchesMusic));
    CHECK(history.SuppressDuplicate(4, 65997, 60000, matchesMusic));
    CHECK(!history.SuppressDuplicate(3, 125997, 60000, matchesMusic));
    history.Clear([](void*) {});
}

void AudioHistoryReleasesEveryRetainedHandleOnce() {
    AudioEventHistory history;
    std::array<int, AudioEventHistory::capacity + 1> handles{};
    for (std::size_t i = 0; i < AudioEventHistory::capacity; ++i) {
        CHECK(history.Remember(i % 2 == 0 ? 1 : 2, i, &handles[i]) == nullptr);
    }
    CHECK(history.Remember(1, 100, nullptr) == nullptr);
    const auto release = [](void* handle) { ++*static_cast<int*>(handle); };
    const auto evicted = history.Remember(2, 101, &handles.back());
    CHECK(evicted == &handles.front());
    release(evicted);

    history.ForgetSession(1, release);
    history.ForgetSession(1, release);
    CHECK(!history.SuppressDuplicate(2, 102, 3000, [&](void* handle) { return handle == &handles[2]; }));
    CHECK(history.SuppressDuplicate(1, 102, 3000, [&](void* handle) { return handle == &handles[1]; }));
    for (std::size_t i = 0; i < AudioEventHistory::capacity; ++i) {
        CHECK(handles[i] == (i % 2 == 0 ? 1 : 0));
    }

    history.Clear(release);
    history.Clear(release);
    for (int releases : handles) CHECK(releases == 1);
}

void AudioTimingSurvivesClockWrap() {
    const auto nearWrap = std::numeric_limits<std::uint64_t>::max() - 99;
    AudioFocusPolicy focus;
    CHECK(focus.UpdateMixer(std::nullopt, nearWrap) == MixerFocusAction::None);
    CHECK(focus.UpdateMixer(std::nullopt, 149) == MixerFocusAction::None);
    CHECK(focus.UpdateMixer(std::nullopt, 150) == MixerFocusAction::ApplyInactivePreference);

    AudioEventHistory history;
    int sound = 0;
    CHECK(history.Remember(1, nearWrap, &sound) == nullptr);
    CHECK(history.SuppressDuplicate(2, 150, 3000, [&](void* guid) { return guid == &sound; }));
    history.Clear([](void*) {});
}

} // namespace

int main() {
    MixerIgnoresTransientFocusLoss();
    MixerAppliesInactivePreferenceOnceAndHonorsChanges();
    PlaylistSelectionIsScopedToTheAccountLifetime();
    DuplicateEventsRefreshOnlyMatchingCrossAccountSounds();
    AudioHistoryReleasesEveryRetainedHandleOnce();
    AudioTimingSurvivesClockWrap();
}
