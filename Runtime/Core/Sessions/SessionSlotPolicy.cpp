#include "Runtime/Core/Sessions/SessionSlotPolicy.h"

namespace single_window::core::sessions {

bool IsSlotPhaseTransitioning(AccountSlotPhase phase) noexcept {
    return phase == AccountSlotPhase::Linking ||
           phase == AccountSlotPhase::ViewStaged ||
           phase == AccountSlotPhase::Booting ||
           phase == AccountSlotPhase::Disconnecting;
}

bool IsSlotPhaseInteractive(AccountSlotPhase phase) noexcept {
    return phase == AccountSlotPhase::Running ||
           phase == AccountSlotPhase::SessionObserved;
}

bool IsSlotSwitchable(
    AccountSlotPhase phase,
    bool close_requested,
    SessionKey key,
    const SessionRegistry& registry) noexcept {
    if (close_requested || !IsSlotPhaseInteractive(phase) || !key.IsValid()) {
        return false;
    }
    return registry.IsOnOwnerThread() && registry.IsReady(key);
}

bool HasSlotDeadlineElapsed(
    std::uint64_t now_ns,
    std::uint64_t& started_ns,
    std::uint64_t timeout_ns,
    std::uint64_t current_logical_frame,
    std::uint64_t started_logical_frame,
    std::uint64_t fallback_logical_frames) noexcept {
    if (now_ns > 0u) {
        if (started_ns == 0u || now_ns < started_ns) {
            started_ns = now_ns;
            return false;
        }
        return (now_ns - started_ns) >= timeout_ns;
    }
    const std::uint64_t elapsed_frames =
        current_logical_frame >= started_logical_frame
            ? (current_logical_frame - started_logical_frame)
            : 0u;
    return elapsed_frames >= fallback_logical_frames;
}

DisconnectWaitDecision EvaluateDisconnectWait(
    AccountSlotPhase phase,
    bool retry_already_sent,
    std::uint64_t now_ns,
    std::uint64_t& started_ns,
    std::uint64_t current_logical_frame,
    std::uint64_t started_logical_frame,
    const SlotPolicyConfig& config) noexcept {
    DisconnectWaitDecision out{};
    if (phase != AccountSlotPhase::Disconnecting && phase != AccountSlotPhase::Quarantined) {
        return out;
    }
    const bool use_monotonic = (now_ns > 0u);
    std::uint64_t elapsed_ns = 0u;
    if (use_monotonic) {
        if (started_ns == 0u || now_ns < started_ns) {
            started_ns = now_ns;
        }
        elapsed_ns = now_ns - started_ns;
    }
    const std::uint64_t elapsed_frames =
        current_logical_frame >= started_logical_frame
            ? (current_logical_frame - started_logical_frame)
            : 0u;

    const bool retry_due = use_monotonic
        ? (elapsed_ns >= config.disconnect_retry_ns)
        : (elapsed_frames >= config.disconnect_retry_fallback_frames);
    out.should_retry = retry_due && !retry_already_sent;

    const bool quarantine_due = use_monotonic
        ? (elapsed_ns >= config.disconnect_quarantine_ns)
        : (elapsed_frames >= config.disconnect_quarantine_fallback_frames);
    out.should_quarantine = quarantine_due && (phase == AccountSlotPhase::Disconnecting);
    return out;
}

bool IdleExitGraceTracker::Update(
    std::uint64_t now_ns,
    bool neutral_host,
    bool received_launch,
    bool exit_requested,
    bool has_queued_launches,
    bool any_slot_busy,
    bool can_complete_host_shutdown,
    std::uint64_t grace_ns) noexcept {
    if (!neutral_host || !received_launch || exit_requested ||
        has_queued_launches || any_slot_busy || !can_complete_host_shutdown) {
        idle_since_ns_.reset();
        return false;
    }
    if (!idle_since_ns_ || now_ns < *idle_since_ns_) {
        idle_since_ns_ = now_ns;
    }
    return (now_ns - *idle_since_ns_) >= grace_ns;
}

}  // namespace single_window::core::sessions
