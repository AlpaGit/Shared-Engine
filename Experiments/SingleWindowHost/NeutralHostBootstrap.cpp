#include "Experiments/SingleWindowHost/NeutralHostBootstrap.h"
#include "Experiments/SingleWindowHost/NeutralZaapStub.h"
#include "Runtime/Adapters/Lifecycle/Dofus/Il2CppRuntimeBridge.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

#include <cstring>
#include <cwchar>
#include <iterator>
#include <memory>
#include <string_view>

namespace single_window::experiments::host {

namespace {

#ifdef _WIN32
constexpr wchar_t kDedicatedHostOption[] = L"--single-window-neutral-host";
constexpr wchar_t kDedicatedShardOption[] = L"--single-window-shard";

struct FreeArguments {
    void operator()(wchar_t** items) const noexcept { LocalFree(items); }
};

std::wstring ReadEnvironmentW(const wchar_t* name) {
    wchar_t value[256]{};
    const DWORD length = GetEnvironmentVariableW(name, value, static_cast<DWORD>(std::size(value)));
    return (length > 0 && length < std::size(value)) ? std::wstring(value, length) : std::wstring{};
}

void AppendArgument(std::wstring& command, std::wstring_view value) {
    if (!command.empty()) command += L' ';
    command += L'"';
    std::size_t slashes = 0;
    for (wchar_t c : value) {
        if (c == L'\\') {
            ++slashes;
        } else {
            command.append(c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
            command += c;
            slashes = 0;
        }
    }
    command.append(2 * slashes, L'\\');
    command += L'"';
}

std::uint16_t ParsePort(std::wstring_view value) noexcept {
    if (value.empty() || value.size() > 5u) return 0;
    unsigned port = 0;
    for (wchar_t c : value) {
        if (c < L'0' || c > L'9') return 0;
        port = port * 10u + static_cast<unsigned>(c - L'0');
    }
    return port <= 65535u ? static_cast<std::uint16_t>(port) : 0u;
}

std::string NarrowAscii(std::wstring_view value) {
    std::string result;
    result.reserve(value.size());
    for (wchar_t c : value) result.push_back(static_cast<char>(c));
    return result;
}

struct DisplayOptions {
    std::wstring language = L"fr";
    std::wstring directx{};
    std::wstring log_file{};
    std::uint16_t connection_port = 5555u;
    bool hd = false;
    bool ultra_hd = false;
};

DisplayOptions ReadDisplayOptions() {
    DisplayOptions result{};
    int count = 0;
    const std::unique_ptr<wchar_t*, FreeArguments> args(CommandLineToArgvW(GetCommandLineW(), &count));
    if (!args) return result;
    for (int i = 1; i < count; ++i) {
        const std::wstring_view flag = args.get()[i];
        if (flag == L"--hdReady") result.hd = true;
        if (flag == L"--4kReady") result.ultra_hd = true;
        if (flag == L"-force-d3d11" || flag == L"-force-d3d12") result.directx = std::wstring(flag);
        if (i + 1 == count) continue;
        if (flag == L"--langCode") {
            const std::wstring_view language = args.get()[++i];
            constexpr std::wstring_view allowed = L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-";
            if (!language.empty() && language.size() <= 16u && language.find_first_not_of(allowed) == language.npos) {
                result.language = std::wstring(language);
            }
        } else if (flag == L"--connectionPort") {
            if (const auto port = ParsePort(args.get()[++i])) result.connection_port = port;
        } else if (flag == L"-logFile") {
            result.log_file = args.get()[++i];
        }
    }
    return result;
}

std::string ConvertToUtf8(std::wstring_view value) {
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
                                         static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string result(static_cast<std::size_t>(size), '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
                             result.data(), size, nullptr, nullptr)) {
        return {};
    }
    return result;
}

bool IncludesExecutable(const wchar_t* command_line, const wchar_t* executable) {
    if (!command_line || !*command_line || !executable || !*executable) return false;
    int count = 0;
    const std::unique_ptr<wchar_t*, FreeArguments> args(CommandLineToArgvW(command_line, &count));
    if (!args || count == 0) return false;
    const auto* name = std::wcsrchr(executable, L'\\');
    return _wcsicmp(args.get()[0], executable) == 0 || (name && _wcsicmp(args.get()[0], name + 1) == 0);
}
#endif

}  // namespace

NeutralHostBootstrap::~NeutralHostBootstrap() {
    Shutdown();
}

bool NeutralHostBootstrap::IsDedicatedProcess() {
#ifdef _WIN32
    int count = 0;
    const std::unique_ptr<wchar_t*, FreeArguments> args(CommandLineToArgvW(GetCommandLineW(), &count));
    return args && count > 1 && std::wstring_view(args.get()[1]) == kDedicatedHostOption;
#else
    return false;
#endif
}

std::size_t NeutralHostBootstrap::DedicatedShardIndex() {
#ifdef _WIN32
    int count = 0;
    const std::unique_ptr<wchar_t*, FreeArguments> args(CommandLineToArgvW(GetCommandLineW(), &count));
    if (!args) return 0u;
    for (int i = 1; i + 1 < count; ++i) {
        if (std::wstring_view(args.get()[i]) == kDedicatedShardOption) {
            const std::wstring_view raw = args.get()[i + 1];
            if (!raw.empty() && raw.size() <= 2u) {
                std::size_t value = 0u;
                bool ok = true;
                for (wchar_t c : raw) {
                    if (c < L'0' || c > L'9') { ok = false; break; }
                    value = value * 10u + static_cast<std::size_t>(c - L'0');
                }
                if (ok && value < 8u) return value;
            }
            break;
        }
    }
#endif
    return 0u;
}

void* NeutralHostBootstrap::StartDedicatedProcess() {
    return StartDedicatedProcessForShard(0u);
}

void* NeutralHostBootstrap::StartDedicatedProcessForShard(std::size_t shard_index) {
#ifdef _WIN32
    if (IsDedicatedProcess()) return nullptr;
    wchar_t image[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, image, MAX_PATH);
    if (!length || length >= MAX_PATH) return nullptr;

    // Never inherit a player's command line, environment or handles. Keep only
    // desktop/runtime paths, shared installation settings and display options.
    constexpr const wchar_t* allowed[] = {
        L"ALLUSERSPROFILE", L"APPDATA", L"CommonProgramFiles", L"CommonProgramFiles(x86)",
        L"CommonProgramW6432", L"COMPUTERNAME", L"ComSpec", L"HOMEDRIVE", L"HOMEPATH",
        L"LOCALAPPDATA", L"NUMBER_OF_PROCESSORS", L"OS", L"Path", L"PATHEXT",
        L"PROCESSOR_ARCHITECTURE", L"PROCESSOR_IDENTIFIER", L"ProgramData", L"ProgramFiles",
        L"ProgramFiles(x86)", L"ProgramW6432", L"PUBLIC", L"SESSIONNAME",
        L"SINGLE_WINDOW_PROFILES_ROOT",
        L"SHARED_ENGINE_OPTIMIZATIONS_ONLY", L"SHARED_ENGINE_MULTI_SESSION",
        L"SHARED_ENGINE_ANIMATOR2D_PACING", L"SHARED_ENGINE_UI_MEMORY_CLEANUP",
        L"SHARED_ENGINE_RUNTIME_TUNING", L"SHARED_ENGINE_LAZY_BACKGROUND_UI",
        L"SHARED_ENGINE_SHARED_MAP_ENV", L"SHARED_ENGINE_MAX_ACCOUNTS_PER_HOST",
        L"SHARED_ENGINE_MAX_HOST_SHARDS",
        L"SystemDrive", L"SystemRoot", L"TEMP", L"TMP",
        L"USERDOMAIN", L"USERNAME", L"USERPROFILE", L"windir", L"ZAAP_GAME", L"ZAAP_RELEASE"
    };
    std::wstring environment;
    for (const auto* key : allowed) {
        const DWORD size = GetEnvironmentVariableW(key, nullptr, 0);
        if (!size) continue;
        std::wstring value(size, L'\0');
        const DWORD copied = GetEnvironmentVariableW(key, value.data(), size);
        if (copied >= size) return nullptr;
        environment.append(key).append(L"=").append(value.data(), copied).push_back(L'\0');
    }
    if (environment.empty()) return nullptr;
    environment.push_back(L'\0');

    const auto display = ReadDisplayOptions();
    std::wstring command;
    AppendArgument(command, image);
    AppendArgument(command, kDedicatedHostOption);
    if (shard_index > 0u) {
        AppendArgument(command, kDedicatedShardOption);
        AppendArgument(command, std::to_wstring(shard_index));
    }
    AppendArgument(command, L"--langCode");
    AppendArgument(command, display.language);
    AppendArgument(command, L"--connectionPort");
    AppendArgument(command, std::to_wstring(display.connection_port));
    if (display.hd) AppendArgument(command, L"--hdReady");
    if (display.ultra_hd) AppendArgument(command, L"--4kReady");
    if (!display.directx.empty()) AppendArgument(command, display.directx);
    if (!display.log_file.empty()) {
        AppendArgument(command, L"-logFile");
        AppendArgument(command, display.log_file);
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(image, command.data(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW,
                        environment.data(), nullptr, &startup, &process)) return nullptr;
    CloseHandle(process.hThread);
    return process.hProcess;
#else
    return nullptr;
#endif
}

bool NeutralHostBootstrap::Prepare(const wchar_t* executable, const wchar_t* original_cmd_line) {
#ifdef _WIN32
    if (prepared_ || executable == nullptr || *executable == L'\0') return false;
    const std::wstring game = ReadEnvironmentW(L"ZAAP_GAME");
    const std::wstring release = ReadEnvironmentW(L"ZAAP_RELEASE");
    if (game.empty() || release.empty()) return false;

    const std::wstring_view path = executable;
    const auto separator = path.find_last_of(L"\\/");
    if (separator == path.npos) return false;
    base_directory_ = ConvertToUtf8(path.substr(0, separator + 1));
    if (base_directory_.empty()) return false;

    char local_hash[33]{};
    if (!neutral_zaap::GenerateRandomHexHash(local_hash)) return false;
    const auto display = ReadDisplayOptions();
    const neutral_zaap::DisplaySettings settings{
        NarrowAscii(display.language),
        display.connection_port,
        display.hd,
        display.ultra_hd,
    };
    port_ = neutral_zaap::Start(local_hash, settings);
    std::wstring hash(std::begin(local_hash), std::end(local_hash) - 1);
    SecureZeroMemory(local_hash, sizeof(local_hash));
    struct ScrubWString {
        std::wstring& s;
        ~ScrubWString() noexcept {
            if (!s.empty()) {
                SecureZeroMemory(s.data(), s.size() * sizeof(wchar_t));
                s.clear();
            }
        }
    } hash_guard{hash};
    if (port_ == 0u) return false;

    const std::wstring port_str = std::to_wstring(port_);
    arguments_ = {
        executable,
        L"--port", port_str,
        L"--gameName", game,
        L"--gameRelease", release,
        L"--instanceId", L"1",
        L"--hash", hash,
        L"--canLogin", L"false",
        L"--langCode", display.language,
        L"--autoConnectType", L"1",
        L"--connectionPort", std::to_wstring(display.connection_port),
        L"-skip-minidump-collection",
    };
    if (display.hd) arguments_.emplace_back(L"--hdReady");
    if (display.ultra_hd) arguments_.emplace_back(L"--4kReady");
    if (!display.directx.empty()) arguments_.push_back(display.directx);
    if (!display.log_file.empty()) {
        arguments_.emplace_back(L"-logFile");
        arguments_.push_back(display.log_file);
    }

    command_line_.clear();
    const std::size_t first = IncludesExecutable(original_cmd_line, executable) ? 0u : 1u;
    for (std::size_t i = first; i < arguments_.size(); ++i) {
        AppendArgument(command_line_, arguments_[i]);
    }

    if (!SetTechnicalEnvironment({port_str.c_str(), L"1", hash.c_str(), L"false", nullptr})) {
        ClearSavedEnvironment(true);
        neutral_zaap::Stop();
        port_ = 0u;
        for (auto& arg : arguments_) {
            if (!arg.empty()) SecureZeroMemory(arg.data(), arg.size() * sizeof(wchar_t));
        }
        arguments_.clear();
        if (!command_line_.empty()) {
            SecureZeroMemory(command_line_.data(), command_line_.size() * sizeof(wchar_t));
            command_line_.clear();
        }
        return false;
    }

    prepared_ = true;
    return true;
#else
    (void)executable;
    (void)original_cmd_line;
    return false;
#endif
}

bool NeutralHostBootstrap::SetTechnicalEnvironment(
    const std::array<const wchar_t*, kEnvironmentNames.size()>& values) noexcept {
#ifdef _WIN32
    for (std::size_t i = 0; i < saved_env_.size(); ++i) {
        auto& saved = saved_env_[i];
        SetLastError(ERROR_SUCCESS);
        const DWORD length = GetEnvironmentVariableW(
            kEnvironmentNames[i], saved.previous.data(), static_cast<DWORD>(saved.previous.size()));
        const DWORD err = length > 0 ? ERROR_SUCCESS : GetLastError();
        if (length >= saved.previous.size() || (err != ERROR_SUCCESS && err != ERROR_ENVVAR_NOT_FOUND)) {
            return false;
        }
        saved.present = (err == ERROR_SUCCESS);
        if (values[i] == nullptr && !saved.present) continue;
        if (!SetEnvironmentVariableW(kEnvironmentNames[i], values[i])) return false;
        saved.changed = true;
    }
    return true;
#else
    (void)values;
    return false;
#endif
}

void NeutralHostBootstrap::ClearSavedEnvironment(bool restore) noexcept {
#ifdef _WIN32
    for (std::size_t i = 0; i < saved_env_.size(); ++i) {
        const auto& saved = saved_env_[i];
        if (restore && saved.changed) {
            SetEnvironmentVariableW(kEnvironmentNames[i], saved.present ? saved.previous.data() : nullptr);
        }
    }
    SecureZeroMemory(saved_env_.data(), sizeof(saved_env_));
#else
    (void)restore;
#endif
}

void NeutralHostBootstrap::Activate(TimeoutCallback on_timeout, std::uint32_t timeout_ms) noexcept {
    if (!prepared_ || activated_) return;
    activated_ = true;
    ClearSavedEnvironment(false);
#ifdef _WIN32
    on_timeout_ = on_timeout;
    startup_timeout_ms_ = timeout_ms > 0u ? timeout_ms : kDefaultStartupTimeoutMs;
    startup_state_.store(StartupState::Starting, std::memory_order_release);
    ready_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (ready_event_ != nullptr) {
        DWORD tid = 0u;
        watchdog_thread_ = CreateThread(nullptr, 0u, &NeutralHostBootstrap::WatchStartupProc, this, 0u, &tid);
        watchdog_thread_id_ = static_cast<std::uint32_t>(tid);
        if (watchdog_thread_ == nullptr) {
            CloseHandle(static_cast<HANDLE>(ready_event_));
            ready_event_ = nullptr;
        }
    }
#else
    (void)on_timeout;
    (void)timeout_ms;
#endif
}

bool NeutralHostBootstrap::MarkReady() noexcept {
    auto expected = StartupState::Starting;
    if (!startup_state_.compare_exchange_strong(expected, StartupState::Ready, std::memory_order_acq_rel)) {
        return expected == StartupState::Ready;
    }
#ifdef _WIN32
    // Neutral ZAAP auth has already succeeded; remove the ephemeral hash from the process environment.
    SetEnvironmentVariableW(L"ZAAP_HASH", nullptr);
    if (ready_event_ != nullptr) {
        SetEvent(static_cast<HANDLE>(ready_event_));
    }
#endif
    return true;
}

#ifdef _WIN32
unsigned long __stdcall NeutralHostBootstrap::WatchStartupProc(void* self) noexcept {
    auto& host = *static_cast<NeutralHostBootstrap*>(self);
    if (WaitForSingleObject(static_cast<HANDLE>(host.ready_event_), host.startup_timeout_ms_) == WAIT_TIMEOUT) {
        auto expected = StartupState::Starting;
        if (host.startup_state_.compare_exchange_strong(expected, StartupState::Expired, std::memory_order_acq_rel)) {
            if (host.on_timeout_ != nullptr) {
                host.on_timeout_();
            } else {
                TerminateProcess(GetCurrentProcess(), ERROR_TIMEOUT);
            }
        }
    }
    return 0u;
}
#endif

void NeutralHostBootstrap::StopWatchdog() noexcept {
#ifdef _WIN32
    auto expected = StartupState::Starting;
    startup_state_.compare_exchange_strong(expected, StartupState::Expired, std::memory_order_acq_rel);
    if (ready_event_ != nullptr) {
        SetEvent(static_cast<HANDLE>(ready_event_));
    }
    if (watchdog_thread_ != nullptr) {
        if (GetCurrentThreadId() != watchdog_thread_id_) {
            WaitForSingleObject(static_cast<HANDLE>(watchdog_thread_), 5000u);
        }
        CloseHandle(static_cast<HANDLE>(watchdog_thread_));
        watchdog_thread_ = nullptr;
        watchdog_thread_id_ = 0u;
    }
    if (ready_event_ != nullptr) {
        CloseHandle(static_cast<HANDLE>(ready_event_));
        ready_event_ = nullptr;
    }
#endif
    startup_state_.store(StartupState::Idle, std::memory_order_release);
    on_timeout_ = nullptr;
}

bool NeutralHostBootstrap::ApplyManagedArguments(void* game_assembly_module) const noexcept {
    if (!prepared_ || game_assembly_module == nullptr) return false;
    std::array<const wchar_t*, 32> argv{};
    if (arguments_.size() > argv.size()) return false;
    for (std::size_t i = 0; i < arguments_.size(); ++i) {
        argv[i] = arguments_[i].c_str();
    }
    return adapters::lifecycle::dofus::ApplyIl2CppManagedCommandLineUtf16(
        game_assembly_module,
        static_cast<int>(arguments_.size()),
        argv.data(),
        base_directory_.c_str());
}

void NeutralHostBootstrap::Shutdown() noexcept {
    StopWatchdog();
#ifdef _WIN32
    if (port_ != 0u) {
        neutral_zaap::Stop();
        port_ = 0u;
    }
    ClearSavedEnvironment(!activated_);
    if (activated_) {
        SetEnvironmentVariableW(L"ZAAP_HASH", nullptr);
    }
    for (auto& arg : arguments_) {
        if (!arg.empty()) SecureZeroMemory(arg.data(), arg.size() * sizeof(wchar_t));
    }
    arguments_.clear();
    if (!command_line_.empty()) {
        SecureZeroMemory(command_line_.data(), command_line_.size() * sizeof(wchar_t));
        command_line_.clear();
    }
    prepared_ = false;
    activated_ = false;
#endif
}

}  // namespace single_window::experiments::host
