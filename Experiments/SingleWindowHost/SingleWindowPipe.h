#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "Runtime/Adapters/Sessions/Dofus/ZaapBootstrap.h"

namespace single_window::experiments::host {

inline constexpr wchar_t kDefaultPipeName[] = L"\\\\.\\pipe\\DofusSingleWindowAttach";
inline constexpr wchar_t kDefaultInitMutexName[] = L"Local\\DofusSingleWindowHostInit";

// Returns a Windows logon-session and user-SID scoped default pipe name so
// concurrent users / RDP sessions never collide on the global \\.\pipe\ namespace.
std::wstring ResolveDefaultPipeName();

// Derives the pipe / mutex name for a host shard (shard 0 preserves the legacy name).
std::wstring ResolveShardPipeName(const std::wstring& base_pipe_name, std::size_t shard_index);
std::wstring ResolveShardMutexName(const std::wstring& base_mutex_name, std::size_t shard_index);

enum class HostElectionRole {
    FallbackVanilla = 0,
    ClaimedAsHost = 1,
    RelayedToHost = 2,
    LaunchFailed = 3,
};

// A connected pipe belongs to one launch, even when the slot is later reused.
using LaunchConnection = std::shared_ptr<void>;

struct HostElectionResult {
    HostElectionRole role = HostElectionRole::FallbackVanilla;
    unsigned long host_pid = 0;
    std::size_t shard_index = 0u;
    void* host_process_handle = nullptr;  // Owned HANDLE when RelayedToHost (close via CloseHostProcessHandle).
    LaunchConnection connection{};
    std::string detail{};
};

// Reads ZAAP_PORT, ZAAP_GAME, ZAAP_RELEASE, ZAAP_INSTANCE_ID, ZAAP_HASH from the
// current process environment. Returns nullopt if any variable is missing or invalid.
std::optional<adapters::sessions::dofus::ZaapLaunchParams> ReadZaapParamsFromEnvironment();

// Clears ZAAP_HASH from the current process environment after successful relay.
void ClearZaapHashEnvironment() noexcept;

void CloseHostProcessHandle(void*& handle) noexcept;
bool WaitForAccountClosure(const LaunchConnection& connection) noexcept;

// Authenticated same-user local Named Pipe server receiving secondary account Zaap
// launch requests inside the single-window Unity host process.
class SingleWindowPipeServer {
public:
    SingleWindowPipeServer() = default;
    ~SingleWindowPipeServer();

    SingleWindowPipeServer(const SingleWindowPipeServer&) = delete;
    SingleWindowPipeServer& operator=(const SingleWindowPipeServer&) = delete;

    using CapacityCheck = std::function<bool(std::size_t pending_count)>;
    using DedicatedShardStarter = std::function<void*(std::size_t shard_index)>;

    // Attempts to relay launch_params to an existing host on pipe_name; if none exists,
    // invokes optional before_claim (while holding init_mutex_name), then claims host
    // ownership by creating the first pipe instance and starting the listener.
    // When stage_initial_launch is true, launch_params is placed at the front of the
    // pending queue before accepting relayed launches (neutral host mode).
    // A dedicated starter returns an owned process handle. Under the election lock the
    // first launcher waits for that listener and follows the exact same path as later ones.
    // verify_same_executable enforces FILE_ID_INFO parity against the current process image.
    HostElectionResult ElectOrRelay(
        const wchar_t* pipe_name,
        const wchar_t* init_mutex_name,
        const adapters::sessions::dofus::ZaapLaunchParams& launch_params,
        bool verify_same_executable = true,
        bool stage_initial_launch = false,
        const std::function<bool()>& before_claim = {},
        void* (*start_dedicated)() = nullptr);

    // Sharded election across shard indices [0, max_shards). When an active shard
    // replies FULL, advances to the next shard and relays or spawns a new host there.
    HostElectionResult ElectOrRelaySharded(
        const std::wstring& base_pipe_name,
        const std::wstring& base_mutex_name,
        std::size_t max_shards,
        const adapters::sessions::dofus::ZaapLaunchParams& launch_params,
        bool verify_same_executable = true,
        bool stage_initial_launch = false,
        const std::function<bool()>& before_claim = {},
        const DedicatedShardStarter& start_dedicated_shard = {});

    // Optional admission predicate invoked under queue_mutex_ before accepting a relayed launch.
    // When it returns false, the server replies FULL so the launcher can overflow to the next shard.
    void SetCapacityCheck(CapacityCheck check);

    // Starts the server directly (primarily for unit tests or pre-claimed hosts).
    bool StartListening(const wchar_t* pipe_name, bool verify_same_executable = true);
    bool WaitForFirstLaunch();

    void Stop();

    std::optional<adapters::sessions::dofus::ZaapLaunchParams> PopPendingLaunch(
        LaunchConnection& connection);
    std::size_t PendingCount() const;
    bool SealIfIdle();
    bool IsRunning() const noexcept { return running_.load(std::memory_order_acquire); }

private:
    void ServerLoop();
    bool StartWithFirstInstance(
        const wchar_t* pipe_name,
        void* first_pipe_handle,
        bool verify_same_executable,
        std::optional<adapters::sessions::dofus::ZaapLaunchParams> initial_launch = std::nullopt);

    std::wstring pipe_name_{};
    bool verify_same_executable_ = true;
    std::atomic<bool> running_{false};
    void* first_pipe_handle_ = nullptr;
    void* stop_event_ = nullptr;
    std::thread worker_{};

    mutable std::mutex queue_mutex_{};
    std::condition_variable queue_changed_{};
    bool sealed_ = false;
    CapacityCheck capacity_check_{};
    struct PendingLaunch {
        adapters::sessions::dofus::ZaapLaunchParams params;
        LaunchConnection connection;
    };
    std::deque<PendingLaunch> pending_{};
};

}  // namespace single_window::experiments::host
