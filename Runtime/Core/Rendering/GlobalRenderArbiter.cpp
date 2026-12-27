#include "Runtime/Core/Rendering/GlobalRenderArbiter.h"

namespace single_window::core::rendering {

bool GlobalRenderArbiter::DesiredWorldPasses(RenderContextId context_id) const noexcept {
    if (context_id >= kMaxRenderContexts) {
        return true;
    }
    return desired_world_passes_[context_id];
}

bool GlobalRenderArbiter::RequestWorldPasses(RenderContextId context_id, bool enabled) noexcept {
    if (context_id >= kMaxRenderContexts) {
        return false;
    }
    desired_world_passes_[context_id] = enabled;
    if (context_id != visible_context_) {
        return false;
    }
    applied_world_passes_ = enabled;
    return true;
}

bool GlobalRenderArbiter::CanReinitPipeline(RenderContextId context_id) const noexcept {
    return context_id < kMaxRenderContexts && context_id == visible_context_;
}

void GlobalRenderArbiter::RecordDesiredPostProcessEnabled(
    RenderContextId context_id, bool enabled) noexcept {
    if (context_id >= kMaxRenderContexts) {
        return;
    }
    desired_post_process_enabled_[context_id] = enabled;
}

bool GlobalRenderArbiter::DesiredPostProcessEnabled(RenderContextId context_id) const noexcept {
    if (context_id >= kMaxRenderContexts) {
        return false;
    }
    return desired_post_process_enabled_[context_id];
}

bool GlobalRenderArbiter::ShouldVolumeBeEnabled(RenderContextId context_id) const noexcept {
    return context_id < kMaxRenderContexts &&
           context_id == visible_context_ &&
           desired_post_process_enabled_[context_id];
}

void GlobalRenderArbiter::SetMapPassSuspended(RenderContextId context_id, bool suspended) noexcept {
    if (context_id >= kMaxRenderContexts) {
        return;
    }
    map_suspended_[context_id] = suspended;
}

bool GlobalRenderArbiter::IsMapPassSuspended(RenderContextId context_id) const noexcept {
    if (context_id >= kMaxRenderContexts) {
        return false;
    }
    return map_suspended_[context_id];
}

bool GlobalRenderArbiter::DesiredMapPassActive(RenderContextId context_id) const noexcept {
    return !IsMapPassSuspended(context_id);
}

void GlobalRenderArbiter::SetMapLoadActive(RenderContextId context_id, bool active) noexcept {
    if (context_id >= kMaxRenderContexts) {
        return;
    }
    map_load_active_[context_id] = active;
}

bool GlobalRenderArbiter::IsMapLoadActive(RenderContextId context_id) const noexcept {
    return context_id < kMaxRenderContexts && map_load_active_[context_id];
}

bool GlobalRenderArbiter::AnyMapLoadActive() const noexcept {
    for (std::size_t i = 0u; i < kMaxRenderContexts; ++i) {
        if (map_load_active_[i] || map_suspended_[i]) {
            return true;
        }
    }
    return false;
}

void GlobalRenderArbiter::SetAuthoritativeTargetFrameRate(std::int32_t user_fps) noexcept {
    // Reject uninitialized zero or invalid negative values other than Unity's -1 (unlimited).
    if (user_fps != -1 && user_fps < 15) {
        return;
    }
    desired_target_frame_rate_ = user_fps;
    user_target_frame_rate_authoritative_ = true;
}

std::int32_t GlobalRenderArbiter::EffectiveTargetFrameRate(std::int32_t desired_fps) const noexcept {
    if (!window_minimized_) {
        return desired_fps;
    }
    if (desired_fps == -1 || desired_fps > kMinimizedWindowFpsCap) {
        return kMinimizedWindowFpsCap;
    }
    return desired_fps;
}

TargetFrameRateDecision GlobalRenderArbiter::RequestTargetFrameRate(
    RenderContextId context_id,
    std::int32_t requested_fps,
    bool inside_map_load,
    bool caller_is_accountless) noexcept {
    TargetFrameRateDecision out{};
    if (inside_map_load) {
        // Never let a map-load finally block (which may have captured 30 FPS during an
        // overlapping load on another session) overwrite the user's preferred frame rate.
        if (desired_target_frame_rate_.has_value()) {
            const bool visible_loading =
                visible_context_ < kMaxRenderContexts &&
                (map_load_active_[visible_context_] || map_suspended_[visible_context_]);
            if (!visible_loading || context_id == visible_context_) {
                out.should_apply = true;
                out.value = EffectiveTargetFrameRate(*desired_target_frame_rate_);
            }
            return out;
        }
        out.should_apply = true;
        out.value = EffectiveTargetFrameRate(requested_fps);
        return out;
    }

    if (caller_is_accountless) {
        // The accountless neutral shell must never latch desired_target_frame_rate_.
        if (!desired_target_frame_rate_.has_value()) {
            out.should_apply = true;
            out.value = EffectiveTargetFrameRate(requested_fps);
        }
        return out;
    }

    if (user_target_frame_rate_authoritative_ && desired_target_frame_rate_.has_value()) {
        // Authoritative user FPS comes from the client's FPS option; transient map-transition
        // callbacks (e.g. 25/30 FPS closures outside PreLoadMap) and hidden-context writes
        // must never overwrite it or drop the foreground window below the user's cap.
        if (context_id < kMaxRenderContexts && context_id == visible_context_) {
            out.should_apply = true;
            out.value = EffectiveTargetFrameRate(*desired_target_frame_rate_);
        }
        return out;
    }

    if (context_id < kMaxRenderContexts &&
        (context_id == visible_context_ || !desired_target_frame_rate_.has_value())) {
        if (context_id == visible_context_ || CanLearnBaselineFrameRate(requested_fps)) {
            desired_target_frame_rate_ = requested_fps;
        }
        out.should_apply = true;
        out.value = EffectiveTargetFrameRate(requested_fps);
        return out;
    }

    // Hidden session options load cannot overwrite the foreground session's frame rate.
    return out;
}

void GlobalRenderArbiter::ObserveBaselineTargetFrameRate(std::int32_t observed_fps) noexcept {
    if (!desired_target_frame_rate_.has_value() &&
        !window_minimized_ &&
        visible_context_ < kMaxRenderContexts &&
        !AnyMapLoadActive() &&
        CanLearnBaselineFrameRate(observed_fps)) {
        desired_target_frame_rate_ = observed_fps;
    }
}

std::optional<std::int32_t> GlobalRenderArbiter::ReconcileTargetFrameRate(
    std::int32_t observed_fps) noexcept {
    if (!desired_target_frame_rate_.has_value()) {
        if (!window_minimized_ &&
            visible_context_ < kMaxRenderContexts &&
            !AnyMapLoadActive() &&
            CanLearnBaselineFrameRate(observed_fps)) {
            desired_target_frame_rate_ = observed_fps;
        }
        return std::nullopt;
    }
    const std::int32_t effective_target = EffectiveTargetFrameRate(*desired_target_frame_rate_);
    if (observed_fps == effective_target) {
        return std::nullopt;
    }
    const bool visible_loading =
        visible_context_ < kMaxRenderContexts &&
        (map_load_active_[visible_context_] || map_suspended_[visible_context_]);
    if (!window_minimized_ && visible_loading && !user_target_frame_rate_authoritative_) {
        return std::nullopt;
    }
    return effective_target;
}

bool GlobalRenderArbiter::ShouldForwardMapEnvironmentWrite(RenderContextId context_id) const noexcept {
    return context_id < kMaxRenderContexts && context_id == visible_context_;
}

MapEnvironmentAction GlobalRenderArbiter::RecordMapEnvironmentApplied(
    RenderContextId context_id,
    bool applied_to_live_gpu,
    std::uint64_t environment_signature) noexcept {
    MapEnvironmentAction action{};
    action.target_context = visible_context_;
    if (context_id >= kMaxRenderContexts) {
        return action;
    }
    map_environment_ready_[context_id] = true;
    map_environment_signatures_[context_id] = environment_signature;
    if (!applied_to_live_gpu) {
        return action;
    }
    applied_map_environment_context_ = context_id;
    applied_map_environment_signature_ = environment_signature;
    if (context_id != visible_context_ && visible_context_ < kMaxRenderContexts &&
        map_environment_ready_[visible_context_]) {
        applied_map_environment_context_ = visible_context_;
        applied_map_environment_signature_ = map_environment_signatures_[visible_context_];
        action.restore_visible = true;
        action.target_context = visible_context_;
    }
    return action;
}

void GlobalRenderArbiter::InvalidateAppliedMapEnvironment() noexcept {
    applied_map_environment_context_ = kNoRenderContext;
    applied_map_environment_signature_ = 0u;
}

bool GlobalRenderArbiter::HasMapEnvironment(RenderContextId context_id) const noexcept {
    return context_id < kMaxRenderContexts && map_environment_ready_[context_id];
}

RenderVisibilityPlan GlobalRenderArbiter::SetVisibleContext(RenderContextId context_id) noexcept {
    RenderVisibilityPlan plan{};
    if (context_id >= kMaxRenderContexts) {
        plan.world_passes_enabled = applied_world_passes_;
        return plan;
    }
    visible_context_ = context_id;
    const bool desired = desired_world_passes_[context_id];
    plan.world_passes_enabled = desired;
    if (desired != applied_world_passes_) {
        applied_world_passes_ = desired;
        plan.apply_world_passes = true;
    }
    if (map_environment_ready_[context_id] && applied_map_environment_context_ != context_id) {
        const std::uint64_t target_sig = map_environment_signatures_[context_id];
        const bool same_shared_env =
            map_environment_sharing_enabled_ &&
            applied_map_environment_context_ < kMaxRenderContexts &&
            target_sig != 0u &&
            target_sig == applied_map_environment_signature_;
        applied_map_environment_context_ = context_id;
        applied_map_environment_signature_ = target_sig;
        if (same_shared_env) {
            plan.map_environment_shared_hit = true;
        } else {
            plan.apply_map_environment = true;
        }
    }
    return plan;
}

void GlobalRenderArbiter::ResetContext(RenderContextId context_id) noexcept {
    if (context_id >= kMaxRenderContexts) {
        return;
    }
    // Keep applied_world_passes_ unchanged until a real focus reconciliation.
    if (visible_context_ == context_id) {
        visible_context_ = kNoRenderContext;
    }
    map_load_active_[context_id] = false;
    map_suspended_[context_id] = false;
    map_environment_ready_[context_id] = false;
    map_environment_signatures_[context_id] = 0u;
    if (applied_map_environment_context_ == context_id) {
        applied_map_environment_context_ = kNoRenderContext;
        applied_map_environment_signature_ = 0u;
    }
    desired_world_passes_[context_id] = true;
    desired_post_process_enabled_[context_id] = true;
}

void GlobalRenderArbiter::ResetAll() noexcept {
    visible_context_ = kNoRenderContext;
    applied_world_passes_ = true;
    applied_map_environment_context_ = kNoRenderContext;
    applied_map_environment_signature_ = 0u;
    desired_target_frame_rate_.reset();
    user_target_frame_rate_authoritative_ = false;
    window_minimized_ = false;
    map_load_active_.fill(false);
    map_suspended_.fill(false);
    map_environment_ready_.fill(false);
    map_environment_signatures_.fill(0u);
    desired_world_passes_.fill(true);
    desired_post_process_enabled_.fill(true);
}

}  // namespace single_window::core::rendering
