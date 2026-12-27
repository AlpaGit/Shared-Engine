// Drop-in single-window version.dll proxy for Dofus 3 (Ankama Launcher).
// Each launcher child represents one account. Only the dedicated accountless
// process enters Unity when the experimental host is enabled.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <memory>

#include "Experiments/SingleWindowHost/HostCrashDiagnostics.h"
#include "Experiments/SingleWindowHost/HostFeatureConfigLoader.h"
#include "Experiments/SingleWindowHost/HostGcConfig.h"
#include "Experiments/SingleWindowHost/NeutralHostBootstrap.h"
#include "Experiments/SingleWindowHost/NeutralZaapStub.h"
#include "Experiments/SingleWindowHost/SingleWindowLiveHost.h"
#include "Experiments/SingleWindowHost/SingleWindowPipe.h"
#include "Runtime/Adapters/Lifecycle/Dofus/ClientSafetyGuards.h"
#include "Runtime/Adapters/Lifecycle/Dofus/Il2CppRuntimeBridge.h"

namespace {

HMODULE g_self_module = nullptr;

struct SystemVersionApi {
    HMODULE mod = nullptr;
    BOOL (WINAPI* GetFileVersionInfoA)(LPCSTR, DWORD, DWORD, LPVOID) = nullptr;
    std::uintptr_t (WINAPI* GetFileVersionInfoByHandle)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t) = nullptr;
    BOOL (WINAPI* GetFileVersionInfoExA)(DWORD, LPCSTR, DWORD, DWORD, LPVOID) = nullptr;
    BOOL (WINAPI* GetFileVersionInfoExW)(DWORD, LPCWSTR, DWORD, DWORD, LPVOID) = nullptr;
    DWORD (WINAPI* GetFileVersionInfoSizeA)(LPCSTR, LPDWORD) = nullptr;
    DWORD (WINAPI* GetFileVersionInfoSizeExA)(DWORD, LPCSTR, LPDWORD) = nullptr;
    DWORD (WINAPI* GetFileVersionInfoSizeExW)(DWORD, LPCWSTR, LPDWORD) = nullptr;
    DWORD (WINAPI* GetFileVersionInfoSizeW)(LPCWSTR, LPDWORD) = nullptr;
    BOOL (WINAPI* GetFileVersionInfoW)(LPCWSTR, DWORD, DWORD, LPVOID) = nullptr;
    DWORD (WINAPI* VerFindFileA)(DWORD, LPCSTR, LPCSTR, LPCSTR, LPSTR, PUINT, LPSTR, PUINT) = nullptr;
    DWORD (WINAPI* VerFindFileW)(DWORD, LPCWSTR, LPCWSTR, LPCWSTR, LPWSTR, PUINT, LPWSTR, PUINT) = nullptr;
    DWORD (WINAPI* VerInstallFileA)(DWORD, LPCSTR, LPCSTR, LPCSTR, LPCSTR, LPCSTR, LPSTR, PUINT) = nullptr;
    DWORD (WINAPI* VerInstallFileW)(DWORD, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, LPWSTR, PUINT) = nullptr;
    DWORD (WINAPI* VerLanguageNameA)(DWORD, LPSTR, DWORD) = nullptr;
    DWORD (WINAPI* VerLanguageNameW)(DWORD, LPWSTR, DWORD) = nullptr;
    BOOL (WINAPI* VerQueryValueA)(LPCVOID, LPCSTR, LPVOID*, PUINT) = nullptr;
    BOOL (WINAPI* VerQueryValueW)(LPCVOID, LPCWSTR, LPVOID*, PUINT) = nullptr;
};

INIT_ONCE g_sys_version_once = INIT_ONCE_STATIC_INIT;
SystemVersionApi g_sys_version{};

template <typename Fn>
void LoadProc(HMODULE mod, const char* name, Fn& out) noexcept {
    if (mod == nullptr) {
        return;
    }
    FARPROC p = GetProcAddress(mod, name);
    if (p != nullptr) {
        std::memcpy(&out, &p, sizeof(out));
    }
}

BOOL CALLBACK InitSystemVersion(PINIT_ONCE, PVOID, PVOID*) {
    wchar_t sys_dir[MAX_PATH]{};
    const UINT len = GetSystemDirectoryW(sys_dir, MAX_PATH);
    HMODULE mod = nullptr;
    if (len > 0 && len < MAX_PATH - 16) {
        wchar_t full_path[MAX_PATH]{};
        if (_snwprintf_s(full_path, MAX_PATH, _TRUNCATE, L"%s\\version.dll", sys_dir) > 0) {
            mod = LoadLibraryExW(full_path, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        }
    }
    if (mod == g_self_module) {
        mod = nullptr;
    }
    g_sys_version.mod = mod;
    if (mod != nullptr) {
        LoadProc(mod, "GetFileVersionInfoA", g_sys_version.GetFileVersionInfoA);
        LoadProc(mod, "GetFileVersionInfoByHandle", g_sys_version.GetFileVersionInfoByHandle);
        LoadProc(mod, "GetFileVersionInfoExA", g_sys_version.GetFileVersionInfoExA);
        LoadProc(mod, "GetFileVersionInfoExW", g_sys_version.GetFileVersionInfoExW);
        LoadProc(mod, "GetFileVersionInfoSizeA", g_sys_version.GetFileVersionInfoSizeA);
        LoadProc(mod, "GetFileVersionInfoSizeExA", g_sys_version.GetFileVersionInfoSizeExA);
        LoadProc(mod, "GetFileVersionInfoSizeExW", g_sys_version.GetFileVersionInfoSizeExW);
        LoadProc(mod, "GetFileVersionInfoSizeW", g_sys_version.GetFileVersionInfoSizeW);
        LoadProc(mod, "GetFileVersionInfoW", g_sys_version.GetFileVersionInfoW);
        LoadProc(mod, "VerFindFileA", g_sys_version.VerFindFileA);
        LoadProc(mod, "VerFindFileW", g_sys_version.VerFindFileW);
        LoadProc(mod, "VerInstallFileA", g_sys_version.VerInstallFileA);
        LoadProc(mod, "VerInstallFileW", g_sys_version.VerInstallFileW);
        LoadProc(mod, "VerLanguageNameA", g_sys_version.VerLanguageNameA);
        LoadProc(mod, "VerLanguageNameW", g_sys_version.VerLanguageNameW);
        LoadProc(mod, "VerQueryValueA", g_sys_version.VerQueryValueA);
        LoadProc(mod, "VerQueryValueW", g_sys_version.VerQueryValueW);
    }
    return TRUE;
}

const SystemVersionApi& SysVersion() noexcept {
    InitOnceExecuteOnce(&g_sys_version_once, InitSystemVersion, nullptr, nullptr);
    return g_sys_version;
}

using FnUnityMain2 = int (WINAPI*)(HINSTANCE, LPCWSTR, LPWSTR, int);

FnUnityMain2 g_orig_unity_main2 = nullptr;

// All non-trivial host objects live inside ProxyHostState, constructed and destroyed
// explicitly inside HookUnityMain2 outside the OS loader lock so DllMain never runs
// non-trivial global C++ destructors during DLL_PROCESS_DETACH.
struct ProxyHostState {
    // Declared first so reverse destruction keeps GameAssembly.dll loaded until
    // live_host and all adapter hooks finish tearing down.
    single_window::adapters::lifecycle::dofus::Il2CppInitHook il2cpp_init_hook{};
    single_window::adapters::lifecycle::dofus::CrashHelperProcessGuard crash_helper_guard{};
    single_window::experiments::host::NeutralHostBootstrap neutral_bootstrap{};
    single_window::experiments::host::SingleWindowPipeServer pipe_server{};
    single_window::experiments::host::SingleWindowLiveHost live_host{};
};

std::atomic<ProxyHostState*> g_active_proxy_state{nullptr};

bool IsDofusProcess() noexcept {
    wchar_t path[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return false;
    }
    const wchar_t* sep = std::wcsrchr(path, L'\\');
    const wchar_t* name = sep ? sep + 1 : path;
    return _wcsicmp(name, L"Dofus.exe") == 0 || _wcsicmp(name, L"Dofus.original.exe") == 0;
}

bool PatchIatSlot(HMODULE mod, const char* import_dll, const char* func_name, void* replacement, void** out_orig) noexcept {
    if (mod == nullptr || import_dll == nullptr || func_name == nullptr || replacement == nullptr) {
        return false;
    }
    auto* base = reinterpret_cast<std::uint8_t*>(mod);
    __try {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 || dos->e_lfanew > 0x1000) {
            return false;
        }
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
            return false;
        }
        const DWORD image_size = nt->OptionalHeader.SizeOfImage;
        const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (dir.VirtualAddress == 0 || dir.Size == 0 || dir.VirtualAddress >= image_size ||
            dir.Size > image_size - dir.VirtualAddress) {
            return false;
        }
        const auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
        const std::size_t max_descs = dir.Size / sizeof(IMAGE_IMPORT_DESCRIPTOR);
        for (std::size_t d = 0; d < max_descs && desc[d].Name != 0; ++d) {
            if (desc[d].Name >= image_size) {
                return false;
            }
            const char* dll_name = reinterpret_cast<const char*>(base + desc[d].Name);
            if (_stricmp(dll_name, import_dll) != 0) {
                continue;
            }
            const DWORD orig_rva = desc[d].OriginalFirstThunk ? desc[d].OriginalFirstThunk : desc[d].FirstThunk;
            if (orig_rva == 0 || desc[d].FirstThunk == 0 ||
                orig_rva >= image_size || desc[d].FirstThunk >= image_size) {
                return false;
            }
            const auto* orig_thunk = reinterpret_cast<const IMAGE_THUNK_DATA64*>(base + orig_rva);
            auto* first_thunk = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + desc[d].FirstThunk);
            const std::size_t max_orig = (image_size - orig_rva) / sizeof(IMAGE_THUNK_DATA64);
            const std::size_t max_first = (image_size - desc[d].FirstThunk) / sizeof(IMAGE_THUNK_DATA64);
            const std::size_t max_thunks = (std::min)(max_orig, max_first);
            for (std::size_t t = 0; t < max_thunks && orig_thunk[t].u1.AddressOfData != 0; ++t) {
                if (IMAGE_SNAP_BY_ORDINAL64(orig_thunk[t].u1.Ordinal)) {
                    continue;
                }
                const ULONGLONG name_rva = orig_thunk[t].u1.AddressOfData;
                if (name_rva + sizeof(WORD) >= image_size) {
                    return false;
                }
                const auto* imp = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + name_rva);
                if (std::strcmp(reinterpret_cast<const char*>(imp->Name), func_name) != 0) {
                    continue;
                }
                DWORD old_prot = 0;
                if (!VirtualProtect(&first_thunk[t].u1.Function, sizeof(ULONGLONG), PAGE_READWRITE, &old_prot)) {
                    return false;
                }
                if (out_orig != nullptr) {
                    *out_orig = reinterpret_cast<void*>(static_cast<std::uintptr_t>(first_thunk[t].u1.Function));
                }
                first_thunk[t].u1.Function = static_cast<ULONGLONG>(reinterpret_cast<std::uintptr_t>(replacement));
                DWORD ignored = 0;
                VirtualProtect(&first_thunk[t].u1.Function, sizeof(ULONGLONG), old_prot, &ignored);
                return true;
            }
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

std::filesystem::path ResolveClientRoot() {
    wchar_t exe_path[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return {};
    }
    return std::filesystem::path(exe_path).parent_path();
}

std::filesystem::path ResolveProfilesRoot(const std::filesystem::path& client_root) {
    wchar_t env_buf[MAX_PATH]{};
    const DWORD env_len = GetEnvironmentVariableW(L"SINGLE_WINDOW_PROFILES_ROOT", env_buf, MAX_PATH);
    if (env_len > 0 && env_len < MAX_PATH) {
        return std::filesystem::path(env_buf);
    }
    return client_root / L"single-window-profiles";
}

void RequestNormalUnityExit() noexcept {
    if (auto* state = g_active_proxy_state.load(std::memory_order_acquire)) {
        state->live_host.RequestNormalApplicationQuit();
    }
}

void OnNeutralStartupWatchdogTimeout() noexcept {
    if (auto* state = g_active_proxy_state.load(std::memory_order_acquire)) {
        state->pipe_server.Stop();
    }
    TerminateProcess(GetCurrentProcess(), ERROR_TIMEOUT);
}

int HookIl2CppInit(const char* domain_name) {
    auto* state = g_active_proxy_state.load(std::memory_order_acquire);
    void* game_assembly = state != nullptr ? state->il2cpp_init_hook.GameAssemblyModule() : nullptr;
    if (state != nullptr && state->neutral_bootstrap.IsActive()) {
        if (game_assembly == nullptr ||
            !state->neutral_bootstrap.ApplyManagedArguments(game_assembly)) {
            state->pipe_server.Stop();
            state->neutral_bootstrap.Shutdown();
            return 0;
        }
    }
    const int rc = state != nullptr ? state->il2cpp_init_hook.InvokeOriginal(domain_name) : 0;
    if (rc != 0 && game_assembly != nullptr && state != nullptr) {
        single_window::experiments::host::diagnostics::RefreshCrashFilter();
        const auto client_root = ResolveClientRoot();
        const auto profiles_root = ResolveProfilesRoot(client_root);
        state->live_host.SetNeutralAuthVerifier(&single_window::experiments::host::neutral_zaap::HasAuthenticatedClient);
        state->live_host.SetOnNeutralReady([]() noexcept {
            if (auto* s = g_active_proxy_state.load(std::memory_order_acquire)) {
                s->neutral_bootstrap.MarkReady();
            }
        });
        if (state->neutral_bootstrap.IsActive()) {
            if (!state->live_host.InitializeNeutralAfterIl2CppInit(
                    game_assembly,
                    client_root,
                    profiles_root,
                    &RequestNormalUnityExit,
                    &state->pipe_server)) {
                state->pipe_server.Stop();
                state->neutral_bootstrap.Shutdown();
                return 0;
            }
        } else {
            auto* pipe = state->live_host.FeatureConfig().enable_multi_session
                ? &state->pipe_server
                : nullptr;
            state->live_host.InitializeAfterIl2CppInit(
                game_assembly, client_root, profiles_root, pipe);
        }
    }
    return rc;
}

int WINAPI HookUnityMain2(HINSTANCE inst, LPCWSTR data_dir, LPWSTR cmd_line, int show_cmd) {
    if (g_orig_unity_main2 == nullptr) {
        return ERROR_PROC_NOT_FOUND;
    }

    auto state = std::make_unique<ProxyHostState>();
    g_active_proxy_state.store(state.get(), std::memory_order_release);
    struct ActiveStateResetGuard {
        ProxyHostState* ptr = nullptr;
        ~ActiveStateResetGuard() noexcept {
            if (ptr != nullptr) {
                g_active_proxy_state.store(nullptr, std::memory_order_release);
                ptr->il2cpp_init_hook.UninstallDetour();
                ptr->live_host.Shutdown();
                const auto blocked = ptr->crash_helper_guard.BlockedCount();
                ptr->crash_helper_guard.Uninstall();
                if (blocked > 0u) {
                    char buf[64]{};
                    std::snprintf(buf, sizeof(buf), "crash_handler_blocked=%llu",
                                  static_cast<unsigned long long>(blocked));
                    single_window::experiments::host::diagnostics::WriteSessionDiagnosticLine(buf);
                }
                ptr->pipe_server.Stop();
                ptr->neutral_bootstrap.Shutdown();
                single_window::experiments::host::diagnostics::ShutdownSessionDiagnostics();
            }
        }
    } state_guard{state.get()};

    LPWSTR effective_cmd_line = cmd_line;
    namespace host = single_window::experiments::host;
    const auto client_root = ResolveClientRoot();
    const auto feature_cfg = host::LoadHostFeatureConfig(client_root);
    state->live_host.SetFeatureConfig(feature_cfg);

    const bool dedicated = host::NeutralHostBootstrap::IsDedicatedProcess();
    const std::wstring default_pipe_name = host::ResolveDefaultPipeName();
    if (dedicated) {
        const std::size_t shard_index = host::NeutralHostBootstrap::DedicatedShardIndex();
        const std::wstring shard_pipe_name =
            host::ResolveShardPipeName(default_pipe_name, shard_index);
        state->live_host.SetShardIndex(shard_index);
        const std::size_t pre_init_cap =
            single_window::core::sessions::ClampMaxAccountsPerHost(feature_cfg.max_accounts_per_host);
        state->pipe_server.SetCapacityCheck([pre_init_cap](std::size_t pending_count) {
            return pending_count < pre_init_cap;
        });

        wchar_t exe_path[MAX_PATH]{};
        const auto exe_len = GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
        if (!exe_len || exe_len >= MAX_PATH || client_root.empty() ||
            !state->live_host.PreflightNeutralHost(client_root, ResolveProfilesRoot(client_root)) ||
            !state->neutral_bootstrap.Prepare(exe_path, cmd_line) ||
            !state->pipe_server.StartListening(shard_pipe_name.c_str()) ||
            !state->pipe_server.WaitForFirstLaunch()) {
            return ERROR_NOT_READY;
        }
        // Initialize local crash reporting, VEH, and crash-helper process blocking
        // before UnityMain2 starts so UnityCrashHandler64/crashpad_handler never spawn.
        (void)host::diagnostics::StartSessionDiagnostics(g_self_module);
        const bool crash_guard_ok = state->crash_helper_guard.Install([]() noexcept {
            host::diagnostics::WriteSessionDiagnosticLine("crash_handler=blocked");
        });
        host::diagnostics::WriteSessionDiagnosticLine(
            crash_guard_ok ? "crash_handler=guard_installed" : "crash_handler=guard_unavailable");

        // Configure GC env before loading GameAssembly.dll so bdwgc picks up host sizing.
        if (feature_cfg.enable_runtime_tuning) {
            host::ConfigureHostGcEnvironment();
        }
        if (state->il2cpp_init_hook.PreloadAndInstall(client_root, &HookIl2CppInit)) {
            state->neutral_bootstrap.Activate(&OnNeutralStartupWatchdogTimeout);
            if (wchar_t* neutral_cmd = state->neutral_bootstrap.CommandLine()) {
                effective_cmd_line = neutral_cmd;
            }
        } else {
            return ERROR_NOT_READY;
        }
    } else if (!feature_cfg.enable_multi_session) {
        // Modular optimization-only mode: keep normal multi-process Dofus.exe windows
        // and only attach selected runtime optimizations inside this process.
        if (!client_root.empty()) {
            (void)host::diagnostics::StartSessionDiagnostics(g_self_module);
            (void)state->crash_helper_guard.Install([]() noexcept {
                host::diagnostics::WriteSessionDiagnosticLine("crash_handler=blocked");
            });
            if (feature_cfg.enable_runtime_tuning) {
                host::ConfigureHostGcEnvironment();
            }
            (void)state->il2cpp_init_hook.PreloadAndInstall(client_root, &HookIl2CppInit);
        }
    } else if (auto zaap = host::ReadZaapParamsFromEnvironment()) {
        auto election = state->pipe_server.ElectOrRelaySharded(
            default_pipe_name, host::kDefaultInitMutexName, feature_cfg.max_host_shards,
            *zaap, true, false,
            [] {
                const auto root = ResolveClientRoot();
                return !root.empty() && host::SingleWindowLiveHost::CanStartNeutralHost(
                    root, ResolveProfilesRoot(root));
            },
            &host::NeutralHostBootstrap::StartDedicatedProcessForShard);
        zaap->Scrub();
        if (election.role == host::HostElectionRole::RelayedToHost) {
            host::ClearZaapHashEnvironment();
            host::CloseHostProcessHandle(election.host_process_handle);
            return host::WaitForAccountClosure(election.connection) ? 0 : ERROR_BROKEN_PIPE;
        }
        if (election.role != host::HostElectionRole::FallbackVanilla) return ERROR_NOT_READY;
    }

    // Start Unity directly in its normal single visible window (never SW_HIDE / cloaked).
    return g_orig_unity_main2(inst, data_dir, effective_cmd_line, show_cmd);
}

}  // namespace

extern "C" {

BOOL WINAPI Proxy_GetFileVersionInfoA(LPCSTR a, DWORD b, DWORD c, LPVOID d) {
    const auto& v = SysVersion();
    return v.GetFileVersionInfoA ? v.GetFileVersionInfoA(a, b, c, d) : FALSE;
}
std::uintptr_t WINAPI Proxy_GetFileVersionInfoByHandle(std::uintptr_t a, std::uintptr_t b, std::uintptr_t c, std::uintptr_t d) {
    const auto& v = SysVersion();
    return v.GetFileVersionInfoByHandle ? v.GetFileVersionInfoByHandle(a, b, c, d) : 0u;
}
BOOL WINAPI Proxy_GetFileVersionInfoExA(DWORD a, LPCSTR b, DWORD c, DWORD d, LPVOID e) {
    const auto& v = SysVersion();
    return v.GetFileVersionInfoExA ? v.GetFileVersionInfoExA(a, b, c, d, e) : FALSE;
}
BOOL WINAPI Proxy_GetFileVersionInfoExW(DWORD a, LPCWSTR b, DWORD c, DWORD d, LPVOID e) {
    const auto& v = SysVersion();
    return v.GetFileVersionInfoExW ? v.GetFileVersionInfoExW(a, b, c, d, e) : FALSE;
}
DWORD WINAPI Proxy_GetFileVersionInfoSizeA(LPCSTR a, LPDWORD b) {
    const auto& v = SysVersion();
    return v.GetFileVersionInfoSizeA ? v.GetFileVersionInfoSizeA(a, b) : 0u;
}
DWORD WINAPI Proxy_GetFileVersionInfoSizeExA(DWORD a, LPCSTR b, LPDWORD c) {
    const auto& v = SysVersion();
    return v.GetFileVersionInfoSizeExA ? v.GetFileVersionInfoSizeExA(a, b, c) : 0u;
}
DWORD WINAPI Proxy_GetFileVersionInfoSizeExW(DWORD a, LPCWSTR b, LPDWORD c) {
    const auto& v = SysVersion();
    return v.GetFileVersionInfoSizeExW ? v.GetFileVersionInfoSizeExW(a, b, c) : 0u;
}
DWORD WINAPI Proxy_GetFileVersionInfoSizeW(LPCWSTR a, LPDWORD b) {
    const auto& v = SysVersion();
    return v.GetFileVersionInfoSizeW ? v.GetFileVersionInfoSizeW(a, b) : 0u;
}
BOOL WINAPI Proxy_GetFileVersionInfoW(LPCWSTR a, DWORD b, DWORD c, LPVOID d) {
    const auto& v = SysVersion();
    return v.GetFileVersionInfoW ? v.GetFileVersionInfoW(a, b, c, d) : FALSE;
}
DWORD WINAPI Proxy_VerFindFileA(DWORD a, LPCSTR b, LPCSTR c, LPCSTR d, LPSTR e, PUINT f, LPSTR g, PUINT h) {
    const auto& v = SysVersion();
    return v.VerFindFileA ? v.VerFindFileA(a, b, c, d, e, f, g, h) : 0u;
}
DWORD WINAPI Proxy_VerFindFileW(DWORD a, LPCWSTR b, LPCWSTR c, LPCWSTR d, LPWSTR e, PUINT f, LPWSTR g, PUINT h) {
    const auto& v = SysVersion();
    return v.VerFindFileW ? v.VerFindFileW(a, b, c, d, e, f, g, h) : 0u;
}
DWORD WINAPI Proxy_VerInstallFileA(DWORD a, LPCSTR b, LPCSTR c, LPCSTR d, LPCSTR e, LPCSTR f, LPSTR g, PUINT h) {
    const auto& v = SysVersion();
    return v.VerInstallFileA ? v.VerInstallFileA(a, b, c, d, e, f, g, h) : 0u;
}
DWORD WINAPI Proxy_VerInstallFileW(DWORD a, LPCWSTR b, LPCWSTR c, LPCWSTR d, LPCWSTR e, LPCWSTR f, LPWSTR g, PUINT h) {
    const auto& v = SysVersion();
    return v.VerInstallFileW ? v.VerInstallFileW(a, b, c, d, e, f, g, h) : 0u;
}
DWORD WINAPI Proxy_VerLanguageNameA(DWORD a, LPSTR b, DWORD c) {
    const auto& v = SysVersion();
    return v.VerLanguageNameA ? v.VerLanguageNameA(a, b, c) : 0u;
}
DWORD WINAPI Proxy_VerLanguageNameW(DWORD a, LPWSTR b, DWORD c) {
    const auto& v = SysVersion();
    return v.VerLanguageNameW ? v.VerLanguageNameW(a, b, c) : 0u;
}
BOOL WINAPI Proxy_VerQueryValueA(LPCVOID a, LPCSTR b, LPVOID* c, PUINT d) {
    const auto& v = SysVersion();
    return v.VerQueryValueA ? v.VerQueryValueA(a, b, c, d) : FALSE;
}
BOOL WINAPI Proxy_VerQueryValueW(LPCVOID a, LPCWSTR b, LPVOID* c, PUINT d) {
    const auto& v = SysVersion();
    return v.VerQueryValueW ? v.VerQueryValueW(a, b, c, d) : FALSE;
}

}  // extern "C"

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID /*lpv_reserved*/) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self_module = instance;
        DisableThreadLibraryCalls(instance);
        if (IsDofusProcess()) {
            void* orig = nullptr;
            if (PatchIatSlot(GetModuleHandleW(nullptr), "UnityPlayer.dll", "UnityMain2",
                             reinterpret_cast<void*>(&HookUnityMain2), &orig)) {
                std::memcpy(&g_orig_unity_main2, &orig, sizeof(g_orig_unity_main2));
            }
        }
    } else if (reason == DLL_PROCESS_DETACH) {
        // Normal shutdown already runs outside the OS loader lock right after HookUnityMain2
        // returns. Never join threads, wait on handles, or perform file I/O inside DllMain.
    }
    return TRUE;
}
