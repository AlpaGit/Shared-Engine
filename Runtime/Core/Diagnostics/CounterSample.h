#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace single_window::core::diagnostics {

enum class CounterAvailability : std::uint8_t {
    Available = 0,
    Unavailable = 1,
    InvalidUnit = 2,
    Lost = 3,
};

enum class CounterUnit : std::uint8_t {
    Unknown = 0,
    Nanoseconds = 1,
    Milliseconds = 2,
    Bytes = 3,
    Count = 4,
    Ratio = 5,
    Hertz = 6,
};

// Single counter observation. Missing or lost counters remain explicitly marked
// as Unavailable/Lost with std::nullopt value; they are never substituted with 0.
struct CounterSample {
    std::string name{};
    std::uint64_t timestamp_ns = 0;
    CounterAvailability availability = CounterAvailability::Unavailable;
    CounterUnit unit = CounterUnit::Unknown;
    std::optional<double> value{};

    bool IsValidMeasurement() const noexcept {
        return availability == CounterAvailability::Available &&
               unit != CounterUnit::Unknown &&
               value.has_value();
    }
};

enum class QuantileConvention : std::uint8_t {
    // Canonical Single Window convention: 1-based rank = ceil(p * n).
    // For 1..30, p99 is 30.
    CeilOneBased = 0,
    // Historical baseline convention: 0-based index = floor(p * (n - 1)).
    // For 1..30, p99 is 29.
    HistoricalFloor = 1,
};

struct ThresholdExceedance {
    double threshold_ms = 0.0;
    std::uint64_t count = 0;
    double per_minute = 0.0;
    double per_1000_frames = 0.0;
    double cumulative_duration_ms = 0.0;
    std::uint64_t longest_run_frames = 0;
};

struct DistributionSummary {
    static constexpr std::uint64_t kDecisiveP999MinSamples = 100000;

    std::uint64_t valid_count = 0;
    std::uint64_t dropped_count = 0;
    double total_duration_ms = 0.0;
    double coverage_ratio = 0.0;
    std::optional<double> p50_ms{};
    std::optional<double> p95_ms{};
    std::optional<double> p99_ms{};
    std::optional<double> p99_9_ms{};
    bool p99_9_decisive = false;
    std::optional<double> max_ms{};
    std::uint64_t long_frames_over_5000ms = 0;
    std::vector<ThresholdExceedance> exceedances{};
};

std::optional<double> ComputeQuantile(
    const std::vector<double>& samples,
    double p,
    QuantileConvention convention = QuantileConvention::CeilOneBased);

// Computes distribution statistics over raw durations without dropping extreme
// frames (> 5 s) or averaging percentiles.
DistributionSummary ComputeDistribution(
    const std::vector<double>& durations_ms,
    std::uint64_t dropped_count = 0,
    double nominal_period_ms = 1000.0 / 60.0,
    QuantileConvention convention = QuantileConvention::CeilOneBased);

struct TimingSection {
    std::uint64_t section_id = 0;
    std::uint64_t parent_section_id = 0;  // 0 means root section.
    std::uint64_t start_ns = 0;
    std::uint64_t end_ns = 0;
    std::uint32_t clock_id = 0;
};

struct ClockSyncMarker {
    std::uint64_t primary_clock_ns = 0;
    std::uint64_t secondary_clock_ns = 0;
};

struct ClockAlignment {
    bool aligned = false;
    double drift_ppm = 0.0;
    std::int64_t offset_ns = 0;
    std::size_t marker_count = 0;
};

// Requires at least two monotonic synchronization markers to estimate drift.
// Without alignment, cross-clock per-frame attribution must be rejected.
ClockAlignment ComputeClockAlignment(
    const std::vector<ClockSyncMarker>& markers,
    double max_allowed_drift_ppm = 500.0) noexcept;

enum class AttributionInvalidReason : std::uint8_t {
    None = 0,
    InvalidFrameSpan = 1,
    InvalidSectionSpan = 2,
    ClockUnaligned = 3,
    ExclusiveExceedsWall = 4,
};

struct SectionAttribution {
    std::uint64_t section_id = 0;
    std::uint64_t clipped_inclusive_ns = 0;
    std::uint64_t clipped_exclusive_ns = 0;
    std::uint64_t full_span_duration_ns = 0;
    bool crosses_frame_boundary = false;
};

struct FrameIntervalAttribution {
    std::uint64_t frame_index = 0;
    std::uint64_t frame_start_ns = 0;
    std::uint64_t frame_end_ns = 0;
    std::uint64_t wall_duration_ns = 0;
    std::uint64_t total_exclusive_ns = 0;
    std::uint64_t total_inclusive_root_ns = 0;
    bool valid = false;
    AttributionInvalidReason invalid_reason = AttributionInvalidReason::None;
    std::vector<SectionAttribution> sections{};
};

// Clips timing sections to [frame_start_ns, frame_end_ns] while preserving full
// operation durations, computes exclusive durations without double-counting
// nested children, and invalidates attribution (without clamping) if exclusive
// duration exceeds wall duration beyond tolerance or if clocks are unaligned.
FrameIntervalAttribution AnalyzeFrameTimeline(
    std::uint64_t frame_index,
    std::uint64_t frame_start_ns,
    std::uint64_t frame_end_ns,
    const std::vector<TimingSection>& sections,
    std::uint64_t wall_tolerance_ns = 0,
    std::uint32_t expected_clock_id = 0,
    const std::optional<ClockAlignment>& secondary_alignment = std::nullopt);

// Display / presentation stream validation (e.g. external PresentMon logs).
struct DisplaySample {
    std::uint64_t swapchain_id = 0;
    std::optional<double> cpu_busy_ms{};
    std::optional<double> between_presents_ms{};
    std::optional<double> displayed_time_ms{};
    bool displayed = false;
};

struct DisplayStreamValidation {
    bool schema_valid = false;
    std::vector<std::string> missing_columns{};
    std::uint64_t chain_replacements = 0;
    std::uint64_t presented_count = 0;
    std::uint64_t displayed_count = 0;
    std::uint64_t presentation_losses = 0;
    std::vector<double> valid_displayed_intervals_ms{};
};

DisplayStreamValidation ValidateDisplayStream(
    const std::vector<std::string>& available_columns,
    const std::vector<std::string>& required_columns,
    const std::vector<DisplaySample>& samples);

enum class PerturbationMode : std::uint8_t {
    Off = 0,
    Lightweight = 1,
    Detailed = 2,
};

struct InstrumentationSeries {
    PerturbationMode mode = PerturbationMode::Off;
    std::vector<double> frame_durations_ms{};
    std::uint64_t dropped_samples = 0;
    std::uint64_t instrumentation_allocations = 0;
    double write_overhead_ms = 0.0;
};

struct PerturbationReport {
    static constexpr double kLightweightMaxP95DeltaRatio = 0.02;

    bool valid = false;
    double baseline_p95_ms = 0.0;
    double measured_p95_ms = 0.0;
    double delta_p95_ratio = 0.0;
    double noise_half_width_ratio = 0.0;
    bool within_lightweight_target = false;
    bool indistinguishable_from_noise = false;
    bool tail_invalidated_by_drops = false;
    std::uint64_t dropped_samples = 0;
    std::uint64_t instrumentation_allocations = 0;
};

PerturbationReport EvaluatePerturbation(
    const InstrumentationSeries& baseline,
    const InstrumentationSeries& instrumented,
    double baseline_noise_ratio = 0.0);

}  // namespace single_window::core::diagnostics
