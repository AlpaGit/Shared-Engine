#include <iostream>

#include "Runtime/Adapters/Sessions/Dofus/ReloginPolicy.h"
#include "Tests/Adapters/Require.h"

namespace {

using namespace single_window::adapters::sessions::dofus;

void TestReconnectDeadlines() {
    using namespace single_window::core::sessions;
    REQUIRE(!ReconnectExpired(1000u, 999u));
    REQUIRE(!ReconnectExpired(1000u, 8999u));
    REQUIRE(ReconnectExpired(1000u, 9000u));
    REQUIRE(!ReconnectExpired(2000u, 9000u));
    REQUIRE(ReconnectExpired(2000u, 2025u, 25u));
    REQUIRE(!NormalizeAuthScreenFlags(false, false, false).promoted);
    REQUIRE(NormalizeAuthScreenFlags(false, false, true).promoted);
}

void TestNormalizeAuthScreenFlags() {
    // Timed-out relogin wait emits (false, false) with no launcher fetch -> promote show_login_ui to true.
    const auto promoted = NormalizeAuthScreenFlags(false, false, true);
    REQUIRE(!promoted.auto_connect && promoted.show_login_ui && promoted.promoted);

    // Startup or normal launcher-backed relogin emits (false, false) while Zaap fetches a token -> keep untouched.
    const auto loading_backdrop = NormalizeAuthScreenFlags(false, false, false);
    REQUIRE(!loading_backdrop.auto_connect && !loading_backdrop.show_login_ui && !loading_backdrop.promoted);

    // Explicit login or auto-connect flags are preserved without promotion.
    const auto explicit_login = NormalizeAuthScreenFlags(false, true, true);
    REQUIRE(!explicit_login.auto_connect && explicit_login.show_login_ui && !explicit_login.promoted);

    const auto auto_reconnect = NormalizeAuthScreenFlags(true, true, true);
    REQUIRE(auto_reconnect.auto_connect && auto_reconnect.show_login_ui && !auto_reconnect.promoted);

    const auto auto_only = NormalizeAuthScreenFlags(true, false, true);
    REQUIRE(auto_only.auto_connect && !auto_only.show_login_ui && !auto_only.promoted);
}

void TestReloginWaitGuardAbsorbsMultiSecondGcPauseAndBoundsTimeout() {
    ReloginWaitGuard guard;
    int stack_sm = 0;
    int heap_runner_a = 1;
    int heap_runner_b = 2;

    REQUIRE(!guard.IsActive());
    const auto start = guard.PrepareMoveNext(&stack_sm, -1, 0.0f, 1000u);
    REQUIRE(guard.IsActive());
    REQUIRE(start.started && !start.rewrite_elapsed && !start.timed_out);

    // First yield moves state machine to pooled runner; synchronous GC pause can make
    // Time.unscaledDeltaTime >= 3.0f (e.g. 4.5s). The negative sentinel must keep
    // elapsed + unscaledDeltaTime strictly below 3.0f during the 8s grace window.
    const auto resume1 = guard.PrepareMoveNext(&heap_runner_a, 0, 0.0f, 1800u);
    REQUIRE(resume1.rewrite_elapsed && resume1.grace_clamped && !resume1.timed_out);
    REQUIRE(resume1.adjusted_elapsed + 4.5f < kReloginTokenNativeTimeoutSec);

    // Still inside grace window at 1000 + 7999 ms.
    const auto resume2 = guard.PrepareMoveNext(&heap_runner_a, 0, 2.9f, 1000u + kReloginTokenGraceTimeoutMs - 1u);
    REQUIRE(resume2.rewrite_elapsed && resume2.grace_clamped && !resume2.timed_out);
    REQUIRE(resume2.adjusted_elapsed + 5.0f < kReloginTokenNativeTimeoutSec);

    // Grace period expires -> allow native 3.0f timeout fallback to run.
    const auto expired = guard.PrepareMoveNext(&heap_runner_a, 0, 0.2f, 1000u + kReloginTokenGraceTimeoutMs);
    REQUIRE(expired.rewrite_elapsed && expired.timed_out && !expired.grace_clamped);
    REQUIRE(expired.adjusted_elapsed >= kReloginTokenNativeTimeoutSec);

    guard.FinishMoveNext(&heap_runner_a, -2);
    REQUIRE(!guard.IsActive());

    // A runner first observed at state 0 starts its own grace timer cleanly.
    const auto late_observe = guard.PrepareMoveNext(&heap_runner_b, 0, 2.8f, 20000u);
    REQUIRE(guard.IsActive() && late_observe.started && late_observe.grace_clamped);
    REQUIRE(late_observe.adjusted_elapsed + 4.0f < kReloginTokenNativeTimeoutSec);

    // A replacement runner owns its deadline even when the previous runner finishes late.
    const auto replacement = guard.PrepareMoveNext(&heap_runner_a, 0, 0.1f, 30000u);
    REQUIRE(replacement.started && replacement.grace_clamped);
    guard.FinishMoveNext(&heap_runner_b, -2);
    REQUIRE(guard.IsActive());
    REQUIRE(!guard.PrepareMoveNext(&heap_runner_a, 0, 0.2f, 37999u).timed_out);
    REQUIRE(guard.PrepareMoveNext(&heap_runner_a, 0, 0.3f, 38000u).timed_out);
    guard.Reset();
    REQUIRE(!guard.IsActive());
}

void TestShouldRunConsoleServiceReset() {
    REQUIRE(ShouldRunConsoleServiceReset(false, true));
    REQUIRE(!ShouldRunConsoleServiceReset(false, false));
    REQUIRE(!ShouldRunConsoleServiceReset(true, false));
    REQUIRE(!ShouldRunConsoleServiceReset(true, true));
}

}  // namespace

int main() {
    TestReconnectDeadlines();
    TestNormalizeAuthScreenFlags();
    TestReloginWaitGuardAbsorbsMultiSecondGcPauseAndBoundsTimeout();
    TestShouldRunConsoleServiceReset();
    std::cout << "relogin_policy_tests PASSED\n";
    return 0;
}
