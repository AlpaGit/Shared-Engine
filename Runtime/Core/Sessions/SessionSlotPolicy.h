#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

namespace single_window::core::sessions {

// Provider-agnostic lifecycle stage for a hosted account slot.
enum class AccountSlotPhase : std::uint8_t {
    Empty = 0,
    Linking = 1,
    ViewStaged = 2,
    Booting = 3,
    Running = 4,
    SessionObserved = 5,
    Disconnecting = 6,
    Quarantined = 7,
};

struct DisconnectWaitDecision {
    bool should_retry = false;
    bool should_quarantine = false;
};

struct SlotPolicyConfig {
    std::uint64_t disconnect_retry_ns = 1'000'000'000ull;
    std::uint64_t disconnect_quarantine_ns = 5'000'000'000ull;
    std::uint64_t disconnect_retry_fallback_frames = 60u;
    std::uint64_t disconnect_quarantine_fallback_frames = 180u;
    std::uint64_t idle_exit_grace_ns = 250'000'000ull;
};

// Pure provider-agnostic lifecycle rules for multi-session slot admission,
// switchability, timeout/quarantine transitions, and last-account shutdown detection.
bool IsSlotPhaseTransitioning(AccountSlotPhase phase) noexcept;
bool IsSlotPhaseInteractive(AccountSlotPhase phase) noexcept;

bool IsSlotSwitchable(
    AccountSlotPhase phase,
    bool close_requested,
    SessionKey key,
    const SessionRegistry& registry) noexcept;

bool HasSlotDeadlineElapsed(
    std::uint64_t now_ns,
    std::uint64_t& started_ns,
    std::uint64_t timeout_ns,
    std::uint64_t current_logical_frame,
    std::uint64_t started_logical_frame,
    std::uint64_t fallback_logical_frames) noexcept;

DisconnectWaitDecision EvaluateDisconnectWait(
    AccountSlotPhase phase,
    bool retry_already_sent,
    std::uint64_t now_ns,
    std::uint64_t& started_ns,
    std::uint64_t current_logical_frame,
    std::uint64_t started_logical_frame,
    const SlotPolicyConfig& config = {}) noexcept;

// Tracks the idle grace window after the last account closes on a neutral host.
class IdleExitGraceTracker final {
public:
    bool Update(
        std::uint64_t now_ns,
        bool neutral_host,
        bool received_launch,
        bool exit_requested,
        bool has_queued_launches,
        bool any_slot_busy,
        bool can_complete_host_shutdown,
        std::uint64_t grace_ns = 250'000'000ull) noexcept;

    void Reset() noexcept { idle_since_ns_.reset(); }
    bool IsArmed() const noexcept { return idle_since_ns_.has_value(); }

private:
    std::optional<std::uint64_t> idle_since_ns_{};
};

}  // namespace single_window::core::sessions
