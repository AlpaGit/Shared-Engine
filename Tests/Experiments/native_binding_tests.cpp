#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>

#include "Runtime/Adapters/Lifecycle/Dofus/HostBoundary.h"
#include "Runtime/Adapters/Lifecycle/Dofus/Il2CppLifecycleBackend.h"
#include "Runtime/Adapters/Lifecycle/Dofus/InlineDetour.h"
#include "Runtime/Adapters/Metrics/Windows/ProcessCounters.h"
#include "Runtime/Adapters/Sessions/Dofus/Il2CppSessionBackend.h"
#include "Runtime/Adapters/Sessions/Dofus/SessionEndpoint.h"
#include "Runtime/Adapters/Sessions/Dofus/SessionMethodDetour.h"
#include "Experiments/NativeTrial/Host/Sw03NativeHost.h"
#include "Runtime/Core/Diagnostics/CapabilityContract.h"
#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

using namespace single_window::adapters::lifecycle::dofus;
using namespace single_window::adapters::metrics::windows;
using namespace single_window::adapters::sessions::dofus;
using namespace single_window::bootstrap::host;
using namespace single_window::core::diagnostics;

int g_failures = 0;

void Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "[FAIL] " << message << "\n";
        ++g_failures;
    }
}

using SampleIntFn = int (*)(int);
InlineDetour* g_active_test_detour = nullptr;
int g_detour_invocations = 0;

int TestDetourCallback(int x) {
    ++g_detour_invocations;
    if (g_active_test_detour != nullptr && g_active_test_detour->Trampoline() != nullptr) {
        SampleIntFn orig = nullptr;
        void* tramp = g_active_test_detour->Trampoline();
        std::memcpy(&orig, &tramp, sizeof(orig));
        return orig(x);
    }
    return -1;
}

void TestPrologueDecoderAndLiveDetour() {
    // Standard push rdi; sub rsp, 0x20 prologue (matches 6-byte non-RIP prologue pattern).
    const std::array<std::uint8_t, 12> valid_prologue_1 = {
        0x40, 0x57, 0x48, 0x83, 0xEC, 0x20, 0x80, 0x3D, 0x05, 0xF7, 0x92, 0x04
    };
    Expect(MeasureSafeX64PrologueBytes(valid_prologue_1.data(), valid_prologue_1.size()) == 6u,
           "Prologue decoder measures 6-byte push rdi + sub rsp, 20h cleanly");

    const std::array<std::uint8_t, 12> valid_prologue_2 = {
        0x40, 0x53, 0x48, 0x83, 0xEC, 0x20, 0x80, 0x3D, 0x96, 0xE0, 0x92, 0x04
    };
    Expect(MeasureSafeX64PrologueBytes(valid_prologue_2.data(), valid_prologue_2.size()) == 6u,
           "Prologue decoder measures 6-byte push rbx + sub rsp, 20h cleanly");

    // RIP-relative mov rax, [rip + disp32] at byte 0 must be refused (0).
    const std::array<std::uint8_t, 8> rip_relative = {
        0x48, 0x8B, 0x05, 0x11, 0x22, 0x33, 0x44, 0xC3
    };
    Expect(MeasureSafeX64PrologueBytes(rip_relative.data(), rip_relative.size()) == 0u,
           "Prologue decoder refuses RIP-relative instruction at byte 0");

    // Short relative branch must be refused (0).
    const std::array<std::uint8_t, 8> short_jmp = {
        0xEB, 0x04, 0x90, 0x90, 0x90, 0x90, 0xC3, 0x90
    };
    Expect(MeasureSafeX64PrologueBytes(short_jmp.data(), short_jmp.size()) == 0u,
           "Prologue decoder refuses short branch in prologue");

#if defined(_WIN32) && defined(_M_X64)
    // Build a live x64 function in RWX memory:
    //   40 57              push rdi
    //   48 83 ec 20        sub rsp, 20h
    //   8d 41 0a           lea eax, [rcx + 10]
    //   48 83 c4 20        add rsp, 20h
    //   5f                 pop rdi
    //   c3                 ret
    const std::array<std::uint8_t, 15> fn_bytes = {
        0x40, 0x57,
        0x48, 0x83, 0xEC, 0x20,
        0x8D, 0x41, 0x0A,
        0x48, 0x83, 0xC4, 0x20,
        0x5F,
        0xC3,
    };

    void* exec_mem = VirtualAlloc(nullptr, 0x1000u, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    Expect(exec_mem != nullptr, "Allocated executable page for live detour test");
    if (exec_mem != nullptr) {
        std::memcpy(exec_mem, fn_bytes.data(), fn_bytes.size());
        FlushInstructionCache(GetCurrentProcess(), exec_mem, fn_bytes.size());

        SampleIntFn target_fn = nullptr;
        std::memcpy(&target_fn, &exec_mem, sizeof(target_fn));
        Expect(target_fn(5) == 15, "Baseline target function returns 15 before detour");

        InlineDetour detour;
        g_active_test_detour = &detour;
        g_detour_invocations = 0;

        const DetourStatus st = detour.Install(exec_mem, reinterpret_cast<void*>(&TestDetourCallback));
        Expect(st == DetourStatus::Installed && detour.IsInstalled() && detour.StolenLength() == 6u,
               "InlineDetour installs cleanly on 6-byte prologue");
        MEMORY_BASIC_INFORMATION mbi{};
        Expect(VirtualQuery(detour.Trampoline(), &mbi, sizeof(mbi)) == sizeof(mbi) &&
                   mbi.Protect == PAGE_EXECUTE_READ,
               "InlineDetour seals trampoline page as PAGE_EXECUTE_READ (W^X, never RWX)");
        Expect(target_fn(5) == 15 && g_detour_invocations == 1,
               "Detoured call invokes callback and runs original via trampoline");
        Expect(target_fn(32) == 42 && g_detour_invocations == 2,
               "Repeated detoured call preserves arguments and return value");

        Expect(detour.Uninstall() && !detour.IsInstalled(),
               "InlineDetour uninstalls cleanly");
        Expect(std::memcmp(exec_mem, fn_bytes.data(), fn_bytes.size()) == 0,
               "Uninstall restores original prologue bytes verbatim");
        Expect(target_fn(5) == 15 && g_detour_invocations == 2,
               "Target executes normally with zero detour invocations after Uninstall");

        // Verify SessionMethodDetour also enforces W^X (PAGE_EXECUTE_READ) on its trampoline page.
        SessionMethodDetour sess_detour;
        const SessionDetourStatus sst =
            sess_detour.Install(exec_mem, reinterpret_cast<void*>(&TestDetourCallback));
        Expect(sst == SessionDetourStatus::Installed && sess_detour.IsInstalled(),
               "SessionMethodDetour installs cleanly on 6-byte prologue");
        MEMORY_BASIC_INFORMATION sess_mbi{};
        Expect(VirtualQuery(sess_detour.Trampoline(), &sess_mbi, sizeof(sess_mbi)) == sizeof(sess_mbi) &&
                   sess_mbi.Protect == PAGE_EXECUTE_READ,
               "SessionMethodDetour seals trampoline page as PAGE_EXECUTE_READ (W^X, never RWX)");
        Expect(sess_detour.Uninstall() && !sess_detour.IsInstalled(),
               "SessionMethodDetour uninstalls cleanly");

        // Unsafe RIP-relative prologue must fail closed without touching target bytes.
        std::uint8_t* bad_target = reinterpret_cast<std::uint8_t*>(exec_mem) + 64u;
        std::memcpy(bad_target, rip_relative.data(), rip_relative.size());
        InlineDetour bad_detour;
        Expect(bad_detour.Install(bad_target, reinterpret_cast<void*>(&TestDetourCallback)) ==
                   DetourStatus::UnsupportedPrologue &&
                   !bad_detour.IsInstalled(),
               "InlineDetour refuses unsupported RIP-relative prologue");
        Expect(std::memcmp(bad_target, rip_relative.data(), rip_relative.size()) == 0,
               "Failed detour leaves target bytes untouched");

        g_active_test_detour = nullptr;
        VirtualFree(exec_mem, 0u, MEM_RELEASE);
    }
#endif
}

void TestWindowsProcessCounters() {
    ProcessCounters counters;
#ifdef _WIN32
    Expect(HasCapability(counters.SupportedCounterCapabilitiesMask(), CapabilityId::ProcessMemoryCounters),
           "Windows ProcessCounters advertises ProcessMemoryCounters");

    // Disabled mask -> zero calls, zero samples.
    const auto empty_when_disabled = counters.Sample(1000u, 0u);
    Expect(empty_when_disabled.empty() && counters.SampleCallCount() == 0u,
           "ProcessCounters does not sample when ProcessMemoryCounters is not enabled");

    const auto empty_wrong_cap = counters.Sample(
        1000u, static_cast<std::uint32_t>(CapabilityId::ProfilerRecorderCounters));
    Expect(empty_wrong_cap.empty() && counters.SampleCallCount() == 0u,
           "ProcessCounters ignores unrelated counter capability masks");

    // Enabled mask -> returns valid live process memory and CPU samples.
    const auto live = counters.Sample(
        2000u, static_cast<std::uint32_t>(CapabilityId::ProcessMemoryCounters));
    Expect(counters.SampleCallCount() == 1u && live.size() == 3u,
           "ProcessCounters collects private bytes, working set, and process CPU time");
    Expect(live[0].IsValidMeasurement() && *live[0].value > 0.0,
           "ProcessCounters reports positive PrivateUsage bytes");
    Expect(live[1].IsValidMeasurement() && *live[1].value > 0.0,
           "ProcessCounters reports positive WorkingSetSize bytes");
    Expect(live[2].IsValidMeasurement() && *live[2].value >= 0.0,
           "ProcessCounters reports non-negative process CPU time");

    counters.Release();
    Expect(counters.IsReleased() && counters.SupportedCounterCapabilitiesMask() == 0u,
           "Released ProcessCounters clears supported capabilities");
    Expect(counters.Sample(3000u, static_cast<std::uint32_t>(CapabilityId::ProcessMemoryCounters)).empty() &&
               counters.SampleCallCount() == 1u,
           "Released ProcessCounters refuses further sampling");
#endif
}

void TestIl2CppBackendsFailClosedWithoutGameAssembly() {
    LifecycleTargetSymbols lc_targets{};
    lc_targets.compositor_base_type = "BaseComp";
    lc_targets.compositor_update_method = "Update";
    lc_targets.game_compositor_type = "GameComp";
    lc_targets.game_compositor_quit_method = "Quit";
    lc_targets.time_type = "Time";
    lc_targets.time_frame_count_method = "get_frameCount";
    lc_targets.sync_context_type = "SynchronizationContext";
    lc_targets.sync_context_get_current_method = "get_Current";
    lc_targets.unity_sync_context_type = "UnitySynchronizationContext";
    lc_targets.unity_sync_context_main_thread_id_method = "get_MainThreadId";
    lc_targets.thread_type = "Thread";
    lc_targets.thread_get_current_method = "get_CurrentThread";
    lc_targets.thread_managed_id_method = "get_ManagedThreadId";

    Il2CppLifecycleBackend lc_null(nullptr, lc_targets, nullptr, nullptr);
    const auto lc_res_null = lc_null.ResolveSymbols();
    Expect(!lc_res_null.ok && lc_res_null.resolved_capabilities_mask == 0u && !lc_null.InstallHooks(),
           "Il2CppLifecycleBackend fails closed with null module handle");

    SessionTargetSymbols sess_targets{};
    sess_targets.game_compositor_type = "GameComp";
    sess_targets.compositor_bus_field = "bus";
    sess_targets.compositor_registry_field = "reg";
    sess_targets.event_bus_type = "Bus";
    sess_targets.connection_type = "Conn";
    sess_targets.connection_bus_field = "cbus";
    sess_targets.options_type = "Opts";

    Il2CppSessionBackend sess_null(nullptr, sess_targets);
    const auto sess_res_null = sess_null.ResolveSymbols();
    Expect(!sess_res_null.ok && sess_res_null.resolved_capabilities_mask == 0u,
           "Il2CppSessionBackend fails closed with null module handle");

#ifdef _WIN32
    HMODULE self_exe = GetModuleHandleW(nullptr);
    Il2CppLifecycleBackend lc_non_il2cpp(self_exe, lc_targets, nullptr, nullptr);
    Expect(!lc_non_il2cpp.ResolveSymbols().ok && !lc_non_il2cpp.InstallHooks(),
           "Il2CppLifecycleBackend fails closed when module lacks IL2CPP exports");

    Il2CppSessionBackend sess_non_il2cpp(self_exe, sess_targets);
    Expect(!sess_non_il2cpp.ResolveSymbols().ok,
           "Il2CppSessionBackend fails closed when module lacks IL2CPP exports");
#endif

    Sw03NativeHost host;
    Sw03AttachConfig cfg{};
    cfg.profiles_root = std::filesystem::temp_directory_path() / "sw_nonexistent_profiles_9876";
    cfg.observed.client_version = "9.9.9.9";
    cfg.observed.engine_version = "6000.0.0f1";
    cfg.observed.assembly_sha256 = std::string(64u, '1');
    cfg.observed.metadata_sha256 = std::string(64u, '2');
    const auto attach_res = host.Attach(cfg);
    Expect(!attach_res.precheck_admitted && !host.IsAttached() && !host.Snapshot().attached,
           "Sw03NativeHost fails closed when profiles directory is missing");
}

void TestObservationVsControlAndMainThreadIdentity(bool emit_summary = false) {
    using single_window::core::events::SessionMailbox;
    using single_window::core::sessions::HostIncarnationSequence;
    using single_window::core::sessions::OwnerTag;
    using single_window::core::sessions::SessionRegistry;

    // Il2CppSessionBackend is strictly observation-only: it must NEVER advertise
    // SessionFactory or SessionTeardown.
    constexpr std::uint32_t kObsCaps = Il2CppSessionBackend::SupportedCapabilitiesMask();
    Expect(HasCapability(kObsCaps, CapabilityId::SessionObservation) &&
               HasCapability(kObsCaps, CapabilityId::ExclusiveOwnerBinding),
           "Il2CppSessionBackend advertises SessionObservation and ExclusiveOwnerBinding");
    Expect(!HasCapability(kObsCaps, CapabilityId::SessionFactory) &&
               !HasCapability(kObsCaps, CapabilityId::SessionTeardown),
           "Il2CppSessionBackend never advertises SessionFactory or SessionTeardown");

    // An observation-only SessionEndpoint must refuse OpenSession() rather than
    // pretending to acquire a real Dofus session.
    SessionEndpointConfig obs_cfg{};
    obs_cfg.provider_revision = "obs-only-test";
    obs_cfg.available_capabilities_mask = kObsCaps;
    SessionEndpoint obs_endpoint(obs_cfg);
    Expect(HasCapability(obs_endpoint.AvailableCapabilitiesMask(), CapabilityId::SessionObservation) &&
               !HasCapability(obs_endpoint.AvailableCapabilitiesMask(), CapabilityId::SessionFactory) &&
               !HasCapability(obs_endpoint.AvailableCapabilitiesMask(), CapabilityId::SessionTeardown),
           "Observation-only SessionEndpoint exposes SessionObservation without control bits");

    HostIncarnationSequence hosts;
    const auto host = *hosts.Next();
    SessionRegistry registry(host);
    SessionMailbox mailbox(registry);
    SessionEndpointOpenRequest req{};
    req.owner = OwnerTag{1u};
    req.handles.connection_handle = 1u;
    req.handles.event_bus_handle = 2u;
    req.handles.mutable_registry_handle = 3u;
    const auto open_res = obs_endpoint.OpenSession(registry, mailbox, req);
    Expect(!open_res.Published() && open_res.status == EndpointOpenStatus::PrecheckRejected,
           "Observation-only SessionEndpoint rejects OpenSession with PrecheckRejected");

    // A profile alone cannot stand in for the embedded owner.
    Sw03NativeHost full_ctrl_host;
    Sw03AttachConfig full_cfg{};
    full_cfg.mode = Sw03AttachMode::FullSessionControl;
    const auto full_res = full_ctrl_host.Attach(full_cfg);
    Expect(!full_res.precheck_admitted &&
               full_res.reason == ReadinessReason::MissingMandatoryCapability &&
               HasCapability(full_res.missing_mandatory_mask, CapabilityId::SessionFactory) &&
               HasCapability(full_res.missing_mandatory_mask, CapabilityId::SessionTeardown),
           "Sw03NativeHost rejects FullSessionControl with explicit missing SessionFactory/SessionTeardown");
    Expect(!full_ctrl_host.OpenSession(OwnerTag{1}).Published() &&
               full_ctrl_host.RetryFailedRelease({}, {}) == single_window::core::sessions::TransitionStatus::UnknownSession &&
               full_ctrl_host.CloseSession({}) == single_window::core::sessions::CloseStatus::UnknownSession &&
               full_ctrl_host.FinishRelease({}, {}, true) == single_window::core::sessions::TransitionStatus::UnknownSession,
           "Unattached hosts reject all control operations");
    full_cfg.session_operations.open_session = [](auto, auto, const auto& request) { return request.handles; };
    full_cfg.session_operations.close_session = [](auto, bool) { return single_window::core::sessions::ReleaseOutcome::Completed; };
    full_cfg.session_operations.confirm_ready = [](auto, const auto&) { return true; };
    full_cfg.resolve_owned_objects = [](auto, const auto&) { return OwnedSessionObjects{}; };
    auto& operations = full_cfg.session_operations;
    operations.acquire_connection = operations.subscribe_event_bus = operations.attach_mutable_registry =
        [](auto, auto, auto) { return true; };
    operations.acquire_options = operations.acquire_connection;
    const auto incomplete = full_ctrl_host.Attach(full_cfg);
    Expect(incomplete.reason == ReadinessReason::MissingMandatoryCapability &&
               incomplete.missing_mandatory_mask == static_cast<std::uint32_t>(CapabilityId::SessionTeardown),
           "Reject missing release operations before accessing the profile or native module");
    operations.release_connection = operations.unsubscribe_event_bus = operations.detach_mutable_registry =
        [](auto, auto) { return single_window::core::sessions::ReleaseOutcome::Completed; };
    Expect(full_ctrl_host.Attach(full_cfg).missing_mandatory_mask ==
               static_cast<std::uint32_t>(CapabilityId::SessionTeardown),
           "A controlled host cannot skip options restitution");
    operations.release_options = [](auto, auto, bool) { return single_window::core::sessions::ReleaseOutcome::Completed; };
    full_cfg.defer_host_init_to_engine_thread = true;
    Expect(full_ctrl_host.Attach(full_cfg).reason == ReadinessReason::MissingMandatoryCapability,
           "Deferred observation transport cannot switch to session control");

    // Constructing and registering HostBoundary must NOT claim Unity main-thread
    // identity is verified until live engine confirmation occurs.
    const std::uint32_t lc_caps =
        static_cast<std::uint32_t>(CapabilityId::MainThreadIdentity) |
        static_cast<std::uint32_t>(CapabilityId::StableFrameBoundary) |
        static_cast<std::uint32_t>(CapabilityId::HostShutdownHook);
    HostBoundaryConfig lc_cfg{};
    lc_cfg.provider_revision = "main-thread-test";
    lc_cfg.readiness.precheck_admitted = true;
    lc_cfg.readiness.reason = ReadinessReason::Admitted;
    lc_cfg.readiness.declared_mask = lc_caps;
    lc_cfg.readiness.static_compatible_mask = lc_caps;
    lc_cfg.available_capabilities_mask = lc_caps;
    lc_cfg.hooks.install_hooks = []() { return true; };
    lc_cfg.hooks.uninstall_hooks = []() {};
    HostBoundary boundary(lc_cfg);
    Expect(boundary.MainThreadStatus() == MainThreadIdentityStatus::Unverified &&
               boundary.MainThreadProof() == MainThreadProofSource::None,
           "HostBoundary starts with MainThreadIdentityStatus::Unverified and MainThreadProofSource::None");

    Expect(boundary.RegisterHost(host, [](const FrameObservationInput&) {}, []() {}),
           "HostBoundary registers cleanly");
    Expect(boundary.MainThreadStatus() == MainThreadIdentityStatus::Unverified &&
               boundary.MainThreadProof() == MainThreadProofSource::None,
           "HostBoundary remains Unverified with None proof after RegisterHost before live engine confirmation");

    boundary.ReportObservedEngineThread(std::this_thread::get_id(), true, MainThreadProofSource::OwnerThreadConsistency);
    Expect(boundary.MainThreadStatus() == MainThreadIdentityStatus::Verified &&
               boundary.MainThreadProof() == MainThreadProofSource::OwnerThreadConsistency,
           "HostBoundary records OwnerThreadConsistency when only OS thread consistency is supplied");

    boundary.ReportObservedEngineThread(std::this_thread::get_id(), true, MainThreadProofSource::HostEngineReference);
    Expect(boundary.MainThreadStatus() == MainThreadIdentityStatus::Verified &&
               boundary.MainThreadProof() == MainThreadProofSource::HostEngineReference,
           "HostBoundary promotes MainThreadProof to HostEngineReference upon independent confirmation");

    // Reporting a conflicting thread from the engine hook flags ConflictDetected.
    std::thread::id other_tid{};
    std::thread other([&]() { other_tid = std::this_thread::get_id(); });
    other.join();
    boundary.ReportObservedEngineThread(other_tid, true);
    Expect(boundary.MainThreadStatus() == MainThreadIdentityStatus::ConflictDetected,
           "HostBoundary flags ConflictDetected when engine thread differs from owner thread");
    boundary.UnregisterHost(host);
    Expect(boundary.MainThreadStatus() == MainThreadIdentityStatus::ConflictDetected,
           "Unregistration preserves a thread conflict for the final summary");

    for (const auto expected : {MainThreadIdentityStatus::Verified,
                                MainThreadIdentityStatus::ConflictDetected,
                                MainThreadIdentityStatus::Unverified}) {
        HostComposition composition(*hosts.Next(), &boundary, &obs_endpoint, nullptr);
        HostLifetime lifetime(composition);
        Expect(lifetime.Start(kSessionObservationCapabilitiesMask, 0).precheck_admitted &&
                   boundary.MainThreadStatus() == MainThreadIdentityStatus::Unverified,
               "New registration starts without evidence from the previous host");
        if (expected != MainThreadIdentityStatus::Unverified) {
            boundary.ReportObservedEngineThread(
                std::this_thread::get_id(), true, MainThreadProofSource::HostEngineReference);
            FrameObservationInput input{};
            input.process_count = 1;
            input.window_count = 1;
            input.hidden_window_count = 0;
            // Synthetic 60 Hz trial with coarse accounting ticks and one double tick.
            std::uint64_t cpu = 1000000000ULL;
            for (std::uint64_t frame = 1; frame <= 1200; ++frame) {
                input.engine_frame_token = frame;
                input.timestamp_ns = frame * 1000000000ULL / 60;
                if (frame % 12 == 0) {
                    cpu += (frame == 1200 ? 2 : 1) * 15625000ULL;
                }
                input.main_thread_cpu_cumulative_ns = cpu;
                Expect(boundary.DispatchCompositorPass(input), "Dispatch quantized thread clock reading");
            }
        }
        if (expected == MainThreadIdentityStatus::ConflictDetected) {
            boundary.ReportObservedEngineThread(std::this_thread::get_id(), false);
            boundary.ReportObservedEngineThread(std::this_thread::get_id(), true);
            Expect(boundary.DispatchClientShutdown(), "Client quit triggers shutdown before final teardown");
        }
        lifetime.BeginShutdown(0);
        Expect(!boundary.IsRegistered() && boundary.MainThreadStatus() == expected,
               "Final summary sees the last engine thread status after ordered teardown");
        const auto json = BuildSw03AnonymousSummary(
            composition, lifetime.LastPrecheck(), expected == MainThreadIdentityStatus::Unverified ? 0u : 1u);
        const auto contains = [&](const std::string& field) { return json.find(field) != std::string::npos; };
        if (expected == MainThreadIdentityStatus::Verified) {
            C2LiveProbeReport session{};
            session.enabled = true;
            session.discovery_status = SessionDiscoveryStatus::RegistryReadFailed;
            session.detail = "private-session-diagnostic";
            UnityProjectionProbeReport projection{};
            projection.enabled = true;
            projection.scene_isolation_backend =
                single_window::adapters::presentation::unity::SceneIsolationBackendKind::PublicManagedApi;
            projection.detail = "private-projection-diagnostic";
            const auto report = BuildSw03AnonymousSummary(
                composition, lifetime.LastPrecheck(), 1u, 1u, &session, &projection);
            Expect(report.find("private-") == std::string::npos &&
                       report.find("\"detail\"") == std::string::npos &&
                       report.find("\"discovery_status\": \"registry_read_failed\"") != std::string::npos &&
                       report.find("\"scene_isolation_backend\": \"public_managed_api\"") != std::string::npos &&
                       report.find("\"c2_live_probe\"") != std::string::npos &&
                       report.find("\"unity_projection_probe\"") != std::string::npos,
                   "Both anonymous probes must retain structured results and omit free-form details");
            Expect(contains("\"main_thread_identity_status\": \"verified\"") &&
                       contains("\"main_thread_proof_source\": \"host_engine_reference\"") &&
                       contains("\"evicted_detailed_records\": 0,") &&
                       contains("\"cpu_valid_samples\": 1199,") && contains("\"wall_total_ms\": 19983.3333,") &&
                       contains("\"cpu_total_ms\": 1578.1250,") && contains("\"cpu_delta_max_ms\": 31.2500") &&
                       contains("\"cpu_frame_percentiles_usable\": false") && contains("\"cpu_p95_ms\": null"),
                   "Summary separates wall, cumulative CPU, proof source, ring evictions and quantized deltas");
            if (emit_summary) {
                std::cout << json;
            }
        } else if (expected == MainThreadIdentityStatus::ConflictDetected) {
            Expect(contains("\"main_thread_identity_status\": \"conflict_detected\"") &&
                       contains("\"cpu_total_ms\": null"), "Conflicting threads cannot supply a thread total");
        } else {
            Expect(contains("\"main_thread_identity_status\": \"unverified\"") &&
                       contains("\"cpu_total_ms\": null"), "No observations cannot imply verified identity or zero CPU");
        }
        boundary.ReportObservedEngineThread(other_tid, true);
        Expect(boundary.MainThreadStatus() == expected, "Late reports cannot rewrite a closed trial");
    }
}

void TestTrialDllExports(const std::string& dll_path_utf8) {
#ifdef _WIN32
    if (dll_path_utf8.empty()) {
        return;
    }
    const std::filesystem::path dll_path(dll_path_utf8);
    HMODULE mod = LoadLibraryW(dll_path.c_str());
    Expect(mod != nullptr, "single_window_sw03_trial.dll loads cleanly via LoadLibraryW");
    if (mod == nullptr) {
        return;
    }

    using AttachFn = std::int32_t (*)(const void*);
    using AttachJsonFn = std::int32_t (*)(const wchar_t*);
    using DetachFn = void (*)();
    using SnapshotFn = std::int32_t (*)(void*);

    auto attach_fn = reinterpret_cast<AttachFn>(GetProcAddress(mod, "SingleWindowTrialAttach"));
    auto attach_json_fn =
        reinterpret_cast<AttachJsonFn>(GetProcAddress(mod, "SingleWindowTrialAttachFromJsonFile"));
    auto detach_fn = reinterpret_cast<DetachFn>(GetProcAddress(mod, "SingleWindowTrialDetach"));
    auto snap_fn = reinterpret_cast<SnapshotFn>(GetProcAddress(mod, "SingleWindowTrialGetSnapshot"));

    Expect(attach_fn != nullptr && attach_json_fn != nullptr && detach_fn != nullptr && snap_fn != nullptr,
           "single_window_sw03_trial.dll exports Attach, AttachFromJsonFile, Detach, and GetSnapshot");
    if (attach_fn != nullptr && attach_json_fn != nullptr && detach_fn != nullptr && snap_fn != nullptr) {
        Expect(attach_fn(nullptr) == -1, "SingleWindowTrialAttach rejects null params");
        Expect(attach_json_fn(nullptr) == -1, "SingleWindowTrialAttachFromJsonFile rejects null path");
        const auto missing_json = std::filesystem::temp_directory_path() / L"sw03_missing_params_9999.json";
        Expect(attach_json_fn(missing_json.c_str()) == -3,
               "SingleWindowTrialAttachFromJsonFile rejects missing JSON file");

        const auto bad_json = std::filesystem::temp_directory_path() / L"sw03_bad_params_9999.json";
        {
            std::ofstream out(bad_json, std::ios::binary | std::ios::trunc);
            out << "{ invalid json";
        }
        Expect(attach_json_fn(bad_json.c_str()) == -4,
               "SingleWindowTrialAttachFromJsonFile rejects malformed JSON");
        std::error_code ec;
        std::filesystem::remove(bad_json, ec);

        const auto missing_mod_json = std::filesystem::temp_directory_path() / L"sw03_missing_mod_9999.json";
        {
            std::ofstream out(missing_mod_json, std::ios::binary | std::ios::trunc);
            out << "{\n"
                << "  \"profiles_root\": \"C:/nonexistent\",\n"
                << "  \"game_assembly_module_name\": \"NonExistentModule9999.dll\",\n"
                << "  \"client_version\": \"9.9.9.9\",\n"
                << "  \"engine_version\": \"6000.0.0f1\",\n"
                << "  \"assembly_sha256\": \"" << std::string(64u, 'a') << "\",\n"
                << "  \"metadata_sha256\": \"" << std::string(64u, 'b') << "\"\n"
                << "}\n";
        }
        Expect(attach_json_fn(missing_mod_json.c_str()) == -6,
               "SingleWindowTrialAttachFromJsonFile fails closed when target module is not loaded");
        std::filesystem::remove(missing_mod_json, ec);
        struct TrialSnap {
            std::uint32_t attached;
            std::uint32_t runtime_playability_verified;
            std::uint32_t session_control_supported;
            std::uint32_t main_thread_identity_status;
            std::uint32_t main_thread_proof_source;
            std::uint32_t available_capabilities_mask;
            std::uint32_t unavailable_optional_mask;
            std::uint64_t logical_frames;
            std::uint64_t compositor_passes;
            std::uint64_t sequence_gaps;
            std::uint64_t dropped_records;
            std::uint64_t dropped_wall_durations;
            std::uint64_t sessions_opened;
            std::uint64_t sessions_closed;
            std::uint64_t observed_compositors_seen;
            std::int32_t last_process_count;
            std::int32_t last_window_count;
            std::int32_t last_hidden_window_count;
            std::int32_t last_unity_instance_count;
        } snap{};
        Expect(snap_fn(&snap) == 0 &&
                   snap.attached == 0u &&
                   snap.runtime_playability_verified == 0u &&
                   snap.session_control_supported == 0u &&
                   snap.main_thread_identity_status == 0u &&
                   snap.main_thread_proof_source == 0u &&
                   snap.last_process_count == -1 &&
                   snap.last_window_count == -1 &&
                   snap.last_hidden_window_count == -1 &&
                   snap.last_unity_instance_count == -1,
               "SingleWindowTrialGetSnapshot reports unattached, unverified, no control, and unavailable counts");
        detach_fn();
    }

    FreeLibrary(mod);
#else
    (void)dll_path_utf8;
#endif
}

void TestIndependentMainThreadBindingsAndSessionControlLease() {
    struct FakeObj {
        void* klass = nullptr;
        std::int32_t value = 0;
        bool connected = false;
    };
    static int unity_sync_cls{};
    static int foreign_sync_cls{};
    static int transport_cls{};
    static int options_cls{};
    static FakeObj fake_sync{&unity_sync_cls, 7, false};
    static FakeObj fake_thread{nullptr, 7, false};
    static void* active_sync = &fake_sync;
    static void* active_thread = &fake_thread;
    static int dummy_mi[4]{};

    MainThreadCheckBindings mt{};
    Expect(!mt.Complete() && !mt.VerifyCurrentThread(), "Incomplete MainThreadCheckBindings fails closed");

    mt.object_get_class = [](void* obj) -> void* { return static_cast<FakeObj*>(obj)->klass; };
    mt.is_assignable_from = [](void* base, void* derived) -> bool { return base == derived; };
    mt.unity_sync_context_class = &unity_sync_cls;
    mt.sync_context_get_current_method = &dummy_mi[0];
    mt.sync_context_get_current_fn = [](const void*) -> void* { return active_sync; };
    mt.unity_sync_context_main_thread_id_method = &dummy_mi[1];
    mt.unity_sync_context_main_thread_id_fn = [](void* self, const void*) -> std::int32_t {
        return static_cast<FakeObj*>(self)->value;
    };
    mt.thread_get_current_method = &dummy_mi[2];
    mt.thread_get_current_fn = [](const void*) -> void* { return active_thread; };
    mt.thread_managed_id_method = &dummy_mi[3];
    mt.thread_managed_id_fn = [](void* self, const void*) -> std::int32_t {
        return static_cast<FakeObj*>(self)->value;
    };

    Expect(mt.Complete() && mt.VerifyCurrentThread(),
           "MainThreadCheckBindings verifies matching UnitySynchronizationContext and Thread managed IDs");

    fake_thread.value = 8;
    Expect(!mt.VerifyCurrentThread(), "MainThreadCheckBindings rejects mismatched managed thread ID");
    fake_thread.value = 7;

    fake_sync.value = 0;
    Expect(!mt.VerifyCurrentThread(), "MainThreadCheckBindings rejects non-positive MainThreadId");
    fake_sync.value = 7;

    fake_sync.klass = &foreign_sync_cls;
    Expect(!mt.VerifyCurrentThread(), "MainThreadCheckBindings rejects non-Unity SynchronizationContext");
    fake_sync.klass = &unity_sync_cls;

    active_sync = nullptr;
    Expect(!mt.VerifyCurrentThread(), "MainThreadCheckBindings rejects null SynchronizationContext");
    active_sync = &fake_sync;

    active_thread = nullptr;
    Expect(!mt.VerifyCurrentThread(), "MainThreadCheckBindings rejects null Thread.CurrentThread");
    active_thread = &fake_thread;

    // SessionControlBindings: GC-rooted lease acquisition, LIFO release, partial-failure rollback, and transport check.
    static std::vector<std::uintptr_t> acquired_handles{};
    static std::vector<std::uintptr_t> freed_handles{};
    static std::uintptr_t next_handle = static_cast<std::uintptr_t>(0x000001E330000001ULL);
    static std::size_t fail_on_call = 0u;
    static std::size_t alloc_calls = 0u;

    acquired_handles.clear();
    freed_handles.clear();
    next_handle = static_cast<std::uintptr_t>(0x000001E330000001ULL);
    fail_on_call = 0u;
    alloc_calls = 0u;

    SessionControlBindings ctrl{};
    Expect(!ctrl.Complete(), "Empty SessionControlBindings is incomplete");
    ctrl.gchandle_new = [](void*, bool pinned) -> std::uintptr_t {
        Expect(!pinned, "CreateRootedLease uses non-pinned strong GC handles");
        ++alloc_calls;
        if (fail_on_call != 0u && alloc_calls == fail_on_call) {
            return 0u;
        }
        const std::uintptr_t h = next_handle++;
        acquired_handles.push_back(h);
        return h;
    };
    ctrl.gchandle_free = [](std::uintptr_t h) { freed_handles.push_back(h); };
    static bool throw_on_invoke = false;
    static int invoke_calls = 0;
    throw_on_invoke = false;
    invoke_calls = 0;
    ctrl.runtime_invoke = [](const void*, void*, void**, void** exc) -> void* {
        ++invoke_calls;
        if (exc != nullptr) {
            static int dummy_exc = 1;
            *exc = throw_on_invoke ? &dummy_exc : nullptr;
        }
        return nullptr;
    };
    ctrl.object_get_class = [](void* obj) -> void* { return static_cast<FakeObj*>(obj)->klass; };
    ctrl.is_assignable_from = [](void* base, void* derived) -> bool { return base == derived; };
    ctrl.transport_class = &transport_cls;
    ctrl.options_class = &options_cls;
    ctrl.transport_is_connected_method = &dummy_mi[0];
    ctrl.transport_is_connected_fn = [](void* self, const void*) -> bool {
        return static_cast<FakeObj*>(self)->connected;
    };
    ctrl.transport_disconnect_method = &dummy_mi[1];
    ctrl.transport_disconnect_fn = &dummy_mi[1];
    ctrl.options_save_all_method = &dummy_mi[2];
    ctrl.options_save_all_fn = [](void*, bool, const void*) {};

    Expect(ctrl.Complete(), "Populated SessionControlBindings is complete");

    int raw_objs[9]{};
    OwnedSessionObjects owned{};
    owned.compositor = &raw_objs[0];
    owned.connection = &raw_objs[1];
    owned.event_bus = &raw_objs[2];
    owned.registry = &raw_objs[3];
    owned.transport = &raw_objs[4];
    owned.channel = &raw_objs[5];
    owned.options = &raw_objs[6];
    owned.game_options = &raw_objs[7];
    owned.preset_options = &raw_objs[8];

    {
        auto lease = ctrl.CreateRootedLease(owned);
        Expect(lease != nullptr && acquired_handles.size() == 9u && freed_handles.empty(),
               "CreateRootedLease roots all 9 distinct objects");
    }
    Expect(freed_handles.size() == 9u && freed_handles.front() == acquired_handles.back() &&
               freed_handles.back() == acquired_handles.front(),
           "Destroying rooted lease releases all 9 GC handles in LIFO order");

    // Partial failure on 5th handle must roll back the 4 already-allocated handles immediately.
    acquired_handles.clear();
    freed_handles.clear();
    alloc_calls = 0u;
    fail_on_call = 5u;
    Expect(ctrl.CreateRootedLease(owned) == nullptr &&
               acquired_handles.size() == 4u && freed_handles.size() == 4u &&
               freed_handles.front() == acquired_handles.back(),
           "Partial GC handle allocation rolls back previously allocated handles cleanly");

    // Duplicate object pointer rejected before any handle allocation.
    acquired_handles.clear();
    freed_handles.clear();
    fail_on_call = 0u;
    alloc_calls = 0u;
    owned.preset_options = owned.game_options;
    Expect(ctrl.CreateRootedLease(owned) == nullptr && alloc_calls == 0u,
           "CreateRootedLease rejects duplicate object pointers without allocating handles");

    FakeObj live_transport{&transport_cls, 0, true};
    FakeObj foreign_transport{&options_cls, 0, true};
    Expect(ctrl.IsTransportConnected(&live_transport) == std::optional<bool>(true),
           "IsTransportConnected reports true for live connected transport");
    live_transport.connected = false;
    Expect(ctrl.IsTransportConnected(&live_transport) == std::optional<bool>(false),
           "IsTransportConnected reports false for disconnected transport");
    Expect(!ctrl.IsTransportConnected(&foreign_transport).has_value() &&
               !ctrl.IsTransportConnected(nullptr).has_value(),
           "IsTransportConnected rejects null or foreign transport instances");

    FakeObj live_options{&options_cls, 0, false};
    Expect(ctrl.SaveOptions(&live_options, false) && invoke_calls == 1,
           "SaveOptions succeeds via runtime_invoke when no managed exception occurs");
    throw_on_invoke = true;
    Expect(!ctrl.SaveOptions(&live_options, false),
           "SaveOptions reports failure cleanly on managed exception");
    Expect(!ctrl.RequestTransportDisconnect(&live_transport),
           "RequestTransportDisconnect reports failure cleanly on managed exception");
    throw_on_invoke = false;
    Expect(ctrl.RequestTransportDisconnect(&live_transport),
           "RequestTransportDisconnect succeeds when no managed exception occurs");
    Expect(!ctrl.SaveOptions(&live_transport, false) && !ctrl.RequestTransportDisconnect(&live_options),
           "SaveOptions and RequestTransportDisconnect reject mismatched object classes");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--emit-test-summary") {
        TestObservationVsControlAndMainThreadIdentity(true);
        return g_failures == 0 ? 0 : 1;
    }
    TestPrologueDecoderAndLiveDetour();
    TestWindowsProcessCounters();
    TestIl2CppBackendsFailClosedWithoutGameAssembly();
    TestObservationVsControlAndMainThreadIdentity();
    TestIndependentMainThreadBindingsAndSessionControlLease();
    TestTrialDllExports(argc >= 2 ? std::string(argv[1]) : std::string{});

    if (g_failures > 0) {
        std::cerr << "Native binding tests FAILED with " << g_failures << " failure(s).\n";
        return 1;
    }
    std::cout << "PASS: SW-03 native binding tests passed (InlineDetour x64, ProcessCounters Win32, IL2CPP fail-closed, trial DLL exports).\n";
    return 0;
}
