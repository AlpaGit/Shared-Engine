#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace single_window::core::rendering {

using RenderContextId = std::size_t;

// Outcome returned when the host switches the foreground render context.
struct RenderVisibilityPlan {
    bool apply_world_passes = false;
    bool world_passes_enabled = true;
    bool apply_map_environment = false;
    bool map_environment_shared_hit = false;
};

// Outcome returned when a render context applies its map's shared global visual environment
// (URP map environment feature + global wind/waves/noise shaders).
struct MapEnvironmentAction {
    bool restore_visible = false;
    RenderContextId target_context = 0u;
};

// Outcome returned when a session writes Unity's process-global target frame rate.
struct TargetFrameRateDecision {
    bool should_apply = false;
    std::int32_t value = -1;
};

// Host-level arbiter for global rendering pipeline state shared across all cameras
// (URP renderer features, pipeline asset reinitialization, and global post-process volumes).
// Independent of Unity, URP, IL2CPP, Dofus, or any host slot-zero layout convention.
class GlobalRenderArbiter final {
public:
    static constexpr std::size_t kMaxRenderContexts = 16u;
    static constexpr RenderContextId kNoRenderContext = kMaxRenderContexts;
    static constexpr std::int32_t kMinimizedWindowFpsCap = 20;

    GlobalRenderArbiter() noexcept {
        desired_world_passes_.fill(true);
        desired_post_process_enabled_.fill(true);
    }

    RenderContextId VisibleContext() const noexcept { return visible_context_; }
    bool DesiredWorldPasses(RenderContextId context_id) const noexcept;
    bool AppliedWorldPasses() const noexcept { return applied_world_passes_; }

    // Records a context's desired world-pass state (e.g. fullscreen UI disabling world passes).
    // Returns true iff the live global pipeline should be mutated right now (caller is visible).
    bool RequestWorldPasses(RenderContextId context_id, bool enabled) noexcept;

    // Pipeline asset reinitialization (e.g. graphics quality reload) affects every camera
    // and temporarily disables the main camera; only the visible context may trigger it.
    bool CanReinitPipeline(RenderContextId context_id) const noexcept;

    // Records the game's desired enabled state for a context's global post-process Volume
    // so the arbiter never forcibly re-enables a Volume that the game intentionally disabled.
    void RecordDesiredPostProcessEnabled(RenderContextId context_id, bool enabled) noexcept;
    bool DesiredPostProcessEnabled(RenderContextId context_id) const noexcept;

    // Only the visible context's global post-process Volume may stay enabled in VolumeManager,
    // and only when the game itself wants that Volume enabled.
    bool ShouldVolumeBeEnabled(RenderContextId context_id) const noexcept;

    // Records a context's logical map-pass suspension state (e.g. while a map transition hides
    // the map render pass). Physical application to the shared URP renderer feature is deferred
    // until beginCameraRendering for the camera about to render.
    void SetMapPassSuspended(RenderContextId context_id, bool suspended) noexcept;
    bool IsMapPassSuspended(RenderContextId context_id) const noexcept;
    bool DesiredMapPassActive(RenderContextId context_id) const noexcept;

    // Tracks whether a context currently has an in-flight map load (which temporarily lowers
    // Unity's global Application.targetFrameRate, e.g. to 30 FPS, and saves/restores it).
    void SetMapLoadActive(RenderContextId context_id, bool active) noexcept;
    bool IsMapLoadActive(RenderContextId context_id) const noexcept;
    bool AnyMapLoadActive() const noexcept;

    // Arbitrates process-global targetFrameRate writes: user/options changes on the visible
    // context update the desired rate, while map-load finally blocks, transient transition
    // throttles, accountless shells, and hidden-context writes cannot replace the user's
    // preferred frame rate with a transient 30 FPS cap.
    TargetFrameRateDecision RequestTargetFrameRate(
        RenderContextId context_id,
        std::int32_t requested_fps,
        bool inside_map_load,
        bool caller_is_accountless = false) noexcept;

    // Records the authoritative user FPS preference loaded from or written to the client's
    // options container so transient throttles outside PreLoadMap can never overwrite it.
    void SetAuthoritativeTargetFrameRate(std::int32_t user_fps) noexcept;
    bool IsTargetFrameRateAuthoritative() const noexcept {
        return user_target_frame_rate_authoritative_;
    }

    // Returns false for known transient engine/loading/minimized caps (0, 8, 20, 25, 30) so
    // passive baseline observation never latches a temporary throttle as user preference.
    static constexpr bool CanLearnBaselineFrameRate(std::int32_t fps) noexcept {
        return fps != 0 && fps != 8 && fps != kMinimizedWindowFpsCap && fps != 25 && fps != 30;
    }

    // Caps live frame rate to kMinimizedWindowFpsCap only while the OS window is minimized
    // (iconic in taskbar), without altering desired_target_frame_rate_.
    void SetWindowMinimized(bool minimized) noexcept { window_minimized_ = minimized; }
    bool IsWindowMinimized() const noexcept { return window_minimized_; }
    std::int32_t EffectiveTargetFrameRate(std::int32_t desired_fps) const noexcept;

    // Captures the baseline targetFrameRate once before any map load lowers it.
    void ObserveBaselineTargetFrameRate(std::int32_t observed_fps) noexcept;

    // Returns the desired user frame rate to re-apply whenever the live engine targetFrameRate
    // drifted away from the user's preference while the visible context is not loading a map.
    std::optional<std::int32_t> ReconcileTargetFrameRate(std::int32_t observed_fps) noexcept;
    std::optional<std::int32_t> DesiredTargetFrameRate() const noexcept {
        return desired_target_frame_rate_;
    }

    // Returns true iff a context's map-environment shader writes should forward immediately
    // to Unity's live global GPU state (only the currently visible context may mutate live globals).
    bool ShouldForwardMapEnvironmentWrite(RenderContextId context_id) const noexcept;

    void SetMapEnvironmentSharingEnabled(bool enabled) noexcept {
        map_environment_sharing_enabled_ = enabled;
    }
    bool IsMapEnvironmentSharingEnabled() const noexcept {
        return map_environment_sharing_enabled_;
    }

    // Records that a context completed a map-environment pass (wind/waves/noise shaders and
    // map environment state). When applied_to_live_gpu is false, the background context's writes
    // were captured into its snapshot and suppressed from the GPU, leaving live ownership intact.
    // An optional non-zero environment_signature allows same-map sessions to skip redundant
    // global GPU shader replays when switching tabs.
    MapEnvironmentAction RecordMapEnvironmentApplied(
        RenderContextId context_id,
        bool applied_to_live_gpu = true,
        std::uint64_t environment_signature = 0u) noexcept;
    void InvalidateAppliedMapEnvironment() noexcept;
    bool HasMapEnvironment(RenderContextId context_id) const noexcept;
    RenderContextId AppliedMapEnvironmentContext() const noexcept {
        return applied_map_environment_context_;
    }
    std::uint64_t AppliedMapEnvironmentSignature() const noexcept {
        return applied_map_environment_signature_;
    }

    // Transfers foreground visibility to a context and returns the reconciliation plan.
    RenderVisibilityPlan SetVisibleContext(RenderContextId context_id) noexcept;

    // Resets desired rendering state when a render context closes.
    void ResetContext(RenderContextId context_id) noexcept;

    // Resets the entire arbiter to initial host defaults (no visible context selected).
    void ResetAll() noexcept;

private:
    RenderContextId visible_context_ = kNoRenderContext;
    bool applied_world_passes_ = true;
    RenderContextId applied_map_environment_context_ = kNoRenderContext;
    std::uint64_t applied_map_environment_signature_ = 0u;
    bool map_environment_sharing_enabled_ = true;
    std::optional<std::int32_t> desired_target_frame_rate_{};
    bool user_target_frame_rate_authoritative_ = false;
    bool window_minimized_ = false;
    std::array<bool, kMaxRenderContexts> map_load_active_{};
    std::array<bool, kMaxRenderContexts> map_suspended_{};
    std::array<bool, kMaxRenderContexts> map_environment_ready_{};
    std::array<std::uint64_t, kMaxRenderContexts> map_environment_signatures_{};
    std::array<bool, kMaxRenderContexts> desired_world_passes_{};
    std::array<bool, kMaxRenderContexts> desired_post_process_enabled_{};
};

}  // namespace single_window::core::rendering
