#pragma once

#include <cstdint>

#include "Runtime/Core/Rendering/UnityRuntimeTuningPolicy.h"

namespace single_window::adapters::lifecycle::dofus {

struct UnityRuntimeTuningStats {
    bool stack_trace_disabled = false;
    bool loading_budget_ready = false;
    bool unload_assets_ready = false;
    std::uint64_t periodic_unloads = 0u;
    std::uint64_t close_unloads = 0u;
    std::uint64_t working_set_trims = 0u;
};

// Applies public Unity runtime performance/memory settings (log stack trace suppression,
// async upload time slice, background loading priority,
// and scheduled Resources.UnloadUnusedAssets + working-set trim). Zero obfuscated symbols.
class UnityRuntimeTuningAdapter final {
public:
    UnityRuntimeTuningAdapter() = default;
    ~UnityRuntimeTuningAdapter() = default;

    UnityRuntimeTuningAdapter(const UnityRuntimeTuningAdapter&) = delete;
    UnityRuntimeTuningAdapter& operator=(const UnityRuntimeTuningAdapter&) = delete;

    bool Bind(void* game_assembly_module) noexcept;
    void Reset() noexcept;

    // Refresh the loading budget without overriding the client's texture quality.
    void Maintain(std::uint64_t now_ns) noexcept;

    // Schedules a delayed close cleanup (UnloadUnusedAssets + GC.Collect(0) + working-set trim).
    void ScheduleCloseCleanup(std::uint64_t now_ns) noexcept;

    // Evaluates whether a close or periodic unused-asset unload or trim is due.
    core::rendering::AssetUnloadScheduleAction PollUnloadSchedule(
        std::uint64_t now_ns, bool busy_loading) noexcept;

    // Executes the scheduled action returned by PollUnloadSchedule.
    bool ExecuteUnloadAction(core::rendering::AssetUnloadScheduleAction action) noexcept;

    const UnityRuntimeTuningStats& Stats() const noexcept { return stats_; }

private:
    using SetStackTraceLogTypeFn = void (*)(std::int32_t log_type, std::int32_t stack_trace_type, const void* method);
    using SetAsyncUploadTimeSliceFn = void (*)(std::int32_t ms, const void* method);
    using SetBackgroundLoadingPriorityFn = void (*)(std::int32_t priority, const void* method);
    using UnloadUnusedAssetsFn = void* (*)(const void* method);
    using GcCollectFn = void (*)(std::int32_t generation, const void* method);

    SetStackTraceLogTypeFn set_stack_trace_log_type_ = nullptr;
    SetAsyncUploadTimeSliceFn set_async_upload_time_slice_ = nullptr;
    SetBackgroundLoadingPriorityFn set_background_loading_priority_ = nullptr;
    UnloadUnusedAssetsFn unload_unused_assets_ = nullptr;
    GcCollectFn gc_collect_ = nullptr;

    std::uint64_t last_loading_budget_ns_ = 0u;
    core::rendering::AssetUnloadScheduler unload_scheduler_{};
    UnityRuntimeTuningStats stats_{};
};

}  // namespace single_window::adapters::lifecycle::dofus
