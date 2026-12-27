#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <thread>
#include <vector>

#include "Runtime/Core/Diagnostics/CounterSample.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionLifetime.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

namespace single_window::core::diagnostics {

enum class FrameTickStatus : std::uint8_t {
    AcceptedNewFrame = 0,
    DeduplicatedSameFrame = 1,
    WrongThread = 2,
    NonMonotonicTimestamp = 3,
    NonMonotonicFrameToken = 4,
    TrackerStopped = 5,
};

struct FrameObservationInput {
    std::uint64_t engine_frame_token = 0;
    std::uint64_t compositor_id = 0;
    std::uint64_t timestamp_ns = 0;
    std::uint64_t phase_revision = 0;
    // Independently measured environment/rendering counts; nullopt means unmeasured/unavailable.
    std::optional<std::uint32_t> process_count{};
    std::optional<std::uint32_t> window_count{};
    std::optional<std::uint32_t> hidden_window_count{};
    std::optional<std::uint32_t> unity_instance_count{};
    std::optional<std::uint32_t> visible_view_count{};
    std::optional<std::uint32_t> scheduled_render_count{};
    std::uint32_t active_session_count = 0;
    // Per-pass main-thread CPU delta in ns (used when caller already computed a delta).
    std::optional<std::uint64_t> main_thread_cpu_ns{};
    // Monotonic cumulative thread CPU time in ns (e.g. OS thread clock).
    // FrameBoundaryTracker differentiates consecutive readings into per-frame deltas.
    std::optional<std::uint64_t> main_thread_cpu_cumulative_ns{};
    std::optional<std::uint64_t> presented_duration_ns{};
};

// Anonymous local frame boundary record. Never retains references to sessions.
struct FrameBoundaryRecord {
    std::uint64_t trial_id = 0;
    sessions::HostIncarnation host{};
    std::uint64_t frame_index = 0;
    std::uint64_t engine_frame_token = 0;
    std::uint64_t timestamp_ns = 0;
    std::uint64_t clock_frequency_hz = 1000000000ULL;
    std::uint64_t wall_duration_ns = 0;
    std::optional<std::uint64_t> main_thread_cpu_ns{};
    std::optional<std::uint64_t> presented_duration_ns{};
    std::uint64_t phase_revision = 0;
    std::optional<std::uint32_t> process_count{};
    std::optional<std::uint32_t> window_count{};
    std::optional<std::uint32_t> hidden_window_count{};
    std::optional<std::uint32_t> unity_instance_count{};
    std::optional<std::uint32_t> visible_view_count{};
    std::optional<std::uint32_t> scheduled_render_count{};
    std::uint32_t compositor_pass_count = 0;
    std::uint32_t active_session_count = 0;
    std::uint64_t sequence_gap_before = 0;
    std::uint64_t dropped_samples_cumulative = 0;
    std::uint32_t available_capabilities_mask = 0;
    std::uint32_t unavailable_optional_mask = 0;
};

struct FrameTrackerConfig {
    std::uint64_t trial_id = 1;
    std::uint64_t clock_frequency_hz = 1000000000ULL;
    // Bounded ring buffer of recent detailed records for diagnostic inspection.
    std::size_t max_retained_records = 4096;
    // Compact wall/CPU duration series retained for exhaustive benchmark percentiles
    // (120,000 samples covers >33 min at 60 FPS and the 100,000-sample decisive p99.9 bar in <2 MiB).
    std::size_t max_retained_duration_samples = 120000;
};

struct SessionLifecycleCounters {
    std::uint64_t opened = 0;
    std::uint64_t closed = 0;
    std::uint64_t aborted = 0;
    std::uint64_t faulted = 0;
};

// Enforces main-thread identity and collapses multiple compositor passes within
// the same engine frame token into one logical frame boundary.
// Optionally attaches to SessionRegistry to record exact-once lifecycle counts
// regardless of transition origin (close, fault, client quit, or host shutdown).
class FrameBoundaryTracker final : private sessions::ISessionCloseParticipant {
public:
    explicit FrameBoundaryTracker(
        sessions::HostIncarnation host,
        FrameTrackerConfig config = {}) noexcept;
    ~FrameBoundaryTracker() override;

    FrameBoundaryTracker(const FrameBoundaryTracker&) = delete;
    FrameBoundaryTracker& operator=(const FrameBoundaryTracker&) = delete;

    bool AttachToRegistry(sessions::SessionRegistry& registry);
    void DetachFromRegistry() noexcept;

    sessions::HostIncarnation Host() const noexcept { return host_; }
    bool IsOnMainThread() const noexcept { return std::this_thread::get_id() == main_thread_id_; }
    std::thread::id MainThreadId() const noexcept { return main_thread_id_; }

    void SetCapabilityMasks(
        std::uint32_t available_mask,
        std::uint32_t unavailable_optional_mask) noexcept;

    void Stop() noexcept { stopped_ = true; }
    bool IsStopped() const noexcept { return stopped_; }

    // Records a compositor/loop observation. Multiple calls with the same
    // engine_frame_token increment compositor_pass_count and scheduled_render_count
    // on the current frame instead of double-counting logical frames.
    FrameTickStatus RecordObservation(const FrameObservationInput& input);

    // Explicit lifecycle event counts (never stores session references).
    void RecordSessionOpened() noexcept { ++lifecycle_counters_.opened; }
    void RecordSessionClosed() noexcept { ++lifecycle_counters_.closed; }
    void RecordSessionAborted() noexcept { ++lifecycle_counters_.aborted; }
    void RecordSessionFaulted() noexcept { ++lifecycle_counters_.faulted; }

    SessionLifecycleCounters LifecycleCounters() const noexcept { return lifecycle_counters_; }
    std::uint64_t LogicalFrameCount() const noexcept { return logical_frame_count_; }
    std::uint64_t TotalCompositorPassCount() const noexcept { return total_compositor_passes_; }
    std::uint64_t TotalSequenceGapCount() const noexcept { return total_sequence_gaps_; }
    std::uint64_t DroppedRecordCount() const noexcept { return dropped_records_; }
    std::uint64_t DroppedWallDurationSampleCount() const noexcept {
        return dropped_wall_duration_samples_;
    }
    std::uint64_t DroppedCpuDurationSampleCount() const noexcept {
        return dropped_cpu_duration_samples_;
    }
    std::uint64_t CpuClockAnomalyCount() const noexcept { return cpu_clock_anomalies_; }
    std::size_t RetainedRecordCount() const noexcept { return records_.size(); }

    const std::deque<FrameBoundaryRecord>& RetainedRecords() const noexcept { return records_; }
    std::optional<FrameBoundaryRecord> LatestRecord() const noexcept;

    // Extracts raw frame wall durations in ms from the exhaustive compact duration series
    // (excluding the initial anchor frame) without dropping extreme values.
    std::vector<double> ExtractWallDurationsMs() const;
    std::vector<double> ExtractCpuDurationsMs() const;

    DistributionSummary SummarizeWallDurations(
        double nominal_period_ms = 1000.0 / 60.0,
        QuantileConvention convention = QuantileConvention::CeilOneBased) const;
    DistributionSummary SummarizeCpuDurations(
        double nominal_period_ms = 1000.0 / 60.0,
        QuantileConvention convention = QuantileConvention::CeilOneBased) const;

private:
    // ISessionCloseParticipant (observer-only, never blocks closure)
    void OnSessionClosing(sessions::SessionKey /*key*/) override {}
    void OnHostShutdown() override {}
    bool HasPendingWork(sessions::SessionKey /*key*/) const noexcept override { return false; }
    bool HasAnyPendingWork() const noexcept override { return false; }
    void OnSessionPublished(sessions::SessionKey /*key*/) override { ++lifecycle_counters_.opened; }
    void OnSessionAborted(sessions::SessionKey /*key*/) override { ++lifecycle_counters_.aborted; }
    void OnSessionClosed(sessions::SessionKey /*key*/) override { ++lifecycle_counters_.closed; }
    void OnSessionFaulted(sessions::SessionKey /*key*/) override { ++lifecycle_counters_.faulted; }
    void OnRegistryDestroyed(sessions::SessionRegistry* registry) noexcept override {
        if (attached_registry_ == registry) {
            attached_registry_ = nullptr;
        }
    }

    std::optional<std::uint64_t> ResolveBoundaryCpuDeltaNs(
        const FrameObservationInput& input,
        bool is_anchor_frame) noexcept;

    sessions::HostIncarnation host_{};
    sessions::SessionRegistry* attached_registry_ = nullptr;
    std::thread::id main_thread_id_{};
    FrameTrackerConfig config_{};
    bool stopped_ = false;
    bool has_previous_frame_ = false;
    bool cpu_cumulative_tracking_active_ = false;
    std::uint64_t last_frame_token_ = 0;
    std::uint64_t last_frame_timestamp_ns_ = 0;
    std::optional<std::uint64_t> last_main_thread_cpu_cumulative_ns_{};
    std::uint64_t logical_frame_count_ = 0;
    std::uint64_t total_compositor_passes_ = 0;
    std::uint64_t total_sequence_gaps_ = 0;
    std::uint64_t dropped_records_ = 0;
    std::uint64_t dropped_wall_duration_samples_ = 0;
    std::uint64_t dropped_cpu_duration_samples_ = 0;
    std::uint64_t cpu_clock_anomalies_ = 0;
    bool current_frame_has_cpu_sample_ = false;
    std::size_t current_frame_cpu_index_ = 0;
    std::uint32_t available_capabilities_mask_ = 0;
    std::uint32_t unavailable_optional_mask_ = 0;
    SessionLifecycleCounters lifecycle_counters_{};
    std::deque<FrameBoundaryRecord> records_{};
    std::vector<std::uint64_t> wall_durations_ns_{};
    std::vector<std::uint64_t> cpu_durations_ns_{};
};

}  // namespace single_window::core::diagnostics
