#include "Runtime/Core/Diagnostics/FrameBoundary.h"

#include <algorithm>

namespace single_window::core::diagnostics {

FrameBoundaryTracker::FrameBoundaryTracker(
    sessions::HostIncarnation host,
    FrameTrackerConfig config) noexcept
    : host_(host),
      main_thread_id_(std::this_thread::get_id()),
      config_(config) {
    if (config_.clock_frequency_hz == 0) {
        config_.clock_frequency_hz = 1000000000ULL;
    }
}

FrameBoundaryTracker::~FrameBoundaryTracker() {
    DetachFromRegistry();
}

bool FrameBoundaryTracker::AttachToRegistry(sessions::SessionRegistry& registry) {
    if (attached_registry_ == &registry) {
        return true;
    }
    DetachFromRegistry();
    if (!registry.AttachCloseParticipant(this)) {
        return false;
    }
    attached_registry_ = &registry;
    return true;
}

void FrameBoundaryTracker::DetachFromRegistry() noexcept {
    if (attached_registry_ != nullptr) {
        attached_registry_->DetachCloseParticipant(this);
        attached_registry_ = nullptr;
    }
}

void FrameBoundaryTracker::SetCapabilityMasks(
    std::uint32_t available_mask,
    std::uint32_t unavailable_optional_mask) noexcept {
    available_capabilities_mask_ = available_mask;
    unavailable_optional_mask_ = unavailable_optional_mask;
}

std::optional<std::uint64_t> FrameBoundaryTracker::ResolveBoundaryCpuDeltaNs(
    const FrameObservationInput& input,
    bool is_anchor_frame) noexcept {
    if (input.main_thread_cpu_cumulative_ns.has_value()) {
        const std::uint64_t current = *input.main_thread_cpu_cumulative_ns;
        cpu_cumulative_tracking_active_ = true;
        if (is_anchor_frame) {
            last_main_thread_cpu_cumulative_ns_ = current;
            return std::nullopt;
        }
        if (!last_main_thread_cpu_cumulative_ns_.has_value()) {
            // Re-anchor after a missing sample or clock anomaly; never span multiple frames.
            last_main_thread_cpu_cumulative_ns_ = current;
            ++dropped_cpu_duration_samples_;
            return std::nullopt;
        }
        if (current < *last_main_thread_cpu_cumulative_ns_) {
            ++cpu_clock_anomalies_;
            last_main_thread_cpu_cumulative_ns_.reset();
            ++dropped_cpu_duration_samples_;
            return std::nullopt;
        }
        const std::uint64_t delta = current - *last_main_thread_cpu_cumulative_ns_;
        last_main_thread_cpu_cumulative_ns_ = current;
        return delta;
    }

    if (cpu_cumulative_tracking_active_) {
        // A missing reading invalidates both this interval and the previous cumulative anchor.
        last_main_thread_cpu_cumulative_ns_.reset();
        if (!is_anchor_frame) {
            ++dropped_cpu_duration_samples_;
        }
        return std::nullopt;
    }

    return input.main_thread_cpu_ns;
}

FrameTickStatus FrameBoundaryTracker::RecordObservation(const FrameObservationInput& input) {
    if (!IsOnMainThread()) {
        return FrameTickStatus::WrongThread;
    }
    if (stopped_) {
        return FrameTickStatus::TrackerStopped;
    }

    if (has_previous_frame_) {
        if (input.engine_frame_token < last_frame_token_) {
            return FrameTickStatus::NonMonotonicFrameToken;
        }
        if (input.timestamp_ns < last_frame_timestamp_ns_) {
            return FrameTickStatus::NonMonotonicTimestamp;
        }

        // Collapse multiple compositor passes for the same engine frame token into one
        // logical frame boundary. Cumulative CPU clocks are sampled ONLY on new frame
        // boundaries so CPU and wall intervals stay strictly aligned.
        if (input.engine_frame_token == last_frame_token_) {
            ++total_compositor_passes_;
            const std::optional<std::uint64_t> direct_pass_cpu_delta =
                (!cpu_cumulative_tracking_active_ && !input.main_thread_cpu_cumulative_ns.has_value())
                    ? input.main_thread_cpu_ns
                    : std::nullopt;
            if (direct_pass_cpu_delta.has_value()) {
                if (current_frame_has_cpu_sample_ && current_frame_cpu_index_ < cpu_durations_ns_.size()) {
                    cpu_durations_ns_[current_frame_cpu_index_] += *direct_pass_cpu_delta;
                } else if (cpu_durations_ns_.size() < config_.max_retained_duration_samples) {
                    current_frame_cpu_index_ = cpu_durations_ns_.size();
                    cpu_durations_ns_.push_back(*direct_pass_cpu_delta);
                    current_frame_has_cpu_sample_ = true;
                } else {
                    ++dropped_cpu_duration_samples_;
                }
            }
            if (!records_.empty() && records_.back().engine_frame_token == input.engine_frame_token) {
                FrameBoundaryRecord& current = records_.back();
                ++current.compositor_pass_count;
                if (input.scheduled_render_count.has_value()) {
                    current.scheduled_render_count = current.scheduled_render_count.has_value()
                        ? (*current.scheduled_render_count + *input.scheduled_render_count)
                        : *input.scheduled_render_count;
                }
                if (input.visible_view_count.has_value()) {
                    current.visible_view_count = current.visible_view_count.has_value()
                        ? std::max(*current.visible_view_count, *input.visible_view_count)
                        : *input.visible_view_count;
                }
                if (input.process_count.has_value()) {
                    current.process_count = input.process_count;
                }
                if (input.window_count.has_value()) {
                    current.window_count = input.window_count;
                }
                if (input.hidden_window_count.has_value()) {
                    current.hidden_window_count = input.hidden_window_count;
                }
                if (input.unity_instance_count.has_value()) {
                    current.unity_instance_count = input.unity_instance_count;
                }
                current.active_session_count = input.active_session_count;
                if (direct_pass_cpu_delta.has_value()) {
                    current.main_thread_cpu_ns = current.main_thread_cpu_ns.has_value()
                        ? (*current.main_thread_cpu_ns + *direct_pass_cpu_delta)
                        : *direct_pass_cpu_delta;
                }
                if (input.presented_duration_ns.has_value()) {
                    current.presented_duration_ns = input.presented_duration_ns;
                }
            }
            return FrameTickStatus::DeduplicatedSameFrame;
        }
    }

    std::uint64_t gap = 0;
    std::uint64_t wall_duration_ns = 0;
    const bool has_wall_duration = has_previous_frame_;
    if (has_previous_frame_) {
        if (input.engine_frame_token > last_frame_token_ + 1) {
            gap = input.engine_frame_token - last_frame_token_ - 1;
            total_sequence_gaps_ += gap;
        }
        wall_duration_ns = input.timestamp_ns - last_frame_timestamp_ns_;
    }

    const std::optional<std::uint64_t> boundary_cpu_delta =
        ResolveBoundaryCpuDeltaNs(input, !has_previous_frame_);

    ++logical_frame_count_;
    ++total_compositor_passes_;
    has_previous_frame_ = true;
    last_frame_token_ = input.engine_frame_token;
    last_frame_timestamp_ns_ = input.timestamp_ns;

    if (has_wall_duration) {
        if (wall_durations_ns_.size() < config_.max_retained_duration_samples) {
            wall_durations_ns_.push_back(wall_duration_ns);
        } else {
            ++dropped_wall_duration_samples_;
        }
    }

    current_frame_has_cpu_sample_ = false;
    current_frame_cpu_index_ = 0;
    if (boundary_cpu_delta.has_value()) {
        if (cpu_durations_ns_.size() < config_.max_retained_duration_samples) {
            current_frame_cpu_index_ = cpu_durations_ns_.size();
            cpu_durations_ns_.push_back(*boundary_cpu_delta);
            current_frame_has_cpu_sample_ = true;
        } else {
            ++dropped_cpu_duration_samples_;
        }
    }

    if (config_.max_retained_records == 0) {
        ++dropped_records_;
        return FrameTickStatus::AcceptedNewFrame;
    }

    if (records_.size() >= config_.max_retained_records) {
        records_.pop_front();
        ++dropped_records_;
    }

    FrameBoundaryRecord rec{};
    rec.trial_id = config_.trial_id;
    rec.host = host_;
    rec.frame_index = logical_frame_count_;
    rec.engine_frame_token = input.engine_frame_token;
    rec.timestamp_ns = input.timestamp_ns;
    rec.clock_frequency_hz = config_.clock_frequency_hz;
    rec.wall_duration_ns = wall_duration_ns;
    rec.main_thread_cpu_ns = boundary_cpu_delta;
    rec.presented_duration_ns = input.presented_duration_ns;
    rec.phase_revision = input.phase_revision;
    rec.process_count = input.process_count;
    rec.window_count = input.window_count;
    rec.hidden_window_count = input.hidden_window_count;
    rec.unity_instance_count = input.unity_instance_count;
    rec.visible_view_count = input.visible_view_count;
    rec.scheduled_render_count = input.scheduled_render_count;
    rec.compositor_pass_count = 1;
    rec.active_session_count = input.active_session_count;
    rec.sequence_gap_before = gap;
    rec.dropped_samples_cumulative = dropped_records_;
    rec.available_capabilities_mask = available_capabilities_mask_;
    rec.unavailable_optional_mask = unavailable_optional_mask_;

    records_.push_back(rec);
    return FrameTickStatus::AcceptedNewFrame;
}

std::optional<FrameBoundaryRecord> FrameBoundaryTracker::LatestRecord() const noexcept {
    if (records_.empty()) {
        return std::nullopt;
    }
    return records_.back();
}

std::vector<double> FrameBoundaryTracker::ExtractWallDurationsMs() const {
    std::vector<double> durations;
    durations.reserve(wall_durations_ns_.size());
    for (std::uint64_t ns : wall_durations_ns_) {
        durations.push_back(static_cast<double>(ns) / 1e6);
    }
    return durations;
}

std::vector<double> FrameBoundaryTracker::ExtractCpuDurationsMs() const {
    std::vector<double> durations;
    durations.reserve(cpu_durations_ns_.size());
    for (std::uint64_t ns : cpu_durations_ns_) {
        durations.push_back(static_cast<double>(ns) / 1e6);
    }
    return durations;
}

DistributionSummary FrameBoundaryTracker::SummarizeWallDurations(
    double nominal_period_ms,
    QuantileConvention convention) const {
    return ComputeDistribution(
        ExtractWallDurationsMs(),
        dropped_wall_duration_samples_,
        nominal_period_ms,
        convention);
}

DistributionSummary FrameBoundaryTracker::SummarizeCpuDurations(
    double nominal_period_ms,
    QuantileConvention convention) const {
    return ComputeDistribution(
        ExtractCpuDurationsMs(),
        dropped_cpu_duration_samples_,
        nominal_period_ms,
        convention);
}

}  // namespace single_window::core::diagnostics
