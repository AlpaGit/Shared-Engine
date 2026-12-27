#include "Experiments/NativeTrial/Host/Sw03NativeHost.h"

#include <chrono>
#include <thread>
#include <utility>

#include "Runtime/Bootstrap/Host/CompatibilityHostBuilder.h"

namespace single_window::bootstrap::host {

Sw03NativeHost::~Sw03NativeHost() {
    Detach();
}

core::diagnostics::CapabilityCheckResult Sw03NativeHost::Attach(const Sw03AttachConfig& config) {
    using core::diagnostics::CapabilityCheckResult;
    using core::diagnostics::CapabilityId;
    using core::diagnostics::ReadinessReason;

    if (attached_.load(std::memory_order_acquire)) {
        CapabilityCheckResult already{};
        already.precheck_admitted = false;
        already.reason = ReadinessReason::AlreadyStarted;
        already.detail = "Sw03NativeHost is already attached.";
        return already;
    }

    const bool control = config.mode == Sw03AttachMode::FullSessionControl;
    const bool c2_probe = config.mode == Sw03AttachMode::C2LiveProbe;
    if (c2_probe && config.c2_probe_action == C2LiveProbeAction::None) {
        CapabilityCheckResult unsupported{};
        unsupported.precheck_admitted = false;
        unsupported.reason = ReadinessReason::InvalidConfiguration;
        unsupported.detail = "C2LiveProbe mode requires an explicit C2LiveProbeAction.";
        return unsupported;
    }
    auto missing = config.session_operations.MissingControlCapabilities();
    if (!config.resolve_owned_objects || config.defer_host_init_to_engine_thread) {
        missing |= static_cast<std::uint32_t>(CapabilityId::SessionFactory);
    }
    if (control && missing != 0u) {
        CapabilityCheckResult unsupported{};
        unsupported.precheck_admitted = false;
        unsupported.runtime_playability_verified = false;
        unsupported.reason = ReadinessReason::MissingMandatoryCapability;
        unsupported.missing_mandatory_mask = missing;
        unsupported.unavailable_optional_mask = core::diagnostics::kOptionalCountersMask;
        unsupported.detail =
            "Control requires an embedded owner-thread session provider and live service resolver.";
        return unsupported;
    }

    game_assembly_module_ = config.game_assembly_module;
    summary_output_path_ = config.summary_output_path;
    enable_process_counters_ = config.enable_process_counters;
    warmup_duration_ns_ = static_cast<std::uint64_t>(config.warmup_seconds) * 1000000000ULL;
    warmup_start_ns_.reset();
    engine_pass_counter_ = 0u;
    should_stop_callback_ = config.should_stop_callback;
    on_detached_callback_ = config.on_detached_callback;
    on_engine_tick_control_ = config.on_engine_tick_control;
    on_session_discovered_ = config.on_session_discovered;
    deferred_mode_ = config.defer_host_init_to_engine_thread || c2_probe;
    control_mode_ = control;
    c2_probe_mode_ = c2_probe;
    c2_probe_action_ = c2_probe ? config.c2_probe_action : C2LiveProbeAction::None;
    c2_probe_report_ = {};
    c2_probe_report_.enabled = c2_probe;
    c2_probe_report_.action = c2_probe_action_;
    c2_probe_session_key_ = {};
    c2_probe_transport_ptr_ = nullptr;
    c2_probe_close_start_pass_ = 0u;
    projection_probe_report_ = {};
    projection_probe_report_.enabled = c2_probe &&
        (c2_probe_action_ == C2LiveProbeAction::VerifySaveOnly ||
         c2_probe_action_ == C2LiveProbeAction::VerifyProjectionOnly);
    projection_probe_attempted_ = false;
    probe_primary_view_ = {};
    probe_isolated_view_ = {};
    probe_teardown_status_ = {};
    unity_projection_backend_.reset();
    summary_written_ = false;
    engine_host_ready_.store(false, std::memory_order_release);
    detach_requested_.store(false, std::memory_order_release);
    engine_teardown_completed_.store(false, std::memory_order_release);

    required_mask_ = (control || c2_probe)
        ? core::diagnostics::kSessionControlCapabilitiesMask
        : core::diagnostics::kSessionObservationCapabilitiesMask;

    adapters::compatibility::dofus::ProfileLoadRequest load_req{};
    load_req.profiles_root = config.profiles_root;
    load_req.observed = config.observed;
    load_req.required_mandatory_mask = required_mask_;

    const auto load_res = profile_loader_.LoadOnce(load_req);
    if (!load_res.Succeeded()) {
        return load_res.ToReadinessResult();
    }

    const auto& profile = *load_res.profile;
    auto lifecycle_targets = BuildLifecycleTargetSymbols(profile);
    auto session_targets = BuildSessionTargetSymbols(profile);

    lifecycle_backend_ = std::make_unique<adapters::lifecycle::dofus::Il2CppLifecycleBackend>(
        config.game_assembly_module,
        std::move(lifecycle_targets),
        [this](void* instance,
               bool is_game_compositor,
               bool main_thread_confirmed,
               core::diagnostics::MainThreadProofSource proof_source,
               const core::diagnostics::FrameObservationInput& obs) {
            OnCompositorPass(instance, is_game_compositor, main_thread_confirmed, proof_source, obs);
        },
        [this]() { OnClientQuit(); });

    const auto lc_resolve = lifecycle_backend_->ResolveSymbols();
    if (!lc_resolve.ok) {
        lifecycle_backend_.reset();
        CapabilityCheckResult fail = load_res.ToReadinessResult();
        fail.precheck_admitted = false;
        fail.reason = ReadinessReason::CompatibilityRejected;
        fail.detail = lc_resolve.detail;
        return fail;
    }

    session_backend_ = std::make_unique<adapters::sessions::dofus::Il2CppSessionBackend>(
        config.game_assembly_module,
        std::move(session_targets));

    const auto sess_resolve = session_backend_->ResolveSymbols(control || c2_probe);
    if (!sess_resolve.ok) {
        session_backend_.reset();
        lifecycle_backend_.reset();
        CapabilityCheckResult fail = load_res.ToReadinessResult();
        fail.precheck_admitted = false;
        fail.reason = ReadinessReason::CompatibilityRejected;
        fail.detail = sess_resolve.detail;
        return fail;
    }
    if (c2_probe) {
        c2_probe_report_.control_bindings_resolved = (session_backend_->ResolvedControlBindings() != nullptr);
        c2_probe_report_.discovery_bindings_resolved = (session_backend_->ResolvedDiscoveryBindings() != nullptr);
    }

    deferred_profile_load_ = load_res;
    deferred_lc_caps_mask_ = lc_resolve.resolved_capabilities_mask;
    deferred_sess_caps_mask_ = sess_resolve.resolved_capabilities_mask;

    if (deferred_mode_) {
        // Install detours first; HostBoundary/HostLifetime will initialize on the
        // first Compositor.Update tick so owner_thread_id_ matches the engine thread.
        attached_.store(true, std::memory_order_release);
        if (!lifecycle_backend_->InstallHooks()) {
            attached_.store(false, std::memory_order_release);
            session_backend_.reset();
            lifecycle_backend_.reset();
            CapabilityCheckResult fail = load_res.ToReadinessResult();
            fail.precheck_admitted = false;
            fail.reason = ReadinessReason::RegistrationFailed;
            fail.detail = "Il2CppLifecycleBackend refused detour installation.";
            return fail;
        }
        CapabilityCheckResult admitted = load_res.ToReadinessResult();
        admitted.precheck_admitted = true;
        admitted.runtime_playability_verified = false;
        admitted.reason = ReadinessReason::Admitted;
        admitted.available_mask =
            (admitted.static_compatible_mask & (deferred_lc_caps_mask_ | deferred_sess_caps_mask_));
        if (enable_process_counters_) {
            admitted.available_mask |=
                static_cast<std::uint32_t>(CapabilityId::ProcessMemoryCounters);
        }
        admitted.unavailable_optional_mask =
            core::diagnostics::kOptionalCountersMask & ~admitted.available_mask;
        admitted.detail = "SW-03 observation hooks installed; host initialization deferred to engine thread.";
        return admitted;
    }

    if (!InitializeHostOnEngineThread(0u, control ? &config : nullptr)) {
        CapabilityCheckResult fail = lifetime_ != nullptr
            ? lifetime_->LastPrecheck()
            : load_res.ToReadinessResult();
        fail.precheck_admitted = false;
        Detach();
        return fail;
    }

    attached_.store(true, std::memory_order_release);
    return lifetime_->LastPrecheck();
}

bool Sw03NativeHost::InitializeHostOnEngineThread(std::uint64_t now_ns, const Sw03AttachConfig* control) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (engine_host_ready_.load(std::memory_order_acquire)) {
        return true;
    }

    auto lc_cfg = BuildLifecycleConfig(deferred_profile_load_, lifecycle_backend_->BuildHooks());
    lc_cfg.available_capabilities_mask &= deferred_lc_caps_mask_;
    host_boundary_ = std::make_unique<adapters::lifecycle::dofus::HostBoundary>(std::move(lc_cfg));

    adapters::sessions::dofus::SessionEndpointConfig sess_cfg{};
    if (control) {
        sess_cfg = BuildControlledSessionConfig(
            deferred_profile_load_,
            *host_boundary_,
            session_backend_->ResolvedObjects(),
            control->session_operations,
            control->resolve_owned_objects);
    } else if (c2_probe_mode_) {
        const auto* obj_b = session_backend_->ResolvedObjects();
        const auto* ctrl_b = session_backend_->ResolvedControlBindings();
        if (obj_b == nullptr || ctrl_b == nullptr) {
            c2_probe_report_.detail = "Resolved object or control bindings unavailable on engine thread.";
            return false;
        }
        c2_probe_controller_ = std::make_unique<adapters::sessions::dofus::DofusSessionController>(
            *obj_b, *ctrl_b);
        auto hooks = c2_probe_controller_->BuildHooks();
        if (c2_probe_action_ == C2LiveProbeAction::VerifySaveOnly ||
            c2_probe_action_ == C2LiveProbeAction::VerifyProjectionOnly) {
            // Non-destructive probe: keep SaveAllOptionsManager(false) and GC-handle LIFO
            // cleanup active, but do NOT disconnect the user's live character on detach.
            hooks.release_connection = [](core::sessions::SessionKey, std::uint64_t) {
                return core::sessions::ReleaseOutcome::Completed;
            };
        }
        auto orig_release_opts = hooks.release_options;
        hooks.release_options = [this, orig_release_opts](
                                    core::sessions::SessionKey key,
                                    std::uint64_t handle,
                                    bool published) {
            const auto res = orig_release_opts(key, handle, published);
            if (published && res == core::sessions::ReleaseOutcome::Completed) {
                c2_probe_report_.save_options_succeeded = true;
            }
            return res;
        };
        sess_cfg = BuildControlledSessionConfig(
            deferred_profile_load_,
            *host_boundary_,
            obj_b,
            std::move(hooks),
            c2_probe_controller_->BuildObjectResolver());
    } else {
        sess_cfg = BuildSessionConfig(deferred_profile_load_, adapters::sessions::dofus::DofusSessionHooks{});
        sess_cfg.available_capabilities_mask &= deferred_sess_caps_mask_;
    }
    session_endpoint_ = std::make_unique<adapters::sessions::dofus::SessionEndpoint>(std::move(sess_cfg));

    if (enable_process_counters_) {
        process_counters_ = std::make_unique<adapters::metrics::windows::ProcessCounters>();
    } else {
        process_counters_.reset();
    }

    const auto incarnation = host_incarnations_.Next();
    if (!incarnation.has_value()) {
        return false;
    }

    composition_ = std::make_unique<HostComposition>(
        *incarnation,
        host_boundary_.get(),
        session_endpoint_.get(),
        process_counters_.get());
    lifetime_ = std::make_unique<HostLifetime>(*composition_);

    const auto start = lifetime_->Start(required_mask_, now_ns);
    if (!start.precheck_admitted) {
        return false;
    }

    engine_host_ready_.store(true, std::memory_order_release);
    return true;
}

core::diagnostics::SessionEndpointOpenResult Sw03NativeHost::OpenSession(core::sessions::OwnerTag owner) {
    using core::diagnostics::EndpointOpenStatus;
    if (!IsAttached() || !control_mode_ || !lifetime_ || !host_boundary_ ||
        detach_requested_.load(std::memory_order_acquire)) {
        return {EndpointOpenStatus::PrecheckRejected, {}, "Session control is unavailable."};
    }
    if (!host_boundary_->IsOnMainThread()) {
        return {EndpointOpenStatus::WrongThread, {}, "Open requires the engine thread."};
    }
    core::diagnostics::SessionEndpointOpenRequest request{};
    request.owner = owner;
    return lifetime_->OpenSession(request);
}

core::sessions::CloseStatus Sw03NativeHost::CloseSession(core::sessions::SessionKey key) {
    if (!IsAttached() || !control_mode_ || !lifetime_ || !host_boundary_) {
        return core::sessions::CloseStatus::UnknownSession;
    }
    if (!host_boundary_->IsOnMainThread()) {
        return core::sessions::CloseStatus::WrongThread;
    }
    return lifetime_->CloseSession(key);
}

core::sessions::TransitionStatus Sw03NativeHost::FinishRelease(
    core::sessions::SessionKey key, core::sessions::ObligationId obligation, bool succeeded) {
    if (!control_mode_ || !lifetime_) {
        return core::sessions::TransitionStatus::UnknownSession;
    }
    return lifetime_->FinishRelease(key, obligation, succeeded);
}

core::sessions::TransitionStatus Sw03NativeHost::RetryFailedRelease(
    core::sessions::SessionKey key, core::sessions::ObligationId obligation) {
    if (!control_mode_ || !lifetime_) {
        return core::sessions::TransitionStatus::UnknownSession;
    }
    return lifetime_->RetryFailedRelease(key, obligation);
}

void Sw03NativeHost::CompleteEngineThreadTeardown() {
    if (control_mode_ && lifetime_ && !engine_teardown_completed_.load(std::memory_order_acquire)) {
        RequestDetach();
        if (!host_boundary_->IsOnMainThread() || draining_sessions_) {
            return;
        }
        // Keep the owner and its callbacks alive until physical confirmation.
        // A release can reenter the host, so never call it under state_mutex_.
        if (!lifetime_->IsShuttingDown()) {
            draining_sessions_ = true;
            composition_->Registry().BeginHostShutdown();
            draining_sessions_ = false;
        }
        if (!lifetime_->CanCompleteShutdown()) {
            return;
        }
    }
    std::function<void()> notify_detached{};
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (engine_teardown_completed_.load(std::memory_order_acquire)) {
            return;
        }
        attached_.store(false, std::memory_order_release);
        if (lifetime_ != nullptr) {
            lifetime_->BeginShutdown(0u);
            if (c2_probe_mode_) {
                if (c2_probe_session_key_.IsValid() && composition_ != nullptr) {
                    c2_probe_report_.physically_closed =
                        composition_->Registry().IsPhysicallyClosed(c2_probe_session_key_);
                }
                if (c2_probe_transport_ptr_ != nullptr && session_backend_ != nullptr) {
                    if (const auto* ctrl_b = session_backend_->ResolvedControlBindings()) {
                        c2_probe_report_.transport_connected_after =
                            ctrl_b->IsTransportConnected(c2_probe_transport_ptr_);
                    }
                }
                c2_probe_report_.can_complete_shutdown = lifetime_->CanCompleteShutdown();
            }
        }
        TeardownUnityProjectionProbeOnEngineThread();
        WriteAnonymousSummaryIfConfigured();
        if (lifecycle_backend_ != nullptr && lifecycle_backend_->AreHooksInstalled()) {
            lifecycle_backend_->UninstallHooks();
        }
        if (session_backend_ != nullptr) {
            session_backend_->ClearObservations();
        }
        engine_host_ready_.store(false, std::memory_order_release);
        engine_teardown_completed_.store(true, std::memory_order_release);
        notify_detached = std::move(on_detached_callback_);
    }
    if (notify_detached) {
        notify_detached();
    }
}

void Sw03NativeHost::Detach() {
    if (deferred_mode_ &&
        attached_.load(std::memory_order_acquire) &&
        !engine_teardown_completed_.load(std::memory_order_acquire)) {
        // Request teardown on the engine thread first so detours and single-threaded
        // Core state unwind without cross-thread races.
        detach_requested_.store(true, std::memory_order_release);
        for (int wait_step = 0; wait_step < 200; ++wait_step) {
            if (engine_teardown_completed_.load(std::memory_order_acquire)) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }

    CompleteEngineThreadTeardown();

    if (!engine_teardown_completed_.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(state_mutex_);
    lifetime_.reset();
    composition_.reset();
    process_counters_.reset();
    session_endpoint_.reset();
    c2_probe_controller_.reset();
    unity_projection_backend_.reset();
    host_boundary_.reset();
    session_backend_.reset();
    lifecycle_backend_.reset();
    deferred_profile_load_ = {};
}

Sw03RuntimeSnapshot Sw03NativeHost::Snapshot() const noexcept {
    std::lock_guard<std::mutex> lock(state_mutex_);
    Sw03RuntimeSnapshot snap{};
    snap.attached = attached_.load(std::memory_order_acquire);
    snap.runtime_playability_verified = false;
    if (lifetime_ != nullptr) {
        snap.available_capabilities_mask = lifetime_->LastPrecheck().available_mask;
        snap.unavailable_optional_mask = lifetime_->LastPrecheck().unavailable_optional_mask;
        snap.session_control_supported =
            core::diagnostics::HasCapability(
                snap.available_capabilities_mask, core::diagnostics::CapabilityId::SessionFactory) &&
            core::diagnostics::HasCapability(
                snap.available_capabilities_mask, core::diagnostics::CapabilityId::SessionTeardown);
    }
    if (host_boundary_ != nullptr) {
        snap.main_thread_identity_status = host_boundary_->MainThreadStatus();
        snap.main_thread_proof_source = host_boundary_->MainThreadProof();
    }
    if (session_backend_ != nullptr) {
        snap.observed_compositors_seen = session_backend_->ObservedCompositorCount();
        snap.discovered_complete_sessions_seen = session_backend_->DiscoveredSessionCount();
    }
    if (composition_ != nullptr) {
        const auto& tracker = composition_->FrameTracker();
        snap.logical_frames = tracker.LogicalFrameCount();
        snap.compositor_passes = tracker.TotalCompositorPassCount();
        snap.sequence_gaps = tracker.TotalSequenceGapCount();
        snap.dropped_records = tracker.DroppedRecordCount();
        snap.dropped_wall_durations = tracker.DroppedWallDurationSampleCount();
        snap.dropped_cpu_durations = tracker.DroppedCpuDurationSampleCount();
        snap.cpu_clock_anomalies = tracker.CpuClockAnomalyCount();
        const auto lc = tracker.LifecycleCounters();
        snap.sessions_opened = lc.opened;
        snap.sessions_closed = lc.closed;
        if (const auto latest = tracker.LatestRecord(); latest.has_value()) {
            snap.last_process_count = latest->process_count;
            snap.last_window_count = latest->window_count;
            snap.last_hidden_window_count = latest->hidden_window_count;
            snap.last_unity_instance_count = latest->unity_instance_count;
            snap.last_visible_view_count = latest->visible_view_count;
            snap.last_scheduled_render_count = latest->scheduled_render_count;
        }
    }
    return snap;
}

void Sw03NativeHost::OnCompositorPass(
    void* compositor_instance,
    bool is_game_compositor,
    bool main_thread_confirmed,
    core::diagnostics::MainThreadProofSource proof_source,
    const core::diagnostics::FrameObservationInput& input) {
    if (!attached_.load(std::memory_order_acquire)) {
        return;
    }

    if (detach_requested_.load(std::memory_order_acquire) ||
        (should_stop_callback_ && (engine_pass_counter_ % 60u) == 0u && should_stop_callback_())) {
        CompleteEngineThreadTeardown();
        return;
    }
    ++engine_pass_counter_;

    if (!engine_host_ready_.load(std::memory_order_acquire)) {
        if (!InitializeHostOnEngineThread(input.timestamp_ns)) {
            CompleteEngineThreadTeardown();
            return;
        }
    }

    if (host_boundary_ == nullptr) {
        return;
    }

    host_boundary_->ReportObservedEngineThread(std::this_thread::get_id(), main_thread_confirmed, proof_source);

    if (is_game_compositor && session_backend_ != nullptr) {
        if (const auto observed = session_backend_->InspectCompositorSession(compositor_instance);
            observed.has_value()) {
            session_backend_->RecordObservedCompositor(*observed);
            if (!session_backend_->HasDiscoveredCompositor(observed->compositor_handle) &&
                (engine_pass_counter_ % 60u) == 1u) {
                if (const auto discovered = session_backend_->DiscoverCompositorSession(compositor_instance);
                    discovered.has_value() && session_backend_->RecordDiscoveredSession(*discovered) &&
                    on_session_discovered_) {
                    on_session_discovered_(*discovered);
                }
            }
        }
    }

    if (c2_probe_mode_ && host_boundary_->IsOnMainThread()) {
        if (projection_probe_report_.enabled) {
            StepUnityProjectionProbeOnEngineThread();
        }
        if (c2_probe_action_ != C2LiveProbeAction::VerifyProjectionOnly) {
            StepC2ProbeOnEngineThread(compositor_instance, is_game_compositor);
        }
    }

    if (warmup_duration_ns_ > 0u) {
        if (!warmup_start_ns_.has_value()) {
            warmup_start_ns_ = input.timestamp_ns;
            return;
        }
        if (input.timestamp_ns < *warmup_start_ns_ ||
            (input.timestamp_ns - *warmup_start_ns_) < warmup_duration_ns_) {
            return;
        }
    }

    if (control_mode_ && on_engine_tick_control_ && host_boundary_->IsOnMainThread()) {
        on_engine_tick_control_(*this);
    }

    host_boundary_->DispatchCompositorPass(input);
}

void Sw03NativeHost::StepC2ProbeOnEngineThread(void* compositor_instance, bool is_game_compositor) {
    if (!c2_probe_controller_ || !session_backend_ || !lifetime_ || !composition_) {
        return;
    }

    // Disconnects can outlive the session and still need polling on each frame.
    if (c2_probe_report_.close_initiated && !c2_probe_report_.physically_closed) {
        c2_probe_controller_->PollPendingReleases(
            [this](core::sessions::SessionKey key, core::sessions::ObligationId oid, bool ok) {
                lifetime_->FinishRelease(key, oid, ok);
            });
        if (c2_probe_session_key_.IsValid() &&
            composition_->Registry().IsPhysicallyClosed(c2_probe_session_key_)) {
            c2_probe_report_.physically_closed = true;
            c2_probe_report_.frames_to_drain_disconnect =
                engine_pass_counter_ >= c2_probe_close_start_pass_
                    ? (engine_pass_counter_ - c2_probe_close_start_pass_)
                    : 0u;
            if (const auto* ctrl_b = session_backend_->ResolvedControlBindings();
                ctrl_b != nullptr && c2_probe_transport_ptr_ != nullptr) {
                c2_probe_report_.transport_connected_after =
                    ctrl_b->IsTransportConnected(c2_probe_transport_ptr_);
            }
            c2_probe_report_.detail = "Full C2 close drained physically on Unity main thread.";
        }
        return;
    }

    if (c2_probe_report_.physically_closed) {
        ++c2_probe_report_.host_frames_after_close;
        return;
    }

    if (!c2_probe_report_.session_published && is_game_compositor &&
        (engine_pass_counter_ % 30u) == 1u) {
        const auto discovery = session_backend_->DiscoverCompositorSessionWithStatus(compositor_instance);
        c2_probe_report_.discovery_status = discovery.status;
        if (!discovery.objects.has_value()) {
            c2_probe_report_.detail =
                std::string("Session discovery pending: ") +
                adapters::sessions::dofus::SessionDiscoveryStatusName(discovery.status);
            return;
        }
        const auto& discovered = discovery.objects;
        session_backend_->RecordDiscoveredSession(*discovered);
        c2_probe_report_.session_discovered = true;
        c2_probe_transport_ptr_ = discovered->transport;

        const auto* ctrl_b = session_backend_->ResolvedControlBindings();
        if (ctrl_b != nullptr) {
            c2_probe_report_.transport_connected_before =
                ctrl_b->IsTransportConnected(discovered->transport);
        }

        const auto stage = c2_probe_controller_->StageDelegatedSession(
            core::sessions::OwnerTag{1u}, *discovered);
        if (stage != adapters::sessions::dofus::StageDelegationStatus::Staged) {
            c2_probe_report_.detail = "StageDelegatedSession rejected discovered live objects.";
            return;
        }
        c2_probe_report_.session_staged = true;

        core::diagnostics::SessionEndpointOpenRequest open_req{};
        open_req.owner = core::sessions::OwnerTag{1u};
        const auto open_res = lifetime_->OpenSession(open_req);
        if (!open_res.Published()) {
            c2_probe_report_.detail = "HostLifetime::OpenSession failed: " + open_res.detail;
            return;
        }
        c2_probe_session_key_ = open_res.key;
        c2_probe_report_.session_published = true;

        if (c2_probe_action_ == C2LiveProbeAction::FullCloseAndDrain) {
            c2_probe_report_.close_initiated = true;
            c2_probe_close_start_pass_ = engine_pass_counter_;
            const auto close_st = lifetime_->CloseSession(c2_probe_session_key_);
            if (close_st == core::sessions::CloseStatus::ClosedPhysically) {
                c2_probe_report_.physically_closed = true;
                c2_probe_report_.frames_to_drain_disconnect = 0u;
                if (ctrl_b != nullptr) {
                    c2_probe_report_.transport_connected_after =
                        ctrl_b->IsTransportConnected(c2_probe_transport_ptr_);
                }
                c2_probe_report_.detail = "Full C2 close completed synchronously on Unity main thread.";
            } else {
                c2_probe_report_.detail = "Full C2 close initiated; polling async DisconnectAsync.";
            }
        } else {
            c2_probe_report_.detail =
                "Live session rooted and published (VerifySaveOnly: SaveAllOptionsManager will run on detach without disconnecting).";
        }
    }
}

void Sw03NativeHost::StepUnityProjectionProbeOnEngineThread() {
    if (projection_probe_attempted_) {
        if (probe_teardown_status_.scene_unload_requested &&
            !probe_teardown_status_.scene_unload_observed_complete &&
            unity_projection_backend_) {
            if (unity_projection_backend_->PollSceneUnloadCompleted(probe_teardown_status_)) {
                projection_probe_report_.scene_unload_observed_complete = true;
            }
        }
        return;
    }
    projection_probe_attempted_ = true;

    unity_projection_backend_ =
        std::make_unique<adapters::presentation::unity::UnityViewProjectionBackend>(game_assembly_module_);
    const auto resolve = unity_projection_backend_->ResolveSymbols();
    projection_probe_report_.scene_isolation_backend = resolve.scene_isolation_backend;
    projection_probe_report_.resolved = resolve.ok && resolve.can_create_isolated_scene;
    if (!projection_probe_report_.resolved) {
        projection_probe_report_.detail = resolve.detail;
        return;
    }

    const auto primary = unity_projection_backend_->CapturePrimaryViewOnce();
    if (!primary.has_value()) {
        projection_probe_report_.detail = "CapturePrimaryViewOnce returned nullopt on Unity main thread.";
        return;
    }
    probe_primary_view_ = *primary;
    projection_probe_report_.primary_view_found = true;
    projection_probe_report_.primary_width = probe_primary_view_.pixel_width;
    projection_probe_report_.primary_height = probe_primary_view_.pixel_height;
    projection_probe_report_.primary_zero_render_texture = probe_primary_view_.zero_render_texture;

    std::string create_detail;
    auto isolated = unity_projection_backend_->CreateIsolatedSessionView(
        "LiveProbeB", probe_primary_view_, probe_teardown_status_, &create_detail);
    if (!isolated.has_value()) {
        projection_probe_report_.objects_destroy_requested = probe_teardown_status_.objects_destroy_requested;
        projection_probe_report_.gc_handles_released = probe_teardown_status_.gc_handles_released;
        projection_probe_report_.scene_unload_requested = probe_teardown_status_.scene_unload_requested;
        projection_probe_report_.scene_unload_observed_complete = probe_teardown_status_.scene_unload_observed_complete;
        projection_probe_report_.detail = "CreateIsolatedSessionView failed: " + create_detail;
        return;
    }
    probe_isolated_view_ = *isolated;
    projection_probe_report_.isolated_scene_created = probe_isolated_view_.distinct_scene;
    projection_probe_report_.distinct_physics_scene = probe_isolated_view_.distinct_physics_scene;
    projection_probe_report_.camera_moved_to_scene = probe_isolated_view_.camera_moved_to_scene;
    projection_probe_report_.ui_moved_to_scene = probe_isolated_view_.ui_moved_to_scene;
    projection_probe_report_.secondary_zero_render_texture = probe_isolated_view_.zero_render_texture;
    projection_probe_report_.initial_hidden_verified = !probe_isolated_view_.currently_visible;

    // Verify a real hidden -> visible -> hidden roundtrip on the isolated secondary view
    // synchronously on the main thread before rendering so Account A is undisturbed.
    const bool shown = unity_projection_backend_->ApplyVisibility(probe_isolated_view_, true) &&
        probe_isolated_view_.currently_visible;
    const bool hidden_again = unity_projection_backend_->ApplyVisibility(probe_isolated_view_, false) &&
        !probe_isolated_view_.currently_visible;
    projection_probe_report_.visibility_roundtrip_verified =
        projection_probe_report_.initial_hidden_verified && shown && hidden_again;

    // Initiate teardown immediately after the roundtrip so subsequent frames during the
    // probe window can observe real async SceneManager.UnloadSceneAsync completion.
    probe_teardown_status_ = unity_projection_backend_->BeginDestroyIsolatedSessionView(probe_isolated_view_);
    projection_probe_report_.objects_destroy_requested = probe_teardown_status_.objects_destroy_requested;
    projection_probe_report_.gc_handles_released = probe_teardown_status_.gc_handles_released;
    projection_probe_report_.scene_unload_requested = probe_teardown_status_.scene_unload_requested;
    projection_probe_report_.scene_unload_observed_complete =
        probe_teardown_status_.scene_unload_observed_complete;
    projection_probe_report_.detail =
        "Isolated Unity Scene/PhysicsScene/Camera/UIDocument roundtripped with zero RenderTexture; polling async unload.";
}

void Sw03NativeHost::TeardownUnityProjectionProbeOnEngineThread() {
    if (!projection_probe_report_.enabled || !unity_projection_backend_) {
        return;
    }
    if (probe_isolated_view_.IsAllocated()) {
        probe_teardown_status_ = unity_projection_backend_->BeginDestroyIsolatedSessionView(probe_isolated_view_);
        projection_probe_report_.objects_destroy_requested = probe_teardown_status_.objects_destroy_requested;
        projection_probe_report_.gc_handles_released = probe_teardown_status_.gc_handles_released;
        projection_probe_report_.scene_unload_requested = probe_teardown_status_.scene_unload_requested;
        projection_probe_report_.scene_unload_observed_complete =
            probe_teardown_status_.scene_unload_observed_complete;
    } else if (probe_teardown_status_.scene_unload_requested &&
               !probe_teardown_status_.scene_unload_observed_complete) {
        if (unity_projection_backend_->PollSceneUnloadCompleted(probe_teardown_status_)) {
            projection_probe_report_.scene_unload_observed_complete = true;
        }
    }
    if (probe_primary_view_.IsAllocated()) {
        unity_projection_backend_->ReleaseCapturedPrimaryView(probe_primary_view_);
    }
}

void Sw03NativeHost::OnClientQuit() {
    if (!control_mode_ && host_boundary_ != nullptr && host_boundary_->IsRegistered()) {
        host_boundary_->DispatchClientShutdown();
    }
    CompleteEngineThreadTeardown();
}

}  // namespace single_window::bootstrap::host
