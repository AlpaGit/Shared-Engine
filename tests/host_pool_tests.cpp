#include "standalone/host/host_pool_policy.h"
#include "test_check.h"

#include <vector>

namespace {

using shared_engine::background_host::DecideLaunchJournal;
using shared_engine::background_host::HostProbeOutcome;
using shared_engine::background_host::IndexedChannelName;
using shared_engine::background_host::LaunchJournalDecision;
using shared_engine::background_host::MaxSharedHosts;
using shared_engine::background_host::SelectHostSlot;

void IndexedChannelNamesPreserveLegacySlotZero() {
    CHECK(IndexedChannelName(L"\\\\.\\pipe\\DofusSharedEngineHotAttach", 0)
          == L"\\\\.\\pipe\\DofusSharedEngineHotAttach");
    CHECK(IndexedChannelName(L"\\\\.\\pipe\\DofusSharedEngineHotAttach", 1)
          == L"\\\\.\\pipe\\DofusSharedEngineHotAttach-2");
    CHECK(IndexedChannelName(L"\\\\.\\pipe\\DofusSharedEngineHotAttach", 2)
          == L"\\\\.\\pipe\\DofusSharedEngineHotAttach-3");
    CHECK(IndexedChannelName(L"Local\\DofusSharedEngineHotAttachInit", 0)
          == L"Local\\DofusSharedEngineHotAttachInit");
    CHECK(IndexedChannelName(L"Local\\DofusSharedEngineHotAttachInit", 3)
          == L"Local\\DofusSharedEngineHotAttachInit-4");
}

void LaunchJournalSkipsRelayOnlyProcesses() {
    CHECK(DecideLaunchJournal(true, false) == LaunchJournalDecision::OpenForHost);
    CHECK(DecideLaunchJournal(false, true) == LaunchJournalDecision::SkipForRelay);
    CHECK(DecideLaunchJournal(false, false) == LaunchJournalDecision::OpenForError);
    CHECK(DecideLaunchJournal(true, true) == LaunchJournalDecision::OpenForHost);
}

void FirstLaunchClaimsHostZeroAndSubsequentAccountsAttach() {
    std::vector<std::size_t> probed;
    const auto claim = SelectHostSlot(
        MaxSharedHosts,
        [&](std::size_t host) {
            probed.push_back(host);
            return HostProbeOutcome::Claimed;
        },
        [](std::size_t) { return true; });
    CHECK(claim.outcome == HostProbeOutcome::Claimed && claim.hostIndex == 0);
    CHECK(probed.size() == 1 && probed[0] == 0);

    probed.clear();
    const auto attach = SelectHostSlot(
        MaxSharedHosts,
        [&](std::size_t host) {
            probed.push_back(host);
            return HostProbeOutcome::Attached;
        },
        [](std::size_t) { return true; });
    CHECK(attach.outcome == HostProbeOutcome::Attached && attach.hostIndex == 0);
    CHECK(probed.size() == 1 && probed[0] == 0);
}

void OverflowFromFullHostSpawnsAndAttachesToSecondEngine() {
    std::vector<std::size_t> probed;
    unsigned waits = 0;
    const auto claimSecond = SelectHostSlot(
        MaxSharedHosts,
        [&](std::size_t host) {
            probed.push_back(host);
            return host == 0 ? HostProbeOutcome::Full : HostProbeOutcome::Claimed;
        },
        [&](std::size_t) {
            ++waits;
            return true;
        });
    CHECK(claimSecond.outcome == HostProbeOutcome::Claimed && claimSecond.hostIndex == 1);
    CHECK(waits == 0);
    CHECK(probed.size() == 2 && probed[0] == 0 && probed[1] == 1);

    probed.clear();
    const auto attachSecond = SelectHostSlot(
        MaxSharedHosts,
        [&](std::size_t host) {
            probed.push_back(host);
            return host == 0 ? HostProbeOutcome::Full : HostProbeOutcome::Attached;
        },
        [&](std::size_t) {
            ++waits;
            return true;
        });
    CHECK(attachSecond.outcome == HostProbeOutcome::Attached && attachSecond.hostIndex == 1);
    CHECK(waits == 0);
    CHECK(probed.size() == 2 && probed[0] == 0 && probed[1] == 1);
}

void ConcurrentBatchWaitsOnStartingHostThenRollsOverToNextHost() {
    unsigned host0Attempts = 0;
    unsigned host1Attempts = 0;
    std::vector<std::size_t> waitedHosts;
    const auto result = SelectHostSlot(
        MaxSharedHosts,
        [&](std::size_t host) {
            if (host == 0) {
                ++host0Attempts;
                return host0Attempts < 3 ? HostProbeOutcome::Wait : HostProbeOutcome::Full;
            }
            if (host == 1) {
                ++host1Attempts;
                return host1Attempts < 2 ? HostProbeOutcome::Wait : HostProbeOutcome::Attached;
            }
            return HostProbeOutcome::Abort;
        },
        [&](std::size_t host) {
            waitedHosts.push_back(host);
            return true;
        });
    CHECK(result.outcome == HostProbeOutcome::Attached && result.hostIndex == 1);
    CHECK(host0Attempts == 3 && host1Attempts == 2);
    CHECK(waitedHosts.size() == 3 && waitedHosts[0] == 0 && waitedHosts[1] == 0 && waitedHosts[2] == 1);
}

void AllFullHostsReturnFullAndAbortStopsImmediately() {
    std::vector<std::size_t> probed;
    const auto allFull = SelectHostSlot(
        MaxSharedHosts,
        [&](std::size_t host) {
            probed.push_back(host);
            return HostProbeOutcome::Full;
        },
        [](std::size_t) { return true; });
    CHECK(allFull.outcome == HostProbeOutcome::Full && allFull.hostIndex == MaxSharedHosts);
    CHECK(probed.size() == MaxSharedHosts);

    // An unconfirmed attach or fatal pipe error must never probe a second host.
    probed.clear();
    const auto aborted = SelectHostSlot(
        MaxSharedHosts,
        [&](std::size_t host) {
            probed.push_back(host);
            return HostProbeOutcome::Abort;
        },
        [](std::size_t) { return true; });
    CHECK(aborted.outcome == HostProbeOutcome::Abort && aborted.hostIndex == 0);
    CHECK(probed.size() == 1 && probed[0] == 0);

    // Wait timeout aborts on the current host without leaking into another host.
    probed.clear();
    unsigned waitCalls = 0;
    const auto timedOut = SelectHostSlot(
        MaxSharedHosts,
        [&](std::size_t host) {
            probed.push_back(host);
            return HostProbeOutcome::Wait;
        },
        [&](std::size_t) {
            ++waitCalls;
            return waitCalls < 2;
        });
    CHECK(timedOut.outcome == HostProbeOutcome::Abort && timedOut.hostIndex == 0);
    CHECK(waitCalls == 2 && probed.size() == 2 && probed[0] == 0 && probed[1] == 0);
}

} // namespace

int main() {
    IndexedChannelNamesPreserveLegacySlotZero();
    LaunchJournalSkipsRelayOnlyProcesses();
    FirstLaunchClaimsHostZeroAndSubsequentAccountsAttach();
    OverflowFromFullHostSpawnsAndAttachesToSecondEngine();
    ConcurrentBatchWaitsOnStartingHostThenRollsOverToNextHost();
    AllFullHostsReturnFullAndAbortStopsImmediately();
}
