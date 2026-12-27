#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace single_window::experiments::host {

// Prepares the single visible Unity window to initialize an accountless technical
// GameCompositor (slot 0) connected to the loopback neutral ZAAP stub, without
// consuming the first launcher account's credentials and without creating any
// hidden or secondary OS windows.
class NeutralHostBootstrap final {
public:
    static constexpr std::uint32_t kDefaultStartupTimeoutMs = 60'000u;
    using TimeoutCallback = void (*)() noexcept;

    NeutralHostBootstrap() = default;
    ~NeutralHostBootstrap();

    NeutralHostBootstrap(const NeutralHostBootstrap&) = delete;
    NeutralHostBootstrap& operator=(const NeutralHostBootstrap&) = delete;

    // Only the dedicated process initializes Unity. The caller owns its process handle.
    static void* StartDedicatedProcess();
    static void* StartDedicatedProcessForShard(std::size_t shard_index);
    static bool IsDedicatedProcess();
    static std::size_t DedicatedShardIndex();

    // Starts the neutral ZAAP stub, builds accountless CLI arguments (--canLogin false),
    // and temporarily switches technical ZAAP_* process environment variables.
    // Restores the original environment automatically if destroyed before Activate().
    bool Prepare(const wchar_t* executable, const wchar_t* original_cmd_line);

    // Commits the neutral environment, scrubs saved original credentials, and arms an OS
    // startup watchdog that aborts if MarkReady() is not called before timeout_ms.
    // When on_timeout is null, the watchdog terminates the process with ERROR_TIMEOUT.
    void Activate(
        TimeoutCallback on_timeout = nullptr,
        std::uint32_t timeout_ms = kDefaultStartupTimeoutMs) noexcept;

    // Disarms the OS startup watchdog once the neutral host reaches ready state.
    bool MarkReady() noexcept;

    // Supplies the neutral argument vector to IL2CPP before il2cpp_init runs so
    // System.Environment.GetCommandLineArgs() never reads Account 1's launcher hash.
    bool ApplyManagedArguments(void* game_assembly_module) const noexcept;

    wchar_t* CommandLine() noexcept { return command_line_.empty() ? nullptr : command_line_.data(); }
    std::uint16_t NeutralPort() const noexcept { return port_; }
    bool IsActive() const noexcept { return activated_; }
    bool IsReady() const noexcept { return startup_state_.load(std::memory_order_acquire) == StartupState::Ready; }

    void Shutdown() noexcept;

private:
    enum class StartupState : std::uint8_t {
        Idle = 0,
        Starting = 1,
        Ready = 2,
        Expired = 3,
    };

    struct SavedEnvironmentValue {
        std::array<wchar_t, 256> previous{};
        bool present = false;
        bool changed = false;
    };

    static constexpr std::array<const wchar_t*, 5> kEnvironmentNames{
        L"ZAAP_PORT",
        L"ZAAP_INSTANCE_ID",
        L"ZAAP_HASH",
        L"ZAAP_CAN_AUTH",
        L"ACCOUNT_ID",
    };

    bool SetTechnicalEnvironment(const std::array<const wchar_t*, kEnvironmentNames.size()>& values) noexcept;
    void ClearSavedEnvironment(bool restore) noexcept;
    void StopWatchdog() noexcept;
#ifdef _WIN32
    static unsigned long __stdcall WatchStartupProc(void* self) noexcept;
#endif

    std::vector<std::wstring> arguments_{};
    std::wstring command_line_{};
    std::string base_directory_{};
    std::array<SavedEnvironmentValue, kEnvironmentNames.size()> saved_env_{};
    std::uint16_t port_ = 0u;
    bool prepared_ = false;
    bool activated_ = false;
    std::atomic<StartupState> startup_state_{StartupState::Idle};
    TimeoutCallback on_timeout_ = nullptr;
    std::uint32_t startup_timeout_ms_ = kDefaultStartupTimeoutMs;
    void* ready_event_ = nullptr;
    void* watchdog_thread_ = nullptr;
    std::uint32_t watchdog_thread_id_ = 0u;
};

}  // namespace single_window::experiments::host
