#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

namespace shared_engine {

// Animator2D normally uses one worker. Extra workers share its locked BufferRequest
// queue under load to reduce main-thread calls to ComputeUnbufferedFrame.
constexpr unsigned MaxExtraAnimatorWorkers = 5;
constexpr unsigned MaxOverrideAnimatorWorkers = 8;

constexpr unsigned ComputeExtraAnimatorWorkers(
    unsigned logicalCores,
    std::optional<unsigned> overrideExtra = std::nullopt) noexcept {
    if (overrideExtra.has_value()) {
        return std::min(*overrideExtra, MaxOverrideAnimatorWorkers);
    }
    if (logicalCores <= 2) return 0;
    if (logicalCores <= 4) return 1;
    const unsigned scaled = logicalCores / 3;
    return std::clamp(scaled, 2u, MaxExtraAnimatorWorkers);
}

constexpr int AnimatorWorkerWakeThreshold(unsigned workerIndex) noexcept {
    constexpr std::array<int, MaxExtraAnimatorWorkers> thresholds{16, 48, 96, 160, 240};
    if (workerIndex < thresholds.size()) return thresholds[workerIndex];
    return thresholds.back() + static_cast<int>(workerIndex - (thresholds.size() - 1)) * 80;
}

constexpr int AnimatorWorkerSleepThreshold(unsigned workerIndex) noexcept {
    constexpr std::array<int, MaxExtraAnimatorWorkers> thresholds{4, 20, 48, 88, 140};
    if (workerIndex < thresholds.size()) return thresholds[workerIndex];
    return thresholds.back() + static_cast<int>(workerIndex - (thresholds.size() - 1)) * 50;
}

constexpr unsigned ComputeActiveExtraAnimatorWorkers(int queueSize, unsigned maxExtra) noexcept {
    if (queueSize <= 0 || maxExtra == 0) return 0;
    unsigned active = 0;
    while (active < maxExtra && queueSize >= AnimatorWorkerWakeThreshold(active)) {
        ++active;
    }
    return active;
}

#ifdef DOFUS_SHARED_ENGINE
bool LieApiPoolAnimator2D(void* jeu);
void MaintientPoolAnimator2D(std::uint64_t maintenantMs = 0);
#endif

} // namespace shared_engine
