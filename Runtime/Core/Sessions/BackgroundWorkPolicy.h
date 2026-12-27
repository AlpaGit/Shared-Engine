#pragma once

#include <array>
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

enum class PanelWorkKind : std::uint8_t {
    TickScheduling = 0,
    UpdateForRepaint = 1,
    Repaint = 2,
};

struct BackgroundUiDeferralConfig {
    bool enabled = true;
    // Allow periodic background layout/style updates (2 Hz default) so hidden
    // panels never starve layout callbacks while eliminating ~96% of 60 Hz work.
    std::uint64_t background_layout_refresh_interval_ms = 500u;
    // Let initial warmup or post-hide transition passes settle cleanly so Unity
    // UI Toolkit processes root.visible = false before deferral engages.
    std::uint32_t settle_passes_required = 2u;
};

struct BackgroundUiDeferralStats {
    std::uint64_t repaints_deferred = 0u;
    std::uint64_t updates_deferred = 0u;
    std::uint64_t critical_bypasses = 0u;
    std::uint64_t periodic_refreshes = 0u;
};

// Pure state machine deciding whether a UI Toolkit panel pass for a hidden tab
// should run immediately or be deferred until the tab becomes visible (or a
// critical notification / periodic safety-net refresh arrives).
template <std::size_t MaxSlots>
class BackgroundUiDeferralPolicy {
public:
    explicit BackgroundUiDeferralPolicy(BackgroundUiDeferralConfig config = {}) noexcept
        : config_(config) {}

    void SetEnabled(bool enabled) noexcept { config_.enabled = enabled; }
    bool IsEnabled() const noexcept { return config_.enabled; }
    void SetConfig(BackgroundUiDeferralConfig config) noexcept { config_ = config; }
    const BackgroundUiDeferralConfig& Config() const noexcept { return config_; }
    const BackgroundUiDeferralStats& Stats() const noexcept { return stats_; }

    void ResetSlot(std::size_t slot) noexcept {
        if (slot < MaxSlots) {
            slots_[slot] = {};
        }
    }

    // Called when a slot transitions into the background so root.visible = false
    // settles cleanly over settle_passes_required passes before deferral begins.
    void OnSlotHidden(std::size_t slot) noexcept {
        if (slot == 0u || slot >= MaxSlots) return;
        auto& st = slots_[slot];
        st.update_settle_remaining = config_.settle_passes_required;
        st.repaint_settle_remaining = config_.settle_passes_required;
    }

    // Called when a slot becomes foreground. Returns true if deferred UI work was pending.
    bool OnSlotActivated(std::size_t slot) noexcept {
        if (slot >= MaxSlots) return false;
        auto& st = slots_[slot];
        const bool had_deferred = st.deferred_dirty;
        st.deferred_dirty = false;
        st.critical_alert_pending = false;
        st.update_settle_remaining = 0u;
        st.repaint_settle_remaining = 0u;
        return had_deferred;
    }

    // Marks a background slot as needing an immediate UI pass (e.g. combat turn,
    // private message, group/trade invitation bringing focus to the account).
    void NotifyCriticalAlert(std::size_t slot) noexcept {
        if (slot == 0u || slot >= MaxSlots) return;
        slots_[slot].critical_alert_pending = true;
    }

    // Returns true when the panel pass should be deferred (skipped) right now.
    bool ShouldDefer(
        std::size_t slot,
        SessionVisibilityRole visibility,
        PanelWorkKind kind,
        std::uint64_t now_ms) noexcept {
        if (!config_.enabled || slot == 0u || slot >= MaxSlots ||
            visibility != SessionVisibilityRole::Background) {
            return false;
        }
        // Scheduled UI timers and logical updaters always run so alerts, turn clocks,
        // and data bindings remain responsive in the background.
        if (kind == PanelWorkKind::TickScheduling) {
            return false;
        }
        auto& st = slots_[slot];
        if (kind == PanelWorkKind::UpdateForRepaint) {
            if (!st.initialized) {
                st.initialized = true;
                st.update_settle_remaining = config_.settle_passes_required;
                st.repaint_settle_remaining = config_.settle_passes_required;
            }
            if (st.update_settle_remaining > 0u) {
                --st.update_settle_remaining;
                st.last_update_ms = now_ms;
                return false;
            }
            if (st.critical_alert_pending) {
                st.critical_alert_pending = false;
                st.last_update_ms = now_ms;
                ++stats_.critical_bypasses;
                return false;
            }
            if (config_.background_layout_refresh_interval_ms > 0u &&
                now_ms >= st.last_update_ms &&
                (now_ms - st.last_update_ms) >= config_.background_layout_refresh_interval_ms) {
                st.last_update_ms = now_ms;
                ++stats_.periodic_refreshes;
                return false;
            }
            st.deferred_dirty = true;
            ++stats_.updates_deferred;
            return true;
        }
        // PanelWorkKind::Repaint
        if (!st.initialized) {
            st.initialized = true;
            st.update_settle_remaining = config_.settle_passes_required;
            st.repaint_settle_remaining = config_.settle_passes_required;
        }
        if (st.repaint_settle_remaining > 0u) {
            --st.repaint_settle_remaining;
            return false;
        }
        st.deferred_dirty = true;
        ++stats_.repaints_deferred;
        return true;
    }

private:
    struct SlotState {
        bool initialized = false;
        bool deferred_dirty = false;
        bool critical_alert_pending = false;
        std::uint32_t update_settle_remaining = 0u;
        std::uint32_t repaint_settle_remaining = 0u;
        std::uint64_t last_update_ms = 0u;
    };

    BackgroundUiDeferralConfig config_{};
    BackgroundUiDeferralStats stats_{};
    std::array<SlotState, MaxSlots> slots_{};
};

}  // namespace single_window::core::sessions
