#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "Experiments/SingleWindowHost/MainThreadStallSampler.h"
#include "Experiments/SingleWindowHost/SingleWindowPipe.h"
#include "Runtime/Adapters/Audio/Fmod/AudioManagerFmodBackend.h"
#include "Runtime/Adapters/Compatibility/Dofus/ProfileLoader.h"
#include "Runtime/Adapters/Events/Dofus/EventSource.h"
#include "Runtime/Adapters/Lifecycle/Dofus/ClientSafetyGuards.h"
#include "Runtime/Adapters/Lifecycle/Dofus/Il2CppLifecycleBackend.h"
#include "Runtime/Adapters/Lifecycle/Dofus/Il2CppRuntimeBridge.h"
#include "Runtime/Adapters/Lifecycle/Dofus/UnityRuntimeTuningAdapter.h"
#include "Runtime/Adapters/Presentation/Dofus/DofusAccountsUiAdapter.h"
#include "Runtime/Adapters/Presentation/Dofus/PortraitAssetProvider.h"
#include "Runtime/Adapters/Presentation/Unity/UnityViewProjection.h"
#include "Runtime/Adapters/Sessions/Dofus/Animator2DPacingAdapter.h"
#include "Runtime/Adapters/Sessions/Dofus/Il2CppSessionBackend.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"
#include "Runtime/Adapters/Sessions/Dofus/UiMemoryCleanupAdapter.h"
#include "Runtime/Adapters/Sessions/Dofus/ZaapBootstrap.h"
#include "Runtime/Adapters/Worlds/Dofus/SequenceReader.h"
#include "Runtime/Adapters/Worlds/Dofus/WorldReader.h"
#include "Runtime/Bootstrap/Host/HostComposition.h"
#include "Runtime/Bootstrap/Host/HostLifetime.h"
#include "Runtime/Bootstrap/Presentation/PresentationComposition.h"
#include "Runtime/Core/Audio/AudioPolicy.h"
#include "Runtime/Core/Sessions/HostFeatureConfig.h"
#include "Runtime/Core/Sessions/SessionSlotPolicy.h"
#include "Runtime/Presentation/Tabs/TabStrip.h"
#include "Runtime/Presentation/Viewport/SceneSweepSchedule.h"
#include "Runtime/Presentation/Viewport/StartupLoadingPresenter.h"
#include "Runtime/Presentation/Viewport/StartupLoadingState.h"

namespace single_window::experiments::host {

// A switchable view may still be on the login screen. Session discovery alone
// does not prove that a character is playable or that its map is current.
class SingleWindowLiveHost final : public bootstrap::presentation::ISessionViewProjector {
public:
    static constexpr std::size_t kMaxSlots =
        adapters::sessions::dofus::SecondaryCompositorBootstrap::kMaxSlots;
    static constexpr std::uint64_t kNeutralStartupTimeoutNs = 30'000'000'000ull;
    static constexpr std::uint64_t kFirstViewRenderTimeoutNs = 30'000'000'000ull;
    static constexpr std::uint64_t kFirstAccountLoadingTimeoutNs = 60'000'000'000ull;
    static constexpr std::uint64_t kZaapLinkTimeoutNs = 10'000'000'000ull;
    static constexpr std::uint64_t kCompositorBootTimeoutNs = 60'000'000'000ull;
    static constexpr std::uint64_t kDisconnectRetryNs = 1'000'000'000ull;
    static constexpr std::uint64_t kDisconnectQuarantineNs = 5'000'000'000ull;
    static constexpr std::uint64_t kPerfHeartbeatIntervalNs = 300'000'000'000ull;
    static constexpr std::uint64_t kDeferredAssetPurgeIntervalNs = 60'000'000'000ull;
    // Supplied by an accountless entry point. The callback requests a normal
    // application exit on the main thread, never a forced process termination.
    using RequestExit = void (*)() noexcept;
    using NeutralAuthVerifier = bool (*)() noexcept;
    using NeutralReadyCallback = void (*)() noexcept;

    struct ExternalHostObserver {
        void (*on_main_thread_ready)(void* game_assembly, void* user_data) noexcept = nullptr;
        void (*on_logical_frame)(void* user_data) noexcept = nullptr;
        void (*on_slot_closed)(std::size_t slot_index, void* user_data) noexcept = nullptr;
        void (*on_shutdown)(void* user_data) noexcept = nullptr;
        void* user_data = nullptr;
    };

    // The optional audio provider must outlive the host.
    explicit SingleWindowLiveHost(core::audio::IAudioBackend* audio_backend = nullptr) noexcept
        : audio_backend_(audio_backend) {}
    ~SingleWindowLiveHost() override;

    SingleWindowLiveHost(const SingleWindowLiveHost&) = delete;
    SingleWindowLiveHost& operator=(const SingleWindowLiveHost&) = delete;

    // Pre-flight check before modifying launcher environment or claiming neutral host role.
    static bool CanStartNeutralHost(
        const std::filesystem::path& client_root,
        const std::filesystem::path& profiles_root);

    // Instance pre-flight that loads and caches the startup compatibility profile once
    // on this host so InitializeNeutralAfterIl2CppInit reuses it with zero extra disk reads.
    bool PreflightNeutralHost(
        const std::filesystem::path& client_root,
        const std::filesystem::path& profiles_root);

    // Optional provider-agnostic selection and close triggers (e.g., Win32DiagnosticHotkeys or UI tabs).
    void SetSelectionTrigger(bootstrap::presentation::ISessionSelectionTrigger* trigger) noexcept {
        selection_trigger_ = trigger;
    }
    void SetCloseTrigger(bootstrap::presentation::ISessionCloseTrigger* trigger) noexcept {
        close_trigger_ = trigger;
    }
    void SetNeutralAuthVerifier(NeutralAuthVerifier verifier) noexcept {
        neutral_auth_verifier_ = verifier;
    }
    void SetOnNeutralReady(NeutralReadyCallback callback) noexcept {
        on_neutral_ready_ = callback;
    }
    void SetExternalObserver(ExternalHostObserver observer) noexcept {
        external_observer_ = observer;
    }
    void SetFeatureConfig(core::sessions::HostFeatureConfig config) noexcept {
        config.max_accounts_per_host =
            core::sessions::ClampMaxAccountsPerHost(config.max_accounts_per_host);
        config.max_host_shards =
            core::sessions::ClampMaxHostShards(config.max_host_shards);
        feature_config_ = config;
    }
    const core::sessions::HostFeatureConfig& FeatureConfig() const noexcept {
        return feature_config_;
    }
    void SetShardIndex(std::size_t shard_index) noexcept {
        shard_index_ = shard_index;
    }
    std::size_t ShardIndex() const noexcept { return shard_index_; }
    std::size_t ActiveHostedAccountCount() const noexcept {
        return occupied_account_slots_.load(std::memory_order_acquire);
    }

    // Enqueues an externally supplied account launch (optional explicit slot 1..kMaxSlots-1).
    bool EnqueueExternalLaunch(
        adapters::sessions::dofus::ZaapLaunchParams params,
        std::size_t preferred_slot = 0u);
    std::size_t PendingExternalLaunchCount() const;
    bool RequestCloseSlot(std::size_t slot_index) noexcept;
    std::size_t ActiveContextSlot() const noexcept;
    std::size_t VisibleSlot() const noexcept;
    void* SlotEventBus(std::size_t slot_index) const noexcept;
    void* NeutralEventBus() const noexcept;

    // Lookup for switchable sessions backed by a live running GameCompositor
    // (returns nullopt for Empty/ZaapLinking/TechnicalViewStaged/CompositorBooting).
    std::optional<core::sessions::SessionKey> SwitchableSessionAtSlot(std::size_t slot_index) const noexcept;
    std::optional<core::sessions::SessionKey> ActiveSessionKey() const noexcept;
    presentation::viewport::StartupLoadingPhase LoadingPhase() const noexcept {
        return startup_loading_.Phase();
    }

    bool InitializeAfterIl2CppInit(
        void* game_assembly_module,
        const std::filesystem::path& client_root,
        const std::filesystem::path& profiles_root,
        SingleWindowPipeServer* pipe_server);

    // Called only by an entry point that started the client without a player.
    // If pipe_server is provided and already running, adopts it instead of binding a second listener.
    bool InitializeNeutralAfterIl2CppInit(
        void* game_assembly_module,
        const std::filesystem::path& client_root,
        const std::filesystem::path& profiles_root,
        RequestExit request_exit,
        SingleWindowPipeServer* pipe_server = nullptr,
        bool start_pipe_listener = true);
    bool RequestAccountClose(core::sessions::SessionKey key) noexcept;
    bool RequestNormalApplicationQuit() const noexcept;

    // ISessionViewProjector: explicitly toggles the owned session's GC-pinned Camera and
    // UIDocument (including Account 1) and returns true only on confirmed readback.
    bool SetSessionViewVisible(core::sessions::SessionKey key, bool visible) override;

    void Shutdown();
    bool IsActive() const noexcept { return active_.load(std::memory_order_acquire); }

    // Experimental stall stack sampler is strictly opt-in (OFF by default).
    void SetStallSamplerEnabled(bool enabled) noexcept { stall_sampler_enabled_ = enabled; }
    bool IsStallSamplerEnabled() const noexcept { return stall_sampler_enabled_; }
    bool IsStallSamplerRunning() const noexcept { return stall_sampler_.IsRunning(); }

private:
    friend struct HostLifetimeTest;
    enum class SlotPhase : std::uint8_t {
        Empty = 0,
        ZaapLinking = 1,
        // The view is allocated but not yet selectable.
        TechnicalViewStaged = 2,
        // Secondary GameCompositor instantiated inside isolated context; Compose() in progress.
        CompositorBooting = 3,
        // Secondary GameCompositor isRunning == true with distinct EventBus & ServiceRegistry
        // (live UI / auth / character selection; switchable via SessionPresentationCoordinator).
        CompositorRunning = 4,
        // Full 9-object live game session verified (distinct connection/transport/channel/options).
        SessionObserved = 5,
        // Graceful options save & async DisconnectAsync in flight before destroying compositor/scene.
        Disconnecting = 6,
        // Disconnect could not be confirmed within the grace deadline; slot is quarantined
        // (never silently recycled or torn down while transport state remains unconfirmed)
        // and continues polling until the transport disconnects or the host exits.
        DisconnectFailed = 7,
    };

    struct HostedSlot {
        LaunchConnection launch_connection{};
        bool close_requested = false;
        adapters::sessions::dofus::ObservedCompositorSession identity{};
        SlotPhase phase = SlotPhase::Empty;
        core::sessions::SessionKey session_key{};
        adapters::events::dofus::ProducerSubscription close_subscription{};
        adapters::worlds::dofus::WorldSourceBinding world_binding{};
        adapters::worlds::dofus::SequencerBinding sequencer_binding{};
        std::uint64_t next_close_sequence = 1u;
        adapters::sessions::dofus::SecondaryZaapLink zaap_link{};
        adapters::presentation::unity::ExplicitUnityView unity_view{};
        adapters::presentation::unity::SceneTeardownStatus teardown_status{};
        std::shared_ptr<const void> disconnect_lease{};
        void* disconnect_transport = nullptr;
        bool RetainDisconnectTransport(
            const adapters::sessions::dofus::SessionControlBindings& control,
            const adapters::sessions::dofus::OwnedSessionObjects& objects) {
            disconnect_transport = nullptr;
            disconnect_lease = control.CreateRootedLease(objects);
            if (!disconnect_lease) return false;
            disconnect_transport = objects.transport;
            return true;
        }
        std::uint64_t disconnect_started_logical_frame = 0u;
        std::uint64_t disconnect_started_ns = 0u;
        bool disconnect_retry_sent = false;
        bool was_session_observed = false;
        bool first_map_logged = false;
        std::optional<std::uint64_t> render_probe_frame{};
        unsigned render_probe_remaining = 0;
        std::uint64_t next_ui_sample = 0;
        adapters::sessions::dofus::SecondaryCompositorBootstrap::UiAttachment previous_ui{};
        bool visibility_sync_failed = false;
        std::uint64_t phase_started_ns = 0u;
        std::uint64_t phase_started_logical_frame = 0u;
    };

    // The client owns this surface. A trial account can borrow it without owning its lifetime.
    struct TechnicalHost {
        adapters::presentation::unity::ExplicitUnityView surface{};
        adapters::sessions::dofus::ObservedCompositorSession identity{};

        bool Ready() const noexcept {
            return surface.HasExplicitHandles() && identity.compositor_handle &&
                   identity.event_bus_handle && identity.mutable_registry_handle;
        }
        bool IsDistinct(std::uint64_t compositor, std::uint64_t bus, std::uint64_t registry) const noexcept {
            return Ready() && compositor && bus && registry && compositor != identity.compositor_handle &&
                   bus != identity.event_bus_handle && registry != identity.mutable_registry_handle;
        }
    };
    presentation::viewport::StartupLoadingTracker startup_loading_{};
    presentation::viewport::StartupLoadingPresenter loading_presenter_{};
    adapters::presentation::unity::NeutralLoadingOverlay loading_overlay_{};
    TechnicalHost host_{};
    SingleWindowPipeServer neutral_queue_{};
    bool owns_pipe_listener_ = false;
    bool InitializeHost(void* game_assembly_module, const std::filesystem::path& client_root,
                        const std::filesystem::path& profiles_root, SingleWindowPipeServer* pipe_server,
                        RequestExit accountless_exit);
    bool HasUniqueIdentity(std::size_t index,
        const adapters::sessions::dofus::ObservedCompositorSession& candidate) const noexcept;
    RequestExit accountless_exit_ = nullptr;
    NeutralAuthVerifier neutral_auth_verifier_ = nullptr;
    NeutralReadyCallback on_neutral_ready_ = nullptr;
    ExternalHostObserver external_observer_{};
    struct ExternalLaunchEntry {
        std::size_t preferred_slot = 0u;
        adapters::sessions::dofus::ZaapLaunchParams params{};
    };
    mutable std::mutex external_launches_mutex_{};
    std::deque<ExternalLaunchEntry> external_launches_{};
    bool external_launches_sealed_ = false;
    bool SealLaunchAdmissions(bool require_idle);
    bool BeginNeutralExit(bool require_idle);
    bool IsNeutral() const noexcept { return accountless_exit_ != nullptr; }
    bool received_launch_ = false;
    bool exit_requested_ = false;
    std::optional<std::uint64_t> neutral_boot_started_ns_{};
    std::optional<std::uint64_t> first_launch_wait_started_ns_{};
    std::optional<std::uint64_t> first_view_attach_started_ns_{};
    core::sessions::IdleExitGraceTracker idle_exit_grace_{};
    static constexpr core::sessions::AccountSlotPhase ToCoreSlotPhase(SlotPhase p) noexcept {
        return static_cast<core::sessions::AccountSlotPhase>(static_cast<std::uint8_t>(p));
    }
    bool IsIdleAfterLastAccount(std::uint64_t now_ns, bool queued) noexcept;
    void TickNeutralHost(std::uint64_t now_ns);
    void SelectAvailableAccount(std::uint64_t now_ns);
    void CaptureNeutralHost(void* compositor_instance);
    void EnsureEarlyNeutralLoadingOverlay(std::uint64_t now_ns);
    bool IsClosingLastAccount() const noexcept;
    void UpdateLoadingFeedback(std::uint64_t now_ns = 0u);
    std::size_t AccountNumber(std::size_t index) const noexcept {
        return IsNeutral() ? index : index + 1u;
    }
    std::optional<adapters::sessions::dofus::SessionDiscoveryStatus> last_startup_status_{};
    std::optional<presentation::viewport::StartupLoadingPhase> last_logged_loading_phase_{};
    auto& ViewAt(std::size_t index) noexcept {
        return index == 0 ? host_.surface : slots_[index].unity_view;
    }
    bool PublishAccount(std::size_t index);
    void CloseAccount(std::size_t index);

    void OnCompositorPass(
        void* compositor_instance,
        bool is_game_compositor,
        bool main_thread_confirmed,
        core::diagnostics::MainThreadProofSource proof_source,
        const core::diagnostics::FrameObservationInput& input);
    void OnClientQuit();
    void OnClientPostQuit();
    bool ShouldRunOriginalClientQuit(void* compositor_instance) const noexcept;
    void BeginShutdownBeforeClientQuit();
    void CompleteShutdownAfterClientQuit();
    void InitializeOnMainThread();
    void InitializeHostComposition(core::sessions::HostIncarnation incarnation);
    static constexpr core::events::SourceId kCloseEventSource{1u};
    static constexpr std::uint64_t kMailboxCloseRequestTag = 0x434C4F53u;  // "CLOS"
    bool HandleMailboxEnvelope(const core::events::EventEnvelope& envelope);
    core::sessions::SessionRegistry* Registry() noexcept {
        return host_composition_ ? &host_composition_->Registry() : nullptr;
    }
    const core::sessions::SessionRegistry* Registry() const noexcept {
        return host_composition_ ? &host_composition_->Registry() : nullptr;
    }
    void CapturePrimarySession(void* compositor_instance, std::uint64_t now_ns);
    bool RegisterView(core::sessions::SessionKey key, const adapters::presentation::unity::ExplicitUnityView& view);
    void UpdatePresentation(const core::diagnostics::FrameObservationInput& input);
    void RunPeriodicMaintenance(std::uint64_t now_ns, std::size_t live_accounts);
    void EmitPerfHeartbeat(std::uint64_t now_ns, std::size_t live_accounts);
    void LogShutdownMemorySummary();
    void TickAccountsUi(const core::diagnostics::FrameObservationInput& input);
    std::size_t SyncAccountTabs();
    void ShutdownAccountsUi(std::uint64_t now_ns = 0u) noexcept;
    bool CheckCameraIsolation();
    void ProcessIncomingLaunches(std::uint64_t now_ns = 0u);
    void AdvanceSecondarySlots(std::uint64_t now_ns = 0u);
    void BeginGracefulSlotClose(std::size_t slot_index, std::uint64_t now_ns = 0u);
    void PollSlotDisconnect(std::size_t slot_index, std::uint64_t now_ns = 0u);
    void TeardownSecondarySlot(std::size_t slot_index);
    void RefreshOccupiedAccountSlots() noexcept;
    std::size_t EffectiveMaxAccountsPerHost() const noexcept;
    static std::uintptr_t EnterUpdateContextBridge(void* compositor_instance, void* user_data) noexcept;
    static void LeaveUpdateContextBridge(std::uintptr_t token, void* user_data) noexcept;
    static void BeginCameraRenderingBridge(void* camera, void* user_data) noexcept;
    static std::size_t ResolveAudioActiveSlotBridge(void* user_data) noexcept;
    static bool IsAudioNeutralHostBridge(void* user_data) noexcept;
    static core::audio::AudioArbiter* GetAudioArbiterBridge(void* user_data) noexcept;
    void LogLine(const std::string& message);

    void* game_assembly_module_ = nullptr;
    std::filesystem::path client_root_{};
    std::filesystem::path profiles_root_{};
    std::filesystem::path log_path_{};
    SingleWindowPipeServer* pipe_server_ = nullptr;
    bootstrap::presentation::ISessionSelectionTrigger* selection_trigger_ = nullptr;
    bootstrap::presentation::ISessionCloseTrigger* close_trigger_ = nullptr;

    adapters::compatibility::dofus::ProfileLoader profile_loader_{};
    std::unique_ptr<adapters::lifecycle::dofus::Il2CppLifecycleBackend> lifecycle_backend_{};
    std::unique_ptr<adapters::sessions::dofus::Il2CppSessionBackend> session_backend_{};
    std::unique_ptr<adapters::presentation::unity::UnityViewProjectionBackend> projection_backend_{};
    std::unique_ptr<adapters::sessions::dofus::ZaapBootstrapBackend> zaap_backend_{};
    std::unique_ptr<adapters::sessions::dofus::SecondaryCompositorBootstrap> secondary_bootstrap_{};
    adapters::sessions::dofus::SecondaryCompositorTargetSymbols secondary_targets_{};
    adapters::audio::fmod::AudioManagerTargets audio_targets_{};
    adapters::presentation::dofus::DofusAccountsUiTargets accounts_ui_targets_{};
    bool profile_supports_secondary_compositor_ = false;

    adapters::presentation::dofus::PortraitAssetProvider portrait_asset_provider_{};
    std::unique_ptr<presentation::widgets::IUiPreferencesStore> ui_preferences_store_{};
    std::unique_ptr<adapters::presentation::dofus::DofusAccountsUiAdapter> accounts_ui_adapter_{};
    std::vector<presentation::tabs::TabEntry> account_tabs_{};
    std::size_t accounts_ui_mounted_slot_ = 0u;
    bool accounts_ui_init_attempted_ = false;

    // Provider bridges connecting SingleWindowLiveHost to portable HostLifetime without
    // introducing any client-specific dependencies into Core or Bootstrap.
    class LiveLifecycleProvider final : public core::diagnostics::IHostLifecycleProvider {
    public:
        std::string ProviderRevision() const override { return "single-window-live-host"; }
        std::uint32_t AvailableCapabilitiesMask() const noexcept override {
            return static_cast<std::uint32_t>(core::diagnostics::CapabilityId::MainThreadIdentity) |
                   static_cast<std::uint32_t>(core::diagnostics::CapabilityId::StableFrameBoundary) |
                   static_cast<std::uint32_t>(core::diagnostics::CapabilityId::HostShutdownHook);
        }
        core::diagnostics::CapabilityCheckResult CheckReadiness(
            std::uint32_t required_mandatory_mask) const override {
            core::diagnostics::CapabilityCheckResult out{};
            const std::uint32_t avail = AvailableCapabilitiesMask();
            out.declared_mask = avail;
            out.static_compatible_mask = avail;
            out.available_mask = avail;
            out.missing_mandatory_mask = required_mandatory_mask & ~avail;
            out.precheck_admitted = (out.missing_mandatory_mask == 0u);
            out.reason = out.precheck_admitted
                ? core::diagnostics::ReadinessReason::Admitted
                : core::diagnostics::ReadinessReason::MissingMandatoryCapability;
            out.detail = out.precheck_admitted ? "live_host_ready" : "missing_lifecycle_capability";
            return out;
        }
        bool RegisterHost(
            core::sessions::HostIncarnation host,
            core::diagnostics::FramePassCallback,
            core::diagnostics::HostShutdownCallback) override {
            if (!host.IsValid() || registered_) return false;
            owner_thread_ = std::this_thread::get_id();
            registered_ = true;
            registered_host_ = host;
            return true;
        }
        bool UnregisterHost(core::sessions::HostIncarnation host) override {
            if (!IsOnMainThread() || registered_host_ != host) return false;
            registered_ = false;
            registered_host_ = {};
            owner_thread_ = {};
            return true;
        }
        bool IsRegistered() const noexcept override { return registered_; }
        bool IsOnMainThread() const noexcept override {
            return registered_ && owner_thread_ == std::this_thread::get_id();
        }

    private:
        std::thread::id owner_thread_{};
        bool registered_ = false;
        core::sessions::HostIncarnation registered_host_{};
    };

    class LiveSessionProvider final : public core::diagnostics::ISessionEndpointProvider {
    public:
        std::string ProviderRevision() const override { return "single-window-live-host"; }
        std::uint32_t AvailableCapabilitiesMask() const noexcept override {
            return static_cast<std::uint32_t>(core::diagnostics::CapabilityId::SessionFactory) |
                   static_cast<std::uint32_t>(core::diagnostics::CapabilityId::SessionTeardown) |
                   static_cast<std::uint32_t>(core::diagnostics::CapabilityId::ExclusiveOwnerBinding);
        }
        core::diagnostics::SessionEndpointOpenResult OpenSession(
            core::sessions::SessionRegistry& registry,
            core::events::SessionMailbox&,
            const core::diagnostics::SessionEndpointOpenRequest& request) override {
            core::diagnostics::SessionEndpointOpenResult out{};
            const auto opened = registry.BeginOpen(request.owner);
            if (!opened.Succeeded()) {
                out.status = core::diagnostics::EndpointOpenStatus::DuplicateOrBlockedOwner;
                out.detail = "begin_open_rejected";
                return out;
            }
            if (registry.Publish(opened.key) != core::sessions::TransitionStatus::Applied) {
                registry.AbortOpening(opened.key);
                out.status = core::diagnostics::EndpointOpenStatus::ClosedSynchronouslyDuringOpen;
                out.detail = "publish_rejected";
                return out;
            }
            bound_keys_.push_back(opened.key);
            out.status = core::diagnostics::EndpointOpenStatus::Published;
            out.key = opened.key;
            out.detail = "published";
            return out;
        }
        core::sessions::CloseStatus CloseSession(
            core::sessions::SessionRegistry& registry,
            core::events::SessionMailbox&,
            core::sessions::SessionKey key) override {
            for (std::size_t i = 0u; i < bound_keys_.size(); ++i) {
                if (bound_keys_[i] == key) {
                    bound_keys_.erase(bound_keys_.begin() + static_cast<std::ptrdiff_t>(i));
                    break;
                }
            }
            return registry.Close(key);
        }
        bool IsSessionBound(core::sessions::SessionKey key) const noexcept override {
            for (const auto& k : bound_keys_) {
                if (k == key) return true;
            }
            return false;
        }
        std::size_t ActiveBoundCount() const noexcept override { return bound_keys_.size(); }
        std::size_t ImmutableLeaseCount(std::uint64_t) const noexcept override { return 0u; }
        void Reset() noexcept { bound_keys_.clear(); }

    private:
        std::vector<core::sessions::SessionKey> bound_keys_{};
    };

    core::sessions::HostIncarnationSequence host_incarnation_seq_{};
    LiveLifecycleProvider live_lifecycle_provider_{};
    LiveSessionProvider live_session_provider_{};
    std::unique_ptr<bootstrap::host::HostComposition> host_composition_{};
    std::unique_ptr<bootstrap::host::HostLifetime> host_lifetime_{};
    std::unique_ptr<adapters::events::dofus::EventSource> event_source_{};
    std::unique_ptr<adapters::worlds::dofus::WorldReader> world_reader_{};
    std::unique_ptr<adapters::worlds::dofus::SequenceReader> sequence_reader_{};
    core::audio::IAudioBackend* audio_backend_ = nullptr;
    std::unique_ptr<adapters::audio::fmod::AudioManagerFmodBackend> owned_audio_backend_{};
    std::unique_ptr<bootstrap::presentation::PresentationComposition> presentation_{};

    std::array<HostedSlot, kMaxSlots> slots_{};

    // Fixed-size multi-resolution frame-time histogram (0..2048 ms + explicit overflow bin)
    // for zero-allocation p50/p95/p99 tracking without letting one spike distort percentiles:
    //   Band 0: [0, 64 ms)      -> 128 bins x 0.5 ms
    //   Band 1: [64, 256 ms)    ->  96 bins x 2.0 ms
    //   Band 2: [256, 2048 ms)  -> 112 bins x 16.0 ms
    //   Overflow: [2048 ms, +∞) -> 1 bin returning explicit lower bound 2048.0 ms (never max_ns).
    struct FrameTimeHistogram {
        static constexpr std::size_t kBand0Bins = 128u;
        static constexpr std::size_t kBand1Bins = 96u;
        static constexpr std::size_t kBand2Bins = 112u;
        static constexpr std::size_t kOverflowBin = kBand0Bins + kBand1Bins + kBand2Bins;
        static constexpr std::size_t kBins = kOverflowBin + 1u;

        static constexpr std::uint64_t kBand0WidthNs = 500'000ull;     // 0.5 ms
        static constexpr std::uint64_t kBand1WidthNs = 2'000'000ull;   // 2.0 ms
        static constexpr std::uint64_t kBand2WidthNs = 16'000'000ull;  // 16.0 ms
        static constexpr std::uint64_t kBand1StartNs = 64'000'000ull;
        static constexpr std::uint64_t kBand2StartNs = 256'000'000ull;
        static constexpr std::uint64_t kOverflowStartNs = 2'048'000'000ull;
        static constexpr double kOverflowThresholdMs = 2048.0;

        std::array<std::uint64_t, kBins> bins{};
        std::uint64_t samples = 0u;
        std::uint64_t sum_ns = 0u;
        std::uint64_t max_ns = 0u;
        std::uint64_t max_rss_bytes = 0u;

        static constexpr std::size_t BinIndexFor(std::uint64_t delta_ns) noexcept {
            if (delta_ns < kBand1StartNs) {
                return static_cast<std::size_t>(delta_ns / kBand0WidthNs);
            }
            if (delta_ns < kBand2StartNs) {
                return kBand0Bins + static_cast<std::size_t>((delta_ns - kBand1StartNs) / kBand1WidthNs);
            }
            if (delta_ns < kOverflowStartNs) {
                return kBand0Bins + kBand1Bins +
                       static_cast<std::size_t>((delta_ns - kBand2StartNs) / kBand2WidthNs);
            }
            return kOverflowBin;
        }

        static constexpr double BinRepresentativeMs(std::size_t idx) noexcept {
            if (idx < kBand0Bins) {
                return (static_cast<double>(idx) + 0.5) * 0.5;
            }
            if (idx < kBand0Bins + kBand1Bins) {
                return 64.0 + (static_cast<double>(idx - kBand0Bins) + 0.5) * 2.0;
            }
            if (idx < kOverflowBin) {
                return 256.0 + (static_cast<double>(idx - kBand0Bins - kBand1Bins) + 0.5) * 16.0;
            }
            return kOverflowThresholdMs;
        }

        void Record(std::uint64_t delta_ns) noexcept {
            ++samples;
            sum_ns += delta_ns;
            if (delta_ns > max_ns) max_ns = delta_ns;
            ++bins[BinIndexFor(delta_ns)];
        }

        std::uint64_t OverflowCount() const noexcept { return bins[kOverflowBin]; }

        std::size_t PercentileBin(double fraction) const noexcept {
            if (samples == 0u) return 0u;
            const double clamped = fraction < 0.0 ? 0.0 : (fraction > 1.0 ? 1.0 : fraction);
            const std::uint64_t target = static_cast<std::uint64_t>(
                clamped * static_cast<double>(samples - 1u)) + 1u;
            std::uint64_t cumulative = 0u;
            for (std::size_t i = 0u; i < kBins; ++i) {
                cumulative += bins[i];
                if (cumulative >= target) {
                    return i;
                }
            }
            return kOverflowBin;
        }

        bool PercentileOverflowed(double fraction) const noexcept {
            return samples > 0u && PercentileBin(fraction) == kOverflowBin;
        }

        double PercentileMs(double fraction) const noexcept {
            if (samples == 0u) return 0.0;
            return BinRepresentativeMs(PercentileBin(fraction));
        }
    };

    struct HostPerfTelemetry {
        struct UpdateScope {
            std::uint64_t start_ns = 0u;
            std::uint8_t role = 0u;  // 0 = neutral, 1 = visible, 2 = hidden
        };
        static constexpr std::size_t kMaxUpdateDepth = 8u;
        std::array<UpdateScope, kMaxUpdateDepth> update_stack{};
        std::size_t update_depth = 0u;
        std::uint64_t visible_update_ns = 0u;
        std::uint64_t visible_update_calls = 0u;
        std::uint64_t hidden_update_ns = 0u;
        std::uint64_t hidden_update_calls = 0u;
        std::uint64_t neutral_update_ns = 0u;
        std::uint64_t neutral_update_calls = 0u;

        std::uint64_t presentation_frames = 0u;
        std::uint64_t presentation_total_ns = 0u;
        std::uint64_t presentation_layers_ns = 0u;
        std::uint64_t presentation_hidden_roots_ns = 0u;
        std::uint64_t presentation_camera_check_ns = 0u;

        std::uint64_t prev_frame_token = 0u;
        std::uint64_t prev_frame_ts_ns = 0u;
        std::size_t last_rss_accounts = kMaxSlots;
        std::array<FrameTimeHistogram, kMaxSlots> frames_by_accounts{};

        // Lightweight per-frame counter snapshot used exclusively when a frame exceeds 40 ms
        // so entry-in-game spikes can be attributed to exact subsystems without per-frame allocations.
        struct FrameSpikeSnapshot {
            std::uint64_t ctx_switches = 0u;
            std::uint64_t ctx_wall_ns = 0u;
            std::uint64_t ctx_static_iso_ns = 0u;
            std::uint64_t vis_update_ns = 0u;
            std::uint64_t hid_update_ns = 0u;
            std::uint64_t pres_total_ns = 0u;
            std::uint64_t pres_layers_ns = 0u;
            std::uint64_t pres_hidden_roots_ns = 0u;
            std::uint64_t panel_updates = 0u;
            std::uint64_t panel_events = 0u;
            std::uint64_t unitask_runs = 0u;
            std::uint64_t pop_resolved = 0u;
            std::uint64_t minimap_draws = 0u;
            std::uint64_t char_entries = 0u;
            std::uint64_t char_entry_ns = 0u;
            std::uint64_t carto_draw_ns = 0u;
            std::uint64_t skin_apply_ns = 0u;
            std::uint64_t skins_deferred = 0u;
            std::uint64_t skins_drained = 0u;
            std::uint64_t lru_o1_hits = 0u;
            std::int64_t gc_heap_bytes = 0;
            std::int64_t gc_used_bytes = 0;
        };
        adapters::lifecycle::dofus::Il2CppGcProbe gc_probe{};
        adapters::lifecycle::dofus::UnityProfilerMemoryProbe unity_mem_probe{};
        adapters::lifecycle::dofus::UnityRuntimeTuningAdapter runtime_tuning{};
        adapters::sessions::dofus::Animator2DPacingAdapter animator_pacing{};
        adapters::sessions::dofus::UiMemoryCleanupAdapter ui_memory_cleanup{};
        bool has_prev_spike_snapshot = false;
        FrameSpikeSnapshot prev_spike_snapshot{};
        std::uint64_t spikes_total = 0u;
        std::uint64_t spikes_logged = 0u;
        std::uint64_t max_spike_ns = 0u;
        std::uint64_t host_start_ts_ns = 0u;
        std::uint64_t last_heartbeat_ts_ns = 0u;
        std::uint64_t last_asset_purge_ts_ns = 0u;
        std::uint64_t heartbeats_logged = 0u;
        void* cached_unity_hwnd = nullptr;
    };

    HostPerfTelemetry perf_{};
    core::sessions::HostFeatureConfig feature_config_{};
    std::size_t shard_index_ = 0u;
    std::atomic<std::size_t> occupied_account_slots_{0u};
    bool stall_sampler_enabled_ = false;
    MainThreadStallSampler stall_sampler_{};
    std::atomic<bool> active_{false};
    std::atomic<bool> shutdown_begun_{false};
    std::atomic<bool> shutdown_completed_{false};
    bool main_thread_initialized_ = false;
    std::uint64_t mailbox_close_events_delivered_ = 0u;
    std::uint64_t current_engine_frame_ = 0u;
    presentation::viewport::SceneSweepSchedule<kMaxSlots> sweep_schedule_{};
    std::optional<core::sessions::SessionKey> suspended_view_{};
    bool camera_check_failed_ = false;
    bool loading_title_applied_ = false;
    std::uint64_t pass_counter_ = 0u;
    std::uint64_t logical_frame_counter_ = 0u;
    std::mutex log_mutex_{};
};

}  // namespace single_window::experiments::host
