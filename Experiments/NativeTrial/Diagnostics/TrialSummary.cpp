#include "Experiments/NativeTrial/Host/Sw03NativeHost.h"

#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>

namespace single_window::bootstrap::host {

namespace {

const char* MainThreadStatusName(core::diagnostics::MainThreadIdentityStatus status) noexcept {
    switch (status) {
        case core::diagnostics::MainThreadIdentityStatus::Unverified:
            return "unverified";
        case core::diagnostics::MainThreadIdentityStatus::Verified:
            return "verified";
        case core::diagnostics::MainThreadIdentityStatus::ConflictDetected:
            return "conflict_detected";
    }
    return "unverified";
}

const char* MainThreadProofName(core::diagnostics::MainThreadProofSource source) noexcept {
    switch (source) {
        case core::diagnostics::MainThreadProofSource::None:
            return "none";
        case core::diagnostics::MainThreadProofSource::OwnerThreadConsistency:
            return "owner_thread_consistency";
        case core::diagnostics::MainThreadProofSource::HostEngineReference:
            return "host_engine_reference";
    }
    return "none";
}

std::string FormatOptionalUint32(std::optional<std::uint32_t> value) {
    return value.has_value() ? std::to_string(*value) : std::string("null");
}

std::string FormatOptionalDouble(std::optional<double> value) {
    if (!value.has_value()) {
        return "null";
    }
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(4) << *value;
    return os.str();
}

std::string FormatOptionalBool(std::optional<bool> value) {
    if (!value.has_value()) {
        return "null";
    }
    return *value ? "true" : "false";
}

const char* C2ProbeActionName(C2LiveProbeAction action) noexcept {
    switch (action) {
        case C2LiveProbeAction::None:
            return "none";
        case C2LiveProbeAction::VerifySaveOnly:
            return "verify_save_only";
        case C2LiveProbeAction::FullCloseAndDrain:
            return "full_close_and_drain";
        case C2LiveProbeAction::VerifyProjectionOnly:
            return "verify_projection_only";
    }
    return "none";
}

}  // namespace

std::string BuildSw03AnonymousSummary(
    const HostComposition& composition,
    const core::diagnostics::CapabilityCheckResult& readiness,
    std::uint64_t observed_compositors,
    std::uint64_t discovered_complete_sessions,
    const C2LiveProbeReport* c2_probe,
    const UnityProjectionProbeReport* projection_probe) {
    const auto& tracker = composition.FrameTracker();
    const auto lc = tracker.LifecycleCounters();
    const auto latest = tracker.LatestRecord();
    const auto avail_mask = readiness.available_mask;
    const auto unavail_opt = readiness.unavailable_optional_mask;
    const bool ctrl_supported =
        core::diagnostics::HasCapability(avail_mask, core::diagnostics::CapabilityId::SessionFactory) &&
        core::diagnostics::HasCapability(avail_mask, core::diagnostics::CapabilityId::SessionTeardown);
    const auto* lifecycle = composition.LifecycleProvider();
    const auto mt_status = lifecycle != nullptr
        ? lifecycle->MainThreadStatus()
        : core::diagnostics::MainThreadIdentityStatus::Unverified;
    const auto mt_proof = lifecycle != nullptr
        ? lifecycle->MainThreadProof()
        : core::diagnostics::MainThreadProofSource::None;

    const auto wall_dist = tracker.SummarizeWallDurations();
    const auto cpu_dist = tracker.SummarizeCpuDurations();
    const bool complete_wall = wall_dist.valid_count > 0 && wall_dist.dropped_count == 0 &&
        wall_dist.valid_count + 1 == tracker.LogicalFrameCount();
    const bool complete_cpu = complete_wall && mt_status == core::diagnostics::MainThreadIdentityStatus::Verified &&
        cpu_dist.valid_count == wall_dist.valid_count && cpu_dist.dropped_count == 0 && !tracker.CpuClockAnomalyCount();
    // Counter deltas telescope over a complete series. A single update can
    // charge multiple accounting ticks to one interval, even beyond its wall time.
    const std::optional<double> wall_total = complete_wall ? std::optional{wall_dist.total_duration_ms} : std::nullopt;
    const std::optional<double> cpu_total = complete_cpu ? std::optional{cpu_dist.total_duration_ms} : std::nullopt;

    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "{\n"
       << "  \"runtime_playability_verified\": false,\n"
       << "  \"session_control_supported\": " << (ctrl_supported ? "true" : "false") << ",\n"
       << "  \"main_thread_identity_status\": \"" << MainThreadStatusName(mt_status) << "\",\n"
       << "  \"main_thread_proof_source\": \"" << MainThreadProofName(mt_proof) << "\",\n"
       << "  \"logical_frames\": " << tracker.LogicalFrameCount() << ",\n"
       << "  \"compositor_passes\": " << tracker.TotalCompositorPassCount() << ",\n"
       << "  \"sequence_gaps\": " << tracker.TotalSequenceGapCount() << ",\n"
       << "  \"dropped_records\": " << tracker.DroppedRecordCount() << ",\n"
       << "  \"evicted_detailed_records\": " << tracker.DroppedRecordCount() << ",\n"
       << "  \"dropped_wall_durations\": " << tracker.DroppedWallDurationSampleCount() << ",\n"
       << "  \"dropped_cpu_durations\": " << tracker.DroppedCpuDurationSampleCount() << ",\n"
       << "  \"cpu_clock_anomalies\": " << tracker.CpuClockAnomalyCount() << ",\n"
       << "  \"sessions_opened\": " << lc.opened << ",\n"
       << "  \"sessions_closed\": " << lc.closed << ",\n"
       << "  \"observed_compositors_seen\": " << observed_compositors << ",\n"
       << "  \"discovered_complete_sessions_seen\": " << discovered_complete_sessions << ",\n"
       << "  \"last_process_count\": " << FormatOptionalUint32(latest ? latest->process_count : std::nullopt) << ",\n"
       << "  \"last_window_count\": " << FormatOptionalUint32(latest ? latest->window_count : std::nullopt) << ",\n"
       << "  \"last_hidden_window_count\": " << FormatOptionalUint32(latest ? latest->hidden_window_count : std::nullopt) << ",\n"
       << "  \"last_unity_instance_count\": " << FormatOptionalUint32(latest ? latest->unity_instance_count : std::nullopt) << ",\n"
       << "  \"last_visible_view_count\": " << FormatOptionalUint32(latest ? latest->visible_view_count : std::nullopt) << ",\n"
       << "  \"last_scheduled_render_count\": " << FormatOptionalUint32(latest ? latest->scheduled_render_count : std::nullopt) << ",\n"
       << "  \"available_capabilities_mask\": " << avail_mask << ",\n"
       << "  \"unavailable_optional_mask\": " << unavail_opt << ",\n"
       << "  \"wall_valid_samples\": " << wall_dist.valid_count << ",\n"
       << "  \"wall_total_ms\": " << FormatOptionalDouble(wall_total) << ",\n"
       << "  \"wall_p50_ms\": " << FormatOptionalDouble(wall_dist.p50_ms) << ",\n"
       << "  \"wall_p95_ms\": " << FormatOptionalDouble(wall_dist.p95_ms) << ",\n"
       << "  \"wall_p99_ms\": " << FormatOptionalDouble(wall_dist.p99_ms) << ",\n"
       << "  \"wall_max_ms\": " << FormatOptionalDouble(wall_dist.max_ms) << ",\n"
       << "  \"cpu_valid_samples\": " << cpu_dist.valid_count << ",\n"
       << "  \"cpu_source\": \"GetThreadTimes\",\n"
       << "  \"cpu_total_ms\": " << FormatOptionalDouble(cpu_total) << ",\n"
       << "  \"cpu_frame_percentiles_usable\": false,\n"
       << "  \"cpu_p50_ms\": null, \"cpu_p95_ms\": null, \"cpu_p99_ms\": null, \"cpu_max_ms\": null,\n"
       << "  \"cpu_delta_p50_ms\": " << FormatOptionalDouble(cpu_dist.p50_ms) << ",\n"
       << "  \"cpu_delta_p95_ms\": " << FormatOptionalDouble(cpu_dist.p95_ms) << ",\n"
       << "  \"cpu_delta_p99_ms\": " << FormatOptionalDouble(cpu_dist.p99_ms) << ",\n"
       << "  \"cpu_delta_max_ms\": " << FormatOptionalDouble(cpu_dist.max_ms);
    // Provider details can contain private data. Only counters and closed sets of labels leave the host.
    if (c2_probe != nullptr && c2_probe->enabled) {
        const char* status = c2_probe->discovery_status
            ? adapters::sessions::dofus::SessionDiscoveryStatusName(*c2_probe->discovery_status) : "";
        os << ",\n"
           << "  \"c2_live_probe\": {\n"
           << "    \"action\": \"" << C2ProbeActionName(c2_probe->action) << "\",\n"
           << "    \"control_bindings_resolved\": " << (c2_probe->control_bindings_resolved ? "true" : "false") << ",\n"
           << "    \"discovery_bindings_resolved\": " << (c2_probe->discovery_bindings_resolved ? "true" : "false") << ",\n"
           << "    \"discovery_status\": \"" << status << "\",\n"
           << "    \"session_discovered\": " << (c2_probe->session_discovered ? "true" : "false") << ",\n"
           << "    \"transport_connected_before\": " << FormatOptionalBool(c2_probe->transport_connected_before) << ",\n"
           << "    \"transport_connected_after\": " << FormatOptionalBool(c2_probe->transport_connected_after) << ",\n"
           << "    \"session_staged\": " << (c2_probe->session_staged ? "true" : "false") << ",\n"
           << "    \"session_published\": " << (c2_probe->session_published ? "true" : "false") << ",\n"
           << "    \"close_initiated\": " << (c2_probe->close_initiated ? "true" : "false") << ",\n"
           << "    \"save_options_succeeded\": " << (c2_probe->save_options_succeeded ? "true" : "false") << ",\n"
           << "    \"physically_closed\": " << (c2_probe->physically_closed ? "true" : "false") << ",\n"
           << "    \"can_complete_shutdown\": " << (c2_probe->can_complete_shutdown ? "true" : "false") << ",\n"
           << "    \"frames_to_drain_disconnect\": " << c2_probe->frames_to_drain_disconnect << ",\n"
           << "    \"host_frames_after_close\": " << c2_probe->host_frames_after_close << "\n"
           << "  }";
    }
    if (projection_probe != nullptr && projection_probe->enabled) {
        os << ",\n"
           << "  \"unity_projection_probe\": {\n"
           << "    \"resolved\": " << (projection_probe->resolved ? "true" : "false") << ",\n"
           << "    \"scene_isolation_backend\": \""
           << adapters::presentation::unity::SceneIsolationBackendKindName(projection_probe->scene_isolation_backend)
           << "\",\n"
           << "    \"primary_view_found\": " << (projection_probe->primary_view_found ? "true" : "false") << ",\n"
           << "    \"primary_width\": " << projection_probe->primary_width << ",\n"
           << "    \"primary_height\": " << projection_probe->primary_height << ",\n"
           << "    \"primary_zero_render_texture\": " << (projection_probe->primary_zero_render_texture ? "true" : "false") << ",\n"
           << "    \"isolated_scene_created\": " << (projection_probe->isolated_scene_created ? "true" : "false") << ",\n"
           << "    \"distinct_physics_scene\": " << (projection_probe->distinct_physics_scene ? "true" : "false") << ",\n"
           << "    \"camera_moved_to_scene\": " << (projection_probe->camera_moved_to_scene ? "true" : "false") << ",\n"
           << "    \"ui_moved_to_scene\": " << (projection_probe->ui_moved_to_scene ? "true" : "false") << ",\n"
           << "    \"secondary_zero_render_texture\": " << (projection_probe->secondary_zero_render_texture ? "true" : "false") << ",\n"
           << "    \"initial_hidden_verified\": " << (projection_probe->initial_hidden_verified ? "true" : "false") << ",\n"
           << "    \"visibility_roundtrip_verified\": " << (projection_probe->visibility_roundtrip_verified ? "true" : "false") << ",\n"
           << "    \"objects_destroy_requested\": " << (projection_probe->objects_destroy_requested ? "true" : "false") << ",\n"
           << "    \"gc_handles_released\": " << (projection_probe->gc_handles_released ? "true" : "false") << ",\n"
           << "    \"scene_unload_requested\": " << (projection_probe->scene_unload_requested ? "true" : "false") << ",\n"
           << "    \"scene_unload_observed_complete\": " << (projection_probe->scene_unload_observed_complete ? "true" : "false") << "\n"
           << "  }";
    }
    os << "\n}\n";
    return os.str();
}

void Sw03NativeHost::WriteAnonymousSummaryIfConfigured() {
    if (summary_written_ || summary_output_path_.empty() || !composition_ || !lifetime_) {
        return;
    }
    summary_written_ = true;
    const auto body = BuildSw03AnonymousSummary(
        *composition_,
        lifetime_->LastPrecheck(),
        session_backend_ ? session_backend_->ObservedCompositorCount() : 0u,
        session_backend_ ? session_backend_->DiscoveredSessionCount() : 0u,
        c2_probe_mode_ ? &c2_probe_report_ : nullptr,
        projection_probe_report_.enabled ? &projection_probe_report_ : nullptr);
    std::error_code ec;
    if (summary_output_path_.has_parent_path()) {
        std::filesystem::create_directories(summary_output_path_.parent_path(), ec);
    }
    std::ofstream out(summary_output_path_, std::ios::binary | std::ios::trunc);
    if (out.is_open()) {
        out.write(body.data(), static_cast<std::streamsize>(body.size()));
    }
}

}  // namespace single_window::bootstrap::host
