#pragma once

#include <windows.h>
#include <array>
#include <memory>
#include <string_view>

namespace shared_engine::hot_attach {

struct CloseHandleDeleter {
    void operator()(HANDLE handle) const noexcept { CloseHandle(handle); }
};

using Handle = std::unique_ptr<void, CloseHandleDeleter>;

class LaunchPayload {
public:
    static constexpr DWORD Capacity = 5 * 256;

    LaunchPayload() = default;
    LaunchPayload(const LaunchPayload&) = delete;
    LaunchPayload& operator=(const LaunchPayload&) = delete;
    ~LaunchPayload() { Clear(); }

    bool ReadFromEnvironment() noexcept;
    void Clear() noexcept;
    std::string_view View() const noexcept { return {bytes_.data(), size_}; }

private:
    std::array<char, Capacity> bytes_{};
    DWORD size_ = 0;
};

struct AttachResult {
    Handle serverProcess;
    // A submitted request may have been accepted even if its reply was lost.
    bool unconfirmed = false;
    // The host rejected the request because all secondary slots are occupied.
    bool full = false;
    char sessionLetter = '\0';
    bool canWait = false;
};

Handle OpenPipe(const wchar_t* name, DWORD timeoutMs) noexcept;
AttachResult TryAttach(Handle pipe, const wchar_t* expectedExecutable, std::string_view payload,
                        HMODULE callbackModule = nullptr, DWORD timeoutMs = 5000) noexcept;
void WaitForServerExit(const AttachResult& attached) noexcept;

} // namespace shared_engine::hot_attach
