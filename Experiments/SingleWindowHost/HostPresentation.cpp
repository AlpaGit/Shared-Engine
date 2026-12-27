#include "Experiments/SingleWindowHost/SingleWindowLiveHost.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/ScopedContextGuard.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define PSAPI_VERSION 2
#include <windows.h>
#include <psapi.h>
#endif

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

namespace single_window::experiments::host {

namespace {

void UpdateLayout(presentation::viewport::ViewAttachment& viewport,
                  const adapters::presentation::unity::ExplicitUnityView& view) {
    // Diagnostic hotkeys use the entire camera surface, with no tab strip or OS scaling.
    viewport.UpdateHostLayout(static_cast<std::uint32_t>(view.pixel_width),
                              static_cast<std::uint32_t>(view.pixel_height), 1.0f, false, 0u);
}

#ifdef _WIN32
HWND FindProcessUnityWindow() noexcept {
    HWND wnd = nullptr;
    const DWORD pid = GetCurrentProcessId();
    while ((wnd = FindWindowExW(nullptr, wnd, L"UnityWndClass", nullptr)) != nullptr) {
        DWORD owner_pid = 0;
        GetWindowThreadProcessId(wnd, &owner_pid);
        if (owner_pid == pid) {
            return wnd;
        }
    }
    return nullptr;
}
#endif

const char* AudioResult(std::optional<core::audio::AudioActionStatus> status) {
    using core::audio::AudioActionStatus;
    if (!status) {
        return "not_confirmed";
    }
    switch (*status) {
    case AudioActionStatus::Applied: return "applied";
    case AudioActionStatus::PreservedExisting: return "preserved";
    case AudioActionStatus::UnavailableBackend: return "unavailable";
    case AudioActionStatus::SuppressedBackground: return "suppressed";
    default: return "failed";
    }
}

}  // namespace

bool SingleWindowLiveHost::RegisterView(
    core::sessions::SessionKey key, const adapters::presentation::unity::ExplicitUnityView& view) {
    presentation::viewport::CameraState camera{};
    camera.camera_handle = view.camera_component_gchandle;
    camera.panel_handle = view.panel_settings_gchandle;
    // Initial capture only identifies a view. No map revision has been observed yet.
    return presentation_->RegisterView(key, camera);
}

bool SingleWindowLiveHost::CheckCameraIsolation() {
    std::array<const adapters::presentation::unity::ExplicitUnityView*, kMaxSlots> others{};
    std::size_t count = 0;
    for (std::size_t i = 1; i < kMaxSlots; ++i) {
        const auto& view = slots_[i].unity_view;
        if (view.HasExplicitHandles()) others[count++] = &view;
    }
    const bool ok = count == 0 || projection_backend_->MaintainCameraCullingMasks(
        host_.surface, others.data(), count);
    if (camera_check_failed_ != !ok) {
        camera_check_failed_ = !ok;
        LogLine(std::string("projection=camera_check ok=") + (ok ? "1" : "0") +
                " secondary_views=" + std::to_string(count));
    }
    return ok;
}

void SingleWindowLiveHost::RunPeriodicMaintenance(std::uint64_t now_ns, std::size_t live_accounts) {
    if (owned_audio_backend_ && (perf_.presentation_frames % 300u) == 0u) {
        (void)owned_audio_backend_->PruneStoppedContinuousEvents();
    }
    if (now_ns == 0u) {
        return;
    }
    if (perf_.host_start_ts_ns == 0u || now_ns < perf_.host_start_ts_ns) {
        perf_.host_start_ts_ns = now_ns;
        perf_.last_heartbeat_ts_ns = now_ns;
        perf_.last_asset_purge_ts_ns = now_ns;
        return;
    }

    if (feature_config_.enable_runtime_tuning) {
        perf_.runtime_tuning.Maintain(now_ns);
    }

    auto collect_active_ui_and_scenes = [&](std::vector<std::uintptr_t>& docs,
                                            std::vector<std::int32_t>& scenes) {
        docs.clear();
        scenes.clear();
        if (host_.surface.HasExplicitHandles()) {
            if (host_.surface.ui_document_gchandle != 0u) docs.push_back(host_.surface.ui_document_gchandle);
            if (host_.surface.scene != 0) scenes.push_back(host_.surface.scene);
        }
        for (std::size_t i = 1u; i < kMaxSlots; ++i) {
            const auto& v = slots_[i].unity_view;
            if (!v.HasExplicitHandles()) continue;
            if (v.ui_document_gchandle != 0u) docs.push_back(v.ui_document_gchandle);
            if (v.scene != 0) scenes.push_back(v.scene);
        }
    };

    const std::uint64_t now_ms = now_ns / 1'000'000ull;
    if (now_ns >= perf_.last_asset_purge_ts_ns &&
        (now_ns - perf_.last_asset_purge_ts_ns) >= kDeferredAssetPurgeIntervalNs) {
        perf_.last_asset_purge_ts_ns = now_ns;
        if (secondary_bootstrap_ && secondary_bootstrap_->DeferredAnimatedAssetCount() > 0u) {
            (void)secondary_bootstrap_->PurgeIdleDeferredAnimatedAssets();
        }
        if (feature_config_.enable_ui_memory_cleanup &&
            live_accounts > 0u && perf_.ui_memory_cleanup.Stats().sprite_cache_ready) {
            std::vector<std::uintptr_t> docs;
            std::vector<std::int32_t> scenes;
            collect_active_ui_and_scenes(docs, scenes);
            (void)perf_.ui_memory_cleanup.SweepSpriteCacheIfDue(now_ms, docs, scenes, live_accounts, false);
        }
    }

    if (!feature_config_.enable_runtime_tuning) {
        if (now_ns >= perf_.last_heartbeat_ts_ns &&
            (now_ns - perf_.last_heartbeat_ts_ns) >= kPerfHeartbeatIntervalNs) {
            perf_.last_heartbeat_ts_ns = now_ns;
            EmitPerfHeartbeat(now_ns, live_accounts);
        }
        return;
    }

    bool busy_loading = false;
    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        const auto ph = slots_[i].phase;
        if (ph == SlotPhase::ZaapLinking || ph == SlotPhase::TechnicalViewStaged ||
            ph == SlotPhase::CompositorBooting) {
            busy_loading = true;
            break;
        }
    }
    const auto unload_action = perf_.runtime_tuning.PollUnloadSchedule(now_ns, busy_loading);
    if (unload_action != core::rendering::AssetUnloadScheduleAction::None) {
        if (unload_action == core::rendering::AssetUnloadScheduleAction::RunCloseUnload ||
            unload_action == core::rendering::AssetUnloadScheduleAction::RunPeriodicUnload) {
            if (secondary_bootstrap_ && secondary_bootstrap_->DeferredAnimatedAssetCount() > 0u) {
                (void)secondary_bootstrap_->PurgeIdleDeferredAnimatedAssets();
            }
            if (feature_config_.enable_ui_memory_cleanup &&
                perf_.ui_memory_cleanup.Stats().sprite_cache_ready) {
                std::vector<std::uintptr_t> docs;
                std::vector<std::int32_t> scenes;
                collect_active_ui_and_scenes(docs, scenes);
                const bool immediate =
                    (unload_action == core::rendering::AssetUnloadScheduleAction::RunCloseUnload);
                (void)perf_.ui_memory_cleanup.SweepSpriteCacheIfDue(
                    now_ms, docs, scenes, live_accounts, immediate);
            }
        }
        if (perf_.runtime_tuning.ExecuteUnloadAction(unload_action)) {
            const char* label =
                unload_action == core::rendering::AssetUnloadScheduleAction::RunCloseUnload
                    ? "close_unload_unused_assets"
                    : (unload_action == core::rendering::AssetUnloadScheduleAction::RunCloseWorkingSetTrim
                           ? "close_working_set_trimmed"
                           : "periodic_unload_unused_assets");
            LogLine(std::string("memory_maintenance=") + label);
        }
    }

    if (now_ns >= perf_.last_heartbeat_ts_ns &&
        (now_ns - perf_.last_heartbeat_ts_ns) >= kPerfHeartbeatIntervalNs) {
        perf_.last_heartbeat_ts_ns = now_ns;
        EmitPerfHeartbeat(now_ns, live_accounts);
    }
}

void SingleWindowLiveHost::EmitPerfHeartbeat(std::uint64_t now_ns, std::size_t live_accounts) {
    double rss_mb = 0.0;
    double private_mb = 0.0;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (K32GetProcessMemoryInfo(
            GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc),
            sizeof(pmc)) != 0) {
        rss_mb = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
        private_mb = static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
    }
#endif
    const double gc_heap_mb = static_cast<double>(perf_.gc_probe.HeapBytes()) / (1024.0 * 1024.0);
    const double gc_used_mb = static_cast<double>(perf_.gc_probe.UsedBytes()) / (1024.0 * 1024.0);
    const std::uint64_t uptime_s =
        (now_ns >= perf_.host_start_ts_ns) ? ((now_ns - perf_.host_start_ts_ns) / 1'000'000'000ull) : 0u;

    std::size_t fmod_tracked = 0u;
    std::uint64_t fmod_pruned = 0u;
    if (owned_audio_backend_) {
        fmod_tracked = owned_audio_backend_->TrackedContinuousEventCount();
        fmod_pruned = owned_audio_backend_->InspectStats().continuous_events_pruned;
    }
    std::size_t anim_deferred = 0u;
    std::uint64_t anim_protected = 0u;
    std::uint64_t anim_released = 0u;
    std::size_t skins_pending = 0u;
    std::size_t unitask_live = 0u;
    std::size_t delegate_live = 0u;
    std::size_t tween_live = 0u;
    std::int32_t fps_live = 0;
    std::int32_t fps_desired = 0;
    bool fps_auth = false;
    bool win_minimized = false;
    std::uint64_t fps_sup = 0u;
    std::uint64_t fps_rst = 0u;
    if (secondary_bootstrap_) {
        anim_deferred = secondary_bootstrap_->DeferredAnimatedAssetCount();
        const auto ar = secondary_bootstrap_->InspectAssetRetention();
        const auto ra = secondary_bootstrap_->InspectRenderArbiter();
        anim_protected = ar.live_assets_protected;
        anim_released = ar.deferred_assets_released;
        skins_pending = secondary_bootstrap_->PendingDeferredSkinsCount();
        unitask_live = secondary_bootstrap_->TrackedUniTaskCount();
        delegate_live = secondary_bootstrap_->TrackedDelegateCount();
        tween_live = secondary_bootstrap_->TrackedTweenCount();
        fps_live = secondary_bootstrap_->CurrentTargetFrameRate();
        fps_desired = secondary_bootstrap_->DesiredTargetFrameRateOrZero();
        fps_auth = secondary_bootstrap_->IsTargetFrameRateAuthoritative();
        win_minimized = secondary_bootstrap_->IsWindowMinimized();
        fps_sup = ra.target_frame_rate_suppressed;
        fps_rst = ra.target_frame_rate_restored;
    }
    ++perf_.heartbeats_logged;
    const auto um = perf_.unity_mem_probe.Sample();
    auto to_mb = [](std::int64_t b) noexcept -> double {
        return b >= 0 ? static_cast<double>(b) / (1024.0 * 1024.0) : -1.0;
    };
    char buf[1024]{};
    int len = std::snprintf(
        buf, sizeof(buf),
        "perf_heartbeat uptime_s=%llu accounts=%zu rss_mb=%.1f private_mb=%.1f "
        "gc_heap_mb=%.1f gc_used_mb=%.1f fmod_tracked=%zu fmod_pruned=%llu "
        "anim_deferred=%zu anim_protected=%llu anim_released=%llu skins_pending=%zu "
        "unitask_live=%zu delegate_live=%zu tween_live=%zu "
        "fps_live=%d fps_desired=%d fps_auth=%d fps_sup=%llu fps_rst=%llu",
        static_cast<unsigned long long>(uptime_s),
        live_accounts,
        rss_mb,
        private_mb,
        gc_heap_mb,
        gc_used_mb,
        fmod_tracked,
        static_cast<unsigned long long>(fmod_pruned),
        anim_deferred,
        static_cast<unsigned long long>(anim_protected),
        static_cast<unsigned long long>(anim_released),
        skins_pending,
        unitask_live,
        delegate_live,
        tween_live,
        fps_live,
        fps_desired,
        fps_auth ? 1 : 0,
        static_cast<unsigned long long>(fps_sup),
        static_cast<unsigned long long>(fps_rst));
    const auto rt_st = perf_.runtime_tuning.Stats();
    const auto ap_st = perf_.animator_pacing.Stats();
    const auto ui_st = perf_.ui_memory_cleanup.Stats();
    if (len > 0 && static_cast<std::size_t>(len) < sizeof(buf)) {
        const int n2 = std::snprintf(
            buf + len, sizeof(buf) - static_cast<std::size_t>(len),
            " unloads=%llu anim_held=%llu anim_clamped=%llu sprites_evicted=%llu sprites_live=%d"
            " minimized=%d",
            static_cast<unsigned long long>(rt_st.periodic_unloads + rt_st.close_unloads),
            static_cast<unsigned long long>(ap_st.held_unrendered),
            static_cast<unsigned long long>(ap_st.clamped_buffered),
            static_cast<unsigned long long>(ui_st.sprite_keys_evicted),
            ui_st.last_sprite_cache_count,
            win_minimized ? 1 : 0);
        if (n2 > 0) len += n2;
    }
    if (um.available && len > 0 && static_cast<std::size_t>(len) < sizeof(buf)) {
        std::snprintf(
            buf + len, sizeof(buf) - static_cast<std::size_t>(len),
            " unity_used_mb=%.1f unity_res_mb=%.1f sys_used_mb=%.1f gfx_mb=%.1f tex_mb=%.1f tex_cnt=%lld "
            "mesh_mb=%.1f audio_mb=%.1f obj_cnt=%lld",
            to_mb(um.total_used_bytes),
            to_mb(um.total_reserved_bytes),
            to_mb(um.system_used_bytes),
            to_mb(um.gfx_used_bytes),
            to_mb(um.texture_bytes),
            static_cast<long long>(um.texture_count),
            to_mb(um.mesh_bytes),
            to_mb(um.audio_used_bytes),
            static_cast<long long>(um.object_count));
    }
    LogLine(buf);
}

void SingleWindowLiveHost::LogShutdownMemorySummary() {
    double rss_mb = 0.0;
    double private_mb = 0.0;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (K32GetProcessMemoryInfo(
            GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc),
            sizeof(pmc)) != 0) {
        rss_mb = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
        private_mb = static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
    }
#endif
    const double gc_heap_mb = static_cast<double>(perf_.gc_probe.HeapBytes()) / (1024.0 * 1024.0);
    const double gc_used_mb = static_cast<double>(perf_.gc_probe.UsedBytes()) / (1024.0 * 1024.0);
    const auto um = perf_.unity_mem_probe.Sample();
    const auto rt_st = perf_.runtime_tuning.Stats();
    const auto ap_st = perf_.animator_pacing.Stats();
    const auto ui_st = perf_.ui_memory_cleanup.Stats();
    auto to_mb = [](std::int64_t b) noexcept -> double {
        return b >= 0 ? static_cast<double>(b) / (1024.0 * 1024.0) : -1.0;
    };
    char buf[768]{};
    int len = std::snprintf(
        buf, sizeof(buf),
        "perf_memory_shutdown rss_mb=%.1f private_mb=%.1f gc_heap_mb=%.1f gc_used_mb=%.1f heartbeats=%llu "
        "unloads=%llu anim_held=%llu anim_clamped=%llu anim_wakes=%llu "
        "closed_ve=%llu sprites_evicted=%llu sprites_released=%llu sprites_blocked=%llu",
        rss_mb,
        private_mb,
        gc_heap_mb,
        gc_used_mb,
        static_cast<unsigned long long>(perf_.heartbeats_logged),
        static_cast<unsigned long long>(rt_st.periodic_unloads + rt_st.close_unloads),
        static_cast<unsigned long long>(ap_st.held_unrendered),
        static_cast<unsigned long long>(ap_st.clamped_buffered),
        static_cast<unsigned long long>(ap_st.worker_wakeups),
        static_cast<unsigned long long>(ui_st.closed_panel_ve_removed),
        static_cast<unsigned long long>(ui_st.sprite_keys_evicted),
        static_cast<unsigned long long>(ui_st.sprite_handles_released),
        static_cast<unsigned long long>(ui_st.sprite_releases_blocked));
    if (um.available && len > 0 && static_cast<std::size_t>(len) < sizeof(buf)) {
        std::snprintf(
            buf + len, sizeof(buf) - static_cast<std::size_t>(len),
            " unity_used_mb=%.1f unity_res_mb=%.1f sys_used_mb=%.1f gfx_mb=%.1f tex_mb=%.1f tex_cnt=%lld "
            "mesh_mb=%.1f audio_mb=%.1f obj_cnt=%lld",
            to_mb(um.total_used_bytes),
            to_mb(um.total_reserved_bytes),
            to_mb(um.system_used_bytes),
            to_mb(um.gfx_used_bytes),
            to_mb(um.texture_bytes),
            static_cast<long long>(um.texture_count),
            to_mb(um.mesh_bytes),
            to_mb(um.audio_used_bytes),
            static_cast<long long>(um.object_count));
    }
    LogLine(buf);
}

void SingleWindowLiveHost::UpdatePresentation(const core::diagnostics::FrameObservationInput& input) {
    if (!host_.Ready() || !projection_backend_) {
        return;
    }
    stall_sampler_.MarkFrameBegin(input.engine_frame_token);
    const auto pres_start = std::chrono::steady_clock::now();
    ++perf_.presentation_frames;
    std::size_t live_accounts = 0u;
    for (std::size_t i = IsNeutral() ? 1u : 0u; i < kMaxSlots; ++i) {
        if (slots_[i].phase == SlotPhase::CompositorRunning ||
            slots_[i].phase == SlotPhase::SessionObserved) {
            ++live_accounts;
        }
    }
    std::uint64_t measured_frame_delta_ns = 0u;
    if (live_accounts < kMaxSlots) {
        if (perf_.prev_frame_token != 0u &&
            input.engine_frame_token == perf_.prev_frame_token + 1u &&
            input.timestamp_ns > perf_.prev_frame_ts_ns) {
            measured_frame_delta_ns = input.timestamp_ns - perf_.prev_frame_ts_ns;
            perf_.frames_by_accounts[live_accounts].Record(measured_frame_delta_ns);
        }
#ifdef _WIN32
        if (live_accounts != perf_.last_rss_accounts || (perf_.presentation_frames % 300u) == 0u) {
            PROCESS_MEMORY_COUNTERS pmc{};
            if (K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)) != 0) {
                const auto rss = static_cast<std::uint64_t>(pmc.WorkingSetSize);
                if (rss > perf_.frames_by_accounts[live_accounts].max_rss_bytes) {
                    perf_.frames_by_accounts[live_accounts].max_rss_bytes = rss;
                }
            }
            perf_.last_rss_accounts = live_accounts;
        }
#endif
    }
    {
        constexpr std::uint64_t kSpikeThresholdNs = 40'000'000ull;  // 40 ms
        constexpr std::uint64_t kMaxLoggedSpikes = 80u;
        const bool is_spike =
            perf_.prev_frame_token != 0u && measured_frame_delta_ns >= kSpikeThresholdNs;
        if (is_spike) {
            ++perf_.spikes_total;
            if (measured_frame_delta_ns > perf_.max_spike_ns) {
                perf_.max_spike_ns = measured_frame_delta_ns;
            }
        }
        // Only gather cross-subsystem spike snapshots while spike-log budget remains.
        // Once kMaxLoggedSpikes entries have been logged, skip per-frame GC probes and
        // slot inspection loops so steady-state frames stay free of diagnostic overhead.
        if (perf_.spikes_logged < kMaxLoggedSpikes) {
            HostPerfTelemetry::FrameSpikeSnapshot snap{};
            snap.vis_update_ns = perf_.visible_update_ns;
            snap.hid_update_ns = perf_.hidden_update_ns;
            snap.pres_total_ns = perf_.presentation_total_ns;
            snap.pres_layers_ns = perf_.presentation_layers_ns;
            snap.pres_hidden_roots_ns = perf_.presentation_hidden_roots_ns;
            snap.gc_heap_bytes = perf_.gc_probe.HeapBytes();
            snap.gc_used_bytes = perf_.gc_probe.UsedBytes();
            if (secondary_bootstrap_) {
                const auto ctx_p = secondary_bootstrap_->InspectContextSwitchProfile();
                const auto async_p = secondary_bootstrap_->InspectAsyncCallbacks();
                snap.ctx_switches = secondary_bootstrap_->ContextSwitchCount();
                snap.ctx_wall_ns = secondary_bootstrap_->ContextSwitchWallNs();
                snap.ctx_static_iso_ns = ctx_p.static_isolation_wall_ns;
                snap.char_entry_ns = ctx_p.character_entry_wall_ns;
                snap.carto_draw_ns = ctx_p.cartography_draw_wall_ns;
                snap.skin_apply_ns = ctx_p.skin_apply_wall_ns;
                snap.skins_deferred = ctx_p.skins_deferred;
                snap.skins_drained = ctx_p.skins_drained;
                snap.lru_o1_hits = ctx_p.lru_o1_hits;
                snap.panel_updates = secondary_bootstrap_->PanelUpdatesScopedCount();
                snap.panel_events = secondary_bootstrap_->PanelEventsScopedCount();
                snap.unitask_runs = async_p.unitask_runs_routed;
                for (std::size_t s = 0u; s < kMaxSlots; ++s) {
                    if (s > 0u && !ViewAt(s).HasExplicitHandles()) continue;
                    const auto pop = secondary_bootstrap_->InspectPopulation(s);
                    const auto inter = secondary_bootstrap_->InspectInteraction(s);
                    snap.pop_resolved += pop.resolved;
                    snap.minimap_draws += pop.minimap_draws;
                    snap.char_entries += inter.character_entries;
                }
            }
            if (perf_.has_prev_spike_snapshot && is_spike) {
                ++perf_.spikes_logged;
                const auto& prev = perf_.prev_spike_snapshot;
                const auto sub = [](std::uint64_t a, std::uint64_t b) noexcept -> std::uint64_t {
                    return a >= b ? (a - b) : 0u;
                };
                const auto to_ms = [](std::uint64_t ns) noexcept -> double {
                    return static_cast<double>(ns) / 1'000'000.0;
                };
                const std::size_t vis_slot = secondary_bootstrap_ ? secondary_bootstrap_->VisibleSlot() : 0u;
                char spike_buf[576]{};
                const double gc_heap_mb = static_cast<double>(snap.gc_heap_bytes) / (1024.0 * 1024.0);
                const double gc_delta_mb = static_cast<double>(snap.gc_used_bytes - prev.gc_used_bytes) / (1024.0 * 1024.0);
                std::snprintf(
                    spike_buf, sizeof(spike_buf),
                    "perf_spike frame=%llu accounts=%zu visible=%zu frame_ms=%.1f ctx_sw=%llu ctx_ms=%.2f "
                    "ctx_iso_ms=%.2f comp_vis_ms=%.2f comp_hid_ms=%.2f pres_ms=%.2f layers_ms=%.2f "
                    "hid_roots_ms=%.2f char_ms=%.2f carto_ms=%.2f skin_ms=%.2f panel_upd=%llu panel_evt=%llu "
                    "unitask=%llu pop=%llu minimap=%llu char_ent=%llu sk_def=%llu sk_drn=%llu lru_hits=%llu "
                    "gc_heap_mb=%.1f gc_dmb=%.1f",
                    static_cast<unsigned long long>(input.engine_frame_token),
                    live_accounts,
                    AccountNumber(vis_slot),
                    to_ms(measured_frame_delta_ns),
                    static_cast<unsigned long long>(sub(snap.ctx_switches, prev.ctx_switches)),
                    to_ms(sub(snap.ctx_wall_ns, prev.ctx_wall_ns)),
                    to_ms(sub(snap.ctx_static_iso_ns, prev.ctx_static_iso_ns)),
                    to_ms(sub(snap.vis_update_ns, prev.vis_update_ns)),
                    to_ms(sub(snap.hid_update_ns, prev.hid_update_ns)),
                    to_ms(sub(snap.pres_total_ns, prev.pres_total_ns)),
                    to_ms(sub(snap.pres_layers_ns, prev.pres_layers_ns)),
                    to_ms(sub(snap.pres_hidden_roots_ns, prev.pres_hidden_roots_ns)),
                    to_ms(sub(snap.char_entry_ns, prev.char_entry_ns)),
                    to_ms(sub(snap.carto_draw_ns, prev.carto_draw_ns)),
                    to_ms(sub(snap.skin_apply_ns, prev.skin_apply_ns)),
                    static_cast<unsigned long long>(sub(snap.panel_updates, prev.panel_updates)),
                    static_cast<unsigned long long>(sub(snap.panel_events, prev.panel_events)),
                    static_cast<unsigned long long>(sub(snap.unitask_runs, prev.unitask_runs)),
                    static_cast<unsigned long long>(sub(snap.pop_resolved, prev.pop_resolved)),
                    static_cast<unsigned long long>(sub(snap.minimap_draws, prev.minimap_draws)),
                    static_cast<unsigned long long>(sub(snap.char_entries, prev.char_entries)),
                    static_cast<unsigned long long>(sub(snap.skins_deferred, prev.skins_deferred)),
                    static_cast<unsigned long long>(sub(snap.skins_drained, prev.skins_drained)),
                    static_cast<unsigned long long>(sub(snap.lru_o1_hits, prev.lru_o1_hits)),
                    gc_heap_mb,
                    gc_delta_mb);
                LogLine(spike_buf);
            }
            perf_.prev_spike_snapshot = snap;
            perf_.has_prev_spike_snapshot = true;
        }
    }
    RunPeriodicMaintenance(input.timestamp_ns, live_accounts);
#ifdef _WIN32
    if (secondary_bootstrap_ && (perf_.presentation_frames % 4u) == 0u) {
        auto hwnd = static_cast<HWND>(perf_.cached_unity_hwnd);
        if (hwnd == nullptr || !IsWindow(hwnd)) {
            hwnd = FindProcessUnityWindow();
            perf_.cached_unity_hwnd = hwnd;
        }
        secondary_bootstrap_->SetWindowMinimized(hwnd != nullptr && IsIconic(hwnd) != 0);
    }
#endif
    perf_.prev_frame_token = input.engine_frame_token;
    perf_.prev_frame_ts_ns = input.timestamp_ns;
    struct PresentationTimerGuard {
        std::uint64_t& out_ns;
        std::chrono::steady_clock::time_point start;
        ~PresentationTimerGuard() noexcept {
            out_ns += static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - start).count());
        }
    } pres_guard{perf_.presentation_total_ns, pres_start};

    // During recovery there may be no attached view. The host retains its camera.
    auto* view = &host_.surface;
    bool matched = false;
    const auto active = presentation_->Viewport().AttachedSession();
    if (active.IsValid()) {
        for (std::size_t i = 0; i < kMaxSlots; ++i) {
            if (slots_[i].session_key == active) {
                view = &ViewAt(i);
                matched = true;
                break;
            }
        }
    }
    const bool valid = projection_backend_->RefreshPixelSize(*view);
    UpdateLayout(presentation_->Viewport(), *view);
    std::array<bool, kMaxSlots> due{};
    bool multiple_views = false;
    for (std::size_t i = 1; i < kMaxSlots; ++i) {
        const auto& other = slots_[i].unity_view;
        multiple_views |= other.HasExplicitHandles();
        due[i] = other.HasExplicitHandles() && !other.currently_visible;
    }
    due[0] = multiple_views && host_.surface.currently_visible;
    // Throttle periodic full child sweeps (which allocate managed Component[] arrays) to 2 Hz
    // total across hidden scenes; root additions and re-enabled visuals are still caught every frame.
    constexpr std::uint64_t kPeriodicSweepIntervalFrames = 30u;
    const auto sweep = (perf_.presentation_frames % kPeriodicSweepIntervalFrames) == 0u
        ? sweep_schedule_.Select(input.engine_frame_token, due)
        : std::nullopt;
    const bool primary_visible = host_.surface.currently_visible;
    bool ready = true;
    for (std::size_t i = 0u; i < kMaxSlots; ++i) {
        auto& slot = slots_[i];
        auto& surface = ViewAt(i);
        if (!surface.HasExplicitHandles()) {
            continue;
        }
        // Hidden secondary scenes have their camera and renderers off; SetSessionViewVisible
        // reconciles their private layers synchronously before displaying them. Keep periodic
        // hidden-scene layer repair only when the primary (layer 0) camera is visible.
        // On a visible secondary slot, new roots and entity/clone hooks are layered immediately
        // every frame while safety-net full child sweeps run every 15 frames (~4 Hz) to minimize
        // recurring Component[] managed array allocations that pressure Boehm GC.
        constexpr std::uint64_t kVisibleSecondaryFullLayerInterval = 15u;
        const bool inspect_layers = surface.currently_visible
            ? (i > 0 || sweep == i)
            : (i > 0 && primary_visible && sweep == i);
        const bool inspect_layer_children = !surface.currently_visible || i == 0 ||
            slot.visibility_sync_failed ||
            (perf_.presentation_frames % kVisibleSecondaryFullLayerInterval) == 0u;
        bool layers_ok = true;
        if (inspect_layers) {
            const auto t0 = std::chrono::steady_clock::now();
            layers_ok = projection_backend_->SyncSessionSceneLayers(surface, inspect_layer_children);
            perf_.presentation_layers_ns += static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - t0).count());
        }
        bool hidden_ok = true;
        if (!surface.currently_visible) {
            const auto& view_state = surface;
            const auto canvases = view_state.last_hidden_canvas_count;
            const auto documents = view_state.last_hidden_document_count;
            const auto t1 = std::chrono::steady_clock::now();
            hidden_ok = projection_backend_->SyncHiddenSceneWorldRoots(
                surface, sweep == i || slot.visibility_sync_failed);
            perf_.presentation_hidden_roots_ns += static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - t1).count());
            // The first selection backdrop can appear before the first focus transfer.
            if (hidden_ok && (canvases != view_state.last_hidden_canvas_count ||
                              documents != view_state.last_hidden_document_count)) {
                LogLine(std::string("projection=hidden_ui session=") + std::to_string(slot.session_key.id.value) +
                        " scene=" + std::to_string(view_state.scene) +
                        " hidden_canvases=" + std::to_string(view_state.last_hidden_canvas_count) +
                        " hidden_documents=" + std::to_string(view_state.last_hidden_document_count));
            }
        }
        // The compositor runs before URP. Inspect the previous frame, never
        // treating a render from an earlier activation as evidence for this one.
        if (slot.render_probe_frame && surface.currently_visible &&
            input.engine_frame_token != *slot.render_probe_frame) {
            const auto prior = *slot.render_probe_frame;
            const bool consecutive = input.engine_frame_token == prior + 1;
            const bool rendered = consecutive && projection_backend_->HasConfirmedCameraRender(surface, prior);
            if (!rendered || slot.render_probe_remaining == 8) {
                LogLine("projection=post_switch slot=" + std::to_string(i) +
                        " frame=" + std::to_string(prior) +
                        " render=" + (!consecutive ? "unmeasured" : rendered ? "confirmed" : "missing") +
                        " roots=" + std::to_string(surface.last_layered_root_count));
            }
            if (--slot.render_probe_remaining) slot.render_probe_frame = input.engine_frame_token;
            else slot.render_probe_frame.reset();
        }
        if (i && secondary_bootstrap_ && surface.currently_visible &&
            input.engine_frame_token >= slot.next_ui_sample) {
            const bool first_sample = slot.next_ui_sample == 0;
            // Sample attachment state at ~0.2 Hz after initial confirmation and exclude
            // monotonic hud_events counts so normal HUD traffic does not trigger main-thread disk writes.
            slot.next_ui_sample = input.engine_frame_token + (first_sample ? 60u : 300u);
            const auto ui = secondary_bootstrap_->InspectUiAttachment(i);
            auto& prev = slot.previous_ui;
            if (first_sample || ui.present != prev.present || ui.attached != prev.attached || ui.foreign != prev.foreign ||
                ui.in_bounds != prev.in_bounds ||
                ui.hud_redirects != prev.hud_redirects ||
                ui.blocked != prev.blocked ||
                std::strcmp(ui.minimap_state, prev.minimap_state) != 0 ||
                std::strcmp(ui.minimap, prev.minimap) != 0 ||
                ui.visible != prev.visible || ui.populated != prev.populated || std::strcmp(ui.widgets, prev.widgets) != 0) {
                const auto counters = secondary_bootstrap_->InspectPopulation(i);
                LogLine("projection=ui_attachment slot=" + std::to_string(i) +
                        " minimap_state=" + ui.minimap_state +
                        " minimap=" + ui.minimap +
                        " minimap_updates=" + std::to_string(counters.minimap_updates) +
                        " minimap_world_starts=" + std::to_string(counters.minimap_world_starts) +
                        " minimap_world_errors=" + std::to_string(counters.minimap_world_errors) +
                        " minimap_draws=" + std::to_string(counters.minimap_draws) +
                        " minimap_draws_before_layout=" + std::to_string(counters.minimap_draws_before_layout) +
                        " minimap_empty_draws=" + std::to_string(counters.minimap_empty_draws) +
                        " minimap_filter_redirects=" + std::to_string(counters.minimap_filter_redirects) +
                        " widgets=" + ui.widgets + " present_mask=" + std::to_string(ui.present) +
                        " attached_mask=" + std::to_string(ui.attached) +
                        " foreign_mask=" + std::to_string(ui.foreign) +
                        " visible_mask=" + std::to_string(ui.visible) +
                        " bounds_mask=" + std::to_string(ui.in_bounds) +
                        " hud_events=" + std::to_string(ui.hud_events) +
                        " hud_redirects=" + std::to_string(ui.hud_redirects) +
                        " blocked=" + std::to_string(ui.blocked) +
                        " populated_mask=" + std::to_string(ui.populated));
                prev = ui;
            }
        }
        const bool failed = !layers_ok || !hidden_ok;
        if (failed != slot.visibility_sync_failed) {
            slot.visibility_sync_failed = failed;
            LogLine(std::string("projection=scene_check layers_ok=") + (layers_ok ? "1" : "0") +
                    " hidden_ok=" + (hidden_ok ? "1" : "0") +
                    " session=" + std::to_string(slot.session_key.id.value));
        }
        ready &= !failed;
    }
    auto& coordinator = presentation_->Coordinator();
    if (accounts_ui_adapter_) {
        using core::focus::OsFocusState;
        const auto sample = accounts_ui_adapter_->TakeWindowFocus();
        // Callbacks can release capture and re-enter the window procedure. Poll outside its lock.
        if (sample.lost_since_poll) {
            coordinator.SetOsFocusState(OsFocusState::Unfocused, input.timestamp_ns);
        }
        const auto state = sample.focused ? OsFocusState::Focused : OsFocusState::Unfocused;
        if (coordinator.Focus().Snapshot().os_focus != state) {
            coordinator.SetOsFocusState(state, input.timestamp_ns);
        }
    }
    const auto cam_t0 = std::chrono::steady_clock::now();
    const bool cam_isolated = CheckCameraIsolation();
    perf_.presentation_camera_check_ns += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - cam_t0).count());
    if (!cam_isolated || !ready) {
        startup_loading_.OnIsolationInvalidated();
        if (coordinator.InvalidateProjection(active)) suspended_view_ = active;
        UpdateLoadingFeedback(input.timestamp_ns);
        return;
    }
    if (!startup_loading_.IsVerified()) {
        const bool visible = matched && valid && coordinator.IsPresentationConfirmed() &&
            Registry() && Registry()->IsReady(active) && view->currently_visible &&
            projection_backend_->HasVisibleTargets(*view);
        const bool observer_active = projection_backend_->IsRenderObserverActive();
        // Neutral startup strictly requires pipeline render confirmation and never
        // downgrades to visibility-only frame counting if the observer is absent.
        const bool require_render = IsNeutral() || observer_active;
        const bool camera_rendered = visible && observer_active &&
            projection_backend_->HasConfirmedCameraRender(*view);
        if (startup_loading_.Observe(active, input.engine_frame_token, visible,
                                     camera_rendered, require_render)) {
            LogLine("host=first_view_verified session=" + std::to_string(active.id.value) +
                    " render=" + (startup_loading_.IsRenderConfirmedByPipeline() ? "confirmed" : "unmeasured"));
        }
    }
    UpdateLoadingFeedback(input.timestamp_ns);
    if (suspended_view_ && valid) {
        const auto previous = *suspended_view_;
        suspended_view_.reset();
        if (coordinator.Focus().Snapshot().active_session == previous &&
            Registry() && Registry()->IsReady(previous)) {
            const auto retry = coordinator.SwitchToSession(previous, input.timestamp_ns);
            LogLine(std::string("projection=restore ok=") + (retry.succeeded ? "1" : "0") +
                    " session=" + std::to_string(previous.id.value));
        }
    }
    // Always pump the native Accounts UI independently of diagnostic hotkeys so
    // removing diagnostic hotkeys never stalls UI selection, closing, or rendering.
    TickAccountsUi(input);

    // Poll close triggers (UI first, then optional diagnostic hotkeys) through the single close path.
    auto poll_close = [&](bootstrap::presentation::ISessionCloseTrigger* trigger, const char* source) {
        if (!trigger) return;
        if (const auto close_key = trigger->PollRequestedClose(); close_key && close_key->IsValid()) {
            const bool accepted = RequestAccountClose(*close_key);
            LogLine(std::string("session=close_command source=") + source +
                    " session=" + std::to_string(close_key->id.value) +
                    " gen=" + std::to_string(close_key->generation.value) +
                    " accepted=" + (accepted ? "1" : "0"));
        }
    };
    poll_close(&presentation_->AccountsUi(), "ui");
    poll_close(close_trigger_, "diagnostic");

    if (valid) {
        bool manual_switch_attempted = false;
        auto poll_select = [&](bootstrap::presentation::ISessionSelectionTrigger* trigger, const char* source) {
            if (!trigger) return;
            if (const auto sw = presentation_->Coordinator().PollSelectionTrigger(*trigger, input.timestamp_ns)) {
                manual_switch_attempted = true;
                LogLine(std::string("focus=switch_result source=") + source +
                        " ok=" + (sw->succeeded ? "1" : "0") +
                        " active=" + std::to_string(sw->active_session.id.value) +
                        " map_revision=" + (sw->map_revision ? std::to_string(*sw->map_revision) : "unavailable") +
                        " audio=" + AudioResult(sw->audio_status) + " detail=" + sw->detail);
            }
        };
        poll_select(&presentation_->AccountsUi(), "ui");
        poll_select(selection_trigger_, "diagnostic");

        if (secondary_bootstrap_) {
            if (const auto focus_slot = secondary_bootstrap_->ConsumePendingFocusRequest();
                focus_slot.has_value() && !manual_switch_attempted &&
                !presentation_->AccountsUi().Shortcuts().IsCapturing()) {
                if (*focus_slot < kMaxSlots) {
                    const auto& target_slot = slots_[*focus_slot];
                    const bool switchable = Registry() && core::sessions::IsSlotSwitchable(
                        ToCoreSlotPhase(target_slot.phase), target_slot.close_requested,
                        target_slot.session_key, *Registry());
                    if (switchable && target_slot.session_key != presentation_->Viewport().AttachedSession()) {
                        const auto sw = presentation_->Coordinator().SwitchToSession(
                            target_slot.session_key, input.timestamp_ns);
                        LogLine(std::string("focus=switch_result source=game_focus") +
                                " ok=" + (sw.succeeded ? "1" : "0") +
                                " active=" + std::to_string(sw.active_session.id.value) +
                                " map_revision=" + (sw.map_revision ? std::to_string(*sw.map_revision) : "unavailable") +
                                " audio=" + AudioResult(sw.audio_status) + " detail=" + sw.detail);
                    }
                }
            }
        }
    }
    if (secondary_bootstrap_) {
        secondary_bootstrap_->DrainDeferredSkins();
        secondary_bootstrap_->FlushPendingEntityPopulations();
    }
    if (feature_config_.enable_animator2d_pacing && live_accounts > 0u) {
        std::uint32_t rendered_slots_mask = IsNeutral() ? 1u : 0u;
        const std::size_t vis_slot = secondary_bootstrap_ ? secondary_bootstrap_->VisibleSlot() : 0u;
        if (vis_slot < 32u) {
            rendered_slots_mask |= (1u << vis_slot);
        }
        perf_.animator_pacing.Tick(rendered_slots_mask, input.timestamp_ns / 1'000'000ull);
    }
}

bool SingleWindowLiveHost::IsClosingLastAccount() const noexcept {
    if (!IsNeutral()) {
        return false;
    }
    if (exit_requested_) {
        return true;
    }
    if (!received_launch_ || !startup_loading_.IsVerified()) {
        return false;
    }
    if (pipe_server_ != nullptr && pipe_server_->PendingCount() != 0u) {
        return false;
    }
    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        const auto p = slots_[i].phase;
        if (!slots_[i].close_requested &&
            (p == SlotPhase::ZaapLinking || p == SlotPhase::TechnicalViewStaged ||
             p == SlotPhase::CompositorBooting || p == SlotPhase::CompositorRunning ||
             p == SlotPhase::SessionObserved)) {
            return false;
        }
    }
    return true;
}

void SingleWindowLiveHost::UpdateLoadingFeedback(std::uint64_t now_ns) {
    using presentation::viewport::StartupLoadingPhase;
    const StartupLoadingPhase phase = startup_loading_.Phase();
    if (last_logged_loading_phase_ != phase) {
        last_logged_loading_phase_ = phase;
        LogLine(std::string("host=loading_phase phase=") +
                presentation::viewport::StartupLoadingPhaseName(phase));
    }

    if (now_ns == 0u) {
        now_ns = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
    }

    presentation::viewport::StartupLoadingInput l_in{};
    l_in.phase = phase;
    l_in.is_neutral = IsNeutral();
    l_in.is_verified = startup_loading_.IsVerified();
    l_in.has_confirmed_view = presentation_ != nullptr &&
                              presentation_->Coordinator().IsPresentationConfirmed();
    l_in.closing_last_account = IsClosingLastAccount();
    l_in.exit_requested = exit_requested_;
    l_in.now_ns = now_ns;
    const auto display = loading_presenter_.Update(l_in);

    if (projection_backend_ && loading_overlay_.IsAllocated()) {
        if (display.show_overlay) {
            projection_backend_->UpdateNeutralLoadingOverlay(
                loading_overlay_, display.label_utf8, display.progress);
            if (!loading_overlay_.visible) {
                projection_backend_->SetNeutralLoadingOverlayVisible(loading_overlay_, true);
            }
        } else if (loading_overlay_.visible) {
            projection_backend_->SetNeutralLoadingOverlayVisible(loading_overlay_, false);
        }
    }

#ifdef _WIN32
    if (IsNeutral()) {
        if (display.show_overlay) {
            if (HWND wnd = FindProcessUnityWindow()) {
                SetWindowTextW(wnd, display.window_title);
                loading_title_applied_ = true;
            }
        } else if (loading_title_applied_) {
            if (HWND wnd = FindProcessUnityWindow()) {
                SetWindowTextW(wnd, L"Dofus");
            }
            loading_title_applied_ = false;
        }
    }
#endif
}

std::optional<core::sessions::SessionKey> SingleWindowLiveHost::ActiveSessionKey() const noexcept {
    const auto* registry = Registry();
    if (!presentation_ || !registry || !registry->IsOnOwnerThread()) {
        return std::nullopt;
    }
    const auto active = presentation_->Viewport().AttachedSession();
    if (!active.IsValid() || !registry->IsReady(active)) {
        return std::nullopt;
    }
    return active;
}

std::optional<core::sessions::SessionKey> SingleWindowLiveHost::SwitchableSessionAtSlot(
    std::size_t slot_index) const noexcept {
    if (slot_index >= kMaxSlots - 1u) return std::nullopt;
    if (IsNeutral()) ++slot_index;
    const auto* registry = Registry();
    if (slot_index >= kMaxSlots || !registry) return std::nullopt;
    const auto& slot = slots_[slot_index];
    if (!core::sessions::IsSlotSwitchable(
            ToCoreSlotPhase(slot.phase), slot.close_requested, slot.session_key, *registry)) {
        return std::nullopt;
    }
    return slot.session_key;
}

bool SingleWindowLiveHost::SetSessionViewVisible(core::sessions::SessionKey key, bool visible) {
    if (!projection_backend_ || !key.IsValid()) {
        return false;
    }
    for (std::size_t i = 0u; i < kMaxSlots; ++i) {
        auto& slot = slots_[i];
        auto& surface = ViewAt(i);
        if (slot.session_key == key && surface.HasExplicitHandles()) {
            // Hiding the outgoing view may release input and showing the next one may
            // enable its document. Both can run callbacks before focus is committed.
            auto* context = secondary_bootstrap_.get();
            adapters::sessions::dofus::ScopedContextGuard guard(
                context, context ? context->EnterSlotContext(i) : 0u);
            if (context && context->ActiveContextSlot() != i) return false;
            bool ok = true;
            if (visible) {
                if (i > 0) {
                    // Reconcile any objects spawned while hidden onto this slot's private layer
                    // before enabling its camera and restoring its renderers.
                    ok = projection_backend_->SyncSessionSceneLayers(surface);
                } else {
                    for (std::size_t j = 1; j < kMaxSlots; ++j) {
                        if (ViewAt(j).HasExplicitHandles()) {
                            ok = projection_backend_->SyncSessionSceneLayers(surface);
                            break;
                        }
                    }
                }
            }
            ok = ok && projection_backend_->ApplyVisibility(surface, visible);
            if (ok && visible && !CheckCameraIsolation()) {
                projection_backend_->ApplyVisibility(surface, false);
                ok = false;
            }
            slot.render_probe_frame.reset();
            if (ok && visible && projection_backend_->IsRenderObserverActive()) {
                slot.render_probe_frame = current_engine_frame_;
                slot.render_probe_remaining = 8;
                slot.next_ui_sample = 0;
            }
            if (ok && visible && host_composition_) {
                host_composition_->FrameCoordinator().SetFocusedSession(key);
            }
            if (ok && visible && owned_audio_backend_) {
                if (host_.surface.camera_component_gchandle != 0u) {
                    owned_audio_backend_->BindSlotCameraHandle(0u, host_.surface.camera_component_gchandle);
                }
                if (surface.camera_component_gchandle != 0u) {
                    owned_audio_backend_->BindSlotCameraHandle(i, surface.camera_component_gchandle);
                }
                owned_audio_backend_->SetFocusedSlot(i);
            }
            if (ok && visible && secondary_bootstrap_) {
                secondary_bootstrap_->SetVisibleSlot(i);
                if (const auto err_mask = secondary_bootstrap_->InspectRenderArbiter().last_visible_slot_error_mask;
                    err_mask != 0u) {
                    LogLine("focus=visible_sync_error slot=" + std::to_string(AccountNumber(i)) +
                            " mask=" + std::to_string(err_mask));
                }
                for (std::size_t j = 0; j < kMaxSlots; ++j) {
                    if (!ViewAt(j).HasExplicitHandles()) continue;
                    const auto state = secondary_bootstrap_->InspectInteraction(j);
                    const auto population = secondary_bootstrap_->InspectPopulation(j);
                    LogLine("interaction=focus slot=" + std::to_string(AccountNumber(j)) +
                            " visible=" + (j == i ? "1" : "0") +
                            " manager_bound=" + (state.manager_bound ? "1" : "0") +
                            " blocker_registered=" + (state.blocker_registered ? "1" : "0") +
                            " cursor_skipped=" + std::to_string(state.cursor_updates_skipped) +
                            " character_entries=" + std::to_string(state.character_entries) +
                            " preview_inline_errors=" + std::to_string(population.preview_inline_errors) +
                            " preview_inline=" + std::to_string(population.preview_inline_runs) +
                            " minimap_updates=" + std::to_string(population.minimap_updates) +
                            " minimap_world_starts=" + std::to_string(population.minimap_world_starts) +
                            " minimap_world_errors=" + std::to_string(population.minimap_world_errors) +
                            " minimap_draws=" + std::to_string(population.minimap_draws) +
                            " minimap_draws_before_layout=" + std::to_string(population.minimap_draws_before_layout) +
                            " minimap_empty_draws=" + std::to_string(population.minimap_empty_draws) +
                            " minimap_filter_resumes=" + std::to_string(population.minimap_filter_resumes) +
                            " minimap_filter_redirects=" + std::to_string(population.minimap_filter_redirects) +
                            " cartography_draws=" + std::to_string(population.cartography_draws) +
                            " cartography_redirects=" + std::to_string(population.cartography_redirects) +
                            " cell_updates=" + std::to_string(population.cell_updates) +
                            " cell_removals=" + std::to_string(population.cell_removals) +
                            " cell_unresolved=" + std::to_string(population.cell_unresolved) +
                            " population_resolved=" + std::to_string(population.resolved) +
                            " population_unresolved=" + std::to_string(population.unresolved) +
                            " looks_recovered=" + std::to_string(population.looks_recovered) +
                            " entities_deferred=" + std::to_string(population.entities_deferred) +
                            " entities_replayed=" + std::to_string(population.entities_replayed));
                }
                const auto ar = secondary_bootstrap_->InspectAssetRetention();
                LogLine("runtime=isolation_guards slot_refreshes_routed=" +
                        std::to_string(secondary_bootstrap_->SlotRefreshesRoutedCount()) +
                        " anim_cleanups=" + std::to_string(ar.cleanups_guarded) +
                        " anim_protected=" + std::to_string(ar.live_assets_protected) +
                        " anim_excess=" + std::to_string(ar.excess_duplicates_released) +
                        " anim_released=" + std::to_string(ar.deferred_assets_released) +
                        " anim_deferred_now=" + std::to_string(secondary_bootstrap_->DeferredAnimatedAssetCount()) +
                        " pop_pending_now=" + std::to_string(secondary_bootstrap_->PendingEntityPopulationCount()));
            }
            LogLine(std::string("projection=set_visible session=") + std::to_string(key.id.value) +
                    " visible=" + (visible ? "1" : "0") + " ok=" + (ok ? "1" : "0") +
                    " layer=" + std::to_string(surface.isolated_layer) +
                    " scene=" + std::to_string(surface.scene) +
                    " mask=" + std::to_string(surface.culling_mask) +
                    " hidden_roots=" + std::to_string(surface.last_hidden_root_count) +
                    " hidden_renderers=" + std::to_string(surface.last_hidden_renderer_count) +
                    " hidden_canvases=" + std::to_string(surface.last_hidden_canvas_count) +
                    " camera_canvases=" + std::to_string(surface.camera_canvas_count) +
                    " canvas_routing=" + (projection_backend_->CanRouteCanvases() ? "1" : "0") +
                    " layout_preserved=" + (projection_backend_->CanKeepLayout() ? "1" : "0") +
                    " input_control=" + (projection_backend_->CanPauseInput() ? "1" : "0") +
                    " paused_inputs=" + std::to_string(surface.paused_inputs.size()) +
                    " hidden_documents=" + std::to_string(surface.last_hidden_document_count) +
                    " layered_roots=" + std::to_string(surface.last_layered_root_count));
            return ok;
        }
    }
    return false;
}

}  // namespace single_window::experiments::host
