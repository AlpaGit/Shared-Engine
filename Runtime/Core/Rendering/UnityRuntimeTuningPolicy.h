#pragma once

#include <cstdint>

namespace single_window::core::rendering {

inline constexpr std::int32_t kAsyncUploadTimeSliceMs = 1;
inline constexpr std::int32_t kBackgroundLoadingPriorityBelowNormal = 1;

inline constexpr std::uint64_t kLoadingBudgetMaintainIntervalNs = 1'000'000'000ull;   // 1 s
inline constexpr std::uint64_t kPeriodicAssetUnloadIntervalNs = 600'000'000'000ull;   // 10 min
inline constexpr std::uint64_t kPeriodicAssetUnloadDeferNs = 15'000'000'000ull;       // 15 s
inline constexpr std::uint64_t kCloseAssetCleanupDelayNs = 3'000'000'000ull;          // 3 s
inline constexpr std::uint64_t kCloseMemoryTrimDelayNs = 2'500'000'000ull;            // 2.5 s

enum class AssetUnloadScheduleAction : std::uint8_t {
    None = 0,
    RunCloseUnload = 1,
    RunCloseWorkingSetTrim = 2,
    RunPeriodicUnload = 3,
};

// Pure deterministic scheduler for post-close and periodic unused-asset unloads.
class AssetUnloadScheduler final {
public:
    void ScheduleCloseCleanup(std::uint64_t now_ns,
                              std::uint64_t delay_ns = kCloseAssetCleanupDelayNs) noexcept {
        if (now_ns == 0u) return;
        next_close_unload_ns_ = now_ns + delay_ns;
    }

    void Reset() noexcept {
        next_close_unload_ns_ = 0u;
        next_close_trim_ns_ = 0u;
        next_periodic_unload_ns_ = 0u;
    }

    AssetUnloadScheduleAction Poll(std::uint64_t now_ns, bool busy_loading) noexcept {
        if (now_ns == 0u) {
            return AssetUnloadScheduleAction::None;
        }
        if (next_close_unload_ns_ != 0u && now_ns >= next_close_unload_ns_) {
            next_close_unload_ns_ = 0u;
            next_periodic_unload_ns_ = now_ns + kPeriodicAssetUnloadIntervalNs;
            next_close_trim_ns_ = now_ns + kCloseMemoryTrimDelayNs;
            return AssetUnloadScheduleAction::RunCloseUnload;
        }
        if (next_close_trim_ns_ != 0u && now_ns >= next_close_trim_ns_) {
            next_close_trim_ns_ = 0u;
            return AssetUnloadScheduleAction::RunCloseWorkingSetTrim;
        }
        if (next_periodic_unload_ns_ == 0u) {
            next_periodic_unload_ns_ = now_ns + kPeriodicAssetUnloadIntervalNs;
            return AssetUnloadScheduleAction::None;
        }
        if (next_close_unload_ns_ != 0u || now_ns < next_periodic_unload_ns_) {
            return AssetUnloadScheduleAction::None;
        }
        if (busy_loading) {
            next_periodic_unload_ns_ = now_ns + kPeriodicAssetUnloadDeferNs;
            return AssetUnloadScheduleAction::None;
        }
        next_periodic_unload_ns_ = now_ns + kPeriodicAssetUnloadIntervalNs;
        return AssetUnloadScheduleAction::RunPeriodicUnload;
    }

    bool HasPendingCloseCleanup() const noexcept {
        return next_close_unload_ns_ != 0u || next_close_trim_ns_ != 0u;
    }

private:
    std::uint64_t next_close_unload_ns_ = 0u;
    std::uint64_t next_close_trim_ns_ = 0u;
    std::uint64_t next_periodic_unload_ns_ = 0u;
};

}  // namespace single_window::core::rendering
