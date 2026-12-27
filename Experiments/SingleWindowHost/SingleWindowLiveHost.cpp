#include "Experiments/SingleWindowHost/SingleWindowLiveHost.h"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string_view>

namespace single_window::experiments::host {

namespace {
// Both preferences and diagnostics are private files owned by this host.
bool IsPrivateFileOrMissing(const std::filesystem::path& path) {
    std::error_code ec;
    const auto type = std::filesystem::symlink_status(path, ec).type();
    return type == std::filesystem::file_type::not_found ||
           (type == std::filesystem::file_type::regular && std::filesystem::hard_link_count(path, ec) == 1u);
}

class FileUiPreferencesStore final : public presentation::widgets::IUiPreferencesStore {
public:
    explicit FileUiPreferencesStore(std::filesystem::path path) : path_(std::move(path)) {}

    bool Load(std::string& out_utf8) const override {
        constexpr std::size_t kMaxPrefsBytes = 64u * 1024u;
        if (path_.empty() || !IsPrivateFileOrMissing(path_)) return false;
        std::error_code ec;
        const auto sz = std::filesystem::file_size(path_, ec);
        if (!ec && sz > kMaxPrefsBytes) return false;
        std::ifstream in(path_, std::ios::binary);
        if (!in.is_open()) return false;
        out_utf8.clear();
        char chunk[4096]{};
        while (in.good()) {
            in.read(chunk, static_cast<std::streamsize>(sizeof(chunk)));
            const std::streamsize got = in.gcount();
            if (got <= 0) break;
            if (out_utf8.size() + static_cast<std::size_t>(got) > kMaxPrefsBytes) {
                out_utf8.clear();
                return false;
            }
            out_utf8.append(chunk, static_cast<std::size_t>(got));
        }
        return !in.bad();
    }

    bool Save(std::string_view utf8) override {
        if (path_.empty() || !IsPrivateFileOrMissing(path_)) return false;
        std::ofstream out(path_, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
        return out.good();
    }

private:
    std::filesystem::path path_{};
};

}  // namespace

SingleWindowLiveHost::~SingleWindowLiveHost() {
    Shutdown();
}

bool SingleWindowLiveHost::RequestNormalApplicationQuit() const noexcept {
    return lifecycle_backend_ != nullptr && lifecycle_backend_->RequestApplicationQuit(0);
}

void SingleWindowLiveHost::LogLine(const std::string& message) {
    constexpr std::uintmax_t kMaxLogBytes = 4u * 1024u * 1024u;
    constexpr std::size_t kMaxLineBytes = 4096u;
    if (log_path_.empty()) {
        return;
    }
    // The host emits ASCII metrics. The trailing provider detail is free text and stays in memory.
    auto line = std::string_view(message).substr(0, kMaxLineBytes);
    line = line.substr(0, line.find(" detail="));
    if (line.substr(0, 7) == "detail=") return;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] < ' ' || line[i] > '~') {
            line = line.substr(0, i);
            break;
        }
    }
    if (line.empty()) return;
    std::lock_guard<std::mutex> lock(log_mutex_);
    if (!IsPrivateFileOrMissing(log_path_)) return;
    std::error_code ec;
    const auto existing = std::filesystem::file_size(log_path_, ec);
    if (!ec && existing >= kMaxLogBytes) {
        auto rotated = log_path_;
        rotated += ".old";
        if (!IsPrivateFileOrMissing(rotated)) return;
        std::filesystem::remove(rotated, ec);
        if (ec) return;
        std::filesystem::rename(log_path_, rotated, ec);
        if (ec) return;
    }
    std::ofstream out(log_path_, std::ios::app | std::ios::binary);
    if (out.is_open()) {
        out << "[single-window] " << line << "\n";
    }
}

std::uintptr_t SingleWindowLiveHost::EnterUpdateContextBridge(
    void* compositor_instance, void* user_data) noexcept {
    auto* self = static_cast<SingleWindowLiveHost*>(user_data);
    if (self != nullptr && self->secondary_bootstrap_ != nullptr) {
        const std::uintptr_t prev = self->secondary_bootstrap_->EnterCompositorContext(compositor_instance);
        if (self->perf_.update_depth < HostPerfTelemetry::kMaxUpdateDepth) {
            const std::size_t slot = self->secondary_bootstrap_->ActiveContextSlot();
            const std::size_t visible = self->secondary_bootstrap_->VisibleSlot();
            std::uint8_t role = 0u;
            if (slot == 0u && self->IsNeutral()) {
                role = 0u;
            } else {
                role = (slot == visible) ? 1u : 2u;
            }
            const auto now_ns = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count());
            self->perf_.update_stack[self->perf_.update_depth++] = {now_ns, role};
        }
        return prev;
    }
    return 0u;
}

void SingleWindowLiveHost::LeaveUpdateContextBridge(
    std::uintptr_t token, void* user_data) noexcept {
    auto* self = static_cast<SingleWindowLiveHost*>(user_data);
    if (self != nullptr && self->secondary_bootstrap_ != nullptr) {
        if (self->perf_.update_depth > 0u) {
            const auto scope = self->perf_.update_stack[--self->perf_.update_depth];
            const auto now_ns = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count());
            const std::uint64_t elapsed = now_ns >= scope.start_ns ? (now_ns - scope.start_ns) : 0u;
            if (scope.role == 1u) {
                self->perf_.visible_update_ns += elapsed;
                ++self->perf_.visible_update_calls;
            } else if (scope.role == 2u) {
                self->perf_.hidden_update_ns += elapsed;
                ++self->perf_.hidden_update_calls;
            } else {
                self->perf_.neutral_update_ns += elapsed;
                ++self->perf_.neutral_update_calls;
            }
        }
        self->secondary_bootstrap_->LeaveContext(token);
    }
}

void SingleWindowLiveHost::BeginCameraRenderingBridge(
    void* camera, void* user_data) noexcept {
    auto* self = static_cast<SingleWindowLiveHost*>(user_data);
    if (self != nullptr && self->secondary_bootstrap_ != nullptr) {
        self->secondary_bootstrap_->ReconcileMapPassForCamera(camera);
    }
}

std::size_t SingleWindowLiveHost::ResolveAudioActiveSlotBridge(void* user_data) noexcept {
    auto* self = static_cast<SingleWindowLiveHost*>(user_data);
    if (self != nullptr && self->secondary_bootstrap_ != nullptr) {
        return self->secondary_bootstrap_->ActiveContextSlot();
    }
    return 0u;
}

bool SingleWindowLiveHost::IsAudioNeutralHostBridge(void* user_data) noexcept {
    auto* self = static_cast<SingleWindowLiveHost*>(user_data);
    return self != nullptr && self->IsNeutral();
}

core::audio::AudioArbiter* SingleWindowLiveHost::GetAudioArbiterBridge(void* user_data) noexcept {
    auto* self = static_cast<SingleWindowLiveHost*>(user_data);
    if (self != nullptr && self->presentation_ != nullptr) {
        return &self->presentation_->Audio();
    }
    return nullptr;
}

void SingleWindowLiveHost::InitializeOnMainThread() {
    if (main_thread_initialized_) {
        return;
    }
    main_thread_initialized_ = true;

    if (feature_config_.enable_multi_session) {
        projection_backend_ = std::make_unique<adapters::presentation::unity::UnityViewProjectionBackend>(
            game_assembly_module_);
        const auto proj_res = projection_backend_->ResolveSymbols();
        const bool render_observer_ok = proj_res.ok && projection_backend_->InstallRenderObserver();
        bool run_in_background_ok = false;
        if (IsNeutral() && proj_res.ok) {
            run_in_background_ok = projection_backend_->EnableRunInBackground();
        }
        LogLine(std::string("projection=resolve ok=") + (proj_res.ok ? "1" : "0") +
                " backend=" + adapters::presentation::unity::SceneIsolationBackendKindName(proj_res.scene_isolation_backend) +
                " isolated=" + (proj_res.can_create_isolated_scene ? "1" : "0") +
                " render_observer=" + (render_observer_ok ? "1" : "0") +
                " begin_camera_observer=" +
                ((render_observer_ok && projection_backend_->HasBeginCameraRenderingObserver()) ? "1" : "0") +
                " run_in_background=" + (run_in_background_ok ? "1" : "0"));

        zaap_backend_ = std::make_unique<adapters::sessions::dofus::ZaapBootstrapBackend>(
            game_assembly_module_);
        const auto zaap_res = zaap_backend_->ResolveSymbols();
        LogLine(std::string("zaap=resolve ok=") + (zaap_res.ok ? "1" : "0"));

        if (profile_supports_secondary_compositor_ && secondary_targets_.Complete()) {
            secondary_bootstrap_ = std::make_unique<adapters::sessions::dofus::SecondaryCompositorBootstrap>(
                game_assembly_module_, secondary_targets_);
            secondary_bootstrap_->SetNeutralHostMode(IsNeutral());
            secondary_bootstrap_->SetLazyBackgroundUiEnabled(feature_config_.enable_lazy_background_ui);
            secondary_bootstrap_->SetSharedMapEnvironmentEnabled(feature_config_.enable_shared_map_environment);
            LogLine("map_binding=area_input map_pass=begin_camera_rendering");
            const auto sec_res = secondary_bootstrap_->ResolveSymbols();
            const std::size_t static_refs = secondary_bootstrap_->IsolatedStaticRefCount();
            const std::size_t static_vals = secondary_bootstrap_->IsolatedStaticValCount();
            bool hooks_ok = false;
            if (sec_res.ok) {
                hooks_ok = secondary_bootstrap_->InstallHooks();
            }
            if (hooks_ok && lifecycle_backend_) {
                adapters::lifecycle::dofus::Il2CppLifecycleBackend::CompositorUpdateContextHooks ctx_hooks{};
                ctx_hooks.enter = &SingleWindowLiveHost::EnterUpdateContextBridge;
                ctx_hooks.leave = &SingleWindowLiveHost::LeaveUpdateContextBridge;
                ctx_hooks.user_data = this;
                lifecycle_backend_->SetUpdateContextHooks(ctx_hooks);
                if (projection_backend_) {
                    projection_backend_->SetBeginCameraRenderingCallback(
                        &SingleWindowLiveHost::BeginCameraRenderingBridge, this);
                }
            } else {
                secondary_bootstrap_.reset();
            }
            LogLine(std::string("secondary_compositor=init resolve=") + (sec_res.ok ? "1" : "0") +
                    " hooks=" + (hooks_ok ? "1" : "0") +
                    " state_machines=" + std::to_string(sec_res.state_machine_detours_planned) +
                    " static_refs=" + std::to_string(static_refs) +
                    " static_vals=" + std::to_string(static_vals) +
                    " static_excluded=" + std::to_string(sec_res.static_excluded_fields) +
                    " no_mutable=" + std::to_string(sec_res.static_no_mutable_classes) +
                    " detail=" + sec_res.detail);
        }

        core::audio::IAudioBackend* effective_audio_backend = audio_backend_;
        if (effective_audio_backend == nullptr && game_assembly_module_ != nullptr &&
            profile_supports_secondary_compositor_) {
            owned_audio_backend_ =
                std::make_unique<adapters::audio::fmod::AudioManagerFmodBackend>(game_assembly_module_);
            adapters::audio::fmod::AudioContextCallbacks audio_cbs{};
            audio_cbs.resolve_active_slot = &SingleWindowLiveHost::ResolveAudioActiveSlotBridge;
            audio_cbs.is_neutral_host = &SingleWindowLiveHost::IsAudioNeutralHostBridge;
            audio_cbs.get_arbiter = &SingleWindowLiveHost::GetAudioArbiterBridge;
            audio_cbs.user_data = this;
            owned_audio_backend_->SetContextCallbacks(audio_cbs);
            const auto audio_res = owned_audio_backend_->ResolveSymbols(audio_targets_);
            const bool audio_hooks_ok = audio_res.ok && owned_audio_backend_->InstallHooks();
            if (audio_hooks_ok) {
                effective_audio_backend = owned_audio_backend_.get();
            } else {
                owned_audio_backend_.reset();
            }
            LogLine(std::string("audio_fmod=init resolve=") + (audio_res.ok ? "1" : "0") +
                    " hooks=" + (audio_hooks_ok ? "1" : "0") +
                    " detail=" + audio_res.detail);
        }

        const auto inc = host_incarnation_seq_.Next();
        InitializeHostComposition(*inc);
        if (!client_root_.empty()) {
            ui_preferences_store_ = std::make_unique<FileUiPreferencesStore>(
                client_root_ / "single-window-ui.ini");
        }
        presentation::input::InputCancelCallbacks cancel_cbs{};
        cancel_cbs.on_owner_revoked = [this](core::sessions::SessionKey) {
            if (accounts_ui_adapter_) accounts_ui_adapter_->RevokeTransientInput();
        };
        presentation_ = std::make_unique<bootstrap::presentation::PresentationComposition>(
            host_composition_->Registry(), *this, effective_audio_backend,
            std::move(cancel_cbs), ui_preferences_store_.get());
        // Keep the focused tab audible when the OS window loses focus so the client's own
        // audio settings (e.g. autoMuteWhenInactive) remain authoritative while background
        // tabs stay muted by the arbiter.
        (void)presentation_->Audio().SetOsUnfocusedPolicy(
            core::audio::OsUnfocusedAudioPolicy::KeepAudible);
    } else {
        const auto inc = host_incarnation_seq_.Next();
        InitializeHostComposition(*inc);
        LogLine("host=optimizations_only_mode multi_session=0");
    }

#ifdef _WIN32
    if (game_assembly_module_ != nullptr) {
        perf_.gc_probe.Bind(game_assembly_module_);
        const bool unity_mem_ok = perf_.unity_mem_probe.Bind(game_assembly_module_);
        const bool tuning_ok = feature_config_.enable_runtime_tuning &&
            perf_.runtime_tuning.Bind(game_assembly_module_);
        const auto tuning_st = perf_.runtime_tuning.Stats();
        const bool anim_pace_ok = feature_config_.enable_animator2d_pacing &&
            perf_.animator_pacing.Bind(
                game_assembly_module_,
                {secondary_targets_.animator2d_namespace,
                 secondary_targets_.animator2d_type,
                 secondary_targets_.animator2d_renderer_interface_namespace,
                 secondary_targets_.animator2d_renderer_interface_type,
                 adapters::presentation::unity::kFirstSecondaryLayer,
                 adapters::presentation::unity::kMaxSecondaryLayer});
        const auto anim_st = perf_.animator_pacing.Stats();
        const bool ui_mem_ok = feature_config_.enable_ui_memory_cleanup &&
            perf_.ui_memory_cleanup.Bind(
                game_assembly_module_,
                secondary_targets_.ui_tracker_namespace,
                secondary_targets_.ui_tracker_type);
        const auto ui_mem_st = perf_.ui_memory_cleanup.Stats();
        const auto gc_snap = perf_.gc_probe.Sample();
        auto read_env = [](const char* name, char* buf, DWORD cap) noexcept -> const char* {
            const DWORD n = GetEnvironmentVariableA(name, buf, cap);
            return (n > 0 && n < cap) ? buf : "unset";
        };
        char env_heap[32]{};
        char env_div[16]{};
        char env_unmap[16]{};
        char env_force_unmap[16]{};
        char gc_buf[512]{};
        std::snprintf(
            gc_buf, sizeof(gc_buf),
            "perf_gc_info incremental=%d strict_wbarriers=%d slice_ns=%lld heap_mb=%.1f used_mb=%.1f "
            "unity_mem_probe=%d env_heap=%s env_div=%s env_unmap=%s env_force_unmap=%s",
            gc_snap.incremental,
            gc_snap.strict_wbarriers,
            static_cast<long long>(gc_snap.max_time_slice_ns),
            gc_snap.heap_bytes >= 0 ? static_cast<double>(gc_snap.heap_bytes) / (1024.0 * 1024.0) : -1.0,
            gc_snap.used_bytes >= 0 ? static_cast<double>(gc_snap.used_bytes) / (1024.0 * 1024.0) : -1.0,
            unity_mem_ok ? 1 : 0,
            read_env("GC_INITIAL_HEAP_SIZE", env_heap, static_cast<DWORD>(sizeof(env_heap))),
            read_env("GC_FREE_SPACE_DIVISOR", env_div, static_cast<DWORD>(sizeof(env_div))),
            read_env("GC_UNMAP_THRESHOLD", env_unmap, static_cast<DWORD>(sizeof(env_unmap))),
            read_env("GC_FORCE_UNMAP_ON_GCOLLECT", env_force_unmap, static_cast<DWORD>(sizeof(env_force_unmap))));
        LogLine(gc_buf);
        LogLine("runtime_optimizations tuning=" + std::string(tuning_ok ? "1" : "0") +
                " stack_off=" + (tuning_st.stack_trace_disabled ? "1" : "0") +
                " load_budget=" + (tuning_st.loading_budget_ready ? "1" : "0") +
                " unload=" + (tuning_st.unload_assets_ready ? "1" : "0") +
                " anim_pool=" + (anim_pace_ok && anim_st.pool_ready ? "1" : "0") +
                " anim_pacing=" + (anim_st.pacing_ready ? "1" : "0") +
                " anim_stage=" + std::to_string(anim_st.pacing_fail_stage) +
                " ui_mem=" + (ui_mem_ok ? "1" : "0") +
                " ve_dicts=" + std::to_string(ui_mem_st.visual_element_dicts) +
                " sprite_cache=" + (ui_mem_st.sprite_cache_ready ? "1" : "0") +
                " sprite_insp=" + (ui_mem_st.sprite_inspector_ready ? "1" : "0") +
                " addr_rel=" + (ui_mem_st.addressables_release_ready ? "1" : "0"));
        const bool enable_sampler =
            stall_sampler_enabled_ || MainThreadStallSampler::IsOptInEnabledByEnv();
        if (enable_sampler) {
            stall_sampler_.Start([this](const std::string& line) { LogLine(line); });
        }
        LogLine(std::string("perf_stall_sampler opt_in=") + (enable_sampler ? "1" : "0") +
                " running=" + (stall_sampler_.IsRunning() ? "1" : "0"));
    }
#endif
    if (external_observer_.on_main_thread_ready != nullptr) {
        external_observer_.on_main_thread_ready(game_assembly_module_, external_observer_.user_data);
    }
}

void SingleWindowLiveHost::OnCompositorPass(
    void* compositor_instance,
    bool is_game_compositor,
    bool main_thread_confirmed,
    core::diagnostics::MainThreadProofSource proof_source,
    const core::diagnostics::FrameObservationInput& input) {
    if (!IsActive() || !main_thread_confirmed ||
        proof_source != core::diagnostics::MainThreadProofSource::HostEngineReference) {
        return;
    }
    if (const auto* registry = Registry(); registry && !registry->IsOnOwnerThread()) return;
    ++pass_counter_;
    current_engine_frame_ = input.engine_frame_token;
    if (!main_thread_initialized_) {
        InitializeOnMainThread();
    }
    if (projection_backend_) {
        projection_backend_->SetObservedFrameToken(current_engine_frame_);
    }

    if (exit_requested_) return;
    if (!feature_config_.enable_multi_session) {
        const bool new_logical_frame = host_composition_
            ? host_composition_->FrameCoordinator().OnCompositorPass(input).ran_logical_frame_work
            : true;
        if (new_logical_frame) {
            ++logical_frame_counter_;
            RunPeriodicMaintenance(input.timestamp_ns, 1u);
            if (feature_config_.enable_animator2d_pacing) {
                perf_.animator_pacing.Tick(1u, input.timestamp_ns / 1'000'000ull);
            }
        }
        return;
    }
    if (IsNeutral() && !host_.Ready() && !loading_overlay_.IsAllocated()) {
        EnsureEarlyNeutralLoadingOverlay(input.timestamp_ns);
    }
    if (is_game_compositor && !host_.Ready()) {
        if (IsNeutral()) CaptureNeutralHost(compositor_instance);
        else if ((pass_counter_ % 30u) == 1u) CapturePrimarySession(compositor_instance, input.timestamp_ns);
    }

    if (is_game_compositor && session_backend_ && (pass_counter_ % 60u) == 1u) {
        if (const auto obs = session_backend_->InspectCompositorSession(compositor_instance);
            obs.has_value()) {
            session_backend_->RecordObservedCompositor(*obs);
        }
    }

    // Advance FrameCoordinator & drain SessionMailbox on every pass, and schedule periodic
    // slot/launch/neutral work off accepted logical frames (logical_frame_counter_) so
    // multi-pass-per-frame cadences can never drift out of phase with periodic progression.
    const bool new_logical_frame = host_composition_
        ? host_composition_->FrameCoordinator().OnCompositorPass(input).ran_logical_frame_work
        : true;
    if (new_logical_frame) {
        ++logical_frame_counter_;
        if (host_.Ready() && external_observer_.on_logical_frame != nullptr) {
            external_observer_.on_logical_frame(external_observer_.user_data);
        }
        if ((logical_frame_counter_ % 6u) == 0u) {
            AdvanceSecondarySlots(input.timestamp_ns);
            if (IsNeutral()) SelectAvailableAccount(input.timestamp_ns);
        }
        UpdatePresentation(input);
        if (IsNeutral() && !host_.Ready() && loading_overlay_.IsAllocated()) {
            UpdateLoadingFeedback(input.timestamp_ns);
        }
        if ((logical_frame_counter_ % 6u) == 0u) {
            ProcessIncomingLaunches(input.timestamp_ns);
            if (IsNeutral()) TickNeutralHost(input.timestamp_ns);
        }
    }
}

void SingleWindowLiveHost::InitializeHostComposition(core::sessions::HostIncarnation incarnation) {
    // Detach adapters and lifetime coordinator before replacing the previous HostComposition.
    sequence_reader_.reset();
    world_reader_.reset();
    event_source_.reset();
    host_lifetime_.reset();
    live_session_provider_.Reset();

    bootstrap::host::HostWiringConfig wiring{};
    wiring.frame_config.perturbation_mode = core::diagnostics::PerturbationMode::Off;
    wiring.asset_provider = &portrait_asset_provider_;
    host_composition_ = std::make_unique<bootstrap::host::HostComposition>(
        incarnation, &live_lifecycle_provider_, &live_session_provider_, nullptr, wiring);
    host_composition_->FrameCoordinator().SetDeliveryHandler(
        [this](const core::events::EventEnvelope& envelope) {
            return HandleMailboxEnvelope(envelope);
        });
    host_lifetime_ = std::make_unique<bootstrap::host::HostLifetime>(*host_composition_);
    (void)host_lifetime_->Start(core::diagnostics::kSessionControlCapabilitiesMask, 0u);
    event_source_ = std::make_unique<adapters::events::dofus::EventSource>(
        host_composition_->Registry(), host_composition_->Mailbox());
    world_reader_ = std::make_unique<adapters::worlds::dofus::WorldReader>(
        host_composition_->Registry(), host_composition_->Worlds(), &host_composition_->Mailbox());
    sequence_reader_ = std::make_unique<adapters::worlds::dofus::SequenceReader>(
        host_composition_->Registry(), host_composition_->Combat(), &host_composition_->Mailbox());
}

bool SingleWindowLiveHost::HandleMailboxEnvelope(const core::events::EventEnvelope& envelope) {
    // RequestAccountClose alone authorizes the transition. A payload tag can
    // also occur in ordinary data and is never authority to close an account.
    if (envelope.target.IsValid() && envelope.payload_tag == kMailboxCloseRequestTag &&
        envelope.category == core::events::EventCategory::Lifecycle &&
        envelope.origin_kind == core::events::EventOriginKind::SynchronousEvent &&
        envelope.order.source == kCloseEventSource) {
        for (std::size_t i = 1u; i < kMaxSlots; ++i) {
            if (slots_[i].session_key == envelope.target && slots_[i].close_requested) {
                ++mailbox_close_events_delivered_;
                break;
            }
        }
    }
    return true;
}

void SingleWindowLiveHost::EnsureEarlyNeutralLoadingOverlay(std::uint64_t now_ns) {
    if (!IsNeutral() || loading_overlay_.IsAllocated() || !projection_backend_) {
        return;
    }
    if (auto overlay = projection_backend_->CreateNeutralLoadingOverlayFromBootstrap(
            "Initialisation du moteur...", 0.04f);
        overlay.has_value()) {
        loading_overlay_ = *overlay;
        loading_presenter_.Reset();
        UpdateLoadingFeedback(now_ns);
        LogLine("host=early_loading_overlay pass=" + std::to_string(pass_counter_) +
                " logo=" + (loading_overlay_.logo_tex_gchandle != 0u ? "1" : "0") +
                " gradient=" + (loading_overlay_.bar_tex_gchandle != 0u ? "1" : "0"));
    }
}

void SingleWindowLiveHost::CaptureNeutralHost(void* compositor) {
    if (!secondary_bootstrap_ || !secondary_bootstrap_->AreHooksInstalled() ||
        !projection_backend_ || !projection_backend_->CanManageIsolatedViews() ||
        !projection_backend_->IsRenderObserverActive() || !zaap_backend_ || !zaap_backend_->IsResolved()) return;
    if (neutral_auth_verifier_ != nullptr && !neutral_auth_verifier_()) return;
    const auto* objects = session_backend_ ? session_backend_->ResolvedObjects() : nullptr;
    if (!objects) return;
    const auto identity = objects->InspectRunning(compositor);
    if (!identity) return;
    auto surface = projection_backend_->CapturePrimaryViewOnce(loading_overlay_.doc_gchandle);
    if (!surface) return;
    if (!surface->zero_render_texture || !projection_backend_->ApplyVisibility(*surface, false)) {
        projection_backend_->ReleaseCapturedPrimaryView(*surface);
        return;
    }
    host_.surface = std::move(*surface);
    host_.identity = *identity;
    neutral_boot_started_ns_.reset();
    secondary_bootstrap_->RegisterPrimaryCompositor(
        compositor, host_.surface.camera_component_gchandle);
    presentation_->Viewport().UpdateHostLayout(host_.surface.pixel_width, host_.surface.pixel_height,
                                               1.0f, false, 0u);
    startup_loading_.MarkEngineReady();
    if (!loading_overlay_.IsAllocated()) {
        if (auto overlay = projection_backend_->CreateNeutralLoadingOverlay(
                host_.surface, "Chargement des comptes...", 0.32f); overlay.has_value()) {
            loading_overlay_ = *overlay;
        }
    }
    if (on_neutral_ready_ != nullptr) {
        on_neutral_ready_();
    }
    UpdateLoadingFeedback();
    LogLine(std::string("host=neutral_ready accounts=0 loading_overlay=") +
            (loading_overlay_.IsAllocated() ? "1" : "0") +
            " render_observer=1" +
            " neutral_zaap_auth=" +
            ((neutral_auth_verifier_ == nullptr || neutral_auth_verifier_()) ? "1" : "0"));
}

void SingleWindowLiveHost::SelectAvailableAccount(std::uint64_t now_ns) {
    auto& coordinator = presentation_->Coordinator();
    if (coordinator.IsPresentationConfirmed() || suspended_view_ ||
        !Registry() || Registry()->IsShuttingDown()) return;
    for (std::size_t tab = 0; tab < kMaxSlots - 1; ++tab) {
        const auto key = SwitchableSessionAtSlot(tab);
        if (key && coordinator.SwitchToSession(*key, now_ns).succeeded) return;
    }
}

bool SingleWindowLiveHost::IsIdleAfterLastAccount(std::uint64_t now_ns, bool queued) noexcept {
    bool any_slot_busy = false;
    for (const auto& slot : slots_) {
        any_slot_busy |= slot.phase != SlotPhase::Empty || slot.teardown_status.IsUnloadPending();
    }
    const bool can_shutdown = Registry() != nullptr && Registry()->CanCompleteHostShutdown();
    return idle_exit_grace_.Update(
        now_ns, IsNeutral(), received_launch_, exit_requested_, queued, any_slot_busy, can_shutdown);
}

bool SingleWindowLiveHost::BeginNeutralExit(bool require_idle) {
    if (!SealLaunchAdmissions(require_idle)) return false;
    exit_requested_ = true;
    // Stop outside the admission lock so a relaunch can claim a fresh host
    // while Unity is still shutting down.
    if (pipe_server_) pipe_server_->Stop();
    return true;
}

void SingleWindowLiveHost::TickNeutralHost(std::uint64_t now_ns) {
    if (!IsNeutral() || exit_requested_) {
        return;
    }
    if (!host_.Ready()) {
        if (!neutral_boot_started_ns_ || now_ns < *neutral_boot_started_ns_) {
            neutral_boot_started_ns_ = now_ns;
        }
        if (now_ns - *neutral_boot_started_ns_ >= kNeutralStartupTimeoutNs) {
            BeginNeutralExit(/*require_idle=*/false);
            LogLine(std::string("host=neutral_startup_timeout render_observer=") +
                    (projection_backend_ && projection_backend_->IsRenderObserverActive() ? "1" : "0") +
                    " neutral_zaap_auth=" +
                    ((neutral_auth_verifier_ == nullptr || neutral_auth_verifier_()) ? "1" : "0") +
                    " surface_ready=" + (host_.surface.HasExplicitHandles() ? "1" : "0"));
            accountless_exit_();
        }
        return;
    }
    neutral_boot_started_ns_.reset();
    if (!startup_loading_.IsVerified() && received_launch_) {
        bool any_slot_active = false;
        for (std::size_t i = 1u; i < kMaxSlots; ++i) {
            if (slots_[i].phase != SlotPhase::Empty) {
                any_slot_active = true;
                break;
            }
        }
        if (any_slot_active) {
            if (!first_launch_wait_started_ns_ || now_ns < *first_launch_wait_started_ns_) {
                first_launch_wait_started_ns_ = now_ns;
            }
            const auto phase = startup_loading_.Phase();
            if (phase == presentation::viewport::StartupLoadingPhase::ViewAttaching) {
                if (!first_view_attach_started_ns_ || now_ns < *first_view_attach_started_ns_) {
                    first_view_attach_started_ns_ = now_ns;
                }
            } else {
                first_view_attach_started_ns_.reset();
            }
            const bool attach_timed_out = first_view_attach_started_ns_.has_value() &&
                (now_ns - *first_view_attach_started_ns_ >= kFirstViewRenderTimeoutNs);
            const bool loading_timed_out =
                (now_ns - *first_launch_wait_started_ns_ >= kFirstAccountLoadingTimeoutNs);
            if (attach_timed_out || loading_timed_out) {
                BeginNeutralExit(/*require_idle=*/false);
                LogLine(std::string("host=first_render_timeout phase=") +
                        presentation::viewport::StartupLoadingPhaseName(phase) +
                        " attach_timeout=" + (attach_timed_out ? "1" : "0") +
                        " render_observer=" +
                        (projection_backend_ && projection_backend_->IsRenderObserverActive() ? "1" : "0"));
                accountless_exit_();
                return;
            }
        } else {
            first_launch_wait_started_ns_.reset();
            first_view_attach_started_ns_.reset();
        }
    } else {
        first_launch_wait_started_ns_.reset();
        first_view_attach_started_ns_.reset();
    }
    const bool any_queued =
        (pipe_server_ != nullptr && pipe_server_->PendingCount() != 0u) ||
        PendingExternalLaunchCount() != 0u;
    if (!IsIdleAfterLastAccount(now_ns, any_queued)) return;
    if (!BeginNeutralExit(/*require_idle=*/true)) {
        idle_exit_grace_.Reset();
        return;
    }
    LogLine("host=neutral_drained");
    accountless_exit_();
}

void SingleWindowLiveHost::OnClientQuit() {
    BeginShutdownBeforeClientQuit();
}

void SingleWindowLiveHost::OnClientPostQuit() {
    CompleteShutdownAfterClientQuit();
}

bool SingleWindowLiveHost::ShouldRunOriginalClientQuit(void* compositor_instance) const noexcept {
    // Unity dispatches OnApplicationQuit across every live GameCompositor MonoBehaviour
    // in registration order. Only the primary/neutral compositor should run original teardown
    // and trigger post-quit hook removal; secondary compositors were already saved and torn
    // down in BeginShutdownBeforeClientQuit().
    if (host_.identity.compositor_handle == 0u || compositor_instance == nullptr) {
        return true;
    }
    return reinterpret_cast<std::uintptr_t>(compositor_instance) == host_.identity.compositor_handle;
}

void SingleWindowLiveHost::Shutdown() {
    BeginShutdownBeforeClientQuit();
    CompleteShutdownAfterClientQuit();
}

void SingleWindowLiveHost::BeginShutdownBeforeClientQuit() {
    SealLaunchAdmissions(/*require_idle=*/false);
    if (!active_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    shutdown_begun_.store(true, std::memory_order_release);
    if (pipe_server_) {
        pipe_server_->SetCapacityCheck({});
        pipe_server_->Stop();
    }
    stall_sampler_.Stop();
    // Workers must finish detaching while the runtime they borrow is still alive.
    perf_.animator_pacing.Shutdown();
    ShutdownAccountsUi(0u);
    LogLine("host=shutdown_begin");
    if (owned_audio_backend_) {
        LogLine("audio_fmod_diag " + owned_audio_backend_->FormatLiveDiagnostics());
    }
    if (lifecycle_backend_) {
        lifecycle_backend_->SetUpdateContextHooks({});
    }
    if (projection_backend_) {
        projection_backend_->SetBeginCameraRenderingCallback(nullptr, nullptr);
    }
    // Notify participants while every view can still be hidden or detached.
    if (host_lifetime_) {
        host_lifetime_->BeginShutdown(0u);
    } else if (host_composition_) {
        host_composition_->FrameTracker().Stop();
        host_composition_->Registry().BeginHostShutdown();
    }
    if (secondary_bootstrap_) {
        for (std::size_t i = 1u; i < kMaxSlots; ++i) {
            const auto pop = secondary_bootstrap_->InspectPopulation(i);
            if (pop.transition_calls || pop.cartography_draws || pop.minimap_draws_deferred ||
                pop.preview_inline_runs || pop.resolved) {
                LogLine("shutdown_slot=" + std::to_string(AccountNumber(i)) +
                        " transition_calls=" + std::to_string(pop.transition_calls) +
                        " transition_redirects=" + std::to_string(pop.transition_redirects) +
                        " transition_roots_verified=" + std::to_string(pop.transition_roots_verified) +
                        " preview_inline_errors=" + std::to_string(pop.preview_inline_errors) +
                        " preview_inline=" + std::to_string(pop.preview_inline_runs) +
                        " minimap_updates=" + std::to_string(pop.minimap_updates) +
                        " minimap_world_starts=" + std::to_string(pop.minimap_world_starts) +
                        " minimap_world_errors=" + std::to_string(pop.minimap_world_errors) +
                        " minimap_draws=" + std::to_string(pop.minimap_draws) +
                        " minimap_draws_deferred=" + std::to_string(pop.minimap_draws_deferred) +
                        " minimap_draws_replayed=" + std::to_string(pop.minimap_draws_replayed) +
                        " minimap_draws_before_layout=" + std::to_string(pop.minimap_draws_before_layout) +
                        " minimap_empty_draws=" + std::to_string(pop.minimap_empty_draws) +
                        " minimap_filter_resumes=" + std::to_string(pop.minimap_filter_resumes) +
                        " minimap_filter_redirects=" + std::to_string(pop.minimap_filter_redirects) +
                        " cartography_draws=" + std::to_string(pop.cartography_draws) +
                        " cartography_redirects=" + std::to_string(pop.cartography_redirects) +
                        " cell_updates=" + std::to_string(pop.cell_updates) +
                        " cell_removals=" + std::to_string(pop.cell_removals) +
                        " cell_unresolved=" + std::to_string(pop.cell_unresolved));
            }
        }
    }
    if (secondary_bootstrap_) {
        // Persist non-visible player slots first and the visible slot last so any
        // computer-scoped option edited on the active window wins on disk.
        const std::size_t visible_slot = secondary_bootstrap_->VisibleSlot();
        for (std::size_t i = 1u; i < kMaxSlots; ++i) {
            if (i != visible_slot) {
                secondary_bootstrap_->SaveSlotOptions(i);
            }
        }
        if (visible_slot >= 1u && visible_slot < kMaxSlots) {
            secondary_bootstrap_->SaveSlotOptions(visible_slot);
        }
    }
    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        TeardownSecondarySlot(i);
        slots_[i] = {};
    }
    RefreshOccupiedAccountSlots();
}

void SingleWindowLiveHost::CompleteShutdownAfterClientQuit() {
    if (!shutdown_begun_.load(std::memory_order_acquire) ||
        shutdown_completed_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    if (external_observer_.on_shutdown != nullptr) {
        external_observer_.on_shutdown(external_observer_.user_data);
    }
    if (secondary_bootstrap_) {
        const auto render_arb = secondary_bootstrap_->InspectRenderArbiter();
        const auto input_rt = secondary_bootstrap_->InspectInputRouting();
        const auto relogin = secondary_bootstrap_->InspectRelogin();
        const auto async_cb = secondary_bootstrap_->InspectAsyncCallbacks();
        std::string sm_mismatch_kinds;
        for (std::size_t k = 0u; k < async_cb.sm_mismatch_by_kind.size(); ++k) {
            if (async_cb.sm_mismatch_by_kind[k] == 0u) continue;
            if (!sm_mismatch_kinds.empty()) sm_mismatch_kinds.push_back(',');
            sm_mismatch_kinds +=
                single_window::adapters::sessions::dofus::SecondaryCompositorBootstrap::StateMachineOwnerKindName(k);
            sm_mismatch_kinds.push_back(':');
            sm_mismatch_kinds += std::to_string(async_cb.sm_mismatch_by_kind[k]);
        }
        std::string sm_mismatch_sites;
        for (std::size_t s = 0u; s < async_cb.sm_mismatch_site_count; ++s) {
            const auto& site = async_cb.sm_mismatch_sites[s];
            if (site.class_name == nullptr || site.count == 0u) continue;
            if (!sm_mismatch_sites.empty()) sm_mismatch_sites.push_back(',');
            sm_mismatch_sites += site.class_name;
            sm_mismatch_sites.push_back(':');
            sm_mismatch_sites += std::to_string(site.count);
        }
        LogLine("render_map_pass_changes=" + std::to_string(render_arb.map_pass_changes) +
                " render_map_pass_lookups=" + std::to_string(render_arb.map_pass_lookups) +
                " render_feature_unavailable=" + std::to_string(render_arb.map_pass_unavailable) +
                " render_world_passes_suppressed=" + std::to_string(render_arb.world_passes_suppressed) +
                " render_world_passes_replayed=" + std::to_string(render_arb.world_passes_replayed) +
                " render_pipeline_reinit_suppressed=" + std::to_string(render_arb.pipeline_reinit_suppressed) +
                " render_post_process_synced=" + std::to_string(render_arb.post_process_volumes_synced) +
                " render_map_env_observed=" + std::to_string(render_arb.map_environment_observed) +
                " render_map_env_suppressed=" + std::to_string(render_arb.map_environment_suppressed) +
                " render_map_env_restored=" + std::to_string(render_arb.map_environment_restored) +
                " render_map_env_replayed=" + std::to_string(render_arb.map_environment_replayed) +
                " render_map_env_shared_skips=" + std::to_string(render_arb.map_environment_shared_skips) +
                " render_map_env_props_replayed=" + std::to_string(render_arb.map_environment_properties_replayed) +
                " render_map_env_failed=" + std::to_string(render_arb.map_environment_failed) +
                " render_sync_time_observed=" + std::to_string(render_arb.map_sync_time_observed) +
                " render_sync_time_suppressed=" + std::to_string(render_arb.map_sync_time_suppressed) +
                " render_sync_time_replayed=" + std::to_string(render_arb.map_sync_time_replayed) +
                " render_sync_time_neutral=" + std::to_string(render_arb.map_sync_time_neutral) +
                " render_visible_sync_errors=" + std::to_string(render_arb.visible_slot_sync_errors) +
                " render_fps_suppressed=" + std::to_string(render_arb.target_frame_rate_suppressed) +
                " render_fps_restored=" + std::to_string(render_arb.target_frame_rate_restored) +
                " render_fps_desired=" + std::to_string(secondary_bootstrap_->DesiredTargetFrameRateOrZero()) +
                " render_fps_auth=" + (secondary_bootstrap_->IsTargetFrameRateAuthoritative() ? "1" : "0") +
                " async_split_invokes=" + std::to_string(async_cb.split_invokes) +
                " async_stale_callbacks=" + std::to_string(async_cb.stale_callbacks) +
                " tween_callbacks_routed=" + std::to_string(async_cb.tween_callbacks_routed) +
                " tween_stale_callbacks=" + std::to_string(async_cb.tween_stale_callbacks) +
                " unitask_runs_routed=" + std::to_string(async_cb.unitask_runs_routed) +
                " unitask_stale_runs=" + std::to_string(async_cb.unitask_stale_runs) +
                " unitask_stale_cleaned=" + std::to_string(async_cb.unitask_stale_cleaned) +
                " sm_context_mismatches=" + std::to_string(async_cb.sm_context_mismatches) +
                " sm_mismatch_kinds=" + (sm_mismatch_kinds.empty() ? std::string("none") : sm_mismatch_kinds) +
                " sm_mismatch_sites=" + (sm_mismatch_sites.empty() ? std::string("none") : sm_mismatch_sites));
        const auto ctx_prof = secondary_bootstrap_->InspectContextSwitchProfile();
        const auto opts_stats = secondary_bootstrap_->InspectOptionsStats();
        const auto ar_stats = secondary_bootstrap_->InspectAssetRetention();
        const auto bg_ui_stats = secondary_bootstrap_->InspectBackgroundUiDeferral();
        LogLine("context_switches=" + std::to_string(secondary_bootstrap_->ContextSwitchCount()) +
                " context_switch_wall_ns=" + std::to_string(secondary_bootstrap_->ContextSwitchWallNs()) +
                " ctx_dedicated_ns=" + std::to_string(ctx_prof.dedicated_statics_wall_ns) +
                " ctx_static_iso_ns=" + std::to_string(ctx_prof.static_isolation_wall_ns) +
                " direct_static_refs=" + std::to_string(secondary_bootstrap_->DirectStaticRefBoundCount()) +
                "/" + std::to_string(secondary_bootstrap_->IsolatedStaticRefCount()) +
                " direct_static_vals=" + std::to_string(secondary_bootstrap_->DirectStaticValBoundCount()) +
                "/" + std::to_string(secondary_bootstrap_->IsolatedStaticValCount()) +
                " ctx_active_scene_ns=" + std::to_string(ctx_prof.set_active_scene_wall_ns) +
                " ctx_active_scene_syncs=" + std::to_string(ctx_prof.active_scene_syncs) +
                " ctx_unitask_resolve_ns=" + std::to_string(ctx_prof.unitask_resolve_wall_ns) +
                " ctx_unitask_track_ns=" + std::to_string(ctx_prof.unitask_track_wall_ns) +
                " ctx_unitask_untrack_ns=" + std::to_string(ctx_prof.unitask_untrack_wall_ns) +
                " ctx_unitask_max_tracked=" + std::to_string(ctx_prof.unitask_max_tracked) +
                " ctx_unitask_prunes=" + std::to_string(ctx_prof.unitask_prunes) +
                " ctx_delegate_track_ns=" + std::to_string(ctx_prof.delegate_track_wall_ns) +
                " ctx_delegate_resolve_ns=" + std::to_string(ctx_prof.delegate_resolve_wall_ns) +
                " ctx_delegate_max_tracked=" + std::to_string(ctx_prof.delegate_max_tracked) +
                " ctx_delegate_prunes=" + std::to_string(ctx_prof.delegate_prunes) +
                " ctx_tween_max_tracked=" + std::to_string(ctx_prof.tween_max_tracked) +
                " ctx_tween_prunes=" + std::to_string(ctx_prof.tween_prunes) +
                " panel_cache_hits=" + std::to_string(ctx_prof.panel_cache_hits) +
                " panel_cache_misses=" + std::to_string(ctx_prof.panel_cache_misses) +
                " ui_root_cache_hits=" + std::to_string(ctx_prof.ui_root_cache_hits) +
                " ui_root_cache_misses=" + std::to_string(ctx_prof.ui_root_cache_misses) +
                " factory_root_scans_skipped=" + std::to_string(ctx_prof.factory_root_scans_skipped) +
                " entity_layer_scans_skipped=" + std::to_string(ctx_prof.entity_layer_scans_skipped) +
                " char_entry_wall_ns=" + std::to_string(ctx_prof.character_entry_wall_ns) +
                " carto_draw_wall_ns=" + std::to_string(ctx_prof.cartography_draw_wall_ns) +
                " skin_apply_wall_ns=" + std::to_string(ctx_prof.skin_apply_wall_ns) +
                " skins_deferred=" + std::to_string(ctx_prof.skins_deferred) +
                " skins_drained=" + std::to_string(ctx_prof.skins_drained) +
                " skins_coalesced=" + std::to_string(ctx_prof.skins_coalesced) +
                " skins_flushed=" + std::to_string(ctx_prof.skins_flushed) +
                " lru_o1_hits=" + std::to_string(ctx_prof.lru_o1_hits) +
                " lru_o1_misses=" + std::to_string(ctx_prof.lru_o1_misses) +
                " camera_unified=" + std::to_string(secondary_bootstrap_->CameraUnifiedCount()) +
                " transition_unknown_owner=" + std::to_string(secondary_bootstrap_->InspectPopulation(0).transition_calls) +
                " world_roots_isolated=" + std::to_string(secondary_bootstrap_->WorldRootsIsolatedCount()) +
                " panel_events_scoped=" + std::to_string(secondary_bootstrap_->PanelEventsScopedCount()) +
                " panel_updates_scoped=" + std::to_string(secondary_bootstrap_->PanelUpdatesScopedCount()) +
                " cursor_resets_on_switch=" + std::to_string(secondary_bootstrap_->CursorResetsOnSwitchCount()) +
                " cursor_bg_blocked=" + std::to_string(secondary_bootstrap_->CursorBgMutationsBlockedCount()) +
                " hidden_panel_inputs_blocked=" + std::to_string(secondary_bootstrap_->HiddenPanelInputsBlockedCount()) +
                " window_title_suppressed=" + std::to_string(secondary_bootstrap_->WindowTitleSuppressedCount()) +
                " input_listeners_routed=" + std::to_string(input_rt.listeners_routed) +
                " input_listeners_switches=" + std::to_string(input_rt.listeners_context_switches) +
                " input_listeners_unmatched=" + std::to_string(input_rt.listeners_unmatched) +
                " input_asset_conflicts=" + std::to_string(input_rt.asset_shared_conflicts) +
                " relogin_wait_starts=" + std::to_string(relogin.wait_starts) +
                " relogin_grace_clamps=" + std::to_string(relogin.grace_clamps) +
                " relogin_timeouts=" + std::to_string(relogin.timeouts) +
                " relogin_auth_promoted=" + std::to_string(relogin.auth_promoted) +
                " relogin_empty_auth_outside_wait=" + std::to_string(relogin.empty_auth_outside_wait) +
                " relogin_console_resets_skipped=" + std::to_string(relogin.console_resets_skipped) +
                " audio_master_overrides=" + std::to_string(secondary_bootstrap_->AudioMasterOverridesCount()) +
                " audio_animated_sounds_routed=" + std::to_string(secondary_bootstrap_->AudioAnimatedSoundsRoutedCount()) +
                " audio_vfx_sounds_routed=" + std::to_string(secondary_bootstrap_->AudioVfxSoundsRoutedCount()) +
                " fight_input_checker_routed=" + std::to_string(secondary_bootstrap_->FightInputCheckerRoutedCount()) +
                " fight_input_checker_suppressed=" + std::to_string(secondary_bootstrap_->FightInputCheckerSuppressedCount()) +
                " options_neutral_skipped=" + std::to_string(opts_stats.neutral_saves_skipped) +
                " options_container_isolated=" + std::to_string(opts_stats.container_saves_isolated) +
                " options_global_syncs=" + std::to_string(opts_stats.global_option_syncs) +
                " options_tab_restored=" + std::to_string(opts_stats.options_tab_restored) +
                " options_shutdown_saves=" + std::to_string(opts_stats.shutdown_saves) +
                " options_backups_deferred=" + std::to_string(opts_stats.backups_deferred_while_active) +
                " anim_cleanups_guarded=" + std::to_string(ar_stats.cleanups_guarded) +
                " anim_protected=" + std::to_string(ar_stats.live_assets_protected) +
                " anim_released=" + std::to_string(ar_stats.deferred_assets_released) +
                " anim_deferred_now=" + std::to_string(secondary_bootstrap_->DeferredAnimatedAssetCount()) +
                " skins_pending=" + std::to_string(secondary_bootstrap_->PendingDeferredSkinsCount()) +
                " bg_ui_repaints_deferred=" + std::to_string(bg_ui_stats.repaints_deferred) +
                " bg_ui_updates_deferred=" + std::to_string(bg_ui_stats.updates_deferred) +
                " bg_ui_critical_bypasses=" + std::to_string(bg_ui_stats.critical_bypasses) +
                " bg_ui_periodic_refreshes=" + std::to_string(bg_ui_stats.periodic_refreshes));
        secondary_bootstrap_->UninstallHooks();
        secondary_bootstrap_.reset();
    }
    if (owned_audio_backend_) {
        const auto audio_stats = owned_audio_backend_->InspectStats();
        const auto audio_bal = presentation_ ? presentation_->Audio().Balance() : core::audio::AudioBalance{};
        LogLine("audio_fmod_shutdown secondary_inits_shared=" + std::to_string(audio_stats.secondary_inits_shared) +
                " releases_blocked=" + std::to_string(audio_stats.releases_blocked) +
                " music_intents=" + std::to_string(audio_stats.music_intents_recorded) +
                " ambience_intents=" + std::to_string(audio_stats.ambience_intents_recorded) +
                " host_tracks_started=" + std::to_string(audio_stats.host_tracks_started) +
                " host_tracks_stopped=" + std::to_string(audio_stats.host_tracks_stopped) +
                " neutral_music_dropped=" + std::to_string(audio_stats.neutral_music_dropped) +
                " one_shots_allowed=" + std::to_string(audio_stats.one_shots_allowed) +
                " one_shots_suppressed=" + std::to_string(audio_stats.one_shots_suppressed) +
                " one_shots_failed=" + std::to_string(audio_stats.one_shots_failed) +
                " cont_events_tracked=" + std::to_string(audio_stats.continuous_events_tracked) +
                " cont_events_paused=" + std::to_string(audio_stats.continuous_events_paused) +
                " cont_events_resumed=" + std::to_string(audio_stats.continuous_events_resumed) +
                " cont_events_pruned=" + std::to_string(audio_stats.continuous_events_pruned) +
                " cont_events_live=" + std::to_string(owned_audio_backend_->TrackedContinuousEventCount()) +
                " cont_events_stopped_close=" + std::to_string(audio_stats.continuous_events_stopped_on_close) +
                " listener_switches=" + std::to_string(audio_stats.listener_switches) +
                " multi_window_snaps_suppressed=" + std::to_string(audio_stats.multi_window_snapshots_suppressed) +
                " global_params_suppressed=" + std::to_string(audio_stats.global_params_suppressed) +
                " global_params_replayed=" + std::to_string(audio_stats.global_params_replayed) +
                " track_params_suppressed=" + std::to_string(audio_stats.track_params_suppressed) +
                " track_params_replayed=" + std::to_string(audio_stats.track_params_replayed) +
                " music_track_updates=" + std::to_string(audio_stats.music_track_updates) +
                " volume_applied=" + std::to_string(audio_stats.volume_calls_applied) +
                " volume_suppressed=" + std::to_string(audio_stats.volume_calls_suppressed) +
                " volume_suppressed_neutral=" + std::to_string(audio_stats.volume_calls_suppressed_neutral) +
                " volume_suppressed_bg=" + std::to_string(audio_stats.volume_calls_suppressed_bg) +
                " mute_suppressed=" + std::to_string(audio_stats.mute_calls_suppressed) +
                " mixer_replays=" + std::to_string(audio_stats.mixer_focus_replays) +
                " arbiter_balanced=" + (audio_bal.IsBalanced() ? "1" : "0") +
                " arbiter_suppressed_sfx=" + std::to_string(audio_bal.suppressed_background_sfx));
        if (presentation_) {
            presentation_->Audio().SetBackend(nullptr);
        }
        owned_audio_backend_->UninstallHooks();
        owned_audio_backend_.reset();
    }
    if (projection_backend_) {
        projection_backend_->UninstallRenderObserver();
        projection_backend_->DestroyNeutralLoadingOverlay(loading_overlay_);
        if (host_.surface.IsAllocated()) {
            projection_backend_->ReleaseCapturedPrimaryView(host_.surface);
        }
    }
    neutral_boot_started_ns_.reset();
    first_launch_wait_started_ns_.reset();
    first_view_attach_started_ns_.reset();
    startup_loading_.Reset();
    loading_presenter_.Reset();
    last_logged_loading_phase_.reset();
    loading_overlay_ = {};
    host_ = {};
    slots_[0] = {};
    suspended_view_.reset();
    if (lifecycle_backend_ && lifecycle_backend_->AreHooksInstalled()) {
        lifecycle_backend_->UninstallHooks();
    }
    LogLine("perf_compositor_update visible_ns=" + std::to_string(perf_.visible_update_ns) +
            " visible_calls=" + std::to_string(perf_.visible_update_calls) +
            " hidden_ns=" + std::to_string(perf_.hidden_update_ns) +
            " hidden_calls=" + std::to_string(perf_.hidden_update_calls) +
            " neutral_ns=" + std::to_string(perf_.neutral_update_ns) +
            " neutral_calls=" + std::to_string(perf_.neutral_update_calls));
    LogLine("perf_presentation frames=" + std::to_string(perf_.presentation_frames) +
            " total_ns=" + std::to_string(perf_.presentation_total_ns) +
            " layers_ns=" + std::to_string(perf_.presentation_layers_ns) +
            " hidden_roots_ns=" + std::to_string(perf_.presentation_hidden_roots_ns) +
            " camera_check_ns=" + std::to_string(perf_.presentation_camera_check_ns) +
            " spikes_total=" + std::to_string(perf_.spikes_total) +
            " spikes_logged=" + std::to_string(perf_.spikes_logged) +
            " max_spike_ns=" + std::to_string(perf_.max_spike_ns));
    for (std::size_t k = 0u; k < kMaxSlots; ++k) {
        const auto& h = perf_.frames_by_accounts[k];
        if (h.samples == 0u) continue;
        char buf[256]{};
        const double avg_ms = static_cast<double>(h.sum_ns) / (static_cast<double>(h.samples) * 1'000'000.0);
        const double max_ms = static_cast<double>(h.max_ns) / 1'000'000.0;
        const double rss_mb = static_cast<double>(h.max_rss_bytes) / (1024.0 * 1024.0);
        std::snprintf(
            buf, sizeof(buf),
            "perf_frames accounts=%zu samples=%llu avg_ms=%.2f p50_ms=%.1f p95_ms=%.1f p99_ms=%.1f "
            "overflow_ge_ms=%.0f overflow=%llu max_ms=%.2f max_rss_mb=%.1f stall_sampler=%d",
            k,
            static_cast<unsigned long long>(h.samples),
            avg_ms,
            h.PercentileMs(0.50),
            h.PercentileMs(0.95),
            h.PercentileMs(0.99),
            FrameTimeHistogram::kOverflowThresholdMs,
            static_cast<unsigned long long>(h.OverflowCount()),
            max_ms,
            rss_mb,
            stall_sampler_.IsRunning() ? 1 : 0);
        LogLine(buf);
    }
    LogShutdownMemorySummary();
    perf_.ui_memory_cleanup.Reset();
    perf_.runtime_tuning.Reset();
    perf_.unity_mem_probe.Release();
    LogLine("host=shutdown_complete");
}

}  // namespace single_window::experiments::host
