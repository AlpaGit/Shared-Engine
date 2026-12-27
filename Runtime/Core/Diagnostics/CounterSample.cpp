#include "Runtime/Core/Diagnostics/CounterSample.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace single_window::core::diagnostics {

namespace {

std::optional<double> QuantileFromSorted(
    const std::vector<double>& sorted,
    double p,
    QuantileConvention convention) noexcept {
    if (sorted.empty() || !(p >= 0.0 && p <= 1.0)) {
        return std::nullopt;
    }
    const std::size_t n = sorted.size();
    if (p == 0.0) {
        return sorted.front();
    }
    if (p == 1.0) {
        return sorted.back();
    }

    if (convention == QuantileConvention::CeilOneBased) {
        const double raw_rank = std::ceil(p * static_cast<double>(n));
        std::size_t rank_one_based = raw_rank < 1.0 ? 1 : static_cast<std::size_t>(raw_rank);
        if (rank_one_based > n) {
            rank_one_based = n;
        }
        return sorted[rank_one_based - 1];
    }

    // HistoricalFloor: 0-based index = floor(p * (n - 1)).
    const double raw_idx = std::floor(p * static_cast<double>(n - 1));
    std::size_t idx = raw_idx < 0.0 ? 0 : static_cast<std::size_t>(raw_idx);
    if (idx >= n) {
        idx = n - 1;
    }
    return sorted[idx];
}

struct Interval {
    std::uint64_t start = 0;
    std::uint64_t end = 0;
};

std::uint64_t UnionLength(std::vector<Interval> intervals) {
    if (intervals.empty()) {
        return 0;
    }
    std::sort(intervals.begin(), intervals.end(), [](const Interval& a, const Interval& b) {
        if (a.start != b.start) {
            return a.start < b.start;
        }
        return a.end < b.end;
    });
    std::uint64_t total = 0;
    std::uint64_t cur_start = intervals[0].start;
    std::uint64_t cur_end = intervals[0].end;
    for (std::size_t i = 1; i < intervals.size(); ++i) {
        if (intervals[i].start <= cur_end) {
            cur_end = std::max(cur_end, intervals[i].end);
        } else {
            total += (cur_end - cur_start);
            cur_start = intervals[i].start;
            cur_end = intervals[i].end;
        }
    }
    total += (cur_end - cur_start);
    return total;
}

}  // namespace

std::optional<double> ComputeQuantile(
    const std::vector<double>& samples,
    double p,
    QuantileConvention convention) {
    if (samples.empty() || !(p >= 0.0 && p <= 1.0)) {
        return std::nullopt;
    }
    std::vector<double> sorted;
    sorted.reserve(samples.size());
    for (double value : samples) {
        if (std::isfinite(value) && value >= 0.0) {
            sorted.push_back(value);
        }
    }
    if (sorted.empty()) {
        return std::nullopt;
    }
    std::sort(sorted.begin(), sorted.end());
    return QuantileFromSorted(sorted, p, convention);
}

DistributionSummary ComputeDistribution(
    const std::vector<double>& durations_ms,
    std::uint64_t dropped_count,
    double nominal_period_ms,
    QuantileConvention convention) {
    DistributionSummary summary{};
    summary.dropped_count = dropped_count;

    std::vector<double> valid;
    valid.reserve(durations_ms.size());
    for (double value : durations_ms) {
        if (!std::isfinite(value) || value < 0.0) {
            continue;
        }
        valid.push_back(value);
        summary.total_duration_ms += value;
        if (value > 5000.0) {
            ++summary.long_frames_over_5000ms;
        }
    }

    summary.valid_count = static_cast<std::uint64_t>(valid.size());
    const std::uint64_t total_expected = summary.valid_count + dropped_count;
    summary.coverage_ratio = total_expected > 0
        ? static_cast<double>(summary.valid_count) / static_cast<double>(total_expected)
        : 0.0;

    if (valid.empty()) {
        return summary;
    }

    const double base_period = (std::isfinite(nominal_period_ms) && nominal_period_ms > 0.0)
        ? nominal_period_ms
        : (1000.0 / 60.0);
    const double thresholds[] = {
        base_period,
        2.0 * base_period,
        50.0,
        100.0,
        250.0,
        400.0,
    };

    summary.exceedances.reserve(sizeof(thresholds) / sizeof(thresholds[0]));
    const double total_minutes = summary.total_duration_ms / 60000.0;
    const double total_frames = static_cast<double>(valid.size());
    for (double threshold : thresholds) {
        ThresholdExceedance ex{};
        ex.threshold_ms = threshold;
        std::uint64_t current_run = 0;
        for (double value : valid) {
            if (value > threshold) {
                ++ex.count;
                ex.cumulative_duration_ms += value;
                ++current_run;
                if (current_run > ex.longest_run_frames) {
                    ex.longest_run_frames = current_run;
                }
            } else {
                current_run = 0;
            }
        }
        ex.per_minute = total_minutes > 0.0 ? static_cast<double>(ex.count) / total_minutes : 0.0;
        ex.per_1000_frames = (static_cast<double>(ex.count) * 1000.0) / total_frames;
        summary.exceedances.push_back(ex);
    }

    std::sort(valid.begin(), valid.end());
    summary.p50_ms = QuantileFromSorted(valid, 0.50, convention);
    summary.p95_ms = QuantileFromSorted(valid, 0.95, convention);
    summary.p99_ms = QuantileFromSorted(valid, 0.99, convention);
    summary.p99_9_ms = QuantileFromSorted(valid, 0.999, convention);
    summary.p99_9_decisive = (summary.valid_count >= DistributionSummary::kDecisiveP999MinSamples);
    summary.max_ms = valid.back();
    return summary;
}

ClockAlignment ComputeClockAlignment(
    const std::vector<ClockSyncMarker>& markers,
    double max_allowed_drift_ppm) noexcept {
    ClockAlignment result{};
    result.marker_count = markers.size();
    if (markers.size() < 2) {
        return result;
    }

    double worst_drift_ppm = 0.0;
    for (std::size_t i = 1; i < markers.size(); ++i) {
        const ClockSyncMarker& prev = markers[i - 1];
        const ClockSyncMarker& cur = markers[i];
        if (cur.primary_clock_ns <= prev.primary_clock_ns ||
            cur.secondary_clock_ns <= prev.secondary_clock_ns) {
            return result;
        }
        const double dt_primary = static_cast<double>(cur.primary_clock_ns - prev.primary_clock_ns);
        const double dt_secondary =
            static_cast<double>(cur.secondary_clock_ns - prev.secondary_clock_ns);
        const double pair_drift = std::abs((dt_secondary - dt_primary) / dt_primary) * 1e6;
        if (pair_drift > worst_drift_ppm) {
            worst_drift_ppm = pair_drift;
        }
    }

    const ClockSyncMarker& first = markers.front();
    const ClockSyncMarker& last = markers.back();
    const double total_primary = static_cast<double>(last.primary_clock_ns - first.primary_clock_ns);
    const double total_secondary =
        static_cast<double>(last.secondary_clock_ns - first.secondary_clock_ns);
    const double total_drift = std::abs((total_secondary - total_primary) / total_primary) * 1e6;

    result.drift_ppm = std::max(worst_drift_ppm, total_drift);
    result.offset_ns = static_cast<std::int64_t>(first.primary_clock_ns) -
                       static_cast<std::int64_t>(first.secondary_clock_ns);
    result.aligned = (result.drift_ppm <= max_allowed_drift_ppm);
    return result;
}

FrameIntervalAttribution AnalyzeFrameTimeline(
    std::uint64_t frame_index,
    std::uint64_t frame_start_ns,
    std::uint64_t frame_end_ns,
    const std::vector<TimingSection>& sections,
    std::uint64_t wall_tolerance_ns,
    std::uint32_t expected_clock_id,
    const std::optional<ClockAlignment>& secondary_alignment) {
    FrameIntervalAttribution out{};
    out.frame_index = frame_index;
    out.frame_start_ns = frame_start_ns;
    out.frame_end_ns = frame_end_ns;

    if (frame_end_ns < frame_start_ns) {
        out.valid = false;
        out.invalid_reason = AttributionInvalidReason::InvalidFrameSpan;
        return out;
    }
    out.wall_duration_ns = frame_end_ns - frame_start_ns;

    struct NormalizedSection {
        std::uint64_t id = 0;
        std::uint64_t parent_id = 0;
        std::uint64_t full_start = 0;
        std::uint64_t full_end = 0;
        std::uint64_t clip_start = 0;
        std::uint64_t clip_end = 0;
        bool overlaps = false;
        bool crosses = false;
    };

    std::vector<NormalizedSection> normalized;
    normalized.reserve(sections.size());
    std::unordered_map<std::uint64_t, std::size_t> by_id;

    for (const TimingSection& sec : sections) {
        if (sec.end_ns < sec.start_ns) {
            out.valid = false;
            out.invalid_reason = AttributionInvalidReason::InvalidSectionSpan;
            return out;
        }

        std::uint64_t start_ns = sec.start_ns;
        std::uint64_t end_ns = sec.end_ns;
        if (sec.clock_id != expected_clock_id) {
            if (!secondary_alignment.has_value() || !secondary_alignment->aligned) {
                out.valid = false;
                out.invalid_reason = AttributionInvalidReason::ClockUnaligned;
                return out;
            }
            const std::int64_t adjusted_start =
                static_cast<std::int64_t>(start_ns) + secondary_alignment->offset_ns;
            const std::int64_t adjusted_end =
                static_cast<std::int64_t>(end_ns) + secondary_alignment->offset_ns;
            if (adjusted_start < 0 || adjusted_end < adjusted_start) {
                out.valid = false;
                out.invalid_reason = AttributionInvalidReason::ClockUnaligned;
                return out;
            }
            start_ns = static_cast<std::uint64_t>(adjusted_start);
            end_ns = static_cast<std::uint64_t>(adjusted_end);
        }

        NormalizedSection nsec{};
        nsec.id = sec.section_id;
        nsec.parent_id = sec.parent_section_id;
        nsec.full_start = start_ns;
        nsec.full_end = end_ns;
        if (end_ns > frame_start_ns && start_ns < frame_end_ns) {
            nsec.overlaps = true;
            nsec.clip_start = std::max(start_ns, frame_start_ns);
            nsec.clip_end = std::min(end_ns, frame_end_ns);
            nsec.crosses = (start_ns < frame_start_ns) || (end_ns > frame_end_ns);
        } else if (start_ns == end_ns && start_ns >= frame_start_ns && start_ns <= frame_end_ns) {
            nsec.overlaps = true;
            nsec.clip_start = start_ns;
            nsec.clip_end = end_ns;
            nsec.crosses = false;
        }

        by_id[nsec.id] = normalized.size();
        normalized.push_back(nsec);
    }

    // Group direct child clipped intervals per parent section id.
    std::unordered_map<std::uint64_t, std::vector<Interval>> child_intervals;
    for (const NormalizedSection& nsec : normalized) {
        if (!nsec.overlaps || nsec.parent_id == 0) {
            continue;
        }
        auto parent_it = by_id.find(nsec.parent_id);
        if (parent_it == by_id.end()) {
            continue;
        }
        const NormalizedSection& parent = normalized[parent_it->second];
        const std::uint64_t cs = std::max(nsec.clip_start, parent.clip_start);
        const std::uint64_t ce = std::min(nsec.clip_end, parent.clip_end);
        if (ce > cs) {
            child_intervals[nsec.parent_id].push_back(Interval{cs, ce});
        }
    }

    out.sections.reserve(normalized.size());
    for (const NormalizedSection& nsec : normalized) {
        if (!nsec.overlaps) {
            continue;
        }
        const std::uint64_t clipped_inclusive = nsec.clip_end - nsec.clip_start;
        std::uint64_t child_covered = 0;
        auto cit = child_intervals.find(nsec.id);
        if (cit != child_intervals.end()) {
            child_covered = UnionLength(cit->second);
        }
        const std::uint64_t clipped_exclusive =
            clipped_inclusive > child_covered ? (clipped_inclusive - child_covered) : 0;

        SectionAttribution attr{};
        attr.section_id = nsec.id;
        attr.clipped_inclusive_ns = clipped_inclusive;
        attr.clipped_exclusive_ns = clipped_exclusive;
        attr.full_span_duration_ns = nsec.full_end - nsec.full_start;
        attr.crosses_frame_boundary = nsec.crosses;
        out.sections.push_back(attr);

        out.total_exclusive_ns += clipped_exclusive;
        if (nsec.parent_id == 0 || by_id.find(nsec.parent_id) == by_id.end()) {
            out.total_inclusive_root_ns += clipped_inclusive;
        }
    }

    if (out.total_exclusive_ns > out.wall_duration_ns + wall_tolerance_ns) {
        out.valid = false;
        out.invalid_reason = AttributionInvalidReason::ExclusiveExceedsWall;
        return out;
    }

    out.valid = true;
    out.invalid_reason = AttributionInvalidReason::None;
    return out;
}

DisplayStreamValidation ValidateDisplayStream(
    const std::vector<std::string>& available_columns,
    const std::vector<std::string>& required_columns,
    const std::vector<DisplaySample>& samples) {
    DisplayStreamValidation out{};

    std::unordered_set<std::string> col_set(available_columns.begin(), available_columns.end());
    for (const std::string& req : required_columns) {
        if (col_set.find(req) == col_set.end()) {
            out.missing_columns.push_back(req);
        }
    }
    out.schema_valid = out.missing_columns.empty();
    if (!out.schema_valid) {
        return out;
    }

    std::optional<std::uint64_t> active_chain;
    for (const DisplaySample& sample : samples) {
        if (sample.swapchain_id != 0) {
            if (active_chain.has_value() && *active_chain != sample.swapchain_id) {
                ++out.chain_replacements;
            }
            active_chain = sample.swapchain_id;
        }

        ++out.presented_count;
        if (!sample.displayed) {
            // Never fabricate a 0 ms displayed interval for unpresented/dropped frames.
            ++out.presentation_losses;
            continue;
        }

        ++out.displayed_count;
        if (sample.displayed_time_ms.has_value() &&
            std::isfinite(*sample.displayed_time_ms) &&
            *sample.displayed_time_ms >= 0.0) {
            out.valid_displayed_intervals_ms.push_back(*sample.displayed_time_ms);
        }
    }

    return out;
}

PerturbationReport EvaluatePerturbation(
    const InstrumentationSeries& baseline,
    const InstrumentationSeries& instrumented,
    double baseline_noise_ratio) {
    PerturbationReport report{};
    report.dropped_samples = instrumented.dropped_samples;
    report.instrumentation_allocations = instrumented.instrumentation_allocations;
    report.noise_half_width_ratio = baseline_noise_ratio >= 0.0 ? baseline_noise_ratio : 0.0;

    const auto base_p95 = ComputeQuantile(baseline.frame_durations_ms, 0.95);
    const auto inst_p95 = ComputeQuantile(instrumented.frame_durations_ms, 0.95);
    if (!base_p95.has_value() || !inst_p95.has_value() || *base_p95 <= 0.0) {
        report.valid = false;
        return report;
    }

    report.baseline_p95_ms = *base_p95;
    report.measured_p95_ms = *inst_p95;
    report.delta_p95_ratio = (*inst_p95 - *base_p95) / *base_p95;
    report.tail_invalidated_by_drops = (instrumented.dropped_samples > 0);
    report.indistinguishable_from_noise =
        (report.noise_half_width_ratio > 0.0) &&
        (std::abs(report.delta_p95_ratio) <= report.noise_half_width_ratio);
    report.within_lightweight_target =
        !report.tail_invalidated_by_drops &&
        (report.delta_p95_ratio <= PerturbationReport::kLightweightMaxP95DeltaRatio);
    report.valid = !report.tail_invalidated_by_drops;
    return report;
}

}  // namespace single_window::core::diagnostics
