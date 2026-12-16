#pragma once

#include "background_surface.h"
#include "host/hot_attach_client.h"
#include "host_pool_policy.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace shared_engine::background_host {

inline constexpr DWORD StartupTimeoutMs = 60000;

struct LaunchTarget {
    hot_attach::AttachResult attached;
    hot_attach::Handle claim;
    std::size_t hostIndex = 0;
};

LaunchTarget ConnectOrClaim(const wchar_t* executable, std::string_view request, const wchar_t* pipeName,
                            const wchar_t* claimName, HMODULE module, DWORD timeoutMs = StartupTimeoutMs) noexcept;
void SelectActiveHostIndex(std::size_t hostIndex) noexcept;
HWINEVENTHOOK ObserveWindowCreation();

class Bootstrap {
public:
    Bootstrap() = default;
    ~Bootstrap();
    Bootstrap(const Bootstrap&) = delete;
    Bootstrap& operator=(const Bootstrap&) = delete;

    bool Prepare(const wchar_t* executable, const wchar_t* originalCommandLine, std::string_view firstAccount);
    void Activate() noexcept;
    wchar_t* CommandLine() noexcept { return commandLine_.data(); }
    bool ApplyManagedArguments(HMODULE game) const noexcept;
    std::uint16_t NeutralPort() const noexcept { return port_; }
    bool MarkReady() noexcept;
    std::string_view FirstAccount() const noexcept { return {firstAccount_.data(), firstAccountSize_}; }
    void ClearFirstAccount() noexcept;

private:
    enum class State { Starting, Ready, Expired };
    struct EnvironmentValue {
        std::array<wchar_t, 256> previous{};
        bool present = false;
        bool changed = false;
    };

    static constexpr std::array EnvironmentNames{
        L"ZAAP_PORT", L"ZAAP_INSTANCE_ID", L"ZAAP_HASH", L"ZAAP_CAN_AUTH", L"ACCOUNT_ID", HotAttachEnvironment,
    };

    bool SetTechnicalEnvironment(const std::array<const wchar_t*, EnvironmentNames.size()>& values) noexcept;
    void ClearSavedEnvironment(bool restore) noexcept;
    static DWORD WINAPI WatchStartup(void* self) noexcept;

    std::vector<std::wstring> arguments_;
    std::wstring commandLine_;
    std::string baseDirectory_;
    std::array<EnvironmentValue, EnvironmentNames.size()> environment_{};
    std::array<char, hot_attach::LaunchPayload::Capacity> firstAccount_{};
    std::size_t firstAccountSize_ = 0;
    hot_attach::Handle readyEvent_;
    hot_attach::Handle watchdog_;
    std::atomic<State> state_{State::Starting};
    std::uint16_t port_ = 0;
    bool activated_ = false;
};

Bootstrap* Current() noexcept;

} // namespace shared_engine::background_host
