#include <cmath>
#include <cstdint>
#include <iostream>
#include <thread>
#include <vector>

#include "Runtime/Adapters/Lifecycle/Dofus/HostBoundary.h"
#include "Runtime/Adapters/Sessions/Dofus/SessionEndpoint.h"
#include "Runtime/Bootstrap/Host/HostComposition.h"
#include "Runtime/Bootstrap/Host/HostLifetime.h"
#include "Runtime/Core/Diagnostics/CounterSample.h"
#include "Runtime/Core/Diagnostics/FrameBoundary.h"

namespace {

using namespace single_window::core::diagnostics;
using namespace single_window::core::events;
using namespace single_window::core::sessions;
using single_window::adapters::lifecycle::dofus::HostBoundary;
using single_window::adapters::lifecycle::dofus::HostBoundaryConfig;
using single_window::adapters::sessions::dofus::SessionEndpoint;
using single_window::adapters::sessions::dofus::SessionEndpointConfig;
using single_window::bootstrap::host::HostComposition;
using single_window::bootstrap::host::HostLifetime;

int g_failures = 0;

void Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "[FAIL] " << message << "\n";
        ++g_failures;
    }
}

bool ApproxEqual(double a, double b, double eps = 1e-6) {
    return std::abs(a - b) <= eps;
}

// T10-1: Quantile conventions (1..30 gives p99=30 canonical vs p99=29 historical),
// zero duration, long frame > 5 s preserved, and p99.9 exploratory vs decisive (100,000).
void TestQuantilesLongFramesAndZeroDuration() {
    std::vector<double> thirty;
    thirty.reserve(30);
    for (int i = 30; i >= 1; --i) {  // Unsorted input to verify sorting before rank selection.
        thirty.push_back(static_cast<double>(i));
    }

    const auto canon_p99 = ComputeQuantile(thirty, 0.99, QuantileConvention::CeilOneBased);
    const auto hist_p99 = ComputeQuantile(thirty, 0.99, QuantileConvention::HistoricalFloor);
    Expect(canon_p99.has_value() && ApproxEqual(*canon_p99, 30.0),
           "T10: canonical ceil(p*n) p99 on 1..30 must equal 30");
    Expect(hist_p99.has_value() && ApproxEqual(*hist_p99, 29.0),
           "T10: historical rank p99 on 1..30 must equal 29");

    // Zero duration and long frame (> 5000 ms) must both be preserved, never dropped or clamped.
    const std::vector<double> edge_series = {0.0, 16.0, 16.5, 5200.0};
    const auto summary = ComputeDistribution(edge_series, /*dropped_count=*/1, 1000.0 / 60.0);
    Expect(summary.valid_count == 4 && summary.dropped_count == 1,
           "T10: valid and dropped counts preserved");
    Expect(ApproxEqual(summary.coverage_ratio, 0.8),
           "T10: coverage ratio reflects dropped samples");
    Expect(summary.max_ms.has_value() && ApproxEqual(*summary.max_ms, 5200.0),
           "T10: extreme >5 s frame preserved in max_ms");
    Expect(summary.long_frames_over_5000ms == 1,
           "T10: >5 s frame counted explicitly");
    Expect(!summary.p99_9_decisive,
           "T10: p99.9 marked exploratory below 100,000 samples");

    // Decisive p99.9 threshold check at exactly 100,000 samples.
    std::vector<double> decisive_series(100000, 16.0);
    decisive_series.back() = 48.0;
    const auto decisive_summary = ComputeDistribution(decisive_series, 0);
    Expect(decisive_summary.p99_9_decisive,
           "T10: p99.9 marked decisive at 100,000 valid samples");
    Expect(decisive_summary.p99_9_ms.has_value() && ApproxEqual(*decisive_summary.p99_9_ms, 16.0),
           "T10: p99.9 rank computed accurately on 100,000 samples");
    Expect(decisive_summary.max_ms.has_value() && ApproxEqual(*decisive_summary.max_ms, 48.0),
           "T10: max_ms retains 100,000th tail sample");
}

// T10-2: Nested timing sections (no double counting), phase crossing two frames
// (clipped per frame while preserving full duration), exclusive > wall invalidation,
// and two-clock synchronization alignment vs unaligned rejection.
void TestTimelineIntegrityAndMultiClock() {
    // Nested sections inside frame [1000, 11000] (wall = 10,000 ns):
    // Root section 1: [2000, 9000] (inclusive 7000)
    // Child section 2 (parent 1): [3000, 6000] (inclusive 3000, exclusive 3000)
    // Root section 3 crosses frame boundary: [8000, 15000] (full = 7000, clipped = 3000)
    // Wait: section 1 and section 3 overlap if both roots; keep disjoint roots for valid frame:
    // Root 1: [2000, 7000] (inc 5000, child 2 [3000, 5000] -> root1 exc 3000, child2 exc 2000)
    // Root 3 crossing boundary: [8000, 15000] (clipped [8000, 11000] = 3000, full = 7000)
    // Total exclusive = 3000 + 2000 + 3000 = 8000 <= 10000 wall.
    const std::vector<TimingSection> sections = {
        TimingSection{1, 0, 2000, 7000, 0},
        TimingSection{2, 1, 3000, 5000, 0},
        TimingSection{3, 0, 8000, 15000, 0},
    };

    const auto f1 = AnalyzeFrameTimeline(1, 1000, 11000, sections);
    Expect(f1.valid && f1.invalid_reason == AttributionInvalidReason::None,
           "T10: valid nested + boundary-crossing attribution");
    Expect(f1.total_exclusive_ns == 8000,
           "T10: nested sections do not double-count exclusive time");
    Expect(f1.sections.size() == 3, "T10: all three sections attributed in frame 1");
    Expect(f1.sections[0].clipped_exclusive_ns == 3000 && f1.sections[0].clipped_inclusive_ns == 5000,
           "T10: parent exclusive subtracts child");
    Expect(f1.sections[2].crosses_frame_boundary &&
           f1.sections[2].clipped_exclusive_ns == 3000 &&
           f1.sections[2].full_span_duration_ns == 7000,
           "T10: boundary-crossing phase clipped for frame 1 while preserving full span duration");

    // Second frame [11000, 21000] receives the tail [11000, 15000] (4000 ns) of section 3.
    const auto f2 = AnalyzeFrameTimeline(2, 11000, 21000, sections);
    Expect(f2.valid && f2.sections.size() == 1 &&
           f2.sections[0].section_id == 3 &&
           f2.sections[0].clipped_exclusive_ns == 4000 &&
           f2.sections[0].full_span_duration_ns == 7000,
           "T10: frame 2 receives remaining 4000 ns of crossing phase");

    // Exclusive exceeding wall duration -> invalidated without clamping!
    const std::vector<TimingSection> overlapping_roots = {
        TimingSection{10, 0, 1000, 8000, 0},
        TimingSection{11, 0, 2000, 9000, 0},
    };
    const auto bad_wall = AnalyzeFrameTimeline(3, 1000, 11000, overlapping_roots);
    Expect(!bad_wall.valid && bad_wall.invalid_reason == AttributionInvalidReason::ExclusiveExceedsWall,
           "T10: exclusive > wall invalidates attribution");
    Expect(bad_wall.total_exclusive_ns == 14000,
           "T10: exclusive total is preserved raw, never silently clamped to wall");

    // Two clocks: unaligned clock_id=1 rejected; aligned with 2 sync markers accepted.
    const std::vector<TimingSection> secondary_clock_sections = {
        TimingSection{20, 0, 502000, 506000, /*clock_id=*/1},
    };
    const auto unaligned = AnalyzeFrameTimeline(4, 1000, 11000, secondary_clock_sections);
    Expect(!unaligned.valid && unaligned.invalid_reason == AttributionInvalidReason::ClockUnaligned,
           "T10: cross-clock section without alignment rejected");

    const auto one_marker = ComputeClockAlignment({ClockSyncMarker{1000, 501000}});
    Expect(!one_marker.aligned, "T10: single sync marker is insufficient to bound clock drift");

    const auto aligned = ComputeClockAlignment({
        ClockSyncMarker{1000, 501000},
        ClockSyncMarker{1000001000, 1000501000},
    });
    Expect(aligned.aligned && aligned.offset_ns == -500000,
           "T10: two sync markers establish clock offset and drift");

    const auto ok_aligned = AnalyzeFrameTimeline(
        4, 1000, 11000, secondary_clock_sections, 0, 0, aligned);
    Expect(ok_aligned.valid && ok_aligned.total_exclusive_ns == 4000,
           "T10: aligned secondary clock section attributed accurately");
}

// T10-3: Stable single frame boundary with 3 compositors / 3 scheduled renders for
// visible_view_count=1, sequence gap detection, ring buffer overflow drops,
// main-thread identity check, and PresentMon schema + chain replacement checks.
void TestFrameBoundaryDeduplicationAndDisplayStream() {
    HostIncarnationSequence hosts;
    const auto host = *hosts.Next();

    FrameTrackerConfig cfg{};
    cfg.trial_id = 42;
    cfg.max_retained_records = 3;  // Small buffer to test overflow drop accounting.
    FrameBoundaryTracker tracker(host, cfg);

    // Off-thread frame tick must be rejected with WrongThread.
    FrameTickStatus off_thread_status = FrameTickStatus::AcceptedNewFrame;
    std::thread worker([&]() {
        FrameObservationInput obs{};
        obs.engine_frame_token = 1;
        obs.timestamp_ns = 1000000;
        off_thread_status = tracker.RecordObservation(obs);
    });
    worker.join();
    Expect(off_thread_status == FrameTickStatus::WrongThread,
           "T10: off-thread frame observation rejected with WrongThread");
    Expect(tracker.LogicalFrameCount() == 0, "T10: off-thread tick did not mutate tracker");

    // Three compositor passes on the SAME engine_frame_token=10 with visible_view_count=1
    // and 1 scheduled render per compositor => 1 logical frame, 3 compositor passes,
    // 3 scheduled renders, visible_view_count=1!
    for (std::uint64_t comp_id = 1; comp_id <= 3; ++comp_id) {
        FrameObservationInput obs{};
        obs.engine_frame_token = 10;
        obs.compositor_id = comp_id;
        obs.timestamp_ns = 10000000 + comp_id * 1000;
        obs.process_count = 1;
        obs.window_count = 1;
        obs.unity_instance_count = 1;
        obs.visible_view_count = 1;
        obs.scheduled_render_count = 1;
        obs.main_thread_cpu_ns = 500000;  // 0.5 ms per pass
        const auto st = tracker.RecordObservation(obs);
        if (comp_id == 1) {
            Expect(st == FrameTickStatus::AcceptedNewFrame, "T10: first compositor opens logical frame");
        } else {
            Expect(st == FrameTickStatus::DeduplicatedSameFrame,
                   "T10: subsequent compositors in same frame deduplicated");
        }
    }

    Expect(tracker.LogicalFrameCount() == 1 && tracker.TotalCompositorPassCount() == 3,
           "T10: 3 compositors collapsed into 1 logical frame boundary");
    const auto rec1 = tracker.LatestRecord();
    Expect(rec1.has_value() &&
           rec1->visible_view_count == 1u &&
           rec1->scheduled_render_count == 3u &&
           rec1->compositor_pass_count == 3u &&
           rec1->main_thread_cpu_ns.has_value() &&
           *rec1->main_thread_cpu_ns == 1500000 &&
           !rec1->presented_duration_ns.has_value(),
           "T10: distinguishes visible=1 vs 3 scheduled renders, accumulates CPU, leaves missing presentation nullopt");

    // Sequence gap: jump from token 10 to token 13 (2 missing frames).
    FrameObservationInput gap_obs{};
    gap_obs.engine_frame_token = 13;
    gap_obs.timestamp_ns = 26666667;
    gap_obs.visible_view_count = 1;
    gap_obs.scheduled_render_count = 1;
    Expect(tracker.RecordObservation(gap_obs) == FrameTickStatus::AcceptedNewFrame,
           "T10: post-gap frame accepted");
    Expect(tracker.TotalSequenceGapCount() == 2 && tracker.LatestRecord()->sequence_gap_before == 2,
           "T10: sequence gap explicitly detected and reported");

    // Fill past max_retained_records=3 to verify explicit dropped-record reporting.
    for (std::uint64_t tok = 14; tok <= 16; ++tok) {
        FrameObservationInput obs{};
        obs.engine_frame_token = tok;
        obs.timestamp_ns = 26666667 + (tok - 13) * 16666667;
        tracker.RecordObservation(obs);
    }
    Expect(tracker.RetainedRecordCount() == 3 && tracker.DroppedRecordCount() == 2,
           "T10: bounded buffer explicitly reports dropped records");

    // Display stream validation (PresentMon schema, missing column, chain replacement, dropped frame).
    const std::vector<std::string> required = {"MsCPUBusy", "MsBetweenPresents", "DisplayedTime"};
    const auto missing_col = ValidateDisplayStream({"MsCPUBusy", "MsBetweenPresents"}, required, {});
    Expect(!missing_col.schema_valid &&
           missing_col.missing_columns.size() == 1 &&
           missing_col.missing_columns[0] == "DisplayedTime",
           "T10: missing PresentMon column flagged explicitly");

    const std::vector<DisplaySample> samples = {
        DisplaySample{101, 4.0, 16.6, 16.6, true},
        DisplaySample{101, 4.2, 16.7, std::nullopt, false},  // Presented but never displayed -> loss!
        DisplaySample{202, 5.1, 16.8, 16.8, true},           // Swapchain replaced 101 -> 202.
    };
    const auto stream = ValidateDisplayStream(required, required, samples);
    Expect(stream.schema_valid, "T10: complete schema valid");
    Expect(stream.chain_replacements == 1, "T10: swapchain replacement detected");
    Expect(stream.presented_count == 3 && stream.displayed_count == 2 && stream.presentation_losses == 1,
           "T10: undisplayed frame counted as presentation loss");
    Expect(stream.valid_displayed_intervals_ms.size() == 2,
           "T10: undisplayed frame never injects synthetic 0 ms displayed interval");
}

// T10-4: Verify FrameCoordinator runs mailbox dispatch at most once per logical
// frame even when 3 compositors fire per engine frame token.
void TestCoordinatorDeduplicatesDispatchAcrossCompositors() {
    HostIncarnationSequence hosts;
    const auto host = *hosts.Next();

    const std::uint32_t lc_caps =
        static_cast<std::uint32_t>(CapabilityId::MainThreadIdentity) |
        static_cast<std::uint32_t>(CapabilityId::StableFrameBoundary) |
        static_cast<std::uint32_t>(CapabilityId::HostShutdownHook);
    const std::uint32_t sess_caps =
        static_cast<std::uint32_t>(CapabilityId::SessionFactory) |
        static_cast<std::uint32_t>(CapabilityId::SessionTeardown) |
        static_cast<std::uint32_t>(CapabilityId::ExclusiveOwnerBinding);

    HostBoundaryConfig lc_cfg{};
    lc_cfg.provider_revision = "fixture-t10-lifecycle";
    lc_cfg.readiness.precheck_admitted = true;
    lc_cfg.readiness.reason = ReadinessReason::Admitted;
    lc_cfg.readiness.declared_mask = lc_caps;
    lc_cfg.readiness.static_compatible_mask = lc_caps;
    lc_cfg.available_capabilities_mask = lc_caps;
    lc_cfg.hooks.install_hooks = []() { return true; };
    lc_cfg.hooks.uninstall_hooks = []() {};
    HostBoundary lifecycle(lc_cfg);

    SessionEndpointConfig sess_cfg{};
    sess_cfg.provider_revision = "fixture-t10-sessions";
    sess_cfg.available_capabilities_mask = sess_caps;
    sess_cfg.hooks.open_session = [](SessionKey, ObligationId, const SessionEndpointOpenRequest& request) {
        return request.handles;
    };
    sess_cfg.hooks.confirm_ready = [](SessionKey, const SessionServiceHandles&) { return true; };
    sess_cfg.hooks.close_session = [](SessionKey, bool) { return ReleaseOutcome::Completed; };
    sess_cfg.hooks.acquire_connection = [](SessionKey, ObligationId, std::uint64_t) { return true; };
    sess_cfg.hooks.acquire_options = [](SessionKey, ObligationId, std::uint64_t) { return true; };
    sess_cfg.hooks.release_options = [](SessionKey, std::uint64_t, bool) { return ReleaseOutcome::Completed; };
    sess_cfg.hooks.release_connection = [](SessionKey, std::uint64_t) { return ReleaseOutcome::Completed; };
    sess_cfg.hooks.attach_mutable_registry = [](SessionKey, ObligationId, std::uint64_t) { return true; };
    sess_cfg.hooks.detach_mutable_registry = [](SessionKey, std::uint64_t) {
        return ReleaseOutcome::Completed;
    };
    sess_cfg.hooks.subscribe_event_bus = [](SessionKey, ObligationId, std::uint64_t) { return true; };
    sess_cfg.hooks.unsubscribe_event_bus = [](SessionKey, std::uint64_t) {
        return ReleaseOutcome::Completed;
    };
    SessionEndpoint sessions(sess_cfg);

    HostComposition comp(host, &lifecycle, &sessions, nullptr);
    HostLifetime lifetime(comp);

    Expect(lifetime.Start().precheck_admitted, "T10-coord: start");

    SessionEndpointOpenRequest req{};
    req.owner = OwnerTag{1};
    req.handles.connection_handle = 1;
    req.handles.event_bus_handle = 2;
    req.handles.mutable_registry_handle = 3;
    req.handles.options_store_handle = 4;
    const auto open_res = lifetime.OpenSession(req, 10);
    Expect(open_res.Published(), "T10-coord: session published");

    int dispatched_events = 0;
    comp.FrameCoordinator().SetDeliveryHandler([&](const EventEnvelope&) {
        ++dispatched_events;
        return true;
    });

    // Enqueue 1 event, then fire 3 compositors for the same frame token.
    // After compositor 1, enqueue a 2nd event before compositor 2 — compositor 2
    // must NOT dispatch it until frame token advances!
    EventEnvelope ev1{};
    ev1.target = open_res.key;
    ev1.order.source = SourceId{1};
    ev1.order.sequence = 1;
    Expect(sessions.ForwardEvent(comp.Mailbox(), std::move(ev1)).Accepted(), "T10-coord: ev1 queued");

    FrameObservationInput pass1{};
    pass1.engine_frame_token = 1;
    pass1.compositor_id = 1;
    pass1.timestamp_ns = 1000000;
    pass1.visible_view_count = 1;
    pass1.scheduled_render_count = 1;
    lifecycle.DispatchCompositorPass(pass1);
    Expect(dispatched_events == 1, "T10-coord: logical frame 1 dispatched ev1");

    EventEnvelope ev2{};
    ev2.target = open_res.key;
    ev2.order.source = SourceId{1};
    ev2.order.sequence = 2;
    Expect(sessions.ForwardEvent(comp.Mailbox(), std::move(ev2)).Accepted(), "T10-coord: ev2 queued");

    FrameObservationInput pass2 = pass1;
    pass2.compositor_id = 2;
    pass2.timestamp_ns = 1005000;
    lifecycle.DispatchCompositorPass(pass2);
    Expect(dispatched_events == 1, "T10-coord: duplicate compositor pass did NOT re-run logical dispatch");

    FrameObservationInput frame2 = pass1;
    frame2.engine_frame_token = 2;
    frame2.compositor_id = 1;
    frame2.timestamp_ns = 17666667;
    lifecycle.DispatchCompositorPass(frame2);
    Expect(dispatched_events == 2, "T10-coord: logical frame 2 dispatched ev2");
    Expect(comp.FrameTracker().LogicalFrameCount() == 2 &&
           comp.FrameTracker().TotalCompositorPassCount() == 3,
           "T10-coord: 2 logical frames across 3 compositor passes");

    // Off-thread compositor dispatch must be rejected at HostBoundary before reaching coordinator.
    bool off_thread_accepted = true;
    std::thread off_thread([&]() {
        FrameObservationInput bad = frame2;
        bad.engine_frame_token = 3;
        bad.timestamp_ns = 34000000;
        off_thread_accepted = lifecycle.DispatchCompositorPass(bad);
    });
    off_thread.join();
    Expect(!off_thread_accepted && comp.FrameTracker().LogicalFrameCount() == 2,
           "T10-coord: off-thread compositor pass rejected at HostBoundary");

    lifetime.BeginShutdown(20000000);
}

// T12 (perturbation): Compare baseline vs lightweight (<2% p95), noise interval
// indistinguishability, excessive detailed overhead (>2%), and dropped-sample invalidation.
void TestT12InstrumentationPerturbation() {
    InstrumentationSeries baseline{};
    baseline.mode = PerturbationMode::Off;
    baseline.frame_durations_ms.assign(100, 10.0);

    // Lightweight within 2% target (+1.0% p95, zero drops).
    InstrumentationSeries light = baseline;
    light.mode = PerturbationMode::Lightweight;
    light.frame_durations_ms.assign(100, 10.10);
    const auto rep_light = EvaluatePerturbation(baseline, light, /*baseline_noise_ratio=*/0.005);
    Expect(rep_light.valid && rep_light.within_lightweight_target && !rep_light.indistinguishable_from_noise,
           "T12: +1.0% lightweight instrumentation passes <2% target outside 0.5% noise");

    // Delta inside baseline noise interval -> flagged indistinguishable_from_noise.
    InstrumentationSeries noisy = baseline;
    noisy.mode = PerturbationMode::Lightweight;
    noisy.frame_durations_ms.assign(100, 10.03);  // +0.3% within +/-0.5% noise
    const auto rep_noise = EvaluatePerturbation(baseline, noisy, 0.005);
    Expect(rep_noise.valid && rep_noise.indistinguishable_from_noise,
           "T12: delta within baseline noise interval reported explicitly");

    // Detailed instrumentation exceeding 2% target (+5.0% p95).
    InstrumentationSeries detailed = baseline;
    detailed.mode = PerturbationMode::Detailed;
    detailed.frame_durations_ms.assign(100, 10.50);
    const auto rep_det = EvaluatePerturbation(baseline, detailed, 0.005);
    Expect(rep_det.valid && !rep_det.within_lightweight_target && ApproxEqual(rep_det.delta_p95_ratio, 0.05),
           "T12: +5.0% detailed instrumentation flagged as exceeding 2% lightweight budget");

    // Dropped samples invalidate distribution tail even if p95 looks small.
    InstrumentationSeries dropped = light;
    dropped.dropped_samples = 3;
    const auto rep_drop = EvaluatePerturbation(baseline, dropped, 0.005);
    Expect(!rep_drop.valid && rep_drop.tail_invalidated_by_drops && !rep_drop.within_lightweight_target,
           "T12: dropped samples invalidate perturbation comparison");
}

// Regression for B1 exhaustive retention (300 s @ 60 FPS = 18,001 frames),
// monotonic cumulative thread CPU delta across multi-pass frames, and
// explicit std::nullopt preservation for unmeasured observation fields.
void TestB1RetentionCumulativeCpuAndUnmeasuredFields() {
    HostIncarnationSequence hosts;
    const auto host = *hosts.Next();

    // Default FrameTrackerConfig must retain all 18,000 wall durations of a 5-minute B1 run
    // without losing early tail spikes, while keeping detailed records bounded.
    FrameBoundaryTracker tracker(host);
    std::uint64_t ts_ns = 1000000000ULL;
    constexpr std::uint64_t kFramePeriodNs = 16666667ULL;
    constexpr std::uint64_t kEarlySpikeNs = 45000000ULL;

    for (std::uint64_t frame = 1; frame <= 18001; ++frame) {
        if (frame > 1) {
            ts_ns += (frame == 100) ? kEarlySpikeNs : kFramePeriodNs;
        }
        FrameObservationInput obs{};
        obs.engine_frame_token = frame;
        obs.compositor_id = 1;
        obs.timestamp_ns = ts_ns;
        obs.process_count = 1u;
        obs.window_count = 1u;
        obs.hidden_window_count = 0u;
        // Leave unity_instance_count, visible_view_count, scheduled_render_count unmeasured.
        obs.main_thread_cpu_cumulative_ns = frame * 1000000ULL;
        const auto st = tracker.RecordObservation(obs);
        Expect(st == FrameTickStatus::AcceptedNewFrame,
               "B1-reg: frame accepted cleanly");
    }

    // A second compositor pass inside frame 18001 happens AFTER frame 18001's boundary;
    // its cumulative CPU belongs to the [18001 -> 18002] interval, never backwards onto 18001.
    {
        FrameObservationInput pass2{};
        pass2.engine_frame_token = 18001;
        pass2.compositor_id = 2;
        pass2.timestamp_ns = ts_ns + 500000ULL;
        pass2.process_count = 1u;
        pass2.window_count = 1u;
        pass2.hidden_window_count = 0u;
        pass2.main_thread_cpu_cumulative_ns = 18002000000ULL;
        Expect(tracker.RecordObservation(pass2) == FrameTickStatus::DeduplicatedSameFrame,
               "B1-reg: second pass on frame 18001 deduplicated");
    }

    const auto wall_durations = tracker.ExtractWallDurationsMs();
    const auto wall_summary = tracker.SummarizeWallDurations();
    Expect(tracker.LogicalFrameCount() == 18001,
           "B1-reg: all 18,001 logical frames counted");
    Expect(tracker.RetainedRecordCount() == 4096,
           "B1-reg: detailed record ring buffer remains bounded at 4,096");
    Expect(tracker.DroppedWallDurationSampleCount() == 0,
           "B1-reg: zero wall duration samples lost across 300 s B1 run");
    Expect(wall_durations.size() == 18000,
           "B1-reg: all 18,000 raw wall durations preserved for percentiles");
    Expect(wall_summary.valid_count == 18000 && wall_summary.dropped_count == 0 &&
               ApproxEqual(wall_summary.coverage_ratio, 1.0),
           "B1-reg: distribution summary has 100% coverage across 18,000 samples");
    Expect(wall_summary.max_ms.has_value() && ApproxEqual(*wall_summary.max_ms, 45.0, 1e-3),
           "B1-reg: early 45 ms spike at frame 100 preserved despite detailed ring rotation");

    const auto latest = tracker.LatestRecord();
    Expect(latest.has_value(), "B1-reg: latest record present");
    if (latest.has_value()) {
        Expect(latest->main_thread_cpu_ns.has_value() &&
                   *latest->main_thread_cpu_ns == 1000000ULL,
               "B1-reg: frame 18001 keeps 1 ms CPU aligned to [18000 -> 18001] boundary");
        Expect(latest->process_count.has_value() && *latest->process_count == 1u,
               "B1-reg: measured process_count preserved");
        Expect(latest->window_count.has_value() && *latest->window_count == 1u,
               "B1-reg: measured window_count preserved");
        Expect(!latest->unity_instance_count.has_value(),
               "B1-reg: unmeasured unity_instance_count stays nullopt");
        Expect(!latest->visible_view_count.has_value(),
               "B1-reg: unmeasured visible_view_count stays nullopt");
        Expect(!latest->scheduled_render_count.has_value(),
               "B1-reg: unmeasured scheduled_render_count stays nullopt");
    }

    const auto cpu_durations = tracker.ExtractCpuDurationsMs();
    const auto cpu_summary = tracker.SummarizeCpuDurations();
    Expect(cpu_durations.size() == 18000 && tracker.DroppedCpuDurationSampleCount() == 0,
           "B1-reg: all 18,000 per-frame CPU deltas retained without loss");
    Expect(cpu_summary.max_ms.has_value() && ApproxEqual(*cpu_summary.max_ms, 1.0, 1e-6),
           "B1-reg: CPU summary max equals 1.0 ms (never cumulative 18,001 or misaligned 2/36,003 ms)");

    // Non-monotonic cumulative CPU reading must be flagged as an anomaly, never wrap around.
    {
        FrameObservationInput non_mono{};
        non_mono.engine_frame_token = 18002;
        non_mono.compositor_id = 1;
        non_mono.timestamp_ns = ts_ns + kFramePeriodNs;
        non_mono.main_thread_cpu_cumulative_ns = 17000000000ULL;
        Expect(tracker.RecordObservation(non_mono) == FrameTickStatus::AcceptedNewFrame,
               "B1-reg: frame with CPU clock regression still records wall frame");
        Expect(tracker.CpuClockAnomalyCount() == 1 &&
                   tracker.LatestRecord().has_value() &&
                   !tracker.LatestRecord()->main_thread_cpu_ns.has_value(),
               "B1-reg: non-monotonic cumulative CPU leaves delta nullopt and increments anomaly count");
    }

    // Regression for CPU/wall boundary alignment across multi-compositor passes and
    // missing CPU sample invalidation without contaminating the subsequent frame.
    {
        const auto host2 = *hosts.Next();
        FrameBoundaryTracker aligned(host2);
        auto emit = [&](std::uint64_t token, std::uint64_t wall_ms, std::optional<std::uint64_t> cpu_ms) {
            FrameObservationInput x{};
            x.engine_frame_token = token;
            x.timestamp_ns = wall_ms * 1000000ULL;
            if (cpu_ms.has_value()) {
                x.main_thread_cpu_cumulative_ns = *cpu_ms * 1000000ULL;
            }
            return aligned.RecordObservation(x);
        };

        // Frame 1 anchor (t=0, cpu=100), Frame 2 start (t=10, cpu=102),
        // Frame 2 second pass (t=19, cpu=111), Frame 3 start (t=20, cpu=112).
        // Aligned boundary-to-boundary intervals:
        //   Frame 2 [0..10 ms]:  wall=10 ms, cpu=2 ms  (NEVER 11 ms)
        //   Frame 3 [10..20 ms]: wall=10 ms, cpu=10 ms (NEVER 1 ms)
        Expect(emit(1, 0, 100) == FrameTickStatus::AcceptedNewFrame, "CPU-align: frame 1 anchor");
        Expect(emit(2, 10, 102) == FrameTickStatus::AcceptedNewFrame, "CPU-align: frame 2 start");
        Expect(emit(2, 19, 111) == FrameTickStatus::DeduplicatedSameFrame, "CPU-align: frame 2 pass 2");
        Expect(emit(3, 20, 112) == FrameTickStatus::AcceptedNewFrame, "CPU-align: frame 3 start");

        const auto& recs = aligned.RetainedRecords();
        Expect(recs.size() == 3, "CPU-align: 3 logical frames retained");
        if (recs.size() == 3) {
            Expect(!recs[0].main_thread_cpu_ns.has_value(),
                   "CPU-align: anchor frame 1 has no preceding CPU interval");
            Expect(recs[1].wall_duration_ns == 10000000ULL &&
                       recs[1].main_thread_cpu_ns.has_value() &&
                       *recs[1].main_thread_cpu_ns == 2000000ULL,
                   "CPU-align: frame 2 [0..10 ms] reports wall=10 ms and cpu=2 ms");
            Expect(recs[2].wall_duration_ns == 10000000ULL &&
                       recs[2].main_thread_cpu_ns.has_value() &&
                       *recs[2].main_thread_cpu_ns == 10000000ULL,
                   "CPU-align: frame 3 [10..20 ms] reports wall=10 ms and cpu=10 ms");
        }

        // Missing CPU sample on frame 4 must invalidate [3->4] and reset the CPU anchor,
        // so frame 5 re-anchors with nullopt (NEVER 130 - 112 = 18 ms across two frames),
        // and frame 6 resumes accurately with 133 - 130 = 3 ms.
        Expect(emit(4, 30, std::nullopt) == FrameTickStatus::AcceptedNewFrame,
               "CPU-gap: frame 4 with missing CPU accepted");
        Expect(aligned.LatestRecord().has_value() && !aligned.LatestRecord()->main_thread_cpu_ns.has_value(),
               "CPU-gap: frame 4 records nullopt CPU");

        Expect(emit(5, 40, 130) == FrameTickStatus::AcceptedNewFrame,
               "CPU-gap: frame 5 after missing CPU accepted");
        Expect(aligned.LatestRecord().has_value() &&
                   aligned.LatestRecord()->wall_duration_ns == 10000000ULL &&
                   !aligned.LatestRecord()->main_thread_cpu_ns.has_value(),
               "CPU-gap: frame 5 re-anchors CPU as nullopt instead of attributing 18 ms over 2 frames");

        Expect(emit(6, 50, 133) == FrameTickStatus::AcceptedNewFrame,
               "CPU-gap: frame 6 after re-anchor accepted");
        Expect(aligned.LatestRecord().has_value() &&
                   aligned.LatestRecord()->wall_duration_ns == 10000000ULL &&
                   aligned.LatestRecord()->main_thread_cpu_ns.has_value() &&
                   *aligned.LatestRecord()->main_thread_cpu_ns == 3000000ULL,
               "CPU-gap: frame 6 resumes accurate 3 ms CPU delta");

        const auto aligned_cpu = aligned.ExtractCpuDurationsMs();
        Expect(aligned_cpu.size() == 3 &&
                   ApproxEqual(aligned_cpu[0], 2.0) &&
                   ApproxEqual(aligned_cpu[1], 10.0) &&
                   ApproxEqual(aligned_cpu[2], 3.0),
               "CPU-gap: compact CPU duration series contains exactly {2, 10, 3} ms");
        Expect(aligned.DroppedCpuDurationSampleCount() == 2,
               "CPU-gap: missing frame 4 and re-anchor frame 5 accounted as 2 unavailable CPU intervals");
    }
}

}  // namespace

int main() {
    TestQuantilesLongFramesAndZeroDuration();
    TestTimelineIntegrityAndMultiClock();
    TestFrameBoundaryDeduplicationAndDisplayStream();
    TestCoordinatorDeduplicatesDispatchAcrossCompositors();
    TestT12InstrumentationPerturbation();
    TestB1RetentionCumulativeCpuAndUnmeasuredFields();

    if (g_failures > 0) {
        std::cerr << "T10/T12 diagnostics suite failed with " << g_failures << " failure(s).\n";
        return 1;
    }
    std::cout << "All T10 & T12 diagnostics/perturbation scenarios passed (6/6).\n";
    return 0;
}
