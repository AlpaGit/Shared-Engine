#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace single_window::core::rendering {

// Animator2D normally runs a single background worker. Extra elastic workers share its
// locked BufferRequest queue only under heavy load to avoid synchronous main-thread fallbacks.
inline constexpr unsigned kMaxExtraAnimatorWorkers = 5u;
inline constexpr unsigned kMaxOverrideAnimatorWorkers = 8u;

constexpr unsigned ComputeExtraAnimatorWorkers(
    unsigned logical_cores,
    std::optional<unsigned> override_extra = std::nullopt) noexcept {
    if (override_extra.has_value()) {
        return std::min(*override_extra, kMaxOverrideAnimatorWorkers);
    }
    if (logical_cores <= 2u) return 0u;
    if (logical_cores <= 4u) return 1u;
    const unsigned scaled = logical_cores / 3u;
    return std::clamp(scaled, 2u, kMaxExtraAnimatorWorkers);
}

constexpr int AnimatorWorkerWakeThreshold(unsigned worker_index) noexcept {
    constexpr std::array<int, kMaxExtraAnimatorWorkers> kThresholds{16, 48, 96, 160, 240};
    if (worker_index < kThresholds.size()) return kThresholds[worker_index];
    return kThresholds.back() + static_cast<int>(worker_index - (kThresholds.size() - 1u)) * 80;
}

constexpr int AnimatorWorkerSleepThreshold(unsigned worker_index) noexcept {
    constexpr std::array<int, kMaxExtraAnimatorWorkers> kThresholds{4, 20, 48, 88, 140};
    if (worker_index < kThresholds.size()) return kThresholds[worker_index];
    return kThresholds.back() + static_cast<int>(worker_index - (kThresholds.size() - 1u)) * 50;
}

constexpr unsigned ComputeActiveExtraAnimatorWorkers(int queue_size, unsigned max_extra) noexcept {
    if (queue_size <= 0 || max_extra == 0u) return 0u;
    max_extra = std::min(max_extra, kMaxOverrideAnimatorWorkers);
    unsigned active = 0u;
    while (active < max_extra && queue_size >= AnimatorWorkerWakeThreshold(active)) {
        ++active;
    }
    return active;
}

enum class Animator2DBufferState : std::int32_t {
    Ready = 0,
    Running = 1,
    Pending = 2,
};

struct Animator2DPacingInput {
    float now = 0.0f;
    float last_frame_time = 0.0f;
    std::int32_t frame_rate = 0;
    std::int32_t current_frame = 0;
    std::int32_t frame_count = 0;
    Animator2DBufferState buffer_state = Animator2DBufferState::Ready;
    std::int32_t stored_frame_index = -1;
    bool session_rendered = true;
    bool looping = false;
    bool initialized = false;
    bool active = false;
    bool suspended = false;
    bool paused = false;
    bool freeze_at_zero = false;
    bool force_refresh = false;
    bool has_pending_animation = false;
};

enum class Animator2DPacingAction : std::uint8_t {
    None = 0,
    HoldUnrendered = 1,
    ClampToBufferedStep = 2,
};

struct Animator2DPacingDecision {
    Animator2DPacingAction action = Animator2DPacingAction::None;
    float adjusted_last_frame_time = 0.0f;
};

// Non-looping combat and movement sequences must advance even in hidden tabs.
inline Animator2DPacingDecision ComputeAnimator2DPacing(const Animator2DPacingInput& in) noexcept {
    if (!in.initialized || !in.active || in.suspended || in.paused || in.freeze_at_zero) return {};
    if (!in.looping || in.force_refresh || in.has_pending_animation) return {};
    if (in.frame_rate <= 0 || in.frame_count <= 1) return {};
    if (!std::isfinite(in.now) || !std::isfinite(in.last_frame_time)) return {};

    const float frame_duration = 1.0f / static_cast<float>(in.frame_rate);
    const float elapsed = in.now - in.last_frame_time;
    if (!(elapsed > 0.0f) || !std::isfinite(elapsed)) return {};

    if (!in.session_rendered) {
        if (elapsed < frame_duration) return {};
        // Stay just below the next mesh rebuild threshold despite floating-point rounding.
        float target = in.now - std::nextafter(frame_duration, 0.0f);
        if (in.now - target >= frame_duration) target = std::nextafter(target, in.now);
        return {Animator2DPacingAction::HoldUnrendered, target};
    }

    // A long gap can exceed the range of an integer frame counter.
    if (elapsed < 2.0f * frame_duration) return {};
    if (in.buffer_state != Animator2DBufferState::Pending) return {};
    if (in.current_frame < -1 || in.current_frame >= in.frame_count) return {};
    const std::int32_t expected_next = in.current_frame >= 0
        ? ((in.current_frame + 1) % in.frame_count)
        : 0;
    if (in.stored_frame_index != expected_next) return {};

    // Skipping the buffered frame would force a synchronous rebuild on the main thread.
    constexpr float kSingleStepFraction = 1.10f;
    const float target = in.now - frame_duration * kSingleStepFraction;
    const float step = in.now - target;
    if (!(step >= frame_duration && step < 2.0f * frame_duration)) return {};
    return {Animator2DPacingAction::ClampToBufferedStep, target};
}

}  // namespace single_window::core::rendering
