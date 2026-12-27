#include "Experiments/SingleWindowHost/SingleWindowLiveHost.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "Experiments/SingleWindowHost/HostCrashDiagnostics.h"
#include "Runtime/Bootstrap/Host/CompatibilityHostBuilder.h"

namespace single_window::experiments::host {

namespace {

bool HasExplicitProfilesRootOverride() noexcept {
#ifdef _WIN32
    wchar_t buf[4]{};
    return GetEnvironmentVariableW(L"SINGLE_WINDOW_PROFILES_ROOT", buf, 4u) > 0u;
#else
    return false;
#endif
}

adapters::compatibility::dofus::InstalledClientLoadRequest MakeInstalledProfileRequest(
    const std::filesystem::path& client_root,
    const std::filesystem::path& profiles_root) {
    adapters::compatibility::dofus::InstalledClientLoadRequest req{};
    req.client_root = client_root;
    req.profiles_root = profiles_root;
    req.required_mandatory_mask = core::diagnostics::kSessionControlCapabilitiesMask;
    // Allow build-time embedded RCDATA profile when no explicit env override is set
    // and no on-disk single-window-profiles directory exists alongside version.dll.
    if (!HasExplicitProfilesRootOverride()) {
        req.embedded_profile = adapters::compatibility::dofus::LoadEmbeddedProfileFromCurrentModule();
    }
    return req;
}

}  // namespace

bool SingleWindowLiveHost::CanStartNeutralHost(
    const std::filesystem::path& client_root,
    const std::filesystem::path& profiles_root) {
    adapters::compatibility::dofus::ProfileLoader loader{};
    const auto loaded = loader.LoadInstalledClientOnce(
        MakeInstalledProfileRequest(client_root, profiles_root));
    return loaded.Succeeded() &&
           bootstrap::host::SupportsNeutralSecondaryCompositor(*loaded.profile);
}

bool SingleWindowLiveHost::PreflightNeutralHost(
    const std::filesystem::path& client_root,
    const std::filesystem::path& profiles_root) {
    const auto loaded = profile_loader_.LoadInstalledClientOnce(
        MakeInstalledProfileRequest(client_root, profiles_root));
    return loaded.Succeeded() &&
           bootstrap::host::SupportsNeutralSecondaryCompositor(*loaded.profile);
}

bool SingleWindowLiveHost::InitializeAfterIl2CppInit(
    void* game_assembly_module,
    const std::filesystem::path& client_root,
    const std::filesystem::path& profiles_root,
    SingleWindowPipeServer* pipe_server) {
    owns_pipe_listener_ = false;
    return InitializeHost(game_assembly_module, client_root, profiles_root, pipe_server, nullptr);
}

bool SingleWindowLiveHost::InitializeNeutralAfterIl2CppInit(
    void* game_assembly_module,
    const std::filesystem::path& client_root,
    const std::filesystem::path& profiles_root,
    RequestExit request_exit,
    SingleWindowPipeServer* pipe_server,
    bool start_pipe_listener) {
    if (!request_exit || !game_assembly_module || IsActive() || main_thread_initialized_) return false;
    if (pipe_server != nullptr) {
        if (!pipe_server->IsRunning()) return false;
        owns_pipe_listener_ = false;
        return InitializeHost(game_assembly_module, client_root, profiles_root, pipe_server, request_exit);
    }
    if (!start_pipe_listener) {
        owns_pipe_listener_ = false;
        return InitializeHost(game_assembly_module, client_root, profiles_root, nullptr, request_exit);
    }
    owns_pipe_listener_ = true;
    return InitializeHost(game_assembly_module, client_root, profiles_root, &neutral_queue_, request_exit);
}

bool SingleWindowLiveHost::InitializeHost(
    void* game_assembly_module,
    const std::filesystem::path& client_root,
    const std::filesystem::path& profiles_root,
    SingleWindowPipeServer* pipe_server,
    RequestExit accountless_exit) {
    if (active_.load(std::memory_order_acquire) || game_assembly_module == nullptr) {
        return false;
    }

    accountless_exit_ = accountless_exit;
    game_assembly_module_ = game_assembly_module;
    client_root_ = client_root;
    profiles_root_ = profiles_root;
    pipe_server_ = pipe_server;
    log_path_.clear();
#ifdef _WIN32
    if (!diagnostics::CreateLogDirectory(client_root_.wstring(), diagnostics::kDiagnosticDirectory).empty()) {
        log_path_ = client_root_ / diagnostics::kDiagnosticDirectory / L"single-window-host.log";
    } else {
        wchar_t temporary[MAX_PATH + 1]{};
        const DWORD length = GetTempPathW(MAX_PATH + 1u, temporary);
        if (length > 0u && length < MAX_PATH + 1u &&
            !diagnostics::CreateLogDirectory(temporary, diagnostics::kDiagnosticDirectory).empty()) {
            log_path_ = std::filesystem::path(temporary) / diagnostics::kDiagnosticDirectory /
                        L"single-window-host.log";
        }
    }
#else
    {
        std::error_code ec;
        const auto log_dir = client_root_ / "shared-engine-logs";
        std::filesystem::create_directories(log_dir, ec);
        if (!ec) {
            log_path_ = log_dir / "single-window-host.log";
        }
    }
#endif

    LogLine(std::string(IsNeutral() ? "host=init_begin mode=neutral" : "host=init_begin mode=attached") +
            " shard=" + std::to_string(shard_index_) +
            " multi_session=" + (feature_config_.enable_multi_session ? "1" : "0") +
            " max_accounts=" + std::to_string(EffectiveMaxAccountsPerHost()) +
            " max_shards=" + std::to_string(feature_config_.max_host_shards) +
            " tuning=" + (feature_config_.enable_runtime_tuning ? "1" : "0") +
            " anim_pacing=" + (feature_config_.enable_animator2d_pacing ? "1" : "0") +
            " ui_mem=" + (feature_config_.enable_ui_memory_cleanup ? "1" : "0") +
            " lazy_ui=" + (feature_config_.enable_lazy_background_ui ? "1" : "0") +
            " shared_map_env=" + (feature_config_.enable_shared_map_environment ? "1" : "0"));

    const auto loaded = profile_loader_.LoadInstalledClientOnce(
        MakeInstalledProfileRequest(client_root_, profiles_root_));
    if (!loaded.Succeeded()) {
        LogLine("host=profile_rejected detail=" + loaded.detail);
        return false;
    }
    LogLine(std::string("host=profile_loaded source=") +
            (loaded.loaded_from_embedded ? "embedded" : "disk"));

    const auto& profile = *loaded.profile;
    profile_supports_secondary_compositor_ = core::diagnostics::HasCapability(
        profile.EffectiveCapabilitiesMask(),
        core::diagnostics::CapabilityId::SecondaryCompositorIsolation);
    if (profile_supports_secondary_compositor_) {
        secondary_targets_ = bootstrap::host::BuildSecondaryCompositorTargetSymbols(profile);
        audio_targets_ = bootstrap::host::BuildAudioTargetSymbols(profile);
        accounts_ui_targets_ = bootstrap::host::BuildAccountsUiTargetSymbols(profile);
    }
    if (IsNeutral() && !secondary_targets_.Complete()) {
        LogLine("host=neutral_isolation_unavailable");
        return false;
    }

    lifecycle_backend_ = std::make_unique<adapters::lifecycle::dofus::Il2CppLifecycleBackend>(
        game_assembly_module_,
        bootstrap::host::BuildLifecycleTargetSymbols(profile),
        [this](void* instance,
               bool is_game_compositor,
               bool main_thread_confirmed,
               core::diagnostics::MainThreadProofSource proof_source,
               const core::diagnostics::FrameObservationInput& obs) {
            OnCompositorPass(instance, is_game_compositor, main_thread_confirmed, proof_source, obs);
        },
        [this]() { OnClientQuit(); },
        [this]() { OnClientPostQuit(); });
    lifecycle_backend_->SetClientQuitOriginalFilter(
        [this](void* compositor_instance) { return ShouldRunOriginalClientQuit(compositor_instance); });

    const auto lc_res = lifecycle_backend_->ResolveSymbols();
    if (!lc_res.ok) {
        LogLine("host=lifecycle_resolve_failed detail=" + lc_res.detail);
        lifecycle_backend_.reset();
        return false;
    }

    session_backend_ = std::make_unique<adapters::sessions::dofus::Il2CppSessionBackend>(
        game_assembly_module_, bootstrap::host::BuildSessionTargetSymbols(profile));
    const auto sess_res = session_backend_->ResolveSymbols(true);
    if (!sess_res.ok) {
        LogLine("host=session_resolve_failed detail=" + sess_res.detail);
        session_backend_.reset();
        lifecycle_backend_.reset();
        return false;
    }

    if (IsNeutral() && owns_pipe_listener_) {
        const std::wstring shard_pipe =
            ResolveShardPipeName(ResolveDefaultPipeName(), shard_index_);
        if (!neutral_queue_.StartListening(shard_pipe.c_str())) {
            LogLine("host=neutral_listener_unavailable");
            return false;
        }
    }
    RefreshOccupiedAccountSlots();
    if (pipe_server_ != nullptr) {
        pipe_server_->SetCapacityCheck([this](std::size_t pending_pipe_count) {
            const std::size_t used =
                occupied_account_slots_.load(std::memory_order_acquire) +
                PendingExternalLaunchCount() +
                pending_pipe_count;
            return used < EffectiveMaxAccountsPerHost();
        });
    }
    {
        std::lock_guard<std::mutex> lock(external_launches_mutex_);
        external_launches_sealed_ = false;
    }
    exit_requested_ = false;
    shutdown_begun_.store(false, std::memory_order_release);
    shutdown_completed_.store(false, std::memory_order_release);
    active_.store(true, std::memory_order_release);
    if (!lifecycle_backend_->InstallHooks()) {
        active_.store(false, std::memory_order_release);
        SealLaunchAdmissions(false);
        if (pipe_server_ != nullptr) {
            pipe_server_->SetCapacityCheck({});
        }
        if (IsNeutral() && owns_pipe_listener_) neutral_queue_.Stop();
        LogLine("host=detour_install_failed");
        session_backend_.reset();
        lifecycle_backend_.reset();
        return false;
    }

    // Neutralize managed Sentry before Unity's BeforeSceneLoad phase.
    const auto sentry_res =
        adapters::lifecycle::dofus::NeutralizeManagedSentry(game_assembly_module_);
    const std::string sentry_line =
        std::string("sentry=") +
        adapters::lifecycle::dofus::SentryNeutralizationStatusName(sentry_res.status) +
        " methods=" + std::to_string(sentry_res.methods_neutralized) +
        " native_loaded=" + (sentry_res.native_sentry_loaded ? "1" : "0");
    LogLine(sentry_line);
#ifdef _WIN32
    diagnostics::WriteSessionDiagnosticLine(sentry_line.c_str());
#endif

    LogLine("host=ready version=" + std::string(profile.ClientVersion()) +
            " engine=" + std::string(profile.EngineVersion()));
    return true;
}

}  // namespace single_window::experiments::host
