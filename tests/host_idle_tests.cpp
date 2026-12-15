#include "standalone/host/host_idle_timer.h"
#include "test_check.h"

#include <cstdint>
#include <limits>

using shared_engine::HostIdleTimer;

namespace {

void ColdStartWaitsForItsFirstAccount() {
    HostIdleTimer timer;
    CHECK(!timer.ShutdownDue(0, false));
    CHECK(!timer.ShutdownDue(59999, false));
    CHECK(timer.ShutdownDue(60000, false));
    CHECK(!timer.HadAccounts());
}

void OpenAccountsKeepTheEngineAlive() {
    HostIdleTimer timer;
    CHECK(!timer.ShutdownDue(100, false));
    CHECK(!timer.ShutdownDue(200, true));
    CHECK(!timer.ShutdownDue(120000, true));
    CHECK(timer.HadAccounts());
    CHECK(!timer.ShutdownDue(120001, false));
    CHECK(!timer.ShutdownDue(120250, false));
    CHECK(timer.ShutdownDue(120251, false));
}

void AnAccountObservedAtTheRecheckCancelsShutdown() {
    HostIdleTimer timer;
    CHECK(!timer.ShutdownDue(100, true));
    CHECK(!timer.ShutdownDue(200, false));
    CHECK(timer.ShutdownDue(450, false));
    CHECK(!timer.ShutdownDue(450, true));
    CHECK(!timer.ShutdownDue(500, false));
    CHECK(!timer.ShutdownDue(749, false));
    CHECK(timer.ShutdownDue(750, false));
}

void IdleDelaySurvivesClockWrap() {
    HostIdleTimer timer;
    const auto nearWrap = std::numeric_limits<std::uint64_t>::max() - 99;
    CHECK(!timer.ShutdownDue(nearWrap - 100, true));
    CHECK(!timer.ShutdownDue(nearWrap, false));
    CHECK(!timer.ShutdownDue(149, false));
    CHECK(timer.ShutdownDue(150, false));
}

} // namespace

int main() {
    ColdStartWaitsForItsFirstAccount();
    OpenAccountsKeepTheEngineAlive();
    AnAccountObservedAtTheRecheckCancelsShutdown();
    IdleDelaySurvivesClockWrap();
}
