#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace shared_engine::background_host {

// Four shared Unity hosts cover up to 32 accounts (4 x 8) while keeping each
// Unity main thread and Boehm GC heap bounded to one 8-account team.
inline constexpr std::size_t MaxSharedHosts = 4;

inline std::wstring IndexedChannelName(std::wstring_view baseName, std::size_t hostIndex) {
    if (hostIndex == 0) return std::wstring(baseName);
    std::wstring result(baseName);
    result.push_back(L'-');
    result += std::to_wstring(hostIndex + 1);
    return result;
}

enum class LaunchJournalDecision {
    OpenForHost,
    SkipForRelay,
    OpenForError,
};

constexpr LaunchJournalDecision DecideLaunchJournal(bool claimedHost, bool attachedRelay) noexcept {
    if (claimedHost) return LaunchJournalDecision::OpenForHost;
    if (attachedRelay) return LaunchJournalDecision::SkipForRelay;
    return LaunchJournalDecision::OpenForError;
}

enum class HostProbeOutcome {
    Attached,
    Claimed,
    Full,
    Wait,
    Abort,
};

struct HostSelection {
    HostProbeOutcome outcome = HostProbeOutcome::Abort;
    std::size_t hostIndex = 0;
};

template <typename ProbeFn, typename WaitFn>
HostSelection SelectHostSlot(std::size_t maxHosts, ProbeFn&& probe, WaitFn&& waitStep) {
    for (std::size_t hostIndex = 0; hostIndex < maxHosts; ) {
        switch (probe(hostIndex)) {
        case HostProbeOutcome::Attached:
            return {HostProbeOutcome::Attached, hostIndex};
        case HostProbeOutcome::Claimed:
            return {HostProbeOutcome::Claimed, hostIndex};
        case HostProbeOutcome::Full:
            ++hostIndex;
            continue;
        case HostProbeOutcome::Wait:
            if (!waitStep(hostIndex)) return {HostProbeOutcome::Abort, hostIndex};
            continue;
        case HostProbeOutcome::Abort:
            return {HostProbeOutcome::Abort, hostIndex};
        }
    }
    return {HostProbeOutcome::Full, maxHosts};
}

} // namespace shared_engine::background_host
