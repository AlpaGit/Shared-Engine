#include "Runtime/Adapters/Lifecycle/Dofus/Il2CppLifecycleBackend.h"

#include <atomic>
#include <cstring>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#endif

namespace single_window::adapters::lifecycle::dofus {

namespace {

// Active hook receiver for the single in-process Unity instance.
// Cleared atomically before restoring bytes on UninstallHooks().
std::atomic<Il2CppLifecycleBackend*> g_active_lifecycle_backend{nullptr};

using CompositorMethodFn = void (*)(void*, void*);

void DetourCompositorUpdate(void* self, void* method_info) {
    Il2CppLifecycleBackend* backend = g_active_lifecycle_backend.load(std::memory_order_acquire);
    if (backend != nullptr) {
        backend->HandleNativeCompositorUpdate(self, method_info);
    }
}

void DetourApplicationQuit(void* self, void* method_info) {
    Il2CppLifecycleBackend* backend = g_active_lifecycle_backend.load(std::memory_order_acquire);
    if (backend != nullptr) {
        backend->HandleNativeApplicationQuit(self, method_info);
    }
}

#ifdef _WIN32
template <typename Fn>
bool LoadExport(HMODULE mod, const char* name, Fn& out) noexcept {
    FARPROC proc = GetProcAddress(mod, name);
    if (proc == nullptr) {
        out = nullptr;
        return false;
    }
    std::memcpy(&out, &proc, sizeof(out));
    return true;
}

std::uint64_t QueryMonotonicTimestampNs(std::uint64_t freq_hz) noexcept {
    LARGE_INTEGER counter{};
    if (freq_hz == 0u || QueryPerformanceCounter(&counter) == 0) {
        return 0u;
    }
    const std::uint64_t ticks = static_cast<std::uint64_t>(counter.QuadPart);
    const std::uint64_t sec = ticks / freq_hz;
    const std::uint64_t rem = ticks % freq_hz;
    return sec * 1000000000ULL + (rem * 1000000000ULL) / freq_hz;
}

std::optional<std::uint64_t> QueryCurrentThreadCpuNs() noexcept {
    FILETIME create_t{}, exit_t{}, kernel_t{}, user_t{};
    if (GetThreadTimes(GetCurrentThread(), &create_t, &exit_t, &kernel_t, &user_t) == 0) {
        return std::nullopt;
    }
    const std::uint64_t kernel_ticks =
        (static_cast<std::uint64_t>(kernel_t.dwHighDateTime) << 32u) | kernel_t.dwLowDateTime;
    const std::uint64_t user_ticks =
        (static_cast<std::uint64_t>(user_t.dwHighDateTime) << 32u) | user_t.dwLowDateTime;
    return (kernel_ticks + user_ticks) * 100ULL;
}

struct PidWindowCount {
    DWORD pid = 0;
    std::uint32_t visible = 0;
    std::uint32_t hidden = 0;
};

BOOL CALLBACK EnumProcessWindowsProc(HWND hwnd, LPARAM lparam) noexcept {
    auto* counts = reinterpret_cast<PidWindowCount*>(lparam);
    DWORD window_pid = 0;
    GetWindowThreadProcessId(hwnd, &window_pid);
    if (window_pid == counts->pid && GetWindow(hwnd, GW_OWNER) == nullptr) {
        if (IsWindowVisible(hwnd) != 0) {
            ++counts->visible;
        } else {
            ++counts->hidden;
        }
    }
    return TRUE;
}

bool QueryProcessTopLevelWindows(std::uint32_t& out_visible, std::uint32_t& out_hidden) noexcept {
    PidWindowCount counts{};
    counts.pid = GetCurrentProcessId();
    if (EnumWindows(EnumProcessWindowsProc, reinterpret_cast<LPARAM>(&counts)) == 0) {
        return false;
    }
    out_visible = counts.visible;
    out_hidden = counts.hidden;
    return true;
}

std::optional<std::uint32_t> QuerySiblingProcessCount() noexcept {
    wchar_t module_path[MAX_PATH]{};
    const DWORD path_len = GetModuleFileNameW(nullptr, module_path, MAX_PATH);
    if (path_len == 0u || path_len >= MAX_PATH) {
        return std::nullopt;
    }

    const wchar_t* exe_name = module_path;
    for (DWORD i = 0; i < path_len; ++i) {
        if (module_path[i] == L'\\' || module_path[i] == L'/') {
            exe_name = module_path + i + 1;
        }
    }

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        return std::nullopt;
    }

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    std::uint32_t count = 0u;
    if (Process32FirstW(snap, &entry) != 0) {
        do {
            if (_wcsicmp(entry.szExeFile, exe_name) == 0) {
                ++count;
            }
        } while (Process32NextW(snap, &entry) != 0);
    }
    CloseHandle(snap);
    return count > 0u ? std::optional<std::uint32_t>(count) : std::nullopt;
}
#endif

}  // namespace

bool MainThreadCheckBindings::Complete() const noexcept {
    return object_get_class && is_assignable_from && unity_sync_context_class &&
        sync_context_get_current_method && sync_context_get_current_fn &&
        unity_sync_context_main_thread_id_method && unity_sync_context_main_thread_id_fn &&
        thread_get_current_method && thread_get_current_fn &&
        thread_managed_id_method && thread_managed_id_fn;
}

bool MainThreadCheckBindings::VerifyCurrentThread() const noexcept {
    if (!Complete()) {
        return false;
    }
    void* sync_ctx = sync_context_get_current_fn(sync_context_get_current_method);
    if (sync_ctx == nullptr) {
        return false;
    }
    void* sync_class = object_get_class(sync_ctx);
    if (sync_class == nullptr || !is_assignable_from(unity_sync_context_class, sync_class)) {
        return false;
    }
    const std::int32_t unity_main_tid =
        unity_sync_context_main_thread_id_fn(sync_ctx, unity_sync_context_main_thread_id_method);
    if (unity_main_tid <= 0) {
        return false;
    }
    void* current_thread = thread_get_current_fn(thread_get_current_method);
    if (current_thread == nullptr) {
        return false;
    }
    const std::int32_t current_managed_tid =
        thread_managed_id_fn(current_thread, thread_managed_id_method);
    return current_managed_tid == unity_main_tid;
}

Il2CppLifecycleBackend::Il2CppLifecycleBackend(
    void* game_assembly_module,
    LifecycleTargetSymbols targets,
    CompositorPassSink on_compositor_pass,
    ClientQuitSink on_client_quit,
    ClientQuitSink on_client_post_quit)
    : game_assembly_module_(game_assembly_module),
      targets_(std::move(targets)),
      on_compositor_pass_(std::move(on_compositor_pass)),
      on_client_quit_(std::move(on_client_quit)),
      on_client_post_quit_(std::move(on_client_post_quit)) {
#ifdef _WIN32
    LARGE_INTEGER freq{};
    if (QueryPerformanceFrequency(&freq) != 0 && freq.QuadPart > 0) {
        qpc_frequency_hz_ = static_cast<std::uint64_t>(freq.QuadPart);
    }
#endif
}

Il2CppLifecycleBackend::~Il2CppLifecycleBackend() {
    UninstallHooks();
}

LifecycleBackendResolveResult Il2CppLifecycleBackend::ResolveSymbols() {
    LifecycleBackendResolveResult out{};
    resolved_ = false;
    resolved_capabilities_mask_ = 0u;
    app_quit_1_method_ = nullptr;
    app_quit_1_fn_ = nullptr;
    app_quit_0_method_ = nullptr;
    app_quit_0_fn_ = nullptr;

    if (game_assembly_module_ == nullptr) {
        out.detail = "GameAssembly module handle is null.";
        return out;
    }

    if (targets_.compositor_base_type.empty() ||
        targets_.compositor_update_method.empty() ||
        targets_.game_compositor_type.empty() ||
        targets_.game_compositor_quit_method.empty() ||
        targets_.time_type.empty() ||
        targets_.time_frame_count_method.empty() ||
        targets_.sync_context_type.empty() ||
        targets_.sync_context_get_current_method.empty() ||
        targets_.unity_sync_context_type.empty() ||
        targets_.unity_sync_context_main_thread_id_method.empty() ||
        targets_.thread_type.empty() ||
        targets_.thread_get_current_method.empty() ||
        targets_.thread_managed_id_method.empty()) {
        out.detail = "LifecycleTargetSymbols is missing one or more required symbol names.";
        return out;
    }

#if defined(_WIN32) && defined(_M_X64)
    auto mod = reinterpret_cast<HMODULE>(game_assembly_module_);
    if (!LoadExport(mod, "il2cpp_domain_get", domain_get_) ||
        !LoadExport(mod, "il2cpp_domain_get_assemblies", domain_get_assemblies_) ||
        !LoadExport(mod, "il2cpp_assembly_get_image", assembly_get_image_) ||
        !LoadExport(mod, "il2cpp_class_from_name", class_from_name_) ||
        !LoadExport(mod, "il2cpp_class_get_method_from_name", class_get_method_from_name_) ||
        !LoadExport(mod, "il2cpp_object_get_class", object_get_class_) ||
        !LoadExport(mod, "il2cpp_class_is_assignable_from", class_is_assignable_from_) ||
        !LoadExport(mod, "il2cpp_thread_current", thread_current_)) {
        out.detail = "Required IL2CPP C API exports were not found on the provided module.";
        return out;
    }

    void* domain = domain_get_();
    if (domain == nullptr) {
        out.detail = "IL2CPP domain is not initialized yet.";
        return out;
    }

    std::size_t assembly_count = 0u;
    const void** assemblies = domain_get_assemblies_(domain, &assembly_count);
    if (assemblies == nullptr || assembly_count == 0u) {
        out.detail = "IL2CPP domain returned zero assemblies.";
        return out;
    }

    auto find_class = [&](const std::string& ns, const std::string& name) -> void* {
        for (std::size_t i = 0; i < assembly_count; ++i) {
            const void* image = assembly_get_image_(assemblies[i]);
            if (image != nullptr) {
                if (void* klass = class_from_name_(image, ns.c_str(), name.c_str())) {
                    return klass;
                }
            }
        }
        return nullptr;
    };

    compositor_base_class_ = find_class(targets_.compositor_base_namespace, targets_.compositor_base_type);
    game_compositor_class_ = find_class(targets_.game_compositor_namespace, targets_.game_compositor_type);
    void* time_class = find_class(targets_.time_namespace, targets_.time_type);
    void* sync_context_class = find_class(targets_.sync_context_namespace, targets_.sync_context_type);
    void* unity_sync_context_class =
        find_class(targets_.unity_sync_context_namespace, targets_.unity_sync_context_type);
    void* thread_class = find_class(targets_.thread_namespace, targets_.thread_type);

    if (compositor_base_class_ == nullptr || game_compositor_class_ == nullptr || time_class == nullptr ||
        sync_context_class == nullptr || unity_sync_context_class == nullptr || thread_class == nullptr) {
        out.detail = "One or more required lifecycle classes could not be resolved via IL2CPP.";
        return out;
    }

    const void* update_mi =
        class_get_method_from_name_(compositor_base_class_, targets_.compositor_update_method.c_str(), 0);
    const void* quit_mi =
        class_get_method_from_name_(game_compositor_class_, targets_.game_compositor_quit_method.c_str(), 0);
    time_frame_count_method_ =
        class_get_method_from_name_(time_class, targets_.time_frame_count_method.c_str(), 0);

    MainThreadCheckBindings mt{};
    mt.object_get_class = object_get_class_;
    mt.is_assignable_from = class_is_assignable_from_;
    mt.unity_sync_context_class = unity_sync_context_class;
    mt.sync_context_get_current_method =
        class_get_method_from_name_(sync_context_class, targets_.sync_context_get_current_method.c_str(), 0);
    mt.unity_sync_context_main_thread_id_method = class_get_method_from_name_(
        unity_sync_context_class, targets_.unity_sync_context_main_thread_id_method.c_str(), 0);
    mt.thread_get_current_method =
        class_get_method_from_name_(thread_class, targets_.thread_get_current_method.c_str(), 0);
    mt.thread_managed_id_method =
        class_get_method_from_name_(thread_class, targets_.thread_managed_id_method.c_str(), 0);

    if (update_mi == nullptr || quit_mi == nullptr || time_frame_count_method_ == nullptr ||
        mt.sync_context_get_current_method == nullptr ||
        mt.unity_sync_context_main_thread_id_method == nullptr ||
        mt.thread_get_current_method == nullptr ||
        mt.thread_managed_id_method == nullptr) {
        out.detail = "One or more required lifecycle methods could not be resolved via IL2CPP.";
        return out;
    }

    // MethodInfo::methodPointer resides at offset 0 in Unity 6000.3 IL2CPP metadata v390.
    compositor_update_fn_ = *reinterpret_cast<void* const*>(update_mi);
    game_compositor_quit_fn_ = *reinterpret_cast<void* const*>(quit_mi);
    void* frame_count_ptr = *reinterpret_cast<void* const*>(time_frame_count_method_);
    std::memcpy(&time_frame_count_fn_, &frame_count_ptr, sizeof(time_frame_count_fn_));

    auto load_method_ptr = [](const void* mi, auto& fn) noexcept {
        void* raw = *reinterpret_cast<void* const*>(mi);
        std::memcpy(&fn, &raw, sizeof(fn));
    };
    load_method_ptr(mt.sync_context_get_current_method, mt.sync_context_get_current_fn);
    load_method_ptr(mt.unity_sync_context_main_thread_id_method, mt.unity_sync_context_main_thread_id_fn);
    load_method_ptr(mt.thread_get_current_method, mt.thread_get_current_fn);
    load_method_ptr(mt.thread_managed_id_method, mt.thread_managed_id_fn);

    if (compositor_update_fn_ == nullptr ||
        game_compositor_quit_fn_ == nullptr ||
        time_frame_count_fn_ == nullptr ||
        !mt.Complete()) {
        out.detail = "Resolved IL2CPP MethodInfo has a null native methodPointer.";
        return out;
    }
    main_thread_check_ = mt;
    verified_os_thread_id_.reset();

    if (MeasureSafeX64PrologueBytes(reinterpret_cast<const std::uint8_t*>(compositor_update_fn_), 16u) < 5u ||
        MeasureSafeX64PrologueBytes(reinterpret_cast<const std::uint8_t*>(game_compositor_quit_fn_), 16u) < 5u) {
        out.detail = "Target lifecycle method prologue is not safely relocatable by InlineDetour.";
        return out;
    }

    if (void* app_class = find_class("UnityEngine", "Application")) {
        app_quit_1_method_ = class_get_method_from_name_(app_class, "Quit", 1);
        if (app_quit_1_method_ != nullptr) {
            load_method_ptr(app_quit_1_method_, app_quit_1_fn_);
        }
        app_quit_0_method_ = class_get_method_from_name_(app_class, "Quit", 0);
        if (app_quit_0_method_ != nullptr) {
            load_method_ptr(app_quit_0_method_, app_quit_0_fn_);
        }
    }

    resolved_ = true;
    resolved_capabilities_mask_ =
        static_cast<std::uint32_t>(core::diagnostics::CapabilityId::MainThreadIdentity) |
        static_cast<std::uint32_t>(core::diagnostics::CapabilityId::StableFrameBoundary) |
        static_cast<std::uint32_t>(core::diagnostics::CapabilityId::HostShutdownHook);
    out.ok = true;
    out.resolved_capabilities_mask = resolved_capabilities_mask_;
    out.detail = "IL2CPP lifecycle classes, methods, and safe x64 prologues resolved.";
    return out;
#else
    out.detail = "Il2CppLifecycleBackend is supported only on Windows x64.";
    return out;
#endif
}

bool Il2CppLifecycleBackend::InstallHooks() {
    if (!resolved_ || hooks_installed_) {
        return false;
    }

    Il2CppLifecycleBackend* expected = nullptr;
    if (!g_active_lifecycle_backend.compare_exchange_strong(
            expected, this, std::memory_order_acq_rel)) {
        return false;
    }

    shutting_down_.store(false, std::memory_order_release);

    if (update_detour_.Install(compositor_update_fn_, reinterpret_cast<void*>(&DetourCompositorUpdate)) !=
        DetourStatus::Installed) {
        g_active_lifecycle_backend.store(nullptr, std::memory_order_release);
        return false;
    }

    if (quit_detour_.Install(game_compositor_quit_fn_, reinterpret_cast<void*>(&DetourApplicationQuit)) !=
        DetourStatus::Installed) {
        update_detour_.Uninstall();
        g_active_lifecycle_backend.store(nullptr, std::memory_order_release);
        return false;
    }

    hooks_installed_ = true;
    return true;
}

void Il2CppLifecycleBackend::UninstallHooks() {
    if (!hooks_installed_) {
        return;
    }
    shutting_down_.store(true, std::memory_order_release);
    Il2CppLifecycleBackend* expected = this;
    g_active_lifecycle_backend.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    quit_detour_.Uninstall();
    update_detour_.Uninstall();
    hooks_installed_ = false;
}

bool Il2CppLifecycleBackend::RequestApplicationQuit(std::int32_t exit_code) const noexcept {
    if (app_quit_1_fn_ != nullptr && app_quit_1_method_ != nullptr) {
        app_quit_1_fn_(exit_code, app_quit_1_method_);
        return true;
    }
    if (app_quit_0_fn_ != nullptr && app_quit_0_method_ != nullptr) {
        app_quit_0_fn_(app_quit_0_method_);
        return true;
    }
    return false;
}

DofusLifecycleHooks Il2CppLifecycleBackend::BuildHooks() {
    DofusLifecycleHooks hooks{};
    // Allow HostBoundary::RegisterHost to succeed cleanly when detours were already
    // installed during deferred engine-thread bootstrap.
    hooks.install_hooks = [this]() { return hooks_installed_ ? true : InstallHooks(); };
    hooks.uninstall_hooks = [this]() { UninstallHooks(); };
    return hooks;
}

void Il2CppLifecycleBackend::HandleNativeCompositorUpdate(void* self, void* method_info) {
    struct UpdateContextGuard {
        CompositorUpdateContextHooks hooks{};
        std::uintptr_t token = 0u;
        bool active = false;
        ~UpdateContextGuard() {
            if (active && hooks.leave != nullptr) {
                hooks.leave(token, hooks.user_data);
            }
        }
    };

    if (void* tramp = update_detour_.Trampoline(); tramp != nullptr) {
        UpdateContextGuard guard{};
        if (update_context_hooks_.enter != nullptr) {
            guard.hooks = update_context_hooks_;
            guard.token = update_context_hooks_.enter(self, update_context_hooks_.user_data);
            guard.active = true;
        }
        CompositorMethodFn original = nullptr;
        std::memcpy(&original, &tramp, sizeof(original));
        original(self, method_info);
    }

    if (shutting_down_.load(std::memory_order_acquire) || !on_compositor_pass_) {
        return;
    }

    core::diagnostics::FrameObservationInput obs{};
    const std::int32_t unity_frame =
        time_frame_count_fn_ != nullptr ? time_frame_count_fn_(time_frame_count_method_) : 0;
    obs.engine_frame_token = unity_frame > 0 ? static_cast<std::uint64_t>(unity_frame) : 1u;
    obs.compositor_id = reinterpret_cast<std::uintptr_t>(self);
#ifdef _WIN32
    obs.timestamp_ns = QueryMonotonicTimestampNs(qpc_frequency_hz_);
    // FILETIME units are 100 ns, but accounting may advance in much coarser steps.
    obs.main_thread_cpu_cumulative_ns = QueryCurrentThreadCpuNs();
    // Refresh Win32 window and process counts periodically to keep per-frame overhead negligible.
    if ((pass_counter_ % 60u) == 0u) {
        std::uint32_t visible = 0u;
        std::uint32_t hidden = 0u;
        if (QueryProcessTopLevelWindows(visible, hidden)) {
            cached_visible_windows_ = visible;
            cached_hidden_windows_ = hidden;
        } else {
            cached_visible_windows_.reset();
            cached_hidden_windows_.reset();
        }
        cached_process_count_ = QuerySiblingProcessCount();
    }
    obs.process_count = cached_process_count_;
    obs.window_count = cached_visible_windows_;
    obs.hidden_window_count = cached_hidden_windows_;
#endif
    ++pass_counter_;
    // unity_instance_count, visible_view_count, and scheduled_render_count are not
    // independently measured by Compositor.Update and remain std::nullopt (unavailable).

    const bool is_game_compositor =
        self != nullptr && object_get_class_ != nullptr &&
        object_get_class_(self) == game_compositor_class_;
    const bool il2cpp_thread_attached =
        thread_current_ != nullptr && thread_current_() != nullptr;

    // Independently verify Unity's SynchronizationContext main-thread ID on the first
    // pass, periodically (1 Hz at 60 FPS), and whenever the executing OS thread changes.
    bool unity_main_thread_ok = false;
#ifdef _WIN32
    const std::uint32_t current_os_tid = static_cast<std::uint32_t>(GetCurrentThreadId());
    const bool need_independent_check =
        !verified_os_thread_id_.has_value() ||
        *verified_os_thread_id_ != current_os_tid ||
        ((pass_counter_ - 1u) % 60u) == 0u;
    if (il2cpp_thread_attached) {
        if (need_independent_check) {
            unity_main_thread_ok = main_thread_check_.VerifyCurrentThread();
            if (unity_main_thread_ok) {
                verified_os_thread_id_ = current_os_tid;
            } else {
                verified_os_thread_id_.reset();
            }
        } else {
            unity_main_thread_ok = true;
        }
    }
#else
    unity_main_thread_ok = il2cpp_thread_attached && main_thread_check_.VerifyCurrentThread();
#endif

    const auto proof_source = unity_main_thread_ok
        ? core::diagnostics::MainThreadProofSource::HostEngineReference
        : core::diagnostics::MainThreadProofSource::None;
    on_compositor_pass_(self, is_game_compositor, unity_main_thread_ok, proof_source, obs);
}

void Il2CppLifecycleBackend::HandleNativeApplicationQuit(void* self, void* method_info) {
    void* raw_original_fn = game_compositor_quit_fn_;
    shutting_down_.store(true, std::memory_order_release);
    if (on_client_quit_) {
        on_client_quit_();
    }
    if (should_run_original_quit_ && !should_run_original_quit_(self)) {
        return;
    }

    // Run post-quit finalization after the client's original OnApplicationQuit finishes so
    // session option-save guards remain armed while the neutral host dispatches GameStopped.
    struct PostQuitGuard {
        ClientQuitSink* sink = nullptr;
        ~PostQuitGuard() {
            if (sink != nullptr && *sink) {
                (*sink)();
            }
        }
    } post_quit_guard{&on_client_post_quit_};

    // If on_client_quit_ uninstalled detours, original bytes are restored at raw_original_fn;
    // otherwise invoke the trampoline so original teardown always runs without recursion.
    void* target_to_call =
        quit_detour_.IsInstalled() ? quit_detour_.Trampoline() : raw_original_fn;
    if (target_to_call != nullptr) {
        CompositorMethodFn original = nullptr;
        std::memcpy(&original, &target_to_call, sizeof(original));
        original(self, method_info);
    }
}

}  // namespace single_window::adapters::lifecycle::dofus
