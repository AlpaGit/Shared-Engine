#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "hot_attach_client.h"

#include <atomic>
#include <charconv>
#include <cstring>
#include <new>
#include <utility>

namespace shared_engine::hot_attach {
namespace {

Handle TakeFileHandle(HANDLE handle) noexcept {
    return Handle(handle == INVALID_HANDLE_VALUE ? nullptr : handle);
}

bool ReadTokenUser(HANDLE process, TOKEN_USER* user, DWORD capacity) noexcept {
    HANDLE rawToken = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &rawToken)) return false;
    const Handle token(rawToken);
    DWORD size = 0;
    return GetTokenInformation(token.get(), TokenUser, user, capacity, &size) != FALSE;
}

bool HasSameUser(HANDLE process) noexcept {
    constexpr DWORD capacity = sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE;
    alignas(TOKEN_USER) BYTE own[capacity]{};
    alignas(TOKEN_USER) BYTE peer[capacity]{};
    auto* ownUser = reinterpret_cast<TOKEN_USER*>(own);
    auto* peerUser = reinterpret_cast<TOKEN_USER*>(peer);
    return ReadTokenUser(GetCurrentProcess(), ownUser, capacity) && ReadTokenUser(process, peerUser, capacity)
        && EqualSid(ownUser->User.Sid, peerUser->User.Sid);
}

bool IdentifyImage(const wchar_t* path, FILE_ID_INFO& identity) noexcept {
    const auto file = TakeFileHandle(CreateFileW(path, FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    return file && GetFileInformationByHandleEx(file.get(), FileIdInfo, &identity, sizeof(identity));
}

Handle VerifyServer(HANDLE pipe, const wchar_t* expectedExecutable, ULONG& serverPid, bool& canWait) noexcept {
    canWait = false;
    if (!expectedExecutable || !*expectedExecutable
        || !GetNamedPipeServerProcessId(pipe, &serverPid) || serverPid == 0) return {};

    // Keep the verified handle for the lifetime wait. An elevated host can deny
    // SYNCHRONIZE to a non-elevated launcher, leaving only exit-code polling.
    Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, serverPid));
    if (process) {
        canWait = true;
    } else if (GetLastError() == ERROR_ACCESS_DENIED) {
        process.reset(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, serverPid));
    }
    if (!process || !HasSameUser(process.get())) return {};

    wchar_t expectedPath[MAX_PATH]{};
    const DWORD expectedLength = GetFullPathNameW(expectedExecutable, MAX_PATH, expectedPath, nullptr);
    if (expectedLength == 0 || expectedLength >= MAX_PATH) return {};
    wchar_t image[MAX_PATH]{};
    DWORD length = MAX_PATH;
    FILE_ID_INFO peer{}, expected{};
    if (!QueryFullProcessImageNameW(process.get(), 0, image, &length) || length == 0 || length >= MAX_PATH
        || CompareStringOrdinal(image, static_cast<int>(length), expectedPath, static_cast<int>(expectedLength), TRUE) != CSTR_EQUAL
        || !IdentifyImage(image, peer) || !IdentifyImage(expectedPath, expected)
        || peer.VolumeSerialNumber != expected.VolumeSerialNumber
        || std::memcmp(&peer.FileId, &expected.FileId, sizeof(peer.FileId)) != 0) return {};
    return process;
}

struct Transfer {
    OVERLAPPED overlapped{};
    Handle complete{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    HMODULE module = nullptr;
    ULONG error = ERROR_IO_PENDING;
    DWORD transferred = 0;

    bool WaitUntil(ULONGLONG deadline) const noexcept {
        const auto now = GetTickCount64();
        const DWORD remaining = now < deadline ? static_cast<DWORD>(deadline - now) : 0;
        return WaitForSingleObject(complete.get(), remaining) == WAIT_OBJECT_0 && error == ERROR_SUCCESS;
    }
};

class Exchange {
public:
    explicit Exchange(Handle pipe, HMODULE module) noexcept : pipe_(std::move(pipe)), module_(module) {}

    ~Exchange() {
        pipe_.reset();
        if (io_) CloseThreadpoolIo(io_);
        SecureZeroMemory(request_.data(), request_.size());
    }

    bool Begin(std::string_view payload) noexcept {
        if (!read_.complete || !write_.complete) return false;
        io_ = CreateThreadpoolIo(pipe_.get(), OnCompletion, this, nullptr);
        if (!io_) return false;
        std::memcpy(request_.data(), payload.data(), payload.size());
        // Arm the read before sending. The server may disconnect as soon as it has written its reply.
        return Start(read_, reply_.data(), static_cast<DWORD>(reply_.size()), false)
            && Start(write_, request_.data(), static_cast<DWORD>(payload.size()), true);
    }

    std::string_view ReadReply(DWORD requestLength, ULONGLONG deadline) noexcept {
        if (!write_.WaitUntil(deadline) || write_.transferred != requestLength) return {};
        DWORD total = 0;
        while (read_.WaitUntil(deadline) && read_.transferred != 0) {
            total += read_.transferred;
            const std::string_view received(reply_.data(), total);
            const auto newline = received.find('\n');
            if (newline != std::string_view::npos) return received.substr(0, newline);
            if (total == reply_.size() || GetTickCount64() >= deadline
                || !Start(read_, reply_.data() + total, static_cast<DWORD>(reply_.size()) - total, false)) break;
        }
        return {};
    }

    void Close() noexcept {
        // Callbacks retain the buffers until the kernel completes or cancels both transfers.
        CancelIoEx(pipe_.get(), nullptr);
        pipe_.reset();
    }

    void Release() noexcept {
        if (owners_.fetch_sub(1, std::memory_order_acq_rel) == 1) delete this;
    }

private:
    bool Start(Transfer& transfer, char* buffer, DWORD size, bool write) noexcept {
        transfer.overlapped = {};
        if (!ResetEvent(transfer.complete.get())) return false;
        if (module_ && !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                                         reinterpret_cast<LPCWSTR>(module_), &transfer.module)) return false;
        owners_.fetch_add(1, std::memory_order_relaxed);
        StartThreadpoolIo(io_);
        const BOOL started = write ? WriteFile(pipe_.get(), buffer, size, nullptr, &transfer.overlapped)
                                   : ReadFile(pipe_.get(), buffer, size, nullptr, &transfer.overlapped);
        if (started || GetLastError() == ERROR_IO_PENDING) return true;
        CancelThreadpoolIo(io_);
        if (transfer.module) FreeLibrary(std::exchange(transfer.module, nullptr));
        Release();
        return false;
    }

    static void CALLBACK OnCompletion(PTP_CALLBACK_INSTANCE instance, void* context,
                                      void* overlapped, ULONG error, ULONG_PTR bytes, PTP_IO) noexcept {
        auto* exchange = static_cast<Exchange*>(context);
        auto& transfer = overlapped == &exchange->read_.overlapped ? exchange->read_ : exchange->write_;
        if (transfer.module) FreeLibraryWhenCallbackReturns(instance, std::exchange(transfer.module, nullptr));
        transfer.error = error;
        transfer.transferred = static_cast<DWORD>(bytes);
        SetEvent(transfer.complete.get());
        exchange->Release();
    }

    std::atomic<unsigned> owners_{1};
    Handle pipe_;
    HMODULE module_;
    PTP_IO io_ = nullptr;
    Transfer read_;
    Transfer write_;
    std::array<char, LaunchPayload::Capacity> request_{};
    std::array<char, 64> reply_{};
};

struct ReleaseExchange {
    void operator()(Exchange* exchange) const noexcept { exchange->Release(); }
};

} // namespace

bool LaunchPayload::ReadFromEnvironment() noexcept {
    Clear();
    constexpr const char* names[]{"ZAAP_PORT", "ZAAP_GAME", "ZAAP_RELEASE", "ZAAP_INSTANCE_ID", "ZAAP_HASH"};
    for (const char* name : names) {
        constexpr DWORD maxField = Capacity / std::size(names);
        char* field = bytes_.data() + size_;
        const DWORD length = GetEnvironmentVariableA(name, field, maxField);
        if (length == 0 || length >= maxField || std::string_view(field, length).find_first_of("\r\n") != std::string_view::npos) {
            Clear();
            return false;
        }
        size_ += length;
        bytes_[size_++] = '\n';
    }
    return true;
}

void LaunchPayload::Clear() noexcept {
    SecureZeroMemory(bytes_.data(), bytes_.size());
    size_ = 0;
}

Handle OpenPipe(const wchar_t* name, DWORD timeoutMs) noexcept {
    const auto open = [name] {
        constexpr DWORD flags = FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS;
        return CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, flags, nullptr);
    };
    HANDLE pipe = open();
    if (pipe == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY && timeoutMs != 0 && timeoutMs != INFINITE
        && WaitNamedPipeW(name, timeoutMs)) pipe = open();
    return TakeFileHandle(pipe);
}

AttachResult TryAttach(Handle pipe, const wchar_t* expectedExecutable, std::string_view payload,
                       HMODULE callbackModule, DWORD timeoutMs) noexcept {
    if (!pipe || payload.empty() || payload.size() > LaunchPayload::Capacity || timeoutMs == 0 || timeoutMs == INFINITE) return {};
    ULONG serverPid = 0;
    bool canWait = false;
    auto process = VerifyServer(pipe.get(), expectedExecutable, serverPid, canWait);
    if (!process) return {};

    const std::unique_ptr<Exchange, ReleaseExchange> exchange(new (std::nothrow) Exchange(std::move(pipe), callbackModule));
    if (!exchange) return {};
    const auto deadline = GetTickCount64() + timeoutMs;
    const bool submitted = exchange->Begin(payload);
    const auto reply = submitted ? exchange->ReadReply(static_cast<DWORD>(payload.size()), deadline) : std::string_view{};
    exchange->Close();
    if (!submitted || reply == "ERR") return {};
    if (reply == "FULL") return {{}, false, true};

    if (reply.compare(0, 3, "OK:") == 0) {
        ULONG replyPid = 0;
        const char* end = reply.data() + reply.size();
        const auto parsed = std::from_chars(reply.data() + 3, end, replyPid);
        if (parsed.ec == std::errc{} && replyPid == serverPid && (parsed.ptr == end || *parsed.ptr == ':')) {
            const char session = end - parsed.ptr == 2 ? parsed.ptr[1] : '\0';
            return {std::move(process), false, false, session, canWait};
        }
    }
    return {{}, true};
}

void WaitForServerExit(const AttachResult& attached) noexcept {
    if (!attached.serverProcess) return;
    if (attached.canWait) {
        WaitForSingleObject(attached.serverProcess.get(), INFINITE);
        return;
    }
    DWORD exitCode = 0;
    while (GetExitCodeProcess(attached.serverProcess.get(), &exitCode) && exitCode == STILL_ACTIVE) {
        Sleep(500);
    }
}

} // namespace shared_engine::hot_attach
