#pragma once

#include <cstdint>

#include "Runtime/Core/Sessions/ReconnectPolicy.h"

namespace single_window::adapters::sessions::dofus {

// Only a timeout from the owning wait may promote an empty client event.
using core::sessions::NormalizeAuthScreenFlags;

// Only the host session owns the single scene QuantumConsole and its static callbacks.
// Secondary sessions lack a QuantumConsole reference (causing NullReferenceException in
// ConsoleService.Reset() during ResetGame) and must never clear the host's global console state.
constexpr bool ShouldRunConsoleServiceReset(
    bool is_secondary_session, bool has_live_console) noexcept {
    return !is_secondary_session && has_live_console;
}

inline constexpr std::uint64_t kReloginTokenGraceTimeoutMs = core::sessions::kReconnectGraceMs;
inline constexpr float kReloginTokenNativeTimeoutSec = 3.0f;
// Negative grace sentinel absorbs even a multi-second synchronous GC.Collect() spike in
// Time.unscaledDeltaTime during session reset without letting elapsed reach 3.0f early.
inline constexpr float kReloginTokenGraceSentinelSec = -1000.0f;

struct ReloginWaitStepDecision {
    bool rewrite_elapsed = false;
    float adjusted_elapsed = 0.0f;
    bool started = false;
    bool grace_clamped = false;
    bool timed_out = false;
};

// Tracks real wall-clock waiting time for a session's relogin token across UniTask's
// stack-to-heap state-machine move and synchronous GC pauses during character/server switch.
class ReloginWaitGuard {
public:
    ReloginWaitStepDecision PrepareMoveNext(
        const void* state_machine,
        std::int32_t state,
        float current_elapsed,
        std::uint64_t now_ms,
        std::uint64_t grace_timeout_ms = kReloginTokenGraceTimeoutMs) noexcept {
        ReloginWaitStepDecision decision{};
        decision.adjusted_elapsed = current_elapsed;
        if (state == -1) {
            active_ = true;
            seen_resumed_address_ = false;
            active_state_machine_ = nullptr;
            start_ms_ = now_ms;
            decision.started = true;
            return decision;
        }
        if (state != 0) {
            return decision;
        }
        if (!active_ || (seen_resumed_address_ && state_machine != active_state_machine_)) {
            active_ = true;
            start_ms_ = now_ms;
            decision.started = true;
        }
        seen_resumed_address_ = true;
        active_state_machine_ = state_machine;
        if (decision.started || !core::sessions::ReconnectExpired(start_ms_, now_ms, grace_timeout_ms)) {
            decision.rewrite_elapsed = true;
            decision.adjusted_elapsed = kReloginTokenGraceSentinelSec;
            decision.grace_clamped = true;
            return decision;
        }
        decision.rewrite_elapsed = true;
        decision.adjusted_elapsed = kReloginTokenNativeTimeoutSec;
        decision.timed_out = true;
        return decision;
    }

    void FinishMoveNext(const void* state_machine, std::int32_t state_after) noexcept {
        if (!active_ || state_after != -2) {
            return;
        }
        if (!seen_resumed_address_ || state_machine == active_state_machine_) {
            Reset();
        }
    }

    void Reset() noexcept {
        active_ = false;
        seen_resumed_address_ = false;
        active_state_machine_ = nullptr;
        start_ms_ = 0u;
    }

    bool IsActive() const noexcept { return active_; }

private:
    bool active_ = false;
    bool seen_resumed_address_ = false;
    const void* active_state_machine_ = nullptr;
    std::uint64_t start_ms_ = 0u;
};

}  // namespace single_window::adapters::sessions::dofus
