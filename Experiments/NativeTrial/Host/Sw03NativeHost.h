#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "Runtime/Adapters/Compatibility/Dofus/CompatibilityProfile.h"
#include "Runtime/Adapters/Compatibility/Dofus/ProfileLoader.h"
#include "Runtime/Adapters/Lifecycle/Dofus/HostBoundary.h"
#include "Runtime/Adapters/Lifecycle/Dofus/Il2CppLifecycleBackend.h"
#include "Runtime/Adapters/Metrics/Windows/ProcessCounters.h"
#include "Runtime/Adapters/Presentation/Unity/UnityViewProjection.h"
#include "Runtime/Adapters/Sessions/Dofus/Il2CppSessionBackend.h"
#include "Runtime/Adapters/Sessions/Dofus/SessionController.h"
#include "Runtime/Adapters/Sessions/Dofus/SessionEndpoint.h"
#include "Runtime/Bootstrap/Host/HostComposition.h"
#include "Runtime/Bootstrap/Host/HostLifetime.h"
#include "Runtime/Core/Diagnostics/CapabilityContract.h"

namespace single_window::bootstrap::host {

class Sw03NativeHost;

enum class Sw03AttachMode : std::uint8_t {
    // Observes live Unity frames and existing GameCompositor handles without claiming
    // SessionFactory or SessionTeardown control.
    ObservationOnly = 0,
    // Embedded host only. The trial DLL cannot supply a session owner.
    FullSessionControl = 1,
    // Opt-in live C2 single-session trial: initializes DofusSessionController on the
    // Unity main thread, delegates the live discovered session, and runs the chosen action.
    C2LiveProbe = 2,
};

enum class C2LiveProbeAction : std::uint8_t {
    None = 0,
    // Roots all 9 live objects, opens/publishes session, runs SaveAllOptionsManager(false),
    // and cleanly unroots without disconnecting the character's network transport.
    VerifySaveOnly = 1,
    // Full C2 teardown: runs SaveAllOptionsManager(false) + DisconnectAsync(), polls
    // IsTransportConnected until physical closure, and verifies Unity stays alive.
    FullCloseAndDrain = 2,
    // Runs only the non-destructive Unity single-window projection probe (primary
    // Camera/UIDocument/Scene inspection + isolated secondary Scene/Camera/UIDocument
    // creation with zero RenderTexture + clean unload on detach).
    VerifyProjectionOnly = 3,
};

struct UnityProjectionProbeReport {
    bool enabled = false;
    bool resolved = false;
    adapters::presentation::unity::SceneIsolationBackendKind scene_isolation_backend =
        adapters::presentation::unity::SceneIsolationBackendKind::Unavailable;
    bool primary_view_found = false;
    std::int32_t primary_width = 0;
    std::int32_t primary_height = 0;
    bool primary_zero_render_texture = false;
    bool isolated_scene_created = false;
    bool distinct_physics_scene = false;
    bool camera_moved_to_scene = false;
    bool ui_moved_to_scene = false;
    bool secondary_zero_render_texture = false;
    bool initial_hidden_verified = false;
    bool visibility_roundtrip_verified = false;
    bool objects_destroy_requested = false;
    bool gc_handles_released = false;
    bool scene_unload_requested = false;
    bool scene_unload_observed_complete = false;
    std::string detail{};
};

struct C2LiveProbeReport {
    bool enabled = false;
    C2LiveProbeAction action = C2LiveProbeAction::None;
    bool control_bindings_resolved = false;
    bool discovery_bindings_resolved = false;
    std::optional<adapters::sessions::dofus::SessionDiscoveryStatus> discovery_status{};
    bool session_discovered = false;
    std::optional<bool> transport_connected_before{};
    std::optional<bool> transport_connected_after{};
    bool session_staged = false;
    bool session_published = false;
    bool close_initiated = false;
    bool save_options_succeeded = false;
    bool physically_closed = false;
    bool can_complete_shutdown = false;
    std::uint64_t frames_to_drain_disconnect = 0;
    std::uint64_t host_frames_after_close = 0;
    std::string detail{};
};

struct Sw03AttachConfig {
    void* game_assembly_module = nullptr;
    std::filesystem::path profiles_root{};
    adapters::compatibility::dofus::ClientFingerprint observed{};
    // Optional path to write an anonymous diagnostic summary JSON on Detach/Quit.
    std::filesystem::path summary_output_path{};
    bool enable_process_counters = true;
    Sw03AttachMode mode = Sw03AttachMode::ObservationOnly;
    C2LiveProbeAction c2_probe_action = C2LiveProbeAction::None;
    adapters::sessions::dofus::DofusSessionHooks session_operations{};
    adapters::sessions::dofus::ResolveOwnedObjects resolve_owned_objects{};
    // When true, Attach() validates the profile, resolves IL2CPP targets, and installs
    // detours immediately, while deferring HostBoundary/HostLifetime creation to the first
    // live Compositor.Update pass so owner_thread_id_ matches the engine thread.
    bool defer_host_init_to_engine_thread = false;
    // Initial observation warmup skipped before forwarding frames into FrameBoundaryTracker.
    std::uint32_t warmup_seconds = 0;
    // Optional non-blocking stop predicate polled periodically on the engine thread.
    std::function<bool()> should_stop_callback{};
    // Optional notification invoked once engine-thread teardown and summary write finish.
    std::function<void()> on_detached_callback{};
    // Optional engine-thread poll invoked in FullSessionControl mode (for example,
    // DofusSessionController::PollPendingReleases) to advance async C2 teardowns.
    std::function<void(Sw03NativeHost&)> on_engine_tick_control{};
    // Optional engine-thread callback fired once per live compositor when read-only
    // 9-object discovery succeeds and passes SessionObjectBindings::Matches.
    std::function<void(const adapters::sessions::dofus::OwnedSessionObjects&)> on_session_discovered{};
};

struct Sw03RuntimeSnapshot {
    bool attached = false;
    bool runtime_playability_verified = false;
    bool session_control_supported = false;
    core::diagnostics::MainThreadIdentityStatus main_thread_identity_status =
        core::diagnostics::MainThreadIdentityStatus::Unverified;
    core::diagnostics::MainThreadProofSource main_thread_proof_source =
        core::diagnostics::MainThreadProofSource::None;
    std::uint32_t available_capabilities_mask = 0;
    std::uint32_t unavailable_optional_mask = 0;
    std::uint64_t logical_frames = 0;
    std::uint64_t compositor_passes = 0;
    std::uint64_t sequence_gaps = 0;
    std::uint64_t dropped_records = 0;
    std::uint64_t dropped_wall_durations = 0;
    std::uint64_t dropped_cpu_durations = 0;
    std::uint64_t cpu_clock_anomalies = 0;
    std::uint64_t sessions_opened = 0;
    std::uint64_t sessions_closed = 0;
    std::uint64_t observed_compositors_seen = 0;
    std::uint64_t discovered_complete_sessions_seen = 0;
    std::optional<std::uint32_t> last_process_count{};
    std::optional<std::uint32_t> last_window_count{};
    std::optional<std::uint32_t> last_hidden_window_count{};
    std::optional<std::uint32_t> last_unity_instance_count{};
    std::optional<std::uint32_t> last_visible_view_count{};
    std::optional<std::uint32_t> last_scheduled_render_count{};
};

// Symbol projections live centrally in Runtime/Bootstrap/Host/CompatibilityHostBuilder.h.

std::string BuildSw03AnonymousSummary(
    const HostComposition& composition,
    const core::diagnostics::CapabilityCheckResult& readiness,
    std::uint64_t observed_compositors,
    std::uint64_t discovered_complete_sessions = 0,
    const C2LiveProbeReport* c2_probe = nullptr,
    const UnityProjectionProbeReport* projection_probe = nullptr);

// Concrete SW-03 Bootstrap host wiring Compatibility/Dofus, Lifecycle/Dofus,
// Sessions/Dofus, and optional Metrics/Windows into a single host incarnation.
class Sw03NativeHost {
public:
    Sw03NativeHost() = default;
    ~Sw03NativeHost();

    Sw03NativeHost(const Sw03NativeHost&) = delete;
    Sw03NativeHost& operator=(const Sw03NativeHost&) = delete;

    // Loads external profile once, resolves live IL2CPP targets on game_assembly_module,
    // starts HostLifetime, and installs reversible x64 detours only if every check passes.
    core::diagnostics::CapabilityCheckResult Attach(const Sw03AttachConfig& config);

    // Embedded operations are owner-thread only. The owner retains this host
    // through all pending releases and detaches only after drainage.
    core::diagnostics::SessionEndpointOpenResult OpenSession(core::sessions::OwnerTag owner);
    core::sessions::CloseStatus CloseSession(core::sessions::SessionKey key);
    core::sessions::TransitionStatus FinishRelease(
        core::sessions::SessionKey key, core::sessions::ObligationId obligation, bool succeeded);
    core::sessions::TransitionStatus RetryFailedRelease(
        core::sessions::SessionKey key, core::sessions::ObligationId obligation);

    // Requests an asynchronous engine-thread detach without blocking the caller.
    void RequestDetach() noexcept { detach_requested_.store(true, std::memory_order_release); }
    bool IsDetached() const noexcept { return !attached_.load(std::memory_order_acquire); }

    // Idempotently closes observed sessions, releases counters, uninstalls detours,
    // and writes the optional anonymous diagnostic summary.
    void Detach();

    bool IsAttached() const noexcept { return attached_.load(std::memory_order_acquire); }
    Sw03RuntimeSnapshot Snapshot() const noexcept;

private:
    bool InitializeHostOnEngineThread(std::uint64_t now_ns, const Sw03AttachConfig* control = nullptr);
    void CompleteEngineThreadTeardown();
    void OnCompositorPass(
        void* compositor_instance,
        bool is_game_compositor,
        bool main_thread_confirmed,
        core::diagnostics::MainThreadProofSource proof_source,
        const core::diagnostics::FrameObservationInput& input);
    void OnClientQuit();
    void WriteAnonymousSummaryIfConfigured();

    core::sessions::HostIncarnationSequence host_incarnations_{};
    adapters::compatibility::dofus::ProfileLoader profile_loader_{};
    std::filesystem::path summary_output_path_{};
    bool enable_process_counters_ = true;
    std::uint64_t warmup_duration_ns_ = 0;
    std::optional<std::uint64_t> warmup_start_ns_{};
    std::uint64_t engine_pass_counter_ = 0;
    std::function<bool()> should_stop_callback_{};
    std::function<void()> on_detached_callback_{};
    std::function<void(Sw03NativeHost&)> on_engine_tick_control_{};
    std::function<void(const adapters::sessions::dofus::OwnedSessionObjects&)> on_session_discovered_{};

    adapters::compatibility::dofus::ProfileLoadResult deferred_profile_load_{};
    std::uint32_t deferred_lc_caps_mask_ = 0;
    std::uint32_t deferred_sess_caps_mask_ = 0;
    std::uint32_t required_mask_ = 0;

    void InitializeC2ProbeOnEngineThread();
    void StepC2ProbeOnEngineThread(void* compositor_instance, bool is_game_compositor);
    void StepUnityProjectionProbeOnEngineThread();
    void TeardownUnityProjectionProbeOnEngineThread();

    void* game_assembly_module_ = nullptr;
    std::unique_ptr<adapters::lifecycle::dofus::Il2CppLifecycleBackend> lifecycle_backend_{};
    std::unique_ptr<adapters::sessions::dofus::Il2CppSessionBackend> session_backend_{};
    std::unique_ptr<adapters::sessions::dofus::DofusSessionController> c2_probe_controller_{};
    std::unique_ptr<adapters::presentation::unity::UnityViewProjectionBackend> unity_projection_backend_{};
    adapters::presentation::unity::ExplicitUnityView probe_primary_view_{};
    adapters::presentation::unity::ExplicitUnityView probe_isolated_view_{};
    adapters::presentation::unity::SceneTeardownStatus probe_teardown_status_{};
    UnityProjectionProbeReport projection_probe_report_{};
    bool projection_probe_attempted_ = false;
    std::unique_ptr<adapters::lifecycle::dofus::HostBoundary> host_boundary_{};
    std::unique_ptr<adapters::sessions::dofus::SessionEndpoint> session_endpoint_{};
    std::unique_ptr<adapters::metrics::windows::ProcessCounters> process_counters_{};
    std::unique_ptr<HostComposition> composition_{};
    std::unique_ptr<HostLifetime> lifetime_{};

    mutable std::mutex state_mutex_{};
    std::atomic<bool> attached_{false};
    std::atomic<bool> engine_host_ready_{false};
    std::atomic<bool> detach_requested_{false};
    std::atomic<bool> engine_teardown_completed_{false};
    bool deferred_mode_ = false;
    bool control_mode_ = false;
    bool c2_probe_mode_ = false;
    C2LiveProbeAction c2_probe_action_ = C2LiveProbeAction::None;
    C2LiveProbeReport c2_probe_report_{};
    core::sessions::SessionKey c2_probe_session_key_{};
    void* c2_probe_transport_ptr_ = nullptr;
    std::uint64_t c2_probe_close_start_pass_ = 0;
    bool draining_sessions_ = false;
    bool summary_written_ = false;
};

}  // namespace single_window::bootstrap::host
