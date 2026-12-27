#pragma once

#include <cstddef>
#include <cstdint>

namespace single_window::core::sessions {

// Presentation visibility role of a session, independent of host slot layout.
enum class SessionVisibilityRole : std::uint8_t {
    Unassigned = 0,
    Foreground = 1,
    Background = 2,
};

// Deferring background decorative/UI surface redraws until the session becomes visible
// avoids background layout/tile rebuild storms during character entry and map loads.
constexpr bool ShouldDeferBackgroundSurfaceRedraw(
    SessionVisibilityRole visibility,
    bool deferrable_surface) noexcept {
    return visibility == SessionVisibilityRole::Background && deferrable_surface;
}

inline constexpr std::size_t kMaxDeferredAppearancesPerSession = 2048u;
inline constexpr std::uint64_t kForegroundAppearanceDrainBudgetUs = 4000u;
inline constexpr std::uint64_t kBackgroundAppearanceDrainBudgetUs = 1000u;
inline constexpr std::size_t kBackgroundMaxAppearancesPerFrame = 1u;
// Maximum wait age for a deferrable background appearance before fairness guarantees
// at least one overdue advancement per frame across hidden sessions.
inline constexpr std::uint64_t kBackgroundAppearanceMaxWaitUs = 250'000u;

// Fire-and-forget appearance rebuilds on background sessions are queued and drained
// under a strict per-frame budget so background population cannot freeze the
// foreground session on the shared main thread.
constexpr bool ShouldDeferBackgroundAppearanceBuild(
    SessionVisibilityRole visibility) noexcept {
    return visibility == SessionVisibilityRole::Background;
}

constexpr std::uint64_t AppearanceDrainBudgetUs(bool is_foreground) noexcept {
    return is_foreground ? kForegroundAppearanceDrainBudgetUs : kBackgroundAppearanceDrainBudgetUs;
}

// Background sessions get an independent trickle budget measured from the start of the
// background phase (never eroded by foreground's 4 ms slice). If an entry exceeds
// kBackgroundAppearanceMaxWaitUs, at least one overdue background item advances per frame.
constexpr bool CanStartBackgroundAppearanceDrain(
    std::uint64_t background_phase_elapsed_us,
    std::uint64_t oldest_pending_age_us,
    std::size_t background_processed_this_frame) noexcept {
    if (background_phase_elapsed_us < kBackgroundAppearanceDrainBudgetUs) {
        return true;
    }
    return background_processed_this_frame == 0u &&
           oldest_pending_age_us >= kBackgroundAppearanceMaxWaitUs;
}

// Allows rapid catch-up on the foreground session (up to 4 ms/frame, guaranteeing
// at least one item per frame so progress never stalls) while trickling at most one
// deferred item per frame per background session within its own phase budget.
constexpr bool CanContinueAppearanceDrain(
    bool is_foreground,
    std::size_t processed_in_session,
    std::uint64_t session_elapsed_us,
    std::uint64_t phase_elapsed_us,
    std::uint64_t oldest_pending_age_us = 0u,
    std::size_t background_processed_this_frame = 0u) noexcept {
    if (!is_foreground) {
        if (processed_in_session >= kBackgroundMaxAppearancesPerFrame) return false;
        return CanStartBackgroundAppearanceDrain(
            phase_elapsed_us, oldest_pending_age_us, background_processed_this_frame);
    }
    if (processed_in_session == 0u) return true;
    return session_elapsed_us < kForegroundAppearanceDrainBudgetUs &&
           phase_elapsed_us < kForegroundAppearanceDrainBudgetUs;
}

// Coalesces redundant nested rebuild triggers for the same opaque target handle
// so a single rebuild flushes when leaving the outermost batch scope.
template <typename TargetHandle = std::uintptr_t>
struct RebuildCoalesceScope {
    unsigned depth = 0u;
    TargetHandle pending_target{};

    void Enter() noexcept { ++depth; }

    // Returns a previously pending target that must be flushed before switching.
    TargetHandle RecordSuppressed(TargetHandle target) noexcept {
        if (target == TargetHandle{} || depth == 0u) return TargetHandle{};
        TargetHandle previous{};
        if (pending_target != TargetHandle{} && pending_target != target) {
            previous = pending_target;
        }
        pending_target = target;
        return previous;
    }

    // Returns the pending target to flush when leaving the outermost scope.
    TargetHandle Exit() noexcept {
        if (depth == 0u) return TargetHandle{};
        --depth;
        if (depth > 0u) return TargetHandle{};
        TargetHandle target = pending_target;
        pending_target = TargetHandle{};
        return target;
    }
};

}  // namespace single_window::core::sessions
