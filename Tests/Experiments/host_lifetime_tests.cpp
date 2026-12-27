#include "Experiments/SingleWindowHost/HostGcConfig.h"
#include "Experiments/SingleWindowHost/NeutralHostBootstrap.h"
#include "Experiments/SingleWindowHost/NeutralZaapStub.h"
#include "Experiments/SingleWindowHost/SingleWindowLiveHost.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#endif

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <new>
#include <thread>
#include <vector>

namespace {
thread_local std::size_t* allocation_counter = nullptr;
}

void* operator new(std::size_t size) {
    if (allocation_counter) ++*allocation_counter;
    if (void* ptr = std::malloc(size == 0 ? 1 : size)) return ptr;
    throw std::bad_alloc();
}

void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }

#if defined(_WIN32) && defined(_M_X64)
namespace single_window::adapters::sessions::dofus {

struct AnimatorWorkerLifetimeProbe {
    static bool CheckPacingBindings() {
        using Adapter = Animator2DPacingAdapter;
        using Request = Adapter::BufferRequestLayout;
        for (const std::size_t header : {16u, 32u}) {
            const auto animation = header + offsetof(Request, animation);
            const auto id = header + offsetof(Request, id);
            if (!Adapter::MatchesBufferLayout(header, animation, id) ||
                Adapter::MatchesBufferLayout(header, animation, id + 1u) ||
                Adapter::MatchesBufferLayout(header, id, animation)) return false;
        }
        struct Object { bool alive; Object* child; };
        Object go{true, nullptr};
        Object animator{true, &go};
        Adapter adapter;
        std::int32_t layer = -1;
        if (adapter.TryGetAnimatorLayer(&animator, layer)) return false;
        adapter.object_is_alive_ = [](void* obj, const void*) { return static_cast<Object*>(obj)->alive; };
        adapter.component_get_game_object_ = [](void* obj, const void*) -> void* {
            return static_cast<Object*>(obj)->child;
        };
        adapter.game_object_get_layer_ = [](void*, const void*) -> std::int32_t { return 27; };
        if (!adapter.TryGetAnimatorLayer(&animator, layer) || layer != 27) return false;
        go.alive = false;
        if (adapter.TryGetAnimatorLayer(&animator, layer)) return false;
        go.alive = true;
        animator.alive = false;
        return !adapter.TryGetAnimatorLayer(&animator, layer);
    }

    static bool CheckPendingRebind(Animator2DPacingAdapter& adapter) {
        // Manual-reset events simulate two join handles, one already signalled.
        auto stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        auto finished = CreateEventW(nullptr, TRUE, TRUE, nullptr);
        auto pending = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!stop || !finished || !pending) {
            if (stop) CloseHandle(stop);
            if (finished) CloseHandle(finished);
            if (pending) CloseHandle(pending);
            return false;
        }
        adapter.workers_stop_event_ = stop;
        adapter.worker_count_ = 2u;
        adapter.workers_[0].thread_handle = finished;
        adapter.workers_[1].thread_handle = pending;
        adapter.workers_[1].owner = &adapter;
        adapter.manager_class_ = &adapter;
        const bool rejected = !adapter.Bind(nullptr, {});
        const bool intact = adapter.manager_class_ == &adapter &&
            adapter.workers_[0].thread_handle == nullptr && adapter.workers_[1].owner == &adapter &&
            WaitForSingleObject(stop, 0) == WAIT_OBJECT_0;
        SetEvent(pending);
        return rejected && intact;
    }

    static bool IsDrained(const Animator2DPacingAdapter& adapter) {
        return adapter.manager_class_ == nullptr && adapter.worker_count_ == 0u &&
               adapter.workers_stop_event_ == nullptr && adapter.workers_[1].owner == nullptr;
    }
};

}  // namespace single_window::adapters::sessions::dofus
#endif

namespace single_window::experiments::host {
using namespace core::sessions;

#define REQUIRE(expr) do { if (!(expr)) { std::cerr << "Failed: " #expr << "\n"; std::exit(1); } } while (false)

struct HostLifetimeTest {
    static void AnimationWorkersDrainBeforeClientQuit() {
#if defined(_WIN32) && defined(_M_X64)
        using Probe = adapters::sessions::dofus::AnimatorWorkerLifetimeProbe;
        REQUIRE(Probe::CheckPacingBindings());
        SingleWindowLiveHost host;
        host.active_ = true;
        const bool retained = Probe::CheckPendingRebind(host.perf_.animator_pacing);
        host.BeginShutdownBeforeClientQuit();
        const bool drained = Probe::IsDrained(host.perf_.animator_pacing);
        host.Shutdown();
        REQUIRE(retained && drained);
        REQUIRE(Probe::IsDrained(host.perf_.animator_pacing));
#endif
    }

#ifdef _WIN32
    // Run the test binary as the accountless listener. No game or launcher is involved.
    static int DedicatedListener() {
        REQUIRE(!NeutralHostBootstrap::StartDedicatedProcess());
        REQUIRE(!GetEnvironmentVariableW(L"SW_TEST_PARENT_ONLY", nullptr, 0));
        REQUIRE(!GetEnvironmentVariableW(L"ZAAP_HASH", nullptr, 0));
        wchar_t suffix[64]{};
        REQUIRE(GetEnvironmentVariableW(L"ZAAP_RELEASE", suffix, 64));
        const auto pipe = std::wstring(L"\\\\.\\pipe\\NeutralHostTest_") + suffix;
        SingleWindowPipeServer server;
        REQUIRE(server.StartListening(pipe.c_str()));
        REQUIRE(server.WaitForFirstLaunch());
        SingleWindowLiveHost host;
        auto receive = [&](unsigned slot, int id) {
            for (int n = 0; n < 500 && !server.PendingCount(); ++n) Sleep(10);
            auto item = server.PopPendingLaunch(host.slots_[slot].launch_connection);
            REQUIRE(item && item->instance_id == id);
            item->Scrub();
        };
        receive(1, 1);
        receive(2, 2);
        host.TeardownSecondarySlot(1);
        // The parent only reopens A once its original launch has ended.
        receive(1, 3);
        host.TeardownSecondarySlot(2);
        host.TeardownSecondarySlot(1);
        REQUIRE(server.SealIfIdle());
        server.Stop();
        return 0;
    }

    static void DedicatedProcessRegression() {
        const auto suffix = std::to_wstring(GetCurrentProcessId());
        const auto pipe = L"\\\\.\\pipe\\NeutralHostTest_" + suffix;
        const auto mutex = L"Local\\NeutralHostMutex_" + suffix;
        wchar_t previous[256]{};
        const auto length = GetEnvironmentVariableW(L"ZAAP_RELEASE", previous, 256);
        REQUIRE(length < 256);
        REQUIRE(SetEnvironmentVariableW(L"ZAAP_RELEASE", suffix.c_str()));
        REQUIRE(SetEnvironmentVariableW(L"SW_TEST_PARENT_ONLY", L"parent"));
        SingleWindowPipeServer launcher;
        auto launch = [&](int id) {
            adapters::sessions::dofus::ZaapLaunchParams params{};
            params.game = "dofus";
            params.release = "main";
            params.instance_id = id;
            params.port = 26117;
            params.hash = "lifetime_test_only";
            auto result = launcher.ElectOrRelay(pipe.c_str(), mutex.c_str(), params, true, false,
                [id] { return id == 1; }, &NeutralHostBootstrap::StartDedicatedProcess);
            REQUIRE(result.role == HostElectionRole::RelayedToHost);
            REQUIRE(result.host_pid != GetCurrentProcessId());
            REQUIRE(!launcher.IsRunning());
            return result;
        };
        auto a = launch(1);
        REQUIRE(SetEnvironmentVariableW(L"ZAAP_RELEASE", length ? previous : nullptr));
        REQUIRE(SetEnvironmentVariableW(L"SW_TEST_PARENT_ONLY", nullptr));
        auto b = launch(2);
        REQUIRE(a.host_pid == b.host_pid);
        REQUIRE(WaitForAccountClosure(a.connection));
        REQUIRE(WaitForSingleObject(a.host_process_handle, 0) == WAIT_TIMEOUT);
        REQUIRE(PeekNamedPipe(b.connection.get(), nullptr, 0, nullptr, nullptr, nullptr));
        auto reopened = launch(3);
        REQUIRE(a.host_pid == reopened.host_pid);
        REQUIRE(WaitForAccountClosure(b.connection));
        REQUIRE(WaitForAccountClosure(reopened.connection));
        REQUIRE(WaitForSingleObject(a.host_process_handle, 5000) == WAIT_OBJECT_0);
        DWORD status = 1;
        REQUIRE(GetExitCodeProcess(a.host_process_handle, &status) && status == 0);
        CloseHostProcessHandle(a.host_process_handle);
        CloseHostProcessHandle(b.host_process_handle);
        CloseHostProcessHandle(reopened.host_process_handle);
    }
#endif

    struct Projector final : bootstrap::presentation::ISessionViewProjector {
        SessionKey visible{};
        bool SetSessionViewVisible(SessionKey key, bool show) override {
            if (show && visible.IsValid() && visible != key) return false;
            if (show) visible = key;
            else if (visible == key) visible = {};
            return true;
        }
    };

    static void Neutral() {
        static int exits = 0;
        Projector projector;
        SingleWindowPipeServer queue;
        SingleWindowLiveHost host;
        REQUIRE(!host.InitializeNeutralAfterIl2CppInit(nullptr, {}, {}, nullptr));
        host.pipe_server_ = &queue;
        host.accountless_exit_ = []() noexcept { ++exits; };
        host.InitializeHostComposition(HostIncarnation{2});
        auto& registry = host.host_composition_->Registry();
        host.presentation_ = std::make_unique<bootstrap::presentation::PresentationComposition>(
            registry, projector, nullptr);
        host.presentation_->Viewport().UpdateHostLayout(1920, 1080, 1.0f, false, 0u);
        host.active_ = true;
        host.host_.identity = {1, 2, 3};
        for (std::size_t i = 0; i < 9; ++i) {
            auto& view = host.ViewAt(i);
            view.camera_component_gchandle = 10 + i;
            view.ui_document_gchandle = 20 + i;
            view.panel_settings_gchandle = 30 + i;
        }
        REQUIRE(host.host_.Ready() && !host.PublishAccount(0));
        REQUIRE(registry.ActiveSessions().empty());
        host.TickNeutralHost(90'000'000'000ull);
        REQUIRE(!exits);
        const auto open = [&](std::size_t slot) {
            REQUIRE(host.PublishAccount(slot));
            host.slots_[slot].phase = SingleWindowLiveHost::SlotPhase::CompositorRunning;
            REQUIRE(host.SwitchableSessionAtSlot(slot - 1) == host.slots_[slot].session_key);
            return host.slots_[slot].session_key;
        };
        struct CloseTrigger final : bootstrap::presentation::ISessionCloseTrigger {
            std::optional<SessionKey> queued{};
            std::optional<SessionKey> PollRequestedClose() override {
                auto out = queued;
                queued.reset();
                return out;
            }
        } close_trigger;
        host.SetCloseTrigger(&close_trigger);
        REQUIRE(host.LoadingPhase() == presentation::viewport::StartupLoadingPhase::EngineInitializing);
        host.startup_loading_.MarkEngineReady();
        REQUIRE(host.LoadingPhase() == presentation::viewport::StartupLoadingPhase::AccountsLoading);

        // Confirm that when render confirmation is required, visibility across frames alone
        // stays in ViewAttaching until URP confirms rendering that camera.
        host.received_launch_ = true;
        auto b = open(2);
        host.slots_[2].identity = {11, 12, 13};
        REQUIRE(!host.HasUniqueIdentity(1, {21, 12, 23}));
        REQUIRE(!host.HasUniqueIdentity(1, {21, 22, 13}));
        REQUIRE(!host.HasUniqueIdentity(1, {11, 22, 23}));
        REQUIRE(host.HasUniqueIdentity(1, {21, 22, 23}));
        host.SelectAvailableAccount(1);
        REQUIRE(projector.visible == b);
        REQUIRE(host.ActiveSessionKey() == b);
        REQUIRE(!host.startup_loading_.Observe(b, 100, true, false, true));
        REQUIRE(host.LoadingPhase() == presentation::viewport::StartupLoadingPhase::ViewAttaching);
        REQUIRE(!host.startup_loading_.IsVerified());
        REQUIRE(!host.startup_loading_.Observe(b, 101, true, false, true));
        REQUIRE(host.LoadingPhase() == presentation::viewport::StartupLoadingPhase::ViewAttaching);
        REQUIRE(!host.startup_loading_.IsVerified());
        REQUIRE(host.startup_loading_.Observe(b, 102, true, true, true));
        REQUIRE(host.LoadingPhase() == presentation::viewport::StartupLoadingPhase::RenderConfirmed);
        REQUIRE(host.startup_loading_.IsVerified());
        REQUIRE(host.startup_loading_.IsRenderConfirmedByPipeline());

        // Exercise ISessionCloseTrigger -> RequestAccountClose -> AdvanceSecondarySlots.
        close_trigger.queued = b;
        const auto polled_close = close_trigger.PollRequestedClose();
        REQUIRE(polled_close == b);
        REQUIRE(!close_trigger.PollRequestedClose().has_value());

        SessionKey stale{};
        for (std::size_t cycle = 0; cycle < 20; ++cycle) {
            host.ViewAt(1).camera_component_gchandle = 11;
            host.ViewAt(1).ui_document_gchandle = 21;
            host.ViewAt(1).panel_settings_gchandle = 31;
            const auto a = open(1);
            REQUIRE(!host.RequestAccountClose(stale));
            stale = a;
            host.SelectAvailableAccount(2);
            REQUIRE(projector.visible == b);
            REQUIRE(host.presentation_->Coordinator().SwitchToSession(a, 3).succeeded);
            REQUIRE(host.ActiveSessionKey() == a);
            REQUIRE(host.RequestAccountClose(a));
            REQUIRE(host.RequestAccountClose(a));
            REQUIRE(!host.SwitchableSessionAtSlot(0));
            host.AdvanceSecondarySlots();
            host.SelectAvailableAccount(4);
            REQUIRE(projector.visible == b && !registry.IsReady(a));
            REQUIRE(!host.IsIdleAfterLastAccount(5, false));
        }
        // Verify Disconnecting phase blocks idle shutdown until async disconnect settles.
        host.slots_[1].phase = SingleWindowLiveHost::SlotPhase::Disconnecting;
        REQUIRE(!host.IsIdleAfterLastAccount(500'000'000, false));
        host.slots_[1].phase = SingleWindowLiveHost::SlotPhase::Empty;

        // Verify OnIsolationInvalidated and OnSessionClosed reset pending startup verification cleanly.
        {
            presentation::viewport::StartupLoadingTracker tracker{};
            REQUIRE(tracker.Phase() == presentation::viewport::StartupLoadingPhase::EngineInitializing);
            tracker.MarkEngineReady();
            REQUIRE(tracker.Phase() == presentation::viewport::StartupLoadingPhase::AccountsLoading);
            REQUIRE(!tracker.Observe(b, 10, true, false, true));
            REQUIRE(tracker.Phase() == presentation::viewport::StartupLoadingPhase::ViewAttaching);
            tracker.OnIsolationInvalidated();
            REQUIRE(tracker.Phase() == presentation::viewport::StartupLoadingPhase::AccountsLoading);
            REQUIRE(!tracker.PendingSession().IsValid());
            REQUIRE(!tracker.Observe(b, 11, true, false, true));
            tracker.OnSessionClosed(b);
            REQUIRE(tracker.Phase() == presentation::viewport::StartupLoadingPhase::AccountsLoading);
            REQUIRE(!tracker.IsVerified());
        }
        host.ViewAt(1).camera_component_gchandle = 11;
        host.ViewAt(1).ui_document_gchandle = 21;
        host.ViewAt(1).panel_settings_gchandle = 31;
        for (std::size_t i = 1; i <= 8; ++i) if (i != 2) open(i);
        REQUIRE(registry.ActiveSessions().size() == 8);
        REQUIRE(!host.SwitchableSessionAtSlot(8));
        REQUIRE(host.RequestAccountClose(b));
        host.AdvanceSecondarySlots();
        host.SelectAvailableAccount(6);
        REQUIRE(projector.visible.IsValid() && projector.visible != b);
        for (std::size_t i = 1; i <= 8; ++i) host.CloseAccount(i);
        REQUIRE(registry.CanCompleteHostShutdown());
        host.slots_[1].teardown_status.scene_unload_requested = true;
        REQUIRE(!host.IsIdleAfterLastAccount(7, false));
        host.slots_[1].teardown_status.scene_unload_observed_complete = true;
        REQUIRE(!host.IsIdleAfterLastAccount(8, false));
        REQUIRE(!host.IsIdleAfterLastAccount(250'000'008, true));
        host.TickNeutralHost(300'000'000);
        host.TickNeutralHost(549'999'999);
        REQUIRE(!exits);
        host.TickNeutralHost(550'000'000);
        host.TickNeutralHost(900'000'000);
        REQUIRE(exits == 1);
        REQUIRE(!host.EnqueueExternalLaunch(ExternalLaunchFixture(), 1));
        host.Shutdown();
    }

    static void Run() {
        SingleWindowLiveHost host;
        host.InitializeHostComposition(HostIncarnation{1});
        auto& registry = host.host_composition_->Registry();
        host.presentation_ = std::make_unique<bootstrap::presentation::PresentationComposition>(
            registry, host, nullptr);
        host.active_ = true;
        host.host_.identity = {1, 2, 3};
        REQUIRE(!host.host_.Ready());
        REQUIRE(!host.PublishAccount(0));
        for (std::size_t i = 0; i < 2; ++i) {
            auto& view = host.ViewAt(i);
            view.camera_component_gchandle = 10 + i;
            view.ui_document_gchandle = 20 + i;
            view.panel_settings_gchandle = 30 + i;
        }
        REQUIRE(host.host_.Ready());
        REQUIRE(!host.SwitchableSessionAtSlot(0));
        REQUIRE(host.host_.IsDistinct(4, 5, 6));
        REQUIRE(!host.host_.IsDistinct(1, 5, 6));
        REQUIRE(!host.host_.IsDistinct(4, 2, 6));
        REQUIRE(!host.host_.IsDistinct(4, 5, 3));
        const auto open = [&](std::size_t i) {
            REQUIRE(host.PublishAccount(i));
            REQUIRE(!host.PublishAccount(i));
            const auto key = host.slots_[i].session_key;
            host.slots_[i].phase = SingleWindowLiveHost::SlotPhase::SessionObserved;
            REQUIRE(host.SwitchableSessionAtSlot(i) == key);
            REQUIRE(host.presentation_->Viewport().SavedCameraOf(key).has_value());
            return key;
        };
        auto keys = std::array{open(0), open(1)};
        auto& startup = host.startup_loading_;
        REQUIRE(startup.CanAdmit(false));
        REQUIRE(!startup.Observe(keys[0], 10, true, false, false));
        REQUIRE(!startup.Observe(keys[0], 10, true, false, false));
        REQUIRE(!startup.IsVerified() && startup.PendingSession() == keys[0]);
        REQUIRE(!startup.Observe(keys[0], 11, false, false, false));
        REQUIRE(!startup.IsVerified() && !startup.PendingSession().IsValid());
        REQUIRE(!startup.CanAdmit(true));
        REQUIRE(!startup.Observe(keys[1], 12, true, false, false));
        REQUIRE(!startup.Observe(keys[0], 13, true, false, false));
        REQUIRE(!startup.IsVerified() && startup.PendingSession() == keys[0]);
        for (std::size_t cycle = 0; cycle < 20; ++cycle) {
            const auto i = cycle % 2;
            const auto previous = keys[i];
            REQUIRE(registry.Close(previous) == CloseStatus::ClosedPhysically);
            REQUIRE(!host.SwitchableSessionAtSlot(i));
            REQUIRE(host.SwitchableSessionAtSlot(1 - i) == keys[1 - i]);
            host.CloseAccount(i);
            host.CloseAccount(i);
            REQUIRE(!startup.PendingSession().IsValid());
            REQUIRE(startup.CanAdmit(registry.IsReady(previous)));
            REQUIRE(host.host_.Ready());
            REQUIRE(!host.presentation_->Viewport().SavedCameraOf(previous));
            REQUIRE(host.presentation_->Viewport().SavedCameraOf(keys[1 - i]));
            REQUIRE(host.IsActive());
            keys[i] = open(i);
            REQUIRE(keys[i] != previous);
        }
        REQUIRE(!startup.Observe(keys[0], 14, true, false, false));
        REQUIRE(!startup.IsVerified());
        REQUIRE(startup.Observe(keys[0], 15, true, false, false));
        REQUIRE(startup.IsVerified() && !startup.IsRenderConfirmedByPipeline() && !startup.PendingSession().IsValid());
        REQUIRE(startup.CanAdmit(true));
        host.CloseAccount(0);
        REQUIRE(!registry.IsReady(keys[0]));
        REQUIRE(host.SwitchableSessionAtSlot(1) == keys[1]);
        REQUIRE(host.host_.Ready());
        keys[0] = open(0);
        host.Shutdown();
        host.Shutdown();
        REQUIRE(!host.host_.Ready());
        REQUIRE(!startup.IsVerified());
        REQUIRE(registry.IsShuttingDown());
        REQUIRE(!registry.IsReady(keys[0]) && !registry.IsReady(keys[1]));
        REQUIRE(registry.CanCompleteHostShutdown());
    }

    static void NeutralZaapLoopback() {
#ifdef _WIN32
        char hex[33]{};
        REQUIRE(neutral_zaap::GenerateRandomHexHash(hex));
        REQUIRE(std::strlen(hex) == 32u);
        neutral_zaap::DisplaySettings settings{"fr", 5555u, true, false};
        const std::uint16_t port = neutral_zaap::Start(hex, settings);
        REQUIRE(port != 0u);
        REQUIRE(!neutral_zaap::HasAuthenticatedClient());

        // Send a minimal Thrift binary "connect" RPC with the expected hash on loopback.
        SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        REQUIRE(s != INVALID_SOCKET);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(port);
        REQUIRE(connect(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == 0);

        std::vector<std::uint8_t> req;
        auto put_i32 = [&](std::int32_t v) {
            const auto u = static_cast<std::uint32_t>(v);
            req.push_back(static_cast<std::uint8_t>((u >> 24) & 0xFF));
            req.push_back(static_cast<std::uint8_t>((u >> 16) & 0xFF));
            req.push_back(static_cast<std::uint8_t>((u >> 8) & 0xFF));
            req.push_back(static_cast<std::uint8_t>(u & 0xFF));
        };
        auto put_str = [&](std::string_view sv) {
            put_i32(static_cast<std::int32_t>(sv.size()));
            req.insert(req.end(), sv.begin(), sv.end());
        };
        put_i32(static_cast<std::int32_t>(0x80010001u));  // CALL
        put_str("connect");
        put_i32(1);
        req.push_back(11);  // TType::String
        req.push_back(0);
        req.push_back(4);   // field id 4 (hash)
        put_str(hex);
        req.push_back(0);   // STOP

        const int sent = send(s, reinterpret_cast<const char*>(req.data()), static_cast<int>(req.size()), 0);
        REQUIRE(sent == static_cast<int>(req.size()));
        char reply[128]{};
        const int recvd = recv(s, reply, static_cast<int>(sizeof(reply)), 0);
        REQUIRE(recvd > 0);
        REQUIRE(neutral_zaap::HasAuthenticatedClient());
        closesocket(s);

        neutral_zaap::Stop();
        REQUIRE(!neutral_zaap::HasAuthenticatedClient());
#endif
    }

    static adapters::sessions::dofus::ZaapLaunchParams ExternalLaunchFixture() {
        adapters::sessions::dofus::ZaapLaunchParams params{};
        params.game = "dofus";
        params.release = "main";
        params.instance_id = 11;
        params.port = 26117;
        params.hash = "ext_slot_one_hash";
        return params;
    }

    static void StartupTimeoutRegression() {
        static int timeout_exits = 0;
        timeout_exits = 0;
        SingleWindowPipeServer queue;
        SingleWindowLiveHost host;
        host.pipe_server_ = &queue;
        host.accountless_exit_ = []() noexcept { ++timeout_exits; };
        host.InitializeHostComposition(HostIncarnation{3});
        host.active_ = true;
        // Technical host never becomes ready (no camera/compositor captured).
        REQUIRE(!host.host_.Ready());
        REQUIRE(host.EnqueueExternalLaunch(ExternalLaunchFixture(), 1));
        REQUIRE(!host.BeginNeutralExit(/*require_idle=*/true));
        REQUIRE(!host.exit_requested_ && host.PendingExternalLaunchCount() == 1u);
        REQUIRE(queue.SealIfIdle());
        host.TickNeutralHost(1'000'000'000ull);
        host.TickNeutralHost(30'999'999'999ull);
        REQUIRE(timeout_exits == 0);
        host.TickNeutralHost(31'000'000'000ull);
        REQUIRE(timeout_exits == 1);
        REQUIRE(host.PendingExternalLaunchCount() == 0u);
        REQUIRE(!host.EnqueueExternalLaunch(ExternalLaunchFixture(), 1));
        host.TickNeutralHost(60'000'000'000ull);
        REQUIRE(timeout_exits == 1);
        host.Shutdown();
    }

    static void UnconfirmedDisconnectRegression() {
        static int fake_transport_class = 1;
        static int fake_options_class = 2;
        static int fake_transport_obj = 3;
        static int fake_method_token = 4;
        static bool fake_connected = true;
        static int disconnect_requests = 0;
        static int transport_reads = 0;

        fake_connected = true;
        disconnect_requests = 0;

        adapters::sessions::dofus::SessionControlBindings ctrl{};
        ctrl.object_get_class = [](void* obj) -> void* {
            return obj == &fake_transport_obj ? static_cast<void*>(&fake_transport_class) : nullptr;
        };
        ctrl.is_assignable_from = [](void* expected, void* actual) -> bool { return expected == actual; };
        ctrl.gchandle_new = [](void*, bool) -> std::uintptr_t { return 77u; };
        ctrl.gchandle_free = [](std::uintptr_t) {};
        ctrl.runtime_invoke = [](const void*, void*, void**, void** exc) -> void* {
            if (exc) *exc = nullptr;
            ++disconnect_requests;
            return nullptr;
        };
        ctrl.transport_class = &fake_transport_class;
        ctrl.options_class = &fake_options_class;
        ctrl.transport_is_connected_method = &fake_method_token;
        ctrl.transport_is_connected_fn = [](void*, const void*) -> bool {
            ++transport_reads;
            return fake_connected;
        };
        ctrl.transport_disconnect_method = &fake_method_token;
        ctrl.transport_disconnect_fn = reinterpret_cast<void*>(&fake_method_token);
        ctrl.options_save_all_method = &fake_method_token;
        ctrl.options_save_all_fn = [](void*, bool, const void*) {};
        REQUIRE(ctrl.Complete());

        SingleWindowLiveHost host;
        host.InitializeHostComposition(HostIncarnation{4});
        host.accountless_exit_ = []() noexcept {};
        host.received_launch_ = true;
        host.session_backend_ = std::make_unique<adapters::sessions::dofus::Il2CppSessionBackend>(
            adapters::sessions::dofus::SessionObjectBindings{}, ctrl);
        host.active_ = true;

        // A failed GC acquisition must not allow even a connectivity read or a retry.
        auto& failed = host.slots_[2];
        failed.phase = SingleWindowLiveHost::SlotPhase::DisconnectFailed;
        failed.disconnect_transport = &fake_transport_obj;
        failed.disconnect_started_ns = 1u;
        transport_reads = 0;
        host.PollSlotDisconnect(2u, 2'000'000'000ull);
        REQUIRE(transport_reads == 0 && disconnect_requests == 0);
        REQUIRE(failed.disconnect_transport == nullptr);
        REQUIRE(failed.phase == SingleWindowLiveHost::SlotPhase::DisconnectFailed);
        int objects[8]{};
        adapters::sessions::dofus::OwnedSessionObjects discovered{};
        discovered.compositor = &objects[0];
        discovered.connection = &objects[1];
        discovered.event_bus = &objects[2];
        discovered.registry = &objects[3];
        discovered.transport = &fake_transport_obj;
        discovered.channel = &objects[4];
        discovered.options = &objects[5];
        discovered.game_options = &objects[6];
        discovered.preset_options = &objects[7];
        static unsigned attempts = 0, released = 0;
        attempts = released = 0;
        ctrl.gchandle_new = [](void*, bool) -> std::uintptr_t {
            return ++attempts == 5u ? 0u : attempts;
        };
        ctrl.gchandle_free = [](std::uintptr_t) { ++released; };
        REQUIRE(!failed.RetainDisconnectTransport(ctrl, discovered));
        REQUIRE(released == 4u && !failed.disconnect_lease && !failed.disconnect_transport);
        host.PollSlotDisconnect(2u, 4'000'000'000ull);
        REQUIRE(transport_reads == 0 && disconnect_requests == 0);
        REQUIRE(failed.RetainDisconnectTransport(ctrl, discovered));
        REQUIRE(failed.disconnect_lease && failed.disconnect_transport == &fake_transport_obj);
        host.TeardownSecondarySlot(2u);
        REQUIRE(released == 13u && !failed.disconnect_transport && !failed.disconnect_lease);

        auto lease_marker = std::make_shared<int>(42);
        host.slots_[1].launch_connection = std::make_shared<int>(1);
        std::weak_ptr<void> launch = host.slots_[1].launch_connection;
        host.slots_[1].phase = SingleWindowLiveHost::SlotPhase::Disconnecting;
        host.slots_[1].disconnect_lease = lease_marker;
        host.slots_[1].disconnect_transport = &fake_transport_obj;
        host.slots_[1].disconnect_started_logical_frame = 10u;
        host.slots_[1].disconnect_started_ns = 1'000'000'000ull;
        host.logical_frame_counter_ = 300u;

        // Before retry deadline: remains Disconnecting, no retry yet.
        host.PollSlotDisconnect(1u, 1'500'000'000ull);
        REQUIRE(host.slots_[1].phase == SingleWindowLiveHost::SlotPhase::Disconnecting);
        REQUIRE(disconnect_requests == 0);

        // At 1s retry deadline: issues one retry and stays Disconnecting.
        host.PollSlotDisconnect(1u, 2'000'000'000ull);
        REQUIRE(host.slots_[1].phase == SingleWindowLiveHost::SlotPhase::Disconnecting);
        REQUIRE(disconnect_requests == 1);
        REQUIRE(host.slots_[1].disconnect_retry_sent);

        // At 5s quarantine deadline while still connected: MUST quarantine to DisconnectFailed,
        // never silently tear down to Empty, keep GC lease alive, and block idle exit.
        host.PollSlotDisconnect(1u, 6'000'000'000ull);
        REQUIRE(host.slots_[1].phase == SingleWindowLiveHost::SlotPhase::DisconnectFailed);
        REQUIRE(host.slots_[1].disconnect_lease != nullptr);
        REQUIRE(disconnect_requests == 1);
        REQUIRE(!host.IsIdleAfterLastAccount(7'000'000'000ull, false));

        // Once the transport actually disconnects later, polling recovers and tears down cleanly.
        REQUIRE(!launch.expired());
        fake_connected = false;
        host.AdvanceSecondarySlots(7'500'000'000ull);
        REQUIRE(launch.expired());
        REQUIRE(host.slots_[1].phase == SingleWindowLiveHost::SlotPhase::Empty);
        REQUIRE(host.slots_[1].disconnect_lease == nullptr);
        host.Shutdown();
    }

    static void MandatoryRenderConfirmationRegression() {
        SingleWindowLiveHost host;
        host.accountless_exit_ = []() noexcept {};
        host.projection_backend_ =
            std::make_unique<adapters::presentation::unity::UnityViewProjectionBackend>(nullptr);
        host.InitializeHostComposition(HostIncarnation{5});
        host.presentation_ = std::make_unique<bootstrap::presentation::PresentationComposition>(
            host.host_composition_->Registry(), host, nullptr);
        host.active_ = true;

        // Without an active URP render observer, neutral mode must refuse to declare ready.
        REQUIRE(!host.projection_backend_->IsRenderObserverActive());
        host.SetNeutralAuthVerifier([]() noexcept { return false; });
        host.CaptureNeutralHost(reinterpret_cast<void*>(0x1000));
        REQUIRE(!host.host_.Ready());

        // Even if host_ were ready and a view were visible across 3 frames, neutral mode
        // with observer inactive must NEVER verify startup_loading_ without pipeline render confirmation.
        host.startup_loading_.MarkEngineReady();
        const auto opened = host.host_composition_->Registry().BeginOpen(OwnerTag{1});
        REQUIRE(opened.Succeeded());
        REQUIRE(host.host_composition_->Registry().Publish(opened.key) == TransitionStatus::Applied);
        const bool observer_active = host.projection_backend_->IsRenderObserverActive();
        const bool require_render = host.IsNeutral() || observer_active;
        REQUIRE(require_render);
        REQUIRE(!host.startup_loading_.Observe(opened.key, 10u, true, false, require_render));
        REQUIRE(!host.startup_loading_.Observe(opened.key, 11u, true, false, require_render));
        REQUIRE(!host.startup_loading_.Observe(opened.key, 12u, true, false, require_render));
        REQUIRE(!host.startup_loading_.IsVerified());
        REQUIRE(host.LoadingPhase() == presentation::viewport::StartupLoadingPhase::ViewAttaching);
        host.Shutdown();
    }

    static void NeutralBootstrapWatchdogRegression() {
        // ApplyManagedArguments must fail closed when bootstrap is unprepared or module is null.
        NeutralHostBootstrap unprepared;
        REQUIRE(!unprepared.ApplyManagedArguments(nullptr));

#ifdef _WIN32
        static std::atomic<int> watchdog_fires{0};
        watchdog_fires.store(0, std::memory_order_release);

        wchar_t prev_game[64]{};
        wchar_t prev_release[64]{};
        const bool had_game = GetEnvironmentVariableW(L"ZAAP_GAME", prev_game, 64) > 0;
        const bool had_release = GetEnvironmentVariableW(L"ZAAP_RELEASE", prev_release, 64) > 0;
        SetEnvironmentVariableW(L"ZAAP_GAME", L"dofus");
        SetEnvironmentVariableW(L"ZAAP_RELEASE", L"main");

        {
            NeutralHostBootstrap timed_out;
            REQUIRE(timed_out.Prepare(L"C:\\Dummy\\Dofus.exe", L""));
            REQUIRE(!timed_out.ApplyManagedArguments(nullptr));
            timed_out.Activate([]() noexcept { watchdog_fires.fetch_add(1, std::memory_order_acq_rel); }, 40u);
            for (int i = 0; i < 40 && watchdog_fires.load(std::memory_order_acquire) == 0; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            REQUIRE(watchdog_fires.load(std::memory_order_acquire) == 1);
            timed_out.Shutdown();
        }
        {
            watchdog_fires.store(0, std::memory_order_release);
            NeutralHostBootstrap disarmed;
            REQUIRE(disarmed.Prepare(L"C:\\Dummy\\Dofus.exe", L""));
            disarmed.Activate([]() noexcept { watchdog_fires.fetch_add(1, std::memory_order_acq_rel); }, 60u);
            REQUIRE(disarmed.MarkReady());
            REQUIRE(disarmed.IsReady());
            std::this_thread::sleep_for(std::chrono::milliseconds(90));
            REQUIRE(watchdog_fires.load(std::memory_order_acquire) == 0);
            disarmed.Shutdown();
        }

        SetEnvironmentVariableW(L"ZAAP_GAME", had_game ? prev_game : nullptr);
        SetEnvironmentVariableW(L"ZAAP_RELEASE", had_release ? prev_release : nullptr);
#endif
    }

    static void FirstRenderTimeoutRegression() {
        // Technical host is ready, Account 1 is attached in ViewAttaching, but URP
        // never confirms first render. Loading must NOT remain stuck indefinitely (30s cap).
        {
            static int render_timeout_exits = 0;
            render_timeout_exits = 0;
            Projector projector;
            SingleWindowPipeServer queue;
            SingleWindowLiveHost host;
            host.pipe_server_ = &queue;
            host.accountless_exit_ = []() noexcept { ++render_timeout_exits; };
            host.InitializeHostComposition(HostIncarnation{6});
            host.presentation_ = std::make_unique<bootstrap::presentation::PresentationComposition>(
                host.host_composition_->Registry(), projector, nullptr);
            host.presentation_->Viewport().UpdateHostLayout(1920, 1080, 1.0f, false, 0u);
            host.active_ = true;
            host.host_.identity = {1, 2, 3};
            for (std::size_t i = 0; i < 2; ++i) {
                auto& view = host.ViewAt(i);
                view.camera_component_gchandle = 10 + i;
                view.ui_document_gchandle = 20 + i;
                view.panel_settings_gchandle = 30 + i;
            }
            REQUIRE(host.host_.Ready());
            host.startup_loading_.MarkEngineReady();
            host.received_launch_ = true;
            REQUIRE(host.PublishAccount(1));
            host.slots_[1].phase = SingleWindowLiveHost::SlotPhase::CompositorRunning;
            host.SelectAvailableAccount(1'000'000'000ull);
            REQUIRE(!host.startup_loading_.Observe(host.slots_[1].session_key, 10u, true, false, true));
            REQUIRE(host.LoadingPhase() == presentation::viewport::StartupLoadingPhase::ViewAttaching);

            host.TickNeutralHost(2'000'000'000ull);
            host.TickNeutralHost(31'999'999'999ull);
            REQUIRE(render_timeout_exits == 0);
            host.TickNeutralHost(32'000'000'000ull);
            REQUIRE(render_timeout_exits == 1);
            host.TickNeutralHost(90'000'000'000ull);
            REQUIRE(render_timeout_exits == 1);
            host.Shutdown();
        }

        // Technical host is ready, Account 1 launch received, stuck in AccountsLoading
        // (never reaches ViewAttaching). Must time out at 60s instead of hanging forever.
        {
            static int load_timeout_exits = 0;
            load_timeout_exits = 0;
            SingleWindowPipeServer queue;
            SingleWindowLiveHost host;
            host.pipe_server_ = &queue;
            host.accountless_exit_ = []() noexcept { ++load_timeout_exits; };
            host.InitializeHostComposition(HostIncarnation{7});
            host.active_ = true;
            host.host_.identity = {1, 2, 3};
            host.host_.surface.camera_component_gchandle = 10;
            host.host_.surface.ui_document_gchandle = 20;
            host.host_.surface.panel_settings_gchandle = 30;
            REQUIRE(host.host_.Ready());
            host.startup_loading_.MarkEngineReady();
            host.received_launch_ = true;
            host.slots_[1].phase = SingleWindowLiveHost::SlotPhase::CompositorBooting;

            host.TickNeutralHost(5'000'000'000ull);
            host.TickNeutralHost(64'999'999'999ull);
            REQUIRE(load_timeout_exits == 0);
            host.TickNeutralHost(65'000'000'000ull);
            REQUIRE(load_timeout_exits == 1);
            host.Shutdown();
        }
    }

    static void DisconnectDiscoveryFailureRegression() {
        static int fake_transport_class = 1;
        static int fake_options_class = 2;
        static int fake_method_token = 4;

        adapters::sessions::dofus::SessionControlBindings ctrl{};
        ctrl.object_get_class = [](void*) -> void* { return nullptr; };
        ctrl.is_assignable_from = [](void* a, void* b) -> bool { return a == b; };
        ctrl.gchandle_new = [](void*, bool) -> std::uintptr_t { return 88u; };
        ctrl.gchandle_free = [](std::uintptr_t) {};
        ctrl.runtime_invoke = [](const void*, void*, void**, void** exc) -> void* {
            if (exc) *exc = nullptr;
            return nullptr;
        };
        ctrl.transport_class = &fake_transport_class;
        ctrl.options_class = &fake_options_class;
        ctrl.transport_is_connected_method = &fake_method_token;
        ctrl.transport_is_connected_fn = [](void*, const void*) -> bool { return true; };
        ctrl.transport_disconnect_method = &fake_method_token;
        ctrl.transport_disconnect_fn = reinterpret_cast<void*>(&fake_method_token);
        ctrl.options_save_all_method = &fake_method_token;
        ctrl.options_save_all_fn = [](void*, bool, const void*) {};
        REQUIRE(ctrl.Complete());

        SingleWindowLiveHost host;
        host.InitializeHostComposition(HostIncarnation{8});
        host.presentation_ = std::make_unique<bootstrap::presentation::PresentationComposition>(
            host.host_composition_->Registry(), host, nullptr);
        host.accountless_exit_ = []() noexcept {};
        host.received_launch_ = true;
        // Discovery bindings intentionally incomplete -> DiscoverCompositorSession fails.
        host.session_backend_ = std::make_unique<adapters::sessions::dofus::Il2CppSessionBackend>(
            adapters::sessions::dofus::SessionObjectBindings{}, ctrl);
        host.active_ = true;
        host.ViewAt(1).camera_component_gchandle = 11;
        host.ViewAt(1).ui_document_gchandle = 21;
        host.ViewAt(1).panel_settings_gchandle = 31;
        REQUIRE(host.PublishAccount(1));
        host.slots_[1].identity = {0x1234, 0x2345, 0x3456};
        host.slots_[1].phase = SingleWindowLiveHost::SlotPhase::SessionObserved;

        // When discovery fails for a previously observed live session, BeginGracefulSlotClose
        // must quarantine the slot instead of falling through to TeardownSecondarySlot.
        host.BeginGracefulSlotClose(1u, 1'000'000'000ull);
        REQUIRE(host.slots_[1].phase == SingleWindowLiveHost::SlotPhase::DisconnectFailed);
        REQUIRE(!host.IsIdleAfterLastAccount(2'000'000'000ull, false));
        host.Shutdown();
    }

    static void FrameTimeHistogramPercentiles() {
        SingleWindowLiveHost::FrameTimeHistogram hist{};
        REQUIRE(hist.PercentileMs(0.50) == 0.0);
        // 90 frames at 10.2 ms (bin 20 -> 10.25 ms), 9 frames at 20.1 ms (bin 40 -> 20.25 ms),
        // 1 spike at 80.0 ms (overflow bin -> max_ms = 80.0).
        for (int i = 0; i < 90; ++i) hist.Record(10'200'000ull);
        for (int i = 0; i < 9; ++i) hist.Record(20'100'000ull);
        hist.Record(80'000'000ull);
        REQUIRE(hist.samples == 100u);
        REQUIRE(hist.PercentileMs(0.50) > 9.9 && hist.PercentileMs(0.50) < 10.6);
        REQUIRE(hist.PercentileMs(0.95) > 19.9 && hist.PercentileMs(0.95) < 20.6);
        REQUIRE(hist.PercentileMs(0.99) >= 20.0);
        REQUIRE(hist.max_ns == 80'000'000ull);

        // Regression (P2.4): 99 frames at 70 ms + 1 spike at 500 ms MUST report ~70 ms for
        // p50/p95/p99 and keep max_ns = 500 ms separately (never 500 ms for all percentiles).
        SingleWindowLiveHost::FrameTimeHistogram heavy{};
        for (int i = 0; i < 99; ++i) heavy.Record(70'000'000ull);
        heavy.Record(500'000'000ull);
        REQUIRE(heavy.PercentileMs(0.50) >= 68.0 && heavy.PercentileMs(0.50) <= 72.0);
        REQUIRE(heavy.PercentileMs(0.95) >= 68.0 && heavy.PercentileMs(0.95) <= 72.0);
        REQUIRE(heavy.PercentileMs(0.99) >= 68.0 && heavy.PercentileMs(0.99) <= 72.0);
        REQUIRE(heavy.OverflowCount() == 0u);
        REQUIRE(!heavy.PercentileOverflowed(0.99));
        REQUIRE(heavy.max_ns == 500'000'000ull);

        // Multiple values in the overflow bin (>= 2048 ms): percentiles MUST report the
        // explicit lower bound (2048 ms) + overflow count, keeping max_ns separate (never 9000 ms).
        SingleWindowLiveHost::FrameTimeHistogram overflowed{};
        for (int i = 0; i < 99; ++i) overflowed.Record(2'500'000'000ull);
        overflowed.Record(9'000'000'000ull);
        REQUIRE(overflowed.OverflowCount() == 100u);
        REQUIRE(overflowed.PercentileOverflowed(0.50));
        REQUIRE(overflowed.PercentileMs(0.50) == SingleWindowLiveHost::FrameTimeHistogram::kOverflowThresholdMs);
        REQUIRE(overflowed.PercentileMs(0.95) == SingleWindowLiveHost::FrameTimeHistogram::kOverflowThresholdMs);
        REQUIRE(overflowed.PercentileMs(0.99) == SingleWindowLiveHost::FrameTimeHistogram::kOverflowThresholdMs);
        REQUIRE(overflowed.max_ns == 9'000'000'000ull);

        // Changing account counts keeps per-account-count histograms completely independent.
        SingleWindowLiveHost host{};
        host.perf_.frames_by_accounts[1].Record(10'000'000ull);
        host.perf_.frames_by_accounts[2].Record(30'000'000ull);
        host.perf_.frames_by_accounts[8].Record(80'000'000ull);
        REQUIRE(host.perf_.frames_by_accounts[1].samples == 1u);
        REQUIRE(host.perf_.frames_by_accounts[2].samples == 1u);
        REQUIRE(host.perf_.frames_by_accounts[8].samples == 1u);
        REQUIRE(host.perf_.frames_by_accounts[1].PercentileMs(0.50) < 12.0);
        REQUIRE(host.perf_.frames_by_accounts[2].PercentileMs(0.50) > 28.0 &&
                host.perf_.frames_by_accounts[2].PercentileMs(0.50) < 32.0);
        REQUIRE(host.perf_.frames_by_accounts[8].PercentileMs(0.50) > 78.0 &&
                host.perf_.frames_by_accounts[8].PercentileMs(0.50) < 84.0);
    }

    static void StallSamplerOptInAndExcludesPlayerInternals() {
        // P2.5: UnityPlayer.dll unwind metadata MUST be excluded; non-Player modules allowed.
        REQUIRE(!MainThreadStallSampler::ShouldInspectModuleUnwind("UnityPlayer.dll"));
        REQUIRE(!MainThreadStallSampler::ShouldInspectModuleUnwind("unityplayer.dll"));
        REQUIRE(!MainThreadStallSampler::ShouldInspectModuleUnwind(""));
        REQUIRE(!MainThreadStallSampler::ShouldInspectModuleUnwind(nullptr));
        const std::string truncated_name(128u, 'x');
        REQUIRE(!MainThreadStallSampler::ShouldInspectModuleUnwind(truncated_name.c_str()));
        REQUIRE(MainThreadStallSampler::ShouldInspectModuleUnwind("GameAssembly.dll"));
        REQUIRE(MainThreadStallSampler::ShouldInspectModuleUnwind("version.dll"));

        // P2.5: Stall sampler is strictly opt-in (OFF by default on SingleWindowLiveHost,
        // even when a module handle is bound during InitializeOnMainThread).
        SingleWindowLiveHost host{};
#ifdef _WIN32
        host.game_assembly_module_ = static_cast<void*>(GetModuleHandleW(nullptr));
#endif
        REQUIRE(!host.IsStallSamplerEnabled());
        REQUIRE(!host.IsStallSamplerRunning());
        host.InitializeOnMainThread();
        REQUIRE(!host.IsStallSamplerRunning());
        host.Shutdown();
    }

    static void HostIncarnationMonotonicAcrossReinit() {
        // Re-initializing on the same host owner MUST allocate a strictly greater
        // HostIncarnation from its member sequence and reject stale keys from prior incarnations.
        SingleWindowLiveHost host{};
        host.InitializeOnMainThread();
        REQUIRE(host.host_composition_ != nullptr);
        const auto inc1 = host.host_composition_->Incarnation();
        const auto open1 = host.host_composition_->Registry().BeginOpen(core::sessions::OwnerTag{1});
        REQUIRE(open1.Succeeded());
        REQUIRE(host.host_composition_->Registry().Publish(open1.key) ==
                core::sessions::TransitionStatus::Applied);

        host.main_thread_initialized_ = false;
        host.InitializeOnMainThread();
        REQUIRE(host.host_composition_ != nullptr);
        const auto inc2 = host.host_composition_->Incarnation();
        REQUIRE(inc2.value > inc1.value);
        // Key from incarnation 1 MUST be rejected by incarnation 2's SessionRegistry.
        REQUIRE(!host.host_composition_->Registry().IsReady(open1.key));
        REQUIRE(host.host_composition_->Registry().Close(open1.key) ==
                core::sessions::CloseStatus::WrongHostIncarnation);
        host.Shutdown();
    }

    static void LastAccountWaitsForUnloadAndObligationsAndParityWithDirectHost() {
        // Experimental host: last-account removal MUST wait for BOTH pending scene unload
        //    AND pending SessionRegistry obligations before declaring idle shutdown ready.
        {
            SingleWindowLiveHost host{};
            host.accountless_exit_ = []() noexcept {};
            host.InitializeOnMainThread();
            host.received_launch_ = true;

            auto& reg = host.host_composition_->Registry();
            const auto opened = reg.BeginOpen(core::sessions::OwnerTag{1});
            REQUIRE(opened.Succeeded());
            bool release_pending = true;
            const auto ob = reg.ReserveObligation(
                opened.key,
                core::sessions::ObligationSpec{[&]() {
                    return release_pending ? core::sessions::ReleaseOutcome::Pending
                                           : core::sessions::ReleaseOutcome::Completed;
                }});
            REQUIRE(ob.has_value());
            REQUIRE(reg.CommitObligation(opened.key, *ob) == core::sessions::TransitionStatus::Applied);
            REQUIRE(reg.Publish(opened.key) == core::sessions::TransitionStatus::Applied);

            // Scene unload pending keeps IsIdleAfterLastAccount false even after grace period.
            host.slots_[1].teardown_status.scene_unload_requested = true;
            host.slots_[1].teardown_status.scene_unload_observed_complete = false;
            REQUIRE(reg.Close(opened.key) == core::sessions::CloseStatus::ClosedLogicallyPendingDrain);
            REQUIRE(!host.IsIdleAfterLastAccount(1'000'000'000ull, false));
            REQUIRE(!host.IsIdleAfterLastAccount(2'000'000'000ull, false));

            // Clearing unload still blocks while obligation drain is pending!
            host.slots_[1].teardown_status.scene_unload_observed_complete = true;
            REQUIRE(!host.IsIdleAfterLastAccount(3'000'000'000ull, false));
            REQUIRE(!host.IsIdleAfterLastAccount(4'000'000'000ull, false));

            // Confirming obligation release unblocks clean idle shutdown after grace window.
            REQUIRE(reg.CompletePendingRelease(opened.key, *ob) ==
                    core::sessions::TransitionStatus::Applied);
            REQUIRE(reg.IsPhysicallyClosed(opened.key));
            REQUIRE(!host.IsIdleAfterLastAccount(5'000'000'000ull, false));  // Arms grace timer.
            REQUIRE(host.IsIdleAfterLastAccount(5'300'000'000ull, false));   // Grace elapsed -> ready!
            host.Shutdown();
        }

        // Direct provider (no profiles) vs Experimental host parity on the exact same
        //    admission -> world/combat/mailbox progression -> faulted close -> shutdown sequence.
        auto run_core_sequence = [](bootstrap::host::HostComposition& comp) {
            auto& reg = comp.Registry();
            auto& mb = comp.Mailbox();
            auto& worlds = comp.Worlds();
            auto& combat = comp.Combat();

            const auto oa = reg.BeginOpen(core::sessions::OwnerTag{10});
            const auto ob = reg.BeginOpen(core::sessions::OwnerTag{20});
            REQUIRE(oa.Succeeded() && ob.Succeeded());
            REQUIRE(reg.Publish(oa.key) == core::sessions::TransitionStatus::Applied);
            REQUIRE(reg.Publish(ob.key) == core::sessions::TransitionStatus::Applied);

            REQUIRE(worlds.BeginMapLoad(oa.key, 100) == core::worlds::WorldMutationStatus::Applied);
            REQUIRE(worlds.ActivateMap(oa.key, 100, 1) == core::worlds::WorldMutationStatus::Applied);
            const auto cbt = combat.BeginCombat(oa.key);
            REQUIRE(cbt.has_value());
            REQUIRE(mb.WorldRevisionOf(oa.key)->combat_revision == *cbt);

            core::events::EventEnvelope ev{};
            ev.target = oa.key;
            ev.category = core::events::EventCategory::Combat;
            ev.revision_guard.expected_combat_revision = *cbt;
            REQUIRE(mb.Enqueue(std::move(ev)).Accepted());
            REQUIRE(mb.DeliverOne(oa.key, [](const core::events::EventEnvelope&) { return true; }).outcome ==
                    core::events::DeliveryOutcome::Applied);

            // Fault session B explicitly while A closes cleanly.
            REQUIRE(reg.Fault(ob.key, core::sessions::FaultReason::ExternalFault) ==
                    core::sessions::CloseStatus::ClosedWithFault);
            REQUIRE(reg.IsReady(oa.key));
            REQUIRE(reg.Close(oa.key) == core::sessions::CloseStatus::ClosedPhysically);
            REQUIRE(mb.HostAccounting().IsDrained());
            reg.BeginHostShutdown();
            REQUIRE(worlds.ActiveWorldCount() == 0u);
            REQUIRE(combat.ActiveSequenceCount() == 0u);
            return std::make_pair(reg.HostObligationBalance().IsPhysicallyClear(),
                                  reg.CanCompleteHostShutdown());
        };

        bootstrap::host::HostComposition direct_comp(
            core::sessions::HostIncarnation{101}, nullptr, nullptr, nullptr);
        const auto direct_result = run_core_sequence(direct_comp);

        SingleWindowLiveHost exp_host{};
        exp_host.InitializeOnMainThread();
        const auto exp_result = run_core_sequence(*exp_host.host_composition_);
        exp_host.Shutdown();

        REQUIRE(direct_result == exp_result);
        REQUIRE(direct_result.first && direct_result.second);
    }

    static void HostGcProfileTiers() {
        const auto low = ComputeHostGcProfile(8192u);
        REQUIRE(low.initial_heap_mib == 256u);
        REQUIRE(low.InitialHeapBytes() == 256ull * 1024ull * 1024ull);
        REQUIRE(low.free_space_divisor == 3u);
        REQUIRE(low.unmap_threshold == 3u);
        REQUIRE(low.force_unmap_on_gcollect);

        const auto mid = ComputeHostGcProfile(16384u);
        REQUIRE(mid.initial_heap_mib == 512u);
        REQUIRE(mid.free_space_divisor == 2u);
        REQUIRE(mid.unmap_threshold == 3u);
        REQUIRE(mid.force_unmap_on_gcollect);

        const auto fallback = ComputeHostGcProfile(0u);
        REQUIRE(fallback.initial_heap_mib == mid.initial_heap_mib);
        REQUIRE(fallback.free_space_divisor == mid.free_space_divisor);

        const auto high = ComputeHostGcProfile(32768u);
        REQUIRE(high.initial_heap_mib == 512u);
        REQUIRE(high.InitialHeapBytes() == 512ull * 1024ull * 1024ull);
        REQUIRE(high.free_space_divisor == 2u);
        REQUIRE(high.unmap_threshold == 3u);
        REQUIRE(high.force_unmap_on_gcollect);
    }

    static void HostCompositionFrameAndMailboxIntegration() {
        Projector projector;
        SingleWindowLiveHost host;
        host.accountless_exit_ = []() noexcept {};
        host.InitializeHostComposition(HostIncarnation{9});
        host.presentation_ = std::make_unique<bootstrap::presentation::PresentationComposition>(
            host.host_composition_->Registry(), projector, nullptr);
        host.active_ = true;
        host.main_thread_initialized_ = true;
        host.host_.identity = {1, 2, 3};
        for (std::size_t i = 0; i < 2; ++i) {
            auto& view = host.ViewAt(i);
            view.camera_component_gchandle = 10 + i;
            view.ui_document_gchandle = 20 + i;
            view.panel_settings_gchandle = 30 + i;
        }
        REQUIRE(host.PublishAccount(1));
        host.slots_[1].phase = SingleWindowLiveHost::SlotPhase::CompositorRunning;
        const auto key = host.slots_[1].session_key;

        // Enqueue a close command via RequestAccountClose -> SessionMailbox, then verify
        // FrameCoordinator deduplicates duplicate passes of the same frame token and delivers once.
        REQUIRE(host.RequestAccountClose(key));
        core::diagnostics::FrameObservationInput f1{};
        f1.engine_frame_token = 42u;
        f1.compositor_id = 1u;
        f1.timestamp_ns = 1'000'000u;

        const auto step1 = host.host_composition_->FrameCoordinator().OnCompositorPass(f1);
        REQUIRE(step1.ran_logical_frame_work);
        REQUIRE(step1.events_dispatched == 1u);
        REQUIRE(host.mailbox_close_events_delivered_ == 1u);

        const auto step1_dup = host.host_composition_->FrameCoordinator().OnCompositorPass(f1);
        REQUIRE(!step1_dup.ran_logical_frame_work);
        REQUIRE(step1_dup.events_dispatched == 0u);
        REQUIRE(host.host_composition_->FrameTracker().LogicalFrameCount() == 1u);
        REQUIRE(host.host_composition_->Registry().ActiveSessionCount() == 1u);

        host.Shutdown();

        // Regression matrix (8 scenarios): 1 or 2 sessions x pass 5 or 6 x new or duplicate frame.
        // On duplicate-frame passes (same engine_frame_token), AdvanceSecondarySlots must NOT tear
        // down the session before the next logical frame delivers the queued SessionMailbox event.
        std::uint64_t inc_id = 10u;
        for (const std::size_t session_count : {std::size_t{1u}, std::size_t{2u}}) {
            for (const std::uint64_t target_pass : {5ull, 6ull}) {
                for (const bool new_frame : {true, false}) {
                    Projector p2;
                    SingleWindowLiveHost h2;
                    h2.accountless_exit_ = []() noexcept {};
                    h2.InitializeHostComposition(HostIncarnation{inc_id++});
                    h2.presentation_ = std::make_unique<bootstrap::presentation::PresentationComposition>(
                        h2.host_composition_->Registry(), p2, nullptr);
                    h2.active_ = true;
                    h2.main_thread_initialized_ = true;
                    h2.host_.identity = {1, 2, 3};
                    for (std::size_t i = 0; i <= session_count; ++i) {
                        auto& view = h2.ViewAt(i);
                        view.camera_component_gchandle = 10 + i;
                        view.ui_document_gchandle = 20 + i;
                        view.panel_settings_gchandle = 30 + i;
                    }
                    REQUIRE(h2.PublishAccount(1));
                    h2.slots_[1].phase = SingleWindowLiveHost::SlotPhase::CompositorRunning;
                    const auto k1 = h2.slots_[1].session_key;
                    SessionKey k2{};
                    if (session_count == 2u) {
                        REQUIRE(h2.PublishAccount(2));
                        h2.slots_[2].phase = SingleWindowLiveHost::SlotPhase::CompositorRunning;
                        k2 = h2.slots_[2].session_key;
                    }
                    REQUIRE(h2.host_composition_->Registry().ActiveSessionCount() == session_count);

                    // Prime frame token 100 before requesting close so duplicate-frame runs reuse 100.
                    core::diagnostics::FrameObservationInput prime{};
                    prime.engine_frame_token = 100u;
                    prime.compositor_id = 1u;
                    prime.timestamp_ns = 1'000'000u;
                    REQUIRE(h2.host_composition_->FrameCoordinator().OnCompositorPass(prime).ran_logical_frame_work);

                    h2.logical_frame_counter_ = target_pass - 1u;
                    REQUIRE(h2.RequestAccountClose(k1));

                    core::diagnostics::FrameObservationInput obs{};
                    obs.engine_frame_token = new_frame ? 101u : 100u;
                    obs.compositor_id = 1u;
                    obs.timestamp_ns = 2'000'000u;
                    h2.OnCompositorPass(
                        nullptr, true, true,
                        core::diagnostics::MainThreadProofSource::HostEngineReference, obs);

                    if (new_frame) {
                        REQUIRE(h2.mailbox_close_events_delivered_ == 1u);
                        if (target_pass == 5ull) {
                            REQUIRE(h2.host_composition_->Registry().IsReady(k1));
                        } else {
                            REQUIRE(!h2.host_composition_->Registry().IsReady(k1));
                            REQUIRE(h2.host_composition_->Registry().ActiveSessionCount() == session_count - 1u);
                        }
                    } else {
                        // Duplicate pass must never tear down k1 before its mailbox event is delivered.
                        REQUIRE(h2.mailbox_close_events_delivered_ == 0u);
                        REQUIRE(h2.host_composition_->Registry().IsReady(k1));
                        // Subsequent logical frame delivers the queued close event reliably.
                        core::diagnostics::FrameObservationInput next{};
                        next.engine_frame_token = 101u;
                        next.compositor_id = 1u;
                        next.timestamp_ns = 3'000'000u;
                        h2.OnCompositorPass(
                            nullptr, true, true,
                            core::diagnostics::MainThreadProofSource::HostEngineReference, next);
                        REQUIRE(h2.mailbox_close_events_delivered_ == 1u);
                    }
                    if (session_count == 2u) {
                        REQUIRE(h2.host_composition_->Registry().IsReady(k2));
                    }
                    h2.Shutdown();
                }
            }
        }

        // Regression matrix (36 scenarios): 2 sessions x 6 passes-per-frame cadences (1..6) x
        // 6 initial pass_counter offsets (0..5) over 120 logical frames. Every scenario must
        // deliver the close event, complete closure of session A, and keep session B ready.
        for (std::uint64_t passes_per_frame = 1u; passes_per_frame <= 6u; ++passes_per_frame) {
            for (std::uint64_t initial_pass = 0u; initial_pass < 6u; ++initial_pass) {
                Projector p3;
                SingleWindowLiveHost h3;
                h3.accountless_exit_ = []() noexcept {};
                h3.InitializeHostComposition(HostIncarnation{inc_id++});
                h3.presentation_ = std::make_unique<bootstrap::presentation::PresentationComposition>(
                    h3.host_composition_->Registry(), p3, nullptr);
                h3.active_ = true;
                h3.main_thread_initialized_ = true;
                h3.pass_counter_ = initial_pass;
                h3.host_.identity = {1, 2, 3};
                for (std::size_t i = 0; i <= 2u; ++i) {
                    auto& view = h3.ViewAt(i);
                    view.camera_component_gchandle = 10 + i;
                    view.ui_document_gchandle = 20 + i;
                    view.panel_settings_gchandle = 30 + i;
                }
                REQUIRE(h3.PublishAccount(1));
                h3.slots_[1].phase = SingleWindowLiveHost::SlotPhase::CompositorRunning;
                const auto ka = h3.slots_[1].session_key;
                REQUIRE(h3.PublishAccount(2));
                h3.slots_[2].phase = SingleWindowLiveHost::SlotPhase::CompositorRunning;
                const auto kb = h3.slots_[2].session_key;

                REQUIRE(h3.RequestAccountClose(ka));
                std::uint64_t ts = 1'000'000u;
                for (std::uint64_t frame = 1u; frame <= 120u; ++frame) {
                    for (std::uint64_t p = 0u; p < passes_per_frame; ++p) {
                        core::diagnostics::FrameObservationInput obs{};
                        obs.engine_frame_token = frame;
                        obs.compositor_id = p + 1u;
                        obs.timestamp_ns = ts;
                        ts += 100'000u;
                        h3.OnCompositorPass(
                            nullptr, true, true,
                            core::diagnostics::MainThreadProofSource::HostEngineReference, obs);
                    }
                }
                REQUIRE(h3.mailbox_close_events_delivered_ == 1u);
                REQUIRE(!h3.host_composition_->Registry().IsReady(ka));
                REQUIRE(h3.host_composition_->Registry().IsReady(kb));
                REQUIRE(h3.host_composition_->Registry().ActiveSessionCount() == 1u);
                h3.Shutdown();
            }
        }
    }

    static void StartupAndBootTimeoutsIndependentOfPassCadence() {
        // Verify ZaapLinking (10 s) and CompositorBooting (60 s) timeouts depend strictly on
        // monotonic elapsed time and never expire prematurely at high passes-per-frame cadences.
        constexpr std::uint64_t kFrameNs = 16'666'667ull;  // ~60 FPS
        constexpr std::uint64_t kStartNs = 1'000'000'000ull;
        std::uint64_t inc_id = 1000u;

        for (const std::uint64_t passes_per_frame : {1ull, 2ull, 3ull, 6ull, 8ull, 9ull}) {
            // ZaapLinking must stay alive up to 9.9 s and time out once >= 10.0 s.
            {
                Projector projector;
                SingleWindowLiveHost host;
                host.accountless_exit_ = []() noexcept {};
                host.InitializeHostComposition(HostIncarnation{inc_id++});
                host.presentation_ = std::make_unique<bootstrap::presentation::PresentationComposition>(
                    host.host_composition_->Registry(), projector, nullptr);
                host.zaap_backend_ = std::make_unique<adapters::sessions::dofus::ZaapBootstrapBackend>(nullptr);
                host.projection_backend_ =
                    std::make_unique<adapters::presentation::unity::UnityViewProjectionBackend>(nullptr);
                host.active_ = true;
                host.main_thread_initialized_ = true;
                host.host_.identity = {1, 2, 3};
                host.host_.surface.camera_component_gchandle = 10;
                host.host_.surface.ui_document_gchandle = 20;
                host.host_.surface.panel_settings_gchandle = 30;
                host.slots_[1].phase = SingleWindowLiveHost::SlotPhase::ZaapLinking;
                host.slots_[1].phase_started_ns = kStartNs;
                host.slots_[1].phase_started_logical_frame = 0u;

                std::uint64_t expired_frame = 0u;
                std::uint64_t expired_elapsed_ns = 0u;
                for (std::uint64_t frame = 1u; frame <= 650u; ++frame) {
                    const std::uint64_t frame_ts = kStartNs + frame * kFrameNs;
                    for (std::uint64_t p = 0u; p < passes_per_frame; ++p) {
                        core::diagnostics::FrameObservationInput obs{};
                        obs.engine_frame_token = frame;
                        obs.compositor_id = p + 1u;
                        obs.timestamp_ns = frame_ts + p * 50'000ull;
                        host.OnCompositorPass(
                            nullptr, true, true,
                            core::diagnostics::MainThreadProofSource::HostEngineReference, obs);
                    }
                    if (expired_frame == 0u &&
                        host.slots_[1].phase == SingleWindowLiveHost::SlotPhase::Empty) {
                        expired_frame = frame;
                        expired_elapsed_ns = frame_ts - kStartNs;
                        break;
                    }
                }
                REQUIRE(expired_frame >= 600u && expired_frame <= 606u);
                REQUIRE(expired_elapsed_ns >= SingleWindowLiveHost::kZaapLinkTimeoutNs);
                REQUIRE(expired_elapsed_ns < SingleWindowLiveHost::kZaapLinkTimeoutNs + 150'000'000ull);
                host.Shutdown();
            }

            // CompositorBooting must stay alive before 60.0 s and time out once >= 60.0 s.
            {
                Projector projector;
                SingleWindowLiveHost host;
                host.accountless_exit_ = []() noexcept {};
                host.InitializeHostComposition(HostIncarnation{inc_id++});
                host.presentation_ = std::make_unique<bootstrap::presentation::PresentationComposition>(
                    host.host_composition_->Registry(), projector, nullptr);
                host.zaap_backend_ = std::make_unique<adapters::sessions::dofus::ZaapBootstrapBackend>(nullptr);
                host.projection_backend_ =
                    std::make_unique<adapters::presentation::unity::UnityViewProjectionBackend>(nullptr);
                host.secondary_bootstrap_ = std::make_unique<adapters::sessions::dofus::SecondaryCompositorBootstrap>(
                    adapters::sessions::dofus::SecondaryCompositorBindings{});
                host.active_ = true;
                host.main_thread_initialized_ = true;
                host.host_.identity = {1, 2, 3};
                host.host_.surface.camera_component_gchandle = 10;
                host.host_.surface.ui_document_gchandle = 20;
                host.host_.surface.panel_settings_gchandle = 30;
                host.slots_[1].phase = SingleWindowLiveHost::SlotPhase::CompositorBooting;
                host.slots_[1].phase_started_ns = kStartNs;
                host.slots_[1].phase_started_logical_frame = 0u;

                // Advance 600 logical frames (10 s) at high pass cadence: must NOT expire yet.
                for (std::uint64_t frame = 1u; frame <= 600u; ++frame) {
                    const std::uint64_t frame_ts = kStartNs + frame * kFrameNs;
                    for (std::uint64_t p = 0u; p < passes_per_frame; ++p) {
                        core::diagnostics::FrameObservationInput obs{};
                        obs.engine_frame_token = frame;
                        obs.compositor_id = p + 1u;
                        obs.timestamp_ns = frame_ts + p * 50'000ull;
                        host.OnCompositorPass(
                            nullptr, true, true,
                            core::diagnostics::MainThreadProofSource::HostEngineReference, obs);
                    }
                }
                REQUIRE(host.slots_[1].phase == SingleWindowLiveHost::SlotPhase::CompositorBooting);

                // Jump monotonic clock to 59.9 s (still below 60 s): must stay CompositorBooting.
                for (std::uint64_t frame = 601u; frame <= 612u; ++frame) {
                    const std::uint64_t ts = kStartNs + 59'900'000'000ull + (frame - 601u) * 1'000'000ull;
                    for (std::uint64_t p = 0u; p < passes_per_frame; ++p) {
                        core::diagnostics::FrameObservationInput obs{};
                        obs.engine_frame_token = frame;
                        obs.compositor_id = p + 1u;
                        obs.timestamp_ns = ts;
                        host.OnCompositorPass(
                            nullptr, true, true,
                            core::diagnostics::MainThreadProofSource::HostEngineReference, obs);
                    }
                }
                REQUIRE(host.slots_[1].phase == SingleWindowLiveHost::SlotPhase::CompositorBooting);

                // Cross 60.0 s: must time out cleanly on the next periodic tick.
                for (std::uint64_t frame = 613u; frame <= 624u; ++frame) {
                    const std::uint64_t ts = kStartNs + SingleWindowLiveHost::kCompositorBootTimeoutNs +
                                             (frame - 613u) * kFrameNs;
                    for (std::uint64_t p = 0u; p < passes_per_frame; ++p) {
                        core::diagnostics::FrameObservationInput obs{};
                        obs.engine_frame_token = frame;
                        obs.compositor_id = p + 1u;
                        obs.timestamp_ns = ts;
                        host.OnCompositorPass(
                            nullptr, true, true,
                            core::diagnostics::MainThreadProofSource::HostEngineReference, obs);
                    }
                }
                REQUIRE(host.slots_[1].phase == SingleWindowLiveHost::SlotPhase::Empty);
                host.Shutdown();
            }
        }
    }

    static void TwoPhaseClientQuitKeepsNeutralOptionsGuardArmedAndSavesVisibleSlotLast() {
        using adapters::lifecycle::dofus::Il2CppLifecycleBackend;
        using adapters::lifecycle::dofus::LifecycleTargetSymbols;
        using adapters::sessions::dofus::SecondaryCompositorBindings;
        using adapters::sessions::dofus::SecondaryCompositorBootstrap;
        using adapters::sessions::dofus::SecondarySlotViewBinding;

        struct FakeObj {
            int kind = 0;
            void* bus = nullptr;
            void* container = nullptr;
            std::uint8_t is_running = 1u;
        };
        struct FakeField {
            int id = 0;
        };
        struct FakeQuitEnv {
            std::vector<void*> handles{};
            std::vector<void*> save_order{};
            FakeField f_comp_bus{1};
            FakeField f_comp_running{2};
            FakeField f_opts_bus{3};
            FakeField f_opts_container{4};
            FakeField f_zaap_link{5};
            FakeField f_opt_flag0{6};
            FakeField f_opt_flag1{7};
            FakeField f_opt_flag2{8};
            FakeField f_layers_list{9};
            FakeField f_layer_order{10};
            FakeField f_layer_name{11};
            FakeField f_layer_slot{12};
            int dummy_class_go = 1;
            int dummy_class_comp = 2;
            int dummy_class_obj = 3;
            int dummy_save_method = 4;
            int dummy_layer_class = 5;
            int dummy_layer_ctor = 6;
            int dummy_list_method = 7;
            void* next_bus = nullptr;
            void* static_link = nullptr;
            void* static_layers_list = nullptr;
            void* static_layer_obj = nullptr;
            std::uint8_t static_flags[3]{1u, 0u, 0u};
            std::vector<std::unique_ptr<FakeObj>> owned{};

            FakeObj* Make(int kind, void* bus = nullptr) {
                owned.push_back(std::make_unique<FakeObj>(FakeObj{kind, bus, nullptr, 1u}));
                return owned.back().get();
            }
        };

        static FakeQuitEnv* s_env = nullptr;
        FakeQuitEnv env{};
        s_env = &env;

        SecondaryCompositorBindings b{};
        b.game_object_class = &env.dummy_class_go;
        b.game_compositor_class = &env.dummy_class_comp;
        b.event_bus_class = &env.dummy_class_obj;
        b.launcher_service_class = &env.dummy_class_obj;
        b.system_object_class = &env.dummy_class_obj;
        b.compositor_bus_field = &env.f_comp_bus;
        b.compositor_running_field = &env.f_comp_running;
        b.launcher_service_bus_field = &env.f_comp_bus;
        b.options_bus_field = &env.f_opts_bus;
        b.option_container_fields[0] = &env.f_opts_container;
        b.launcher_primary_link_static_field = &env.f_zaap_link;
        b.options_loaded_static_fields = {&env.f_opt_flag0, &env.f_opt_flag1, &env.f_opt_flag2};
        b.ui_layers_list_static_field = &env.f_layers_list;
        b.ui_layers_slot_static_fields.fill(&env.f_layer_slot);
        b.ui_layer_class = &env.dummy_layer_class;
        b.ui_layer_ctor = &env.dummy_layer_ctor;
        b.ui_layer_order_field = &env.f_layer_order;
        b.ui_layer_name_field = &env.f_layer_name;
        b.class_get_method_from_name = [](void*, const char*, int) -> const void* {
            return &s_env->dummy_list_method;
        };
        b.options_save_all_method = &env.dummy_save_method;
        env.static_layers_list = env.Make(50);
        env.static_layer_obj = env.Make(51);
        b.object_new = [](void* cls) -> void* {
            return s_env->Make(cls == &s_env->dummy_class_go ? 1 : 2);
        };
        b.object_get_class = [](void*) -> void* { return &s_env->dummy_class_obj; };
        b.string_new = [](const char*) -> void* { return s_env->Make(9); };
        b.string_length = [](void*) -> std::int32_t { return 0; };
        b.string_chars = [](void*) -> const wchar_t* { return L""; };
        b.gchandle_new = [](void* obj, bool) -> std::uintptr_t {
            s_env->handles.push_back(obj);
            return s_env->handles.size();
        };
        b.new_weak_handle = [](void* obj, bool) -> std::uintptr_t {
            s_env->handles.push_back(obj);
            return s_env->handles.size();
        };
        b.gchandle_get_target = [](std::uintptr_t h) -> void* {
            if (h == 0u || h > s_env->handles.size()) return nullptr;
            return s_env->handles[h - 1u];
        };
        b.gchandle_free = [](std::uintptr_t h) {
            if (h > 0u && h <= s_env->handles.size()) s_env->handles[h - 1u] = nullptr;
        };
        b.field_get_value = [](void* obj, void* field, void* out) {
            auto* o = static_cast<FakeObj*>(obj);
            auto* f = static_cast<FakeField*>(field);
            if (!o || !f || !out) return;
            if (f->id == 1 || f->id == 3) {
                std::memcpy(out, &o->bus, sizeof(void*));
            } else if (f->id == 2) {
                std::memcpy(out, &o->is_running, sizeof(std::uint8_t));
            } else if (f->id == 4) {
                std::memcpy(out, &o->container, sizeof(void*));
            }
        };
        b.field_static_get_value = [](void* field, void* out) {
            auto* f = static_cast<FakeField*>(field);
            if (!f || !out) return;
            if (f->id == 5) std::memcpy(out, &s_env->static_link, sizeof(void*));
            else if (f->id >= 6 && f->id <= 8) std::memcpy(out, &s_env->static_flags[f->id - 6], 1u);
            else if (f->id == 9) std::memcpy(out, &s_env->static_layers_list, sizeof(void*));
            else if (f->id == 12) std::memcpy(out, &s_env->static_layer_obj, sizeof(void*));
        };
        b.field_static_set_value = [](void* field, void* val) {
            auto* f = static_cast<FakeField*>(field);
            if (!f) return;
            if (f->id == 5) s_env->static_link = val;
            else if (f->id >= 6 && f->id <= 8 && val) {
                std::memcpy(&s_env->static_flags[f->id - 6], val, 1u);
            } else if (f->id == 9) {
                s_env->static_layers_list = val;
            }
        };
        b.runtime_invoke = [](const void* mi, void* obj, void**, void** exc) -> void* {
            if (exc) *exc = nullptr;
            if (mi == &s_env->dummy_save_method) {
                s_env->save_order.push_back(obj);
            }
            return nullptr;
        };
        b.type_get_object = [](const void* t) -> void* { return const_cast<void*>(t); };
        b.class_get_type = [](void* c) -> const void* { return c; };
        b.game_object_ctor = &env.dummy_class_go;
        b.game_object_set_active = [](void*, bool, const void*) {};
        b.game_object_add_component = [](void*, void*, const void*) -> void* {
            return s_env->Make(2, s_env->next_bus);
        };
        b.object_destroy = [](void*, const void*) {};
        b.object_dont_destroy_on_load = [](void*, const void*) {};
        b.object_is_alive = [](void* obj, const void*) -> bool { return obj != nullptr; };
        b.scene_manager_move_game_object = [](void*, std::int32_t, const void*) {};
        b.scene_manager_get_active_scene = [](const void*) -> std::int32_t { return 1; };
        b.scene_manager_set_active_scene = [](std::int32_t, const void*) -> bool { return true; };

        auto boot = std::make_unique<SecondaryCompositorBootstrap>(b);
        REQUIRE(boot->IsResolved());
        boot->SetNeutralHostMode(true);
        FakeObj* bus0 = env.Make(10);
        FakeObj* comp0 = env.Make(2, bus0);
        boot->RegisterPrimaryCompositor(comp0);

        FakeObj* bus1 = env.Make(10);
        FakeObj* bus2 = env.Make(10);
        FakeObj* c0 = env.Make(20);
        FakeObj* c1 = env.Make(20);
        FakeObj* c2 = env.Make(20);
        FakeObj* svc0 = env.Make(30, bus0); svc0->container = c0;
        FakeObj* svc1 = env.Make(30, bus1); svc1->container = c1;
        FakeObj* svc2 = env.Make(30, bus2); svc2->container = c2;

        auto make_bind = [&](std::int32_t scene) {
            SecondarySlotViewBinding bind{};
            bind.scene_handle = scene;
            bind.zaap_link_gchandle = b.gchandle_new(env.Make(40), false);
            bind.camera_gchandle = b.gchandle_new(env.Make(41), false);
            bind.ui_object_gchandle = b.gchandle_new(env.Make(42), false);
            bind.ui_document_gchandle = b.gchandle_new(env.Make(43), false);
            return bind;
        };
        env.next_bus = bus1;
        REQUIRE(boot->SpawnSecondaryCompositor(1u, make_bind(101)));
        env.next_bus = bus2;
        REQUIRE(boot->SpawnSecondaryCompositor(2u, make_bind(102)));
        boot->HandleOptionsLoadAll(svc1, 0, nullptr, nullptr);
        boot->HandleOptionsLoadAll(svc2, 0, nullptr, nullptr);
        boot->SetVisibleSlot(1u);

        SingleWindowLiveHost host;
        host.accountless_exit_ = []() noexcept {};
        host.host_.identity.compositor_handle = reinterpret_cast<std::uintptr_t>(comp0);
        host.secondary_bootstrap_ = std::move(boot);
        host.active_.store(true, std::memory_order_release);
        host.main_thread_initialized_ = true;

        void* comp1 = host.secondary_bootstrap_->InspectSlot(1u).compositor_instance;
        void* comp2 = host.secondary_bootstrap_->InspectSlot(2u).compositor_instance;
        REQUIRE(comp1 != nullptr && comp2 != nullptr);

        // Wire two-phase quit callbacks + primary-compositor filter through Il2CppLifecycleBackend.
        // Simulate Unity visiting secondary compositors BEFORE the neutral slot 0 compositor!
        std::vector<int> lifecycle_order{};
        Il2CppLifecycleBackend lc(
            nullptr,
            LifecycleTargetSymbols{},
            nullptr,
            [&]() {
                lifecycle_order.push_back(1);
                host.OnClientQuit();
            },
            [&]() {
                lifecycle_order.push_back(2);
                host.OnClientPostQuit();
            });
        lc.SetClientQuitOriginalFilter(
            [&](void* comp) { return host.ShouldRunOriginalClientQuit(comp); });

        // Secondary slot 1 quits first: saves slot 2 then visible slot 1, destroys secondary slots,
        //    suppresses secondary original quit, and keeps secondary_bootstrap_ ARMED for slot 0!
        lc.HandleNativeApplicationQuit(comp1, nullptr);
        REQUIRE(env.save_order.size() == 2u);
        REQUIRE(env.save_order[0] == svc2);
        REQUIRE(env.save_order[1] == svc1);
        REQUIRE(host.secondary_bootstrap_ != nullptr);
        REQUIRE(!host.shutdown_completed_.load(std::memory_order_acquire));
        REQUIRE(!host.secondary_bootstrap_->InspectSlot(1u).spawned);
        REQUIRE(!host.secondary_bootstrap_->InspectSlot(2u).spawned);
        REQUIRE(lifecycle_order.size() == 1u);

        // Secondary slot 2 quits next: still suppressed, hooks still armed.
        lc.HandleNativeApplicationQuit(comp2, nullptr);
        REQUIRE(host.secondary_bootstrap_ != nullptr);
        REQUIRE(!host.shutdown_completed_.load(std::memory_order_acquire));

        // Neutral slot 0 quits last: option-save guards MUST still block slot 0's OnGameStopped /
        //    SaveAllOptionsManager / OptionsContainerJson.Save BEFORE OnClientPostQuit uninstalls hooks.
        static int s_neutral_fallbacks = 0;
        s_neutral_fallbacks = 0;
        host.secondary_bootstrap_->HandleOptionsGameStopped(
            svc0, nullptr, [](void*, void*, const void*) { ++s_neutral_fallbacks; }, nullptr);
        host.secondary_bootstrap_->HandleOptionsSaveAll(
            svc0, true, [](void*, bool, const void*) { ++s_neutral_fallbacks; }, nullptr);
        host.secondary_bootstrap_->HandleOptionsContainerSave(
            c0, [](void*, const void*) { ++s_neutral_fallbacks; }, nullptr);
        REQUIRE(s_neutral_fallbacks == 0);
        REQUIRE(host.secondary_bootstrap_->InspectOptionsStats().neutral_saves_skipped == 3u);

        lc.HandleNativeApplicationQuit(comp0, nullptr);
        REQUIRE(lifecycle_order.back() == 2);
        REQUIRE(host.secondary_bootstrap_ == nullptr);
        REQUIRE(host.shutdown_completed_.load(std::memory_order_acquire));

        // Calling Shutdown() after two-phase quit completes must remain idempotent.
        host.Shutdown();
        REQUIRE(env.save_order.size() == 2u);
        s_env = nullptr;
    }

    static void ClosingLastAccountReportsShutdownInsteadOfAccountLoading() {
        SingleWindowLiveHost host;
        host.accountless_exit_ = []() noexcept {};
        host.startup_loading_.MarkEngineReady();
        const SessionKey k1{HostIncarnation{1u}, SessionId{1u}, SessionGeneration{1u}};
        REQUIRE(!host.IsClosingLastAccount());

        // Complete initial render verification (attach on frame 1, confirm render on frame 2).
        REQUIRE(!host.startup_loading_.Observe(k1, 1u, true, true, true));
        REQUIRE(host.startup_loading_.Observe(k1, 2u, true, true, true));
        host.received_launch_ = true;

        // While a slot is live and not closing, we are NOT closing the last account.
        host.slots_[1].phase = SingleWindowLiveHost::SlotPhase::SessionObserved;
        REQUIRE(!host.IsClosingLastAccount());

        // Once the last account starts disconnecting (or close is requested), feedback switches to closing.
        host.slots_[1].close_requested = true;
        REQUIRE(host.IsClosingLastAccount());
        host.slots_[1].close_requested = false;
        host.slots_[1].phase = SingleWindowLiveHost::SlotPhase::Disconnecting;
        REQUIRE(host.IsClosingLastAccount());

        // Empty slots during disconnect cleanup must not bring back the loading screen.
        host.slots_[1].phase = SingleWindowLiveHost::SlotPhase::Empty;
        REQUIRE(host.IsClosingLastAccount());

        // If a new account starts linking while draining, feedback returns to loading.
        host.slots_[2].phase = SingleWindowLiveHost::SlotPhase::ZaapLinking;
        REQUIRE(!host.IsClosingLastAccount());
    }

    static void AccountsUiTriggersOperateWithoutDiagnosticHotkeys() {
        Projector projector;
        SingleWindowLiveHost host;
        host.accountless_exit_ = []() noexcept {};
        host.InitializeHostComposition(HostIncarnation{12});
        auto& registry = host.host_composition_->Registry();
        host.presentation_ = std::make_unique<bootstrap::presentation::PresentationComposition>(
            registry, projector, nullptr);
        host.presentation_->Viewport().UpdateHostLayout(1920, 1080, 1.0f, false, 0u);
        host.active_ = true;
        host.host_.identity = {1, 2, 3};
        for (std::size_t i = 0; i < 3; ++i) {
            auto& view = host.ViewAt(i);
            view.camera_component_gchandle = 10 + i;
            view.ui_document_gchandle = 20 + i;
            view.panel_settings_gchandle = 30 + i;
        }
        // Diagnostic triggers are deliberately null — production UI must work without them.
        REQUIRE(host.selection_trigger_ == nullptr);
        REQUIRE(host.close_trigger_ == nullptr);

        REQUIRE(host.PublishAccount(1));
        REQUIRE(host.PublishAccount(2));
        host.slots_[1].phase = SingleWindowLiveHost::SlotPhase::CompositorRunning;
        host.slots_[2].phase = SingleWindowLiveHost::SlotPhase::CompositorRunning;
        const auto k1 = host.slots_[1].session_key;
        const auto k2 = host.slots_[2].session_key;

        host.SelectAvailableAccount(100u);
        REQUIRE(projector.visible == k1);

        auto& ui = host.presentation_->AccountsUi();
        REQUIRE(host.SyncAccountTabs() == 1u);
        std::size_t allocations = 0u;
        allocation_counter = &allocations;
        for (int cycle = 0; cycle < 1000; ++cycle) REQUIRE(host.SyncAccountTabs() == 1u);
        allocation_counter = nullptr;
        std::cout << "steady_tab_sync_allocations=" << allocations << "\n";
        REQUIRE(allocations == 0u);
        REQUIRE(ui.Tabs().Count() == 2u);
        host.slots_[1].close_requested = true;
        REQUIRE(host.SyncAccountTabs() == SingleWindowLiveHost::kMaxSlots);
        REQUIRE(ui.Tabs().Count() == 1u);
        REQUIRE(ui.Tabs().OrderedEntries().front().key == k2);
        REQUIRE(ui.Tabs().OrderedEntries().front().label == "Compte 2");
        host.slots_[1].close_requested = false;
        REQUIRE(host.SyncAccountTabs() == 1u);
        auto make_tab = [](SessionKey key, const char* name) {
            single_window::presentation::tabs::TabEntry e{};
            e.key = key;
            e.switchable = true;
            e.status = single_window::presentation::tabs::TabStatus::InGame;
            e.label = name;
            return e;
        };
        ui.SyncAccounts({make_tab(k1, "One"), make_tab(k2, "Two")}, k1);

        // Queue a selection via AccountsUiCoordinator and verify host consumes it without selection_trigger_.
        ui.RequestSelectSession(k2);
        const auto requested = ui.PollRequestedSession();
        REQUIRE(requested == k2);
        REQUIRE(host.presentation_->Coordinator().SwitchToSession(*requested, 200u).succeeded);
        REQUIRE(projector.visible == k2);

        // Queue a close for k1, retire k1, reopen slot 1 with a new generation k1_new -> stale close discarded.
        ui.RequestCloseSession(k1);
        host.CloseAccount(1);
        host.ViewAt(1).camera_component_gchandle = 11;
        host.ViewAt(1).ui_document_gchandle = 21;
        host.ViewAt(1).panel_settings_gchandle = 31;
        REQUIRE(host.PublishAccount(1));
        host.slots_[1].phase = SingleWindowLiveHost::SlotPhase::CompositorRunning;
        const auto k1_new = host.slots_[1].session_key;
        REQUIRE(k1_new != k1);

        ui.SyncAccounts({make_tab(k1_new, "OneNew"), make_tab(k2, "Two")}, k2);
        REQUIRE(!ui.PollRequestedClose().has_value());
        REQUIRE(registry.IsReady(k1_new));
        REQUIRE(projector.visible == k2);

        host.Shutdown();
    }

    static void LiveHostPortableConvergenceEndToEnd() {
        // Verifies that SingleWindowLiveHost actually instantiates and executes HostLifetime,
        // SessionScheduler (via FrameCoordinator), EventSource, WorldReader, SequenceReader,
        // and SharedAssetHost on its live path (not only in isolated unit tests).
        Projector projector;
        SingleWindowLiveHost host;
        host.accountless_exit_ = []() noexcept {};
        host.InitializeHostComposition(HostIncarnation{42});
        host.presentation_ = std::make_unique<bootstrap::presentation::PresentationComposition>(
            host.host_composition_->Registry(), projector, nullptr);
        host.active_ = true;
        host.main_thread_initialized_ = true;
        host.host_.identity = {1, 2, 3};
        for (std::size_t i = 0; i < 3; ++i) {
            auto& view = host.ViewAt(i);
            view.camera_component_gchandle = 100 + i;
            view.ui_document_gchandle = 200 + i;
            view.panel_settings_gchandle = 300 + i;
        }

        REQUIRE(host.host_lifetime_ != nullptr && host.host_lifetime_->IsStarted());
        REQUIRE(host.event_source_ != nullptr);
        REQUIRE(host.world_reader_ != nullptr);
        REQUIRE(host.sequence_reader_ != nullptr);
        REQUIRE(host.host_composition_->Assets() != nullptr);

        core::diagnostics::FrameObservationInput untrusted_pass{};
        untrusted_pass.engine_frame_token = 91u;
        const auto initial_passes = host.pass_counter_;
        bool worker_is_main = true;
        std::thread worker([&] {
            worker_is_main = host.live_lifecycle_provider_.IsOnMainThread();
            host.OnCompositorPass(nullptr, false, true,
                core::diagnostics::MainThreadProofSource::HostEngineReference, untrusted_pass);
        });
        worker.join();
        host.OnCompositorPass(nullptr, false, true,
            core::diagnostics::MainThreadProofSource::None, untrusted_pass);
        REQUIRE(!worker_is_main && host.live_lifecycle_provider_.IsOnMainThread());
        REQUIRE(host.pass_counter_ == initial_passes && host.current_engine_frame_ != 91u);

        // A partially assembled host must not fall back to publishing directly
        // through the registry or advertising an account without a reader.
        auto sequencer = std::move(host.sequence_reader_);
        REQUIRE(!host.PublishAccount(1));
        host.sequence_reader_ = std::move(sequencer);
        auto lifetime = std::move(host.host_lifetime_);
        REQUIRE(!host.PublishAccount(1));
        host.host_lifetime_ = std::move(lifetime);
        REQUIRE(host.host_composition_->Registry().ActiveSessionCount() == 0u);
        REQUIRE(host.live_session_provider_.ActiveBoundCount() == 0u);

        REQUIRE(host.PublishAccount(1));
        host.slots_[1].phase = SingleWindowLiveHost::SlotPhase::CompositorRunning;
        const auto key1 = host.slots_[1].session_key;
        const auto old_sub = host.slots_[1].close_subscription;
        const auto old_world = host.slots_[1].world_binding;
        const auto old_seq = host.slots_[1].sequencer_binding;
        REQUIRE(old_sub.IsValid() && old_world.IsValid() && old_seq.IsValid());

        for (unsigned cycle = 0; cycle < 20; ++cycle) {
            // The final binding fails after the first two have been acquired.
            const auto occupied = host.sequence_reader_->BindSequencer(
                adapters::worlds::dofus::SequencerSourceId{2u}, key1);
            REQUIRE(occupied.has_value());
            REQUIRE(!host.PublishAccount(2));
            REQUIRE(!host.slots_[2].session_key.IsValid());
            REQUIRE(host.host_composition_->Registry().ActiveSessionCount() == 1u);
            REQUIRE(host.live_session_provider_.ActiveBoundCount() == 1u);
            REQUIRE(host.event_source_->ActiveProducerCount() == 1u);
            REQUIRE(!host.world_reader_->OwnerOf(adapters::worlds::dofus::WorldSourceId{2u}));
            REQUIRE(host.sequence_reader_->RevokeSequencerBinding(*occupied));
            REQUIRE(host.PublishAccount(2));
            host.CloseAccount(2);
            REQUIRE(host.event_source_->IsSubscriptionActive(old_sub));
        }

        // WorldReader + SequenceReader sync directly into SessionMailbox!
        std::uint64_t map_rev = 0u;
        REQUIRE(host.world_reader_->OnMapLoadStarted(old_world, 777u, &map_rev) ==
                adapters::worlds::dofus::WorldAdapterStatus::Accepted);
        REQUIRE(host.world_reader_->OnMapActivated(old_world, 777u, map_rev) ==
                adapters::worlds::dofus::WorldAdapterStatus::Accepted);
        const auto cbt_rev = host.sequence_reader_->OnCombatStarted(old_seq);
        REQUIRE(cbt_rev.has_value());
        const auto mb_rev = host.host_composition_->Mailbox().WorldRevisionOf(key1);
        REQUIRE(mb_rev.has_value() && mb_rev->map_revision == map_rev &&
                mb_rev->combat_revision == *cbt_rev);

        core::events::EventEnvelope unrelated{};
        unrelated.target = key1;
        unrelated.payload_tag = 0x434C4F53u;
        unrelated.category = core::events::EventCategory::Network;
        REQUIRE(host.HandleMailboxEnvelope(unrelated));
        REQUIRE(!host.slots_[1].close_requested && host.mailbox_close_events_delivered_ == 0u);
        unrelated.category = core::events::EventCategory::Lifecycle;
        unrelated.order.source = SingleWindowLiveHost::kCloseEventSource;
        REQUIRE(host.HandleMailboxEnvelope(unrelated));
        REQUIRE(!host.slots_[1].close_requested && host.mailbox_close_events_delivered_ == 0u);

        // RequestAccountClose publishes via EventSource and is delivered via FrameCoordinator's SessionScheduler!
        REQUIRE(host.RequestAccountClose(key1));
        unrelated.order.source = core::events::SourceId{2u};
        REQUIRE(host.HandleMailboxEnvelope(unrelated));
        REQUIRE(host.mailbox_close_events_delivered_ == 0u);
        core::diagnostics::FrameObservationInput pass{};
        pass.engine_frame_token = 1u;
        pass.compositor_id = 1u;
        pass.timestamp_ns = 1'000'000ull;
        host.OnCompositorPass(reinterpret_cast<void*>(0x1000), true, true,
                              core::diagnostics::MainThreadProofSource::HostEngineReference, pass);
        REQUIRE(host.mailbox_close_events_delivered_ == 1u);
        REQUIRE(host.host_composition_->FrameCoordinator().Scheduler().Telemetry().total_units_dispatched >= 1u);

        // Close and reopen slot 1 -> stale bindings from generation 1 MUST be rejected!
        host.CloseAccount(1);
        REQUIRE(host.PublishAccount(1));
        host.slots_[1].phase = SingleWindowLiveHost::SlotPhase::CompositorRunning;
        const auto key2 = host.slots_[1].session_key;
        REQUIRE(key2 != key1);

        adapters::events::dofus::IncomingEventData stale_ev{};
        stale_ev.payload_tag = 0x434C4F53u;
        REQUIRE(!host.event_source_->EmitSynchronous(old_sub, std::move(stale_ev)).Accepted());
        REQUIRE(host.world_reader_->OnMapLoadStarted(old_world, 888u) !=
                adapters::worlds::dofus::WorldAdapterStatus::Accepted);
        REQUIRE(!host.sequence_reader_->OnCombatEnded(old_seq, *cbt_rev));

        // Shutdown goes through HostLifetime cleanly and records ordered audit trail.
        host.Shutdown();
        REQUIRE(!host.host_lifetime_->IsStarted());
        REQUIRE(host.host_lifetime_->CanCompleteShutdown());
        REQUIRE(!host.host_lifetime_->AuditLog().empty());
    }

    static void ExternalHostObserverAndLaunchQueue() {
        SingleWindowLiveHost host;
        struct ObserverState {
            int frame_calls = 0;
            int shutdown_calls = 0;
            std::vector<std::size_t> closed_slots{};
        } obs_state{};

        SingleWindowLiveHost::ExternalHostObserver obs{};
        obs.on_logical_frame = [](void* ud) noexcept {
            static_cast<ObserverState*>(ud)->frame_calls += 1;
        };
        obs.on_slot_closed = [](std::size_t slot, void* ud) noexcept {
            static_cast<ObserverState*>(ud)->closed_slots.push_back(slot);
        };
        obs.on_shutdown = [](void* ud) noexcept {
            static_cast<ObserverState*>(ud)->shutdown_calls += 1;
        };
        obs.user_data = &obs_state;
        host.SetExternalObserver(obs);

        // Enqueue external launches with explicit preferred slots (rejecting out-of-range slots).
        const auto p1 = ExternalLaunchFixture();
        {
            SingleWindowLiveHost before_start;
            REQUIRE(before_start.EnqueueExternalLaunch(p1, 1));
            before_start.Shutdown();
            REQUIRE(before_start.PendingExternalLaunchCount() == 0u);
            REQUIRE(!before_start.EnqueueExternalLaunch(p1, 1));
        }
        REQUIRE(host.EnqueueExternalLaunch(p1, 2));
        REQUIRE(!host.EnqueueExternalLaunch(p1, 99));
        REQUIRE(host.PendingExternalLaunchCount() == 1u);

        // Verify RequestCloseSlot routes to RequestAccountClose and fires on_slot_closed on teardown.
        Projector projector;
        host.InitializeHostComposition(HostIncarnation{4});
        auto& registry = host.host_composition_->Registry();
        host.presentation_ = std::make_unique<bootstrap::presentation::PresentationComposition>(
            registry, projector, nullptr);
        host.active_ = true;
        host.host_.identity = {1, 2, 3};
        for (std::size_t i = 0; i < 3; ++i) {
            auto& view = host.ViewAt(i);
            view.camera_component_gchandle = 10 + i;
            view.ui_document_gchandle = 20 + i;
            view.panel_settings_gchandle = 30 + i;
        }
        REQUIRE(host.PublishAccount(2));
        host.slots_[2].phase = SingleWindowLiveHost::SlotPhase::CompositorRunning;
        bool cross_thread = true;
        const auto published_key = host.slots_[2].session_key;
        std::thread worker([&] {
            cross_thread = host.RequestCloseSlot(2);
            host.host_lifetime_->CloseSession(published_key);
        });
        worker.join();
        REQUIRE(!cross_thread && !host.slots_[2].close_requested);
        REQUIRE(host.live_session_provider_.IsSessionBound(published_key));
        REQUIRE(host.RequestCloseSlot(2));
        REQUIRE(!host.RequestCloseSlot(0));
        REQUIRE(!host.RequestCloseSlot(9));
        // TeardownSecondarySlot fires on_slot_closed exactly once (idempotent on empty slot).
        host.TeardownSecondarySlot(2);
        REQUIRE(obs_state.closed_slots.size() == 1u);
        REQUIRE(obs_state.closed_slots[0] == 2u);
        host.TeardownSecondarySlot(2);
        REQUIRE(obs_state.closed_slots.size() == 1u);

        host.BeginShutdownBeforeClientQuit();
        REQUIRE(host.PendingExternalLaunchCount() == 0u);
        REQUIRE(!host.EnqueueExternalLaunch(p1, 2));
        host.Shutdown();
        REQUIRE(obs_state.shutdown_calls == 1);
        REQUIRE(!host.EnqueueExternalLaunch(p1, 2));
        REQUIRE(host.PendingExternalLaunchCount() == 0u);
    }
    static void PeriodicMaintenanceAndPerfHeartbeat() {
        SingleWindowLiveHost host;
        const auto directory = std::filesystem::temp_directory_path() /
            ("sw_heartbeat_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        REQUIRE(std::filesystem::create_directory(directory));
        const auto tmp_log = directory / "heartbeat.log";
        std::error_code ec;
        host.log_path_ = tmp_log;

        constexpr std::uint64_t kSec = 1'000'000'000ull;
        // First call seeds baseline timestamps without emitting a heartbeat.
        host.RunPeriodicMaintenance(10ull * kSec, 2u);
        REQUIRE(host.perf_.heartbeats_logged == 0u);

        // Before 5 minutes (300 s): still 0 heartbeats.
        host.RunPeriodicMaintenance(299ull * kSec, 2u);
        REQUIRE(host.perf_.heartbeats_logged == 0u);

        // At +300 s and +600 s: emits one perf_heartbeat line each.
        host.RunPeriodicMaintenance(310ull * kSec, 3u);
        REQUIRE(host.perf_.heartbeats_logged == 1u);
        host.RunPeriodicMaintenance(610ull * kSec, 5u);
        REQUIRE(host.perf_.heartbeats_logged == 2u);

        host.LogShutdownMemorySummary();
        host.LogLine("session=rejected slot=1 detail=private-session");
        host.LogLine("projection=failed detail=private-view\nhost=unexpected");
        host.LogLine("host=partial\r\nhost=unexpected");
        host.LogLine("host=long " + std::string(16384u, 'x') + "private-tail");

        std::ifstream in(tmp_log, std::ios::binary);
        REQUIRE(in.is_open());
        std::string content;
        char chunk[1024]{};
        while (in.good()) {
            in.read(chunk, sizeof(chunk));
            if (in.gcount() > 0) content.append(chunk, static_cast<std::size_t>(in.gcount()));
        }
        in.close();
        const auto alias = directory / "alias";
        std::filesystem::create_hard_link(tmp_log, alias);
        host.LogLine("session=closed");
        const bool shared_file_untouched = std::filesystem::file_size(alias) == content.size();
        std::filesystem::remove(alias, ec);
        std::filesystem::remove(tmp_log, ec);
        std::filesystem::remove(directory, ec);
        host.log_path_.clear();
        REQUIRE(shared_file_untouched);

        REQUIRE(content.find("perf_heartbeat uptime_s=300 accounts=3") != std::string::npos);
        REQUIRE(content.find("perf_heartbeat uptime_s=600 accounts=5") != std::string::npos);
        REQUIRE(content.find("perf_memory_shutdown ") != std::string::npos);
        REQUIRE(content.find("heartbeats=2") != std::string::npos);
        REQUIRE(content.find("session=rejected slot=1") != std::string::npos);
        REQUIRE(content.find("projection=failed") != std::string::npos);
        REQUIRE(content.find("private-") == std::string::npos);
        REQUIRE(content.find("host=unexpected") == std::string::npos);
        REQUIRE(content.find("host=partial") != std::string::npos);
    }
    static void HostLogResidesInSharedEngineLogsDirectory() {
        SingleWindowLiveHost host;
        const auto client_dir = std::filesystem::temp_directory_path() /
            ("sw_hostlog_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        const auto profiles_dir = client_dir / "missing_profiles";
        std::error_code ec;
        REQUIRE(std::filesystem::create_directory(client_dir));
        int dummy_module = 0;
        REQUIRE(!host.InitializeHost(&dummy_module, client_dir, profiles_dir, nullptr, nullptr));
        const auto root_log = client_dir / "single-window-host.log";
        const auto subdir_log = client_dir / "shared-engine-logs" / "single-window-host.log";
        REQUIRE(!std::filesystem::exists(root_log, ec));
        REQUIRE(std::filesystem::exists(subdir_log, ec));
        std::ifstream in(subdir_log, std::ios::binary);
        REQUIRE(in.is_open());
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        in.close();
        REQUIRE(text.find("host=init_begin") != std::string::npos);
        std::filesystem::remove_all(client_dir, ec);
    }
};
}

int main() {
#ifdef _WIN32
    using namespace single_window::experiments::host;
    if (NeutralHostBootstrap::IsDedicatedProcess()) return HostLifetimeTest::DedicatedListener();
    HostLifetimeTest::DedicatedProcessRegression();
#endif
    single_window::experiments::host::HostLifetimeTest::Neutral();
    single_window::experiments::host::HostLifetimeTest::Run();
    single_window::experiments::host::HostLifetimeTest::NeutralZaapLoopback();
    single_window::experiments::host::HostLifetimeTest::StartupTimeoutRegression();
    single_window::experiments::host::HostLifetimeTest::UnconfirmedDisconnectRegression();
    single_window::experiments::host::HostLifetimeTest::MandatoryRenderConfirmationRegression();
    single_window::experiments::host::HostLifetimeTest::NeutralBootstrapWatchdogRegression();
    single_window::experiments::host::HostLifetimeTest::FirstRenderTimeoutRegression();
    single_window::experiments::host::HostLifetimeTest::DisconnectDiscoveryFailureRegression();
    single_window::experiments::host::HostLifetimeTest::FrameTimeHistogramPercentiles();
    single_window::experiments::host::HostLifetimeTest::StallSamplerOptInAndExcludesPlayerInternals();
    single_window::experiments::host::HostLifetimeTest::HostIncarnationMonotonicAcrossReinit();
    single_window::experiments::host::HostLifetimeTest::LastAccountWaitsForUnloadAndObligationsAndParityWithDirectHost();
    single_window::experiments::host::HostLifetimeTest::HostGcProfileTiers();
    single_window::experiments::host::HostLifetimeTest::HostCompositionFrameAndMailboxIntegration();
    single_window::experiments::host::HostLifetimeTest::StartupAndBootTimeoutsIndependentOfPassCadence();
    single_window::experiments::host::HostLifetimeTest::TwoPhaseClientQuitKeepsNeutralOptionsGuardArmedAndSavesVisibleSlotLast();
    single_window::experiments::host::HostLifetimeTest::ClosingLastAccountReportsShutdownInsteadOfAccountLoading();
    single_window::experiments::host::HostLifetimeTest::AccountsUiTriggersOperateWithoutDiagnosticHotkeys();
    single_window::experiments::host::HostLifetimeTest::LiveHostPortableConvergenceEndToEnd();
    single_window::experiments::host::HostLifetimeTest::ExternalHostObserverAndLaunchQueue();
    single_window::experiments::host::HostLifetimeTest::AnimationWorkersDrainBeforeClientQuit();
    single_window::experiments::host::HostLifetimeTest::PeriodicMaintenanceAndPerfHeartbeat();
    single_window::experiments::host::HostLifetimeTest::HostLogResidesInSharedEngineLogsDirectory();
    std::cout << "PASS: experiments_host_lifetime\n";
}
