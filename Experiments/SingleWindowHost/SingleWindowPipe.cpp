#include "Experiments/SingleWindowHost/SingleWindowPipe.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sddl.h>
#endif

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace single_window::experiments::host {

namespace {

#ifdef _WIN32
struct ScopedHandle {
    HANDLE h = nullptr;
    ~ScopedHandle() {
        if (h != nullptr && h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
    }
};

bool ReadTokenUserSid(HANDLE process, std::vector<BYTE>& storage, PSID& out_sid) noexcept {
    HANDLE raw_token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &raw_token)) {
        return false;
    }
    ScopedHandle token{raw_token};
    DWORD needed = 0;
    GetTokenInformation(token.h, TokenUser, nullptr, 0, &needed);
    if (needed == 0) {
        return false;
    }
    storage.resize(needed);
    if (!GetTokenInformation(token.h, TokenUser, storage.data(), needed, &needed)) {
        return false;
    }
    out_sid = reinterpret_cast<TOKEN_USER*>(storage.data())->User.Sid;
    return out_sid != nullptr;
}

bool ProcessMatchesCurrentUser(HANDLE peer_process) noexcept {
    std::vector<BYTE> own_buf;
    std::vector<BYTE> peer_buf;
    PSID own_sid = nullptr;
    PSID peer_sid = nullptr;
    return ReadTokenUserSid(GetCurrentProcess(), own_buf, own_sid) &&
        ReadTokenUserSid(peer_process, peer_buf, peer_sid) &&
        EqualSid(own_sid, peer_sid) != FALSE;
}

bool IdentifyImageFile(const wchar_t* path, FILE_ID_INFO& out_id) noexcept {
    HANDLE raw = CreateFileW(
        path,
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        0,
        nullptr);
    if (raw == INVALID_HANDLE_VALUE) {
        return false;
    }
    ScopedHandle f{raw};
    return GetFileInformationByHandleEx(f.h, FileIdInfo, &out_id, sizeof(out_id)) != FALSE;
}

bool ProcessMatchesCurrentImage(HANDLE peer_process) noexcept {
    wchar_t own_path[MAX_PATH]{};
    wchar_t peer_path[MAX_PATH]{};
    const DWORD own_len = GetModuleFileNameW(nullptr, own_path, MAX_PATH);
    DWORD peer_len = MAX_PATH;
    if (own_len == 0 || own_len >= MAX_PATH ||
        !QueryFullProcessImageNameW(peer_process, 0, peer_path, &peer_len) ||
        peer_len == 0 || peer_len >= MAX_PATH) {
        return false;
    }
    if (CompareStringOrdinal(own_path, static_cast<int>(own_len), peer_path, static_cast<int>(peer_len), TRUE) != CSTR_EQUAL) {
        return false;
    }
    FILE_ID_INFO own_id{};
    FILE_ID_INFO peer_id{};
    return IdentifyImageFile(own_path, own_id) &&
        IdentifyImageFile(peer_path, peer_id) &&
        own_id.VolumeSerialNumber == peer_id.VolumeSerialNumber &&
        std::memcmp(&own_id.FileId, &peer_id.FileId, sizeof(own_id.FileId)) == 0;
}

PSECURITY_DESCRIPTOR CreateCurrentUserPipeSd() noexcept {
    std::vector<BYTE> own_buf;
    PSID sid = nullptr;
    if (!ReadTokenUserSid(GetCurrentProcess(), own_buf, sid)) {
        return nullptr;
    }
    LPWSTR sid_str = nullptr;
    if (!ConvertSidToStringSidW(sid, &sid_str) || sid_str == nullptr) {
        return nullptr;
    }
    // Grant full pipe access strictly to the current user SID.
    std::wstring sddl = L"D:(A;;GA;;;";
    sddl += sid_str;
    sddl += L")";
    LocalFree(sid_str);

    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            sddl.c_str(), SDDL_REVISION_1, &sd, nullptr)) {
        return nullptr;
    }
    return sd;
}

HANDLE CreateAuthenticatedPipeInstance(const wchar_t* pipe_name, bool first_instance) noexcept {
    PSECURITY_DESCRIPTOR sd = CreateCurrentUserPipeSd();
    if (sd == nullptr) {
        // Fail closed: never expose a pipe with the default OS DACL.
        return INVALID_HANDLE_VALUE;
    }
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = sd;
    sa.bInheritHandle = FALSE;

    DWORD open_mode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED;
    if (first_instance) {
        open_mode |= FILE_FLAG_FIRST_PIPE_INSTANCE;
    }
    const DWORD pipe_mode = PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS;
    HANDLE pipe = CreateNamedPipeW(
        pipe_name,
        open_mode,
        pipe_mode,
        PIPE_UNLIMITED_INSTANCES,
        2048,
        2048,
        0,
        &sa);
    LocalFree(sd);
    return pipe;
}

void CancelAndWaitOverlapped(HANDLE pipe, OVERLAPPED& ov) noexcept {
    if (CancelIoEx(pipe, &ov) || GetLastError() != ERROR_NOT_FOUND) {
        DWORD ignored = 0;
        // Block until the kernel finishes touching stack-owned OVERLAPPED and I/O buffers.
        (void)GetOverlappedResult(pipe, &ov, &ignored, TRUE);
    }
}

bool VerifyPeerPid(ULONG pid, bool verify_same_executable, HANDLE* out_process = nullptr) noexcept {
    if (pid == 0) {
        return false;
    }
    HANDLE raw = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (raw == nullptr && GetLastError() == ERROR_ACCESS_DENIED) {
        raw = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    }
    if (raw == nullptr) {
        return false;
    }
    const bool ok = ProcessMatchesCurrentUser(raw) &&
        (!verify_same_executable || ProcessMatchesCurrentImage(raw));
    if (!ok) {
        CloseHandle(raw);
        return false;
    }
    if (out_process != nullptr) {
        *out_process = raw;
    } else {
        CloseHandle(raw);
    }
    return true;
}

enum class RelayOutcome {
    NotFound = 0,
    Relayed = 1,
    HostFull = 2,
    Failed = 3,
};

RelayOutcome TryRelayToExistingPipe(
    const wchar_t* pipe_name,
    const adapters::sessions::dofus::ZaapLaunchParams& launch_params,
    bool verify_same_executable,
    HostElectionResult& out_res) {
    constexpr DWORD flags = SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS;
    HANDLE raw = CreateFileW(
        pipe_name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, flags, nullptr);
    if (raw == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY) {
        if (WaitNamedPipeW(pipe_name, 3000)) {
            raw = CreateFileW(
                pipe_name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, flags, nullptr);
        }
    }
    if (raw == INVALID_HANDLE_VALUE) {
        return RelayOutcome::NotFound;
    }
    ScopedHandle pipe{raw};
    // Once connected, an ambiguous acknowledgement must never replay the launch.
    out_res.role = HostElectionRole::LaunchFailed;

    ULONG server_pid = 0;
    if (!GetNamedPipeServerProcessId(pipe.h, &server_pid)) {
        return RelayOutcome::Failed;
    }
    HANDLE host_proc = nullptr;
    if (!VerifyPeerPid(server_pid, verify_same_executable, &host_proc)) {
        return RelayOutcome::Failed;
    }

    std::string payload = launch_params.FormatPayload();
    if (payload.empty()) {
        CloseHandle(host_proc);
        return RelayOutcome::Failed;
    }
    DWORD written = 0;
    const BOOL write_ok = WriteFile(
        pipe.h, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr);
    SecureZeroMemory(payload.data(), payload.size());
    if (!write_ok || written != payload.size()) {
        CloseHandle(host_proc);
        return RelayOutcome::Failed;
    }
    FlushFileBuffers(pipe.h);

    char reply[64]{};
    DWORD read = 0;
    const BOOL read_ok = ReadFile(pipe.h, reply, sizeof(reply) - 1u, &read, nullptr);
    if (read_ok && read == 5u && std::memcmp(reply, "FULL\n", 5) == 0) {
        CloseHandle(host_proc);
        // Host explicitly refused admission before enqueuing; safe to try the next shard.
        out_res.role = HostElectionRole::FallbackVanilla;
        out_res.detail = "Single-window host shard is at configured account capacity.";
        return RelayOutcome::HostFull;
    }
    if (!read_ok || read != 3u || std::memcmp(reply, "OK\n", 3) != 0) {
        CloseHandle(host_proc);
        return RelayOutcome::Failed;
    }

    out_res.role = HostElectionRole::RelayedToHost;
    out_res.host_pid = server_pid;
    out_res.host_process_handle = host_proc;
    out_res.connection = LaunchConnection(pipe.h, CloseHandle);
    pipe.h = nullptr;
    out_res.detail = "Relayed secondary Zaap credentials to active single-window host.";
    return RelayOutcome::Relayed;
}
#endif

}  // namespace

std::wstring ResolveDefaultPipeName() {
#ifdef _WIN32
    DWORD session_id = 0u;
    (void)ProcessIdToSessionId(GetCurrentProcessId(), &session_id);
    std::uint64_t sid_hash = 14695981039346656037ull;
    std::vector<BYTE> own_buf;
    PSID sid = nullptr;
    if (ReadTokenUserSid(GetCurrentProcess(), own_buf, sid)) {
        LPWSTR sid_str = nullptr;
        if (ConvertSidToStringSidW(sid, &sid_str) && sid_str != nullptr) {
            for (const wchar_t* p = sid_str; *p != L'\0'; ++p) {
                sid_hash ^= static_cast<std::uint64_t>(*p);
                sid_hash *= 1099511628211ull;
            }
            LocalFree(sid_str);
        }
    }
    wchar_t suffix[48]{};
    (void)_snwprintf_s(
        suffix,
        sizeof(suffix) / sizeof(suffix[0]),
        _TRUNCATE,
        L"_s%lu_%016llx",
        static_cast<unsigned long>(session_id),
        static_cast<unsigned long long>(sid_hash));
    return std::wstring(kDefaultPipeName) + suffix;
#else
    return std::wstring(kDefaultPipeName);
#endif
}

std::wstring ResolveShardPipeName(const std::wstring& base_pipe_name, std::size_t shard_index) {
    if (shard_index == 0u) return base_pipe_name;
    return base_pipe_name + L"_shard" + std::to_wstring(shard_index);
}

std::wstring ResolveShardMutexName(const std::wstring& base_mutex_name, std::size_t shard_index) {
    if (shard_index == 0u) return base_mutex_name;
    return base_mutex_name + L"_shard" + std::to_wstring(shard_index);
}

std::optional<adapters::sessions::dofus::ZaapLaunchParams> ReadZaapParamsFromEnvironment() {
#ifdef _WIN32
    constexpr const char* kNames[5] = {
        "ZAAP_PORT", "ZAAP_GAME", "ZAAP_RELEASE", "ZAAP_INSTANCE_ID", "ZAAP_HASH"
    };
    // Fixed stack buffer avoids heap reallocations that could leave unscrubbed credential copies.
    char payload_buf[1400]{};
    std::size_t payload_len = 0u;
    char buf[260]{};
    for (const char* name : kNames) {
        const DWORD len = GetEnvironmentVariableA(name, buf, static_cast<DWORD>(sizeof(buf)));
        if (len == 0 || len >= sizeof(buf) || payload_len + len + 1u > sizeof(payload_buf)) {
            SecureZeroMemory(buf, sizeof(buf));
            SecureZeroMemory(payload_buf, sizeof(payload_buf));
            return std::nullopt;
        }
        std::memcpy(payload_buf + payload_len, buf, len);
        payload_len += len;
        payload_buf[payload_len++] = '\n';
        SecureZeroMemory(buf, sizeof(buf));
    }
    auto parsed = adapters::sessions::dofus::ZaapLaunchParams::ParsePayload(
        std::string_view(payload_buf, payload_len));
    SecureZeroMemory(payload_buf, sizeof(payload_buf));
    return parsed;
#else
    return std::nullopt;
#endif
}

void ClearZaapHashEnvironment() noexcept {
#ifdef _WIN32
    SetEnvironmentVariableA("ZAAP_HASH", nullptr);
#endif
}

void CloseHostProcessHandle(void*& handle) noexcept {
#ifdef _WIN32
    if (handle != nullptr) {
        CloseHandle(reinterpret_cast<HANDLE>(handle));
        handle = nullptr;
    }
#else
    handle = nullptr;
#endif
}

bool WaitForAccountClosure(const LaunchConnection& connection) noexcept {
#ifdef _WIN32
    if (!connection) return false;
    // The acknowledgement is the last message. EOF follows slot teardown or host exit.
    char byte{};
    DWORD count = 0;
    if (!ReadFile(connection.get(), &byte, 1, &count, nullptr)) {
        const auto error = GetLastError();
        return error == ERROR_BROKEN_PIPE || error == ERROR_PIPE_NOT_CONNECTED;
    }
    return count == 0;
#else
    (void)connection;
    return false;
#endif
}

SingleWindowPipeServer::~SingleWindowPipeServer() {
    Stop();
}

HostElectionResult SingleWindowPipeServer::ElectOrRelay(
    const wchar_t* pipe_name,
    const wchar_t* init_mutex_name,
    const adapters::sessions::dofus::ZaapLaunchParams& launch_params,
    bool verify_same_executable,
    bool stage_initial_launch,
    const std::function<bool()>& before_claim,
    void* (*start_dedicated)()) {
    HostElectionResult res{};
#ifdef _WIN32
    if (pipe_name == nullptr || init_mutex_name == nullptr || !launch_params.IsValid()) {
        res.detail = "Invalid pipe election parameters.";
        return res;
    }

    HANDLE raw_mutex = CreateMutexW(nullptr, FALSE, init_mutex_name);
    if (raw_mutex == nullptr) {
        if (start_dedicated) res.role = HostElectionRole::LaunchFailed;
        res.detail = "Failed to create host election mutex.";
        return res;
    }
    ScopedHandle mutex{raw_mutex};
    const DWORD wait_rc = WaitForSingleObject(mutex.h, start_dedicated ? 30000 : 10000);
    if (wait_rc != WAIT_OBJECT_0 && wait_rc != WAIT_ABANDONED) {
        if (start_dedicated) res.role = HostElectionRole::LaunchFailed;
        res.detail = "Timed out waiting on host election mutex.";
        return res;
    }

    struct MutexUnlock {
        HANDLE h = nullptr;
        ~MutexUnlock() {
            if (h != nullptr) {
                ReleaseMutex(h);
            }
        }
    } unlock{mutex.h};

    const auto initial_relay = TryRelayToExistingPipe(pipe_name, launch_params, verify_same_executable, res);
    if (initial_relay == RelayOutcome::Relayed || initial_relay == RelayOutcome::Failed) {
        return res;
    }
    if (initial_relay == RelayOutcome::HostFull) {
        return res;
    }

    if (start_dedicated) {
        if (before_claim && !before_claim()) return res;
        ScopedHandle child{start_dedicated()};
        if (child.h) {
            const auto deadline = GetTickCount64() + 20000ULL;
            while (GetTickCount64() < deadline) {
                const auto r = TryRelayToExistingPipe(pipe_name, launch_params, verify_same_executable, res);
                if (r == RelayOutcome::Relayed || r == RelayOutcome::Failed) return res;
                if (r == RelayOutcome::HostFull) return res;
                if (WaitForSingleObject(child.h, 25u) != WAIT_TIMEOUT) break;
            }
        }
        res.role = HostElectionRole::LaunchFailed;
        res.detail = "Dedicated Unity host did not accept the first launch.";
        return res;
    }

    HANDLE first_pipe = INVALID_HANDLE_VALUE;
    bool pre_claim_done = false;
    const ULONGLONG retry_deadline = GetTickCount64() + 2000ULL;
    while (true) {
        if (before_claim && !pre_claim_done) {
            if (!before_claim()) {
                res.detail = "Host pre-claim check declined neutral startup.";
                return res;
            }
            pre_claim_done = true;
        }
        first_pipe = CreateAuthenticatedPipeInstance(pipe_name, true);
        if (first_pipe != INVALID_HANDLE_VALUE) {
            break;
        }
        // Race fallback: another instance created the pipe moments ago, or a dying
        // sealed host is still closing its pipe handle.
        const auto race_relay = TryRelayToExistingPipe(pipe_name, launch_params, verify_same_executable, res);
        if (race_relay == RelayOutcome::Relayed || race_relay == RelayOutcome::Failed ||
            race_relay == RelayOutcome::HostFull) {
            return res;
        }
        if (GetTickCount64() >= retry_deadline) {
            res.detail = "Could neither connect to nor create single-window attach pipe.";
            return res;
        }
        Sleep(50);
    }

    std::optional<adapters::sessions::dofus::ZaapLaunchParams> initial{};
    if (stage_initial_launch) {
        initial = launch_params;
    }
    if (!StartWithFirstInstance(pipe_name, first_pipe, verify_same_executable, std::move(initial))) {
        CloseHandle(first_pipe);
        res.detail = "Failed to start single-window pipe server thread.";
        return res;
    }

    res.role = HostElectionRole::ClaimedAsHost;
    res.host_pid = GetCurrentProcessId();
    res.detail = stage_initial_launch
        ? "Claimed neutral single-window Unity host role with staged initial account."
        : "Claimed single-window Unity host role.";
    return res;
#else
    (void)pipe_name;
    (void)init_mutex_name;
    (void)launch_params;
    (void)verify_same_executable;
    (void)stage_initial_launch;
    (void)before_claim;
    (void)start_dedicated;
    res.detail = "Named pipe server is supported only on Windows.";
    return res;
#endif
}

HostElectionResult SingleWindowPipeServer::ElectOrRelaySharded(
    const std::wstring& base_pipe_name,
    const std::wstring& base_mutex_name,
    std::size_t max_shards,
    const adapters::sessions::dofus::ZaapLaunchParams& launch_params,
    bool verify_same_executable,
    bool stage_initial_launch,
    const std::function<bool()>& before_claim,
    const DedicatedShardStarter& start_dedicated_shard) {
    HostElectionResult res{};
#ifdef _WIN32
    if (base_pipe_name.empty() || base_mutex_name.empty() || max_shards == 0u || !launch_params.IsValid()) {
        res.detail = "Invalid sharded pipe election parameters.";
        return res;
    }
    const std::size_t clamped_shards = max_shards > 8u ? 8u : max_shards;
    for (std::size_t shard = 0u; shard < clamped_shards; ++shard) {
        const std::wstring shard_pipe = ResolveShardPipeName(base_pipe_name, shard);
        const std::wstring shard_mutex = ResolveShardMutexName(base_mutex_name, shard);

        HANDLE raw_mutex = CreateMutexW(nullptr, FALSE, shard_mutex.c_str());
        if (raw_mutex == nullptr) {
            if (start_dedicated_shard) res.role = HostElectionRole::LaunchFailed;
            res.detail = "Failed to create shard election mutex.";
            return res;
        }
        ScopedHandle mutex{raw_mutex};
        const DWORD wait_rc = WaitForSingleObject(mutex.h, start_dedicated_shard ? 30000 : 10000);
        if (wait_rc != WAIT_OBJECT_0 && wait_rc != WAIT_ABANDONED) {
            if (start_dedicated_shard) res.role = HostElectionRole::LaunchFailed;
            res.detail = "Timed out waiting on shard election mutex.";
            return res;
        }
        struct MutexUnlock {
            HANDLE h = nullptr;
            ~MutexUnlock() { if (h != nullptr) ReleaseMutex(h); }
        } unlock{mutex.h};

        HostElectionResult attempt{};
        attempt.shard_index = shard;
        const auto relay = TryRelayToExistingPipe(
            shard_pipe.c_str(), launch_params, verify_same_executable, attempt);
        if (relay == RelayOutcome::Relayed || relay == RelayOutcome::Failed) {
            attempt.shard_index = shard;
            return attempt;
        }
        if (relay == RelayOutcome::HostFull) {
            res = std::move(attempt);
            continue;
        }

        if (start_dedicated_shard) {
            if (before_claim && !before_claim()) return attempt;
            ScopedHandle child{start_dedicated_shard(shard)};
            if (child.h) {
                const auto deadline = GetTickCount64() + 20000ULL;
                while (GetTickCount64() < deadline) {
                    const auto r = TryRelayToExistingPipe(
                        shard_pipe.c_str(), launch_params, verify_same_executable, attempt);
                    if (r == RelayOutcome::Relayed || r == RelayOutcome::Failed) {
                        attempt.shard_index = shard;
                        return attempt;
                    }
                    if (r == RelayOutcome::HostFull) {
                        res = std::move(attempt);
                        break;
                    }
                    if (WaitForSingleObject(child.h, 25u) != WAIT_TIMEOUT) break;
                }
                if (res.detail.find("capacity") != std::string::npos) {
                    continue;
                }
            }
            attempt.role = HostElectionRole::LaunchFailed;
            attempt.detail = "Dedicated Unity host shard did not accept the first launch.";
            return attempt;
        }

        // Direct in-process host claim (primarily used by tests and non-dedicated mode).
        if (before_claim && !before_claim()) {
            attempt.detail = "Host pre-claim check declined neutral startup.";
            return attempt;
        }
        HANDLE first_pipe = CreateAuthenticatedPipeInstance(shard_pipe.c_str(), true);
        if (first_pipe == INVALID_HANDLE_VALUE) {
            const auto r = TryRelayToExistingPipe(
                shard_pipe.c_str(), launch_params, verify_same_executable, attempt);
            if (r == RelayOutcome::Relayed || r == RelayOutcome::Failed) {
                attempt.shard_index = shard;
                return attempt;
            }
            if (r == RelayOutcome::HostFull) {
                res = std::move(attempt);
                continue;
            }
            attempt.detail = "Could neither connect to nor create shard attach pipe.";
            return attempt;
        }
        std::optional<adapters::sessions::dofus::ZaapLaunchParams> initial{};
        if (stage_initial_launch) initial = launch_params;
        if (!StartWithFirstInstance(shard_pipe.c_str(), first_pipe, verify_same_executable, std::move(initial))) {
            CloseHandle(first_pipe);
            attempt.detail = "Failed to start shard pipe server thread.";
            return attempt;
        }
        attempt.role = HostElectionRole::ClaimedAsHost;
        attempt.host_pid = GetCurrentProcessId();
        attempt.shard_index = shard;
        attempt.detail = "Claimed single-window Unity host shard role.";
        return attempt;
    }
    res.role = HostElectionRole::FallbackVanilla;
    res.detail = "All configured host shards are at capacity; falling back to vanilla launch.";
    return res;
#else
    (void)base_pipe_name;
    (void)base_mutex_name;
    (void)max_shards;
    (void)launch_params;
    (void)verify_same_executable;
    (void)stage_initial_launch;
    (void)before_claim;
    (void)start_dedicated_shard;
    res.detail = "Named pipe server is supported only on Windows.";
    return res;
#endif
}

void SingleWindowPipeServer::SetCapacityCheck(CapacityCheck check) {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    capacity_check_ = std::move(check);
}

bool SingleWindowPipeServer::StartListening(const wchar_t* pipe_name, bool verify_same_executable) {
#ifdef _WIN32
    if (pipe_name == nullptr || running_.load(std::memory_order_acquire)) {
        return false;
    }
    HANDLE first_pipe = CreateAuthenticatedPipeInstance(pipe_name, true);
    if (first_pipe == INVALID_HANDLE_VALUE) {
        return false;
    }
    if (!StartWithFirstInstance(pipe_name, first_pipe, verify_same_executable)) {
        CloseHandle(first_pipe);
        return false;
    }
    return true;
#else
    (void)pipe_name;
    (void)verify_same_executable;
    return false;
#endif
}

bool SingleWindowPipeServer::StartWithFirstInstance(
    const wchar_t* pipe_name,
    void* first_pipe_handle,
    bool verify_same_executable,
    std::optional<adapters::sessions::dofus::ZaapLaunchParams> initial_launch) {
#ifdef _WIN32
    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (ev == nullptr) {
        return false;
    }
    pipe_name_ = pipe_name;
    verify_same_executable_ = verify_same_executable;
    first_pipe_handle_ = first_pipe_handle;
    stop_event_ = ev;
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        sealed_ = false;
        pending_.clear();
        if (initial_launch.has_value() && initial_launch->IsValid()) {
            pending_.push_back({std::move(*initial_launch), {}});
        }
    }
    running_.store(true, std::memory_order_release);
    worker_ = std::thread(&SingleWindowPipeServer::ServerLoop, this);
    return true;
#else
    (void)pipe_name;
    (void)first_pipe_handle;
    (void)verify_same_executable;
    (void)initial_launch;
    return false;
#endif
}

bool SingleWindowPipeServer::WaitForFirstLaunch() {
    std::unique_lock lock(queue_mutex_);
    queue_changed_.wait_for(lock, std::chrono::seconds(15), [&] {
        return !pending_.empty() || !IsRunning();
    });
    if (pending_.empty()) sealed_ = true;
    return !pending_.empty();
}

void SingleWindowPipeServer::Stop() {
#ifdef _WIN32
    if (!running_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    {
        std::lock_guard lock(queue_mutex_);
        sealed_ = true;
    }
    queue_changed_.notify_all();
    if (stop_event_ != nullptr) {
        SetEvent(reinterpret_cast<HANDLE>(stop_event_));
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    if (stop_event_ != nullptr) {
        CloseHandle(reinterpret_cast<HANDLE>(stop_event_));
        stop_event_ = nullptr;
    }
    std::lock_guard<std::mutex> lock(queue_mutex_);
    pending_.clear();
#endif
}

std::optional<adapters::sessions::dofus::ZaapLaunchParams> SingleWindowPipeServer::PopPendingLaunch(
    LaunchConnection& connection) {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    if (pending_.empty()) {
        return std::nullopt;
    }
    auto item = std::move(pending_.front());
    pending_.pop_front();
    connection = std::move(item.connection);
    return std::move(item.params);
}

std::size_t SingleWindowPipeServer::PendingCount() const {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    return pending_.size();
}

bool SingleWindowPipeServer::SealIfIdle() {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    if (sealed_ || !pending_.empty()) return false;
    sealed_ = true;
    return true;
}

void SingleWindowPipeServer::ServerLoop() {
#ifdef _WIN32
    HANDLE connect_ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (connect_ev == nullptr) {
        if (first_pipe_handle_ != nullptr) {
            CloseHandle(reinterpret_cast<HANDLE>(first_pipe_handle_));
            first_pipe_handle_ = nullptr;
        }
        return;
    }
    ScopedHandle connect_event_guard{connect_ev};

    HANDLE current_pipe = reinterpret_cast<HANDLE>(first_pipe_handle_);
    first_pipe_handle_ = nullptr;

    while (running_.load(std::memory_order_acquire)) {
        if (current_pipe == nullptr || current_pipe == INVALID_HANDLE_VALUE) {
            current_pipe = CreateAuthenticatedPipeInstance(pipe_name_.c_str(), false);
            if (current_pipe == INVALID_HANDLE_VALUE) {
                Sleep(50);
                continue;
            }
        }

        ResetEvent(connect_ev);
        OVERLAPPED ov{};
        ov.hEvent = connect_ev;
        BOOL connected = ConnectNamedPipe(current_pipe, &ov);
        if (!connected) {
            const DWORD err = GetLastError();
            if (err == ERROR_PIPE_CONNECTED) {
                connected = TRUE;
            } else if (err == ERROR_IO_PENDING) {
                HANDLE waits[2] = {reinterpret_cast<HANDLE>(stop_event_), connect_ev};
                const DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
                if (w == WAIT_OBJECT_0 || !running_.load(std::memory_order_acquire)) {
                    CancelAndWaitOverlapped(current_pipe, ov);
                    CloseHandle(current_pipe);
                    current_pipe = nullptr;
                    break;
                }
                DWORD ignored = 0;
                connected = GetOverlappedResult(current_pipe, &ov, &ignored, FALSE);
            }
        }

        if (connected) {
            ULONG client_pid = 0;
            bool accepted = false;
            bool refused_full = false;
            LaunchConnection connection;
            if (GetNamedPipeClientProcessId(current_pipe, &client_pid) &&
                VerifyPeerPid(client_pid, verify_same_executable_)) {
                char buf[1024]{};
                DWORD total = 0;
                OVERLAPPED read_ov{};
                read_ov.hEvent = connect_ev;
                ResetEvent(connect_ev);
                DWORD read_bytes = 0;
                BOOL r_ok = ReadFile(current_pipe, buf, sizeof(buf) - 1u, &read_bytes, &read_ov);
                if (!r_ok && GetLastError() == ERROR_IO_PENDING) {
                    HANDLE waits[2] = {reinterpret_cast<HANDLE>(stop_event_), connect_ev};
                    const DWORD w = WaitForMultipleObjects(2, waits, FALSE, 3000);
                    if (w == WAIT_OBJECT_0 + 1) {
                        r_ok = GetOverlappedResult(current_pipe, &read_ov, &read_bytes, FALSE);
                    } else {
                        CancelAndWaitOverlapped(current_pipe, read_ov);
                    }
                }
                if (r_ok && read_bytes > 0) {
                    total = read_bytes;
                    auto parsed = adapters::sessions::dofus::ZaapLaunchParams::ParsePayload(
                        std::string_view(buf, total));
                    if (parsed.has_value()) {
                        {
                            std::lock_guard<std::mutex> lock(queue_mutex_);
                            const bool has_capacity = !sealed_ && pending_.size() < 8u &&
                                (!capacity_check_ || capacity_check_(pending_.size()));
                            if (has_capacity) {
                                // Keep one reference through the acknowledgement even if
                                // admission fails on the main thread immediately after enqueue.
                                connection = LaunchConnection(current_pipe, CloseHandle);
                                pending_.push_back({std::move(*parsed), connection});
                                queue_changed_.notify_one();
                                accepted = true;
                            } else {
                                refused_full = true;
                            }
                        }
                    }
                }
                SecureZeroMemory(buf, sizeof(buf));
            }

            if (accepted || running_.load(std::memory_order_acquire)) {
                const char* reply = accepted ? "OK\n" : (refused_full ? "FULL\n" : "ERR\n");
                OVERLAPPED write_ov{};
                write_ov.hEvent = connect_ev;
                ResetEvent(connect_ev);
                DWORD written = 0;
                if (!WriteFile(current_pipe, reply, static_cast<DWORD>(std::strlen(reply)), &written, &write_ov) &&
                    GetLastError() == ERROR_IO_PENDING) {
                    HANDLE waits[2] = {reinterpret_cast<HANDLE>(stop_event_), connect_ev};
                    if (WaitForMultipleObjects(2, waits, FALSE, 1000) == WAIT_OBJECT_0 + 1) {
                        (void)GetOverlappedResult(current_pipe, &write_ov, &written, FALSE);
                    } else {
                        CancelAndWaitOverlapped(current_pipe, write_ov);
                    }
                }
            }
            // Never call FlushFileBuffers here: it blocks synchronously with no timeout
            // if a stalled peer never drains the pipe, causing an indefinite DoS/hang.
            if (accepted) {
                current_pipe = nullptr;
                continue;
            }
            if (!refused_full) {
                DisconnectNamedPipe(current_pipe);
            }
        }

        CloseHandle(current_pipe);
        current_pipe = nullptr;
    }

    if (current_pipe != nullptr && current_pipe != INVALID_HANDLE_VALUE) {
        CloseHandle(current_pipe);
    }
#endif
}

}  // namespace single_window::experiments::host
