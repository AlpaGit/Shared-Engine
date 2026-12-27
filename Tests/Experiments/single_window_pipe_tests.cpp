#include <chrono>
#include <cstdlib>
#include <cwchar>
#include <iostream>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "Experiments/SingleWindowHost/SingleWindowPipe.h"

namespace {

using namespace single_window::experiments::host;
using single_window::adapters::sessions::dofus::ZaapLaunchParams;

#define REQUIRE(cond)                                                                             \
    do {                                                                                          \
        if (!(cond)) {                                                                            \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n";          \
            std::exit(1);                                                                         \
        }                                                                                         \
    } while (0)

void TestElectAndRelayLoopback() {
#ifdef _WIN32
    const unsigned long pid = GetCurrentProcessId();
    const std::wstring pipe_name =
        L"\\\\.\\pipe\\SingleWindowPipeTest_" + std::to_wstring(pid);
    const std::wstring mutex_name =
        L"Local\\SingleWindowPipeTestMutex_" + std::to_wstring(pid);

    SingleWindowPipeServer host_server{};
    ZaapLaunchParams p1{};
    p1.port = 26117;
    p1.game = "dofus";
    p1.release = "dofus3";
    p1.instance_id = 1;
    p1.hash = "account1_secret_hash";

    const auto r1 = host_server.ElectOrRelay(pipe_name.c_str(), mutex_name.c_str(), p1, true);
    REQUIRE(r1.role == HostElectionRole::ClaimedAsHost);
    REQUIRE(r1.host_pid == pid);
    REQUIRE(host_server.IsRunning());
    REQUIRE(host_server.PendingCount() == 0u);

    SingleWindowPipeServer secondary_client{};
    ZaapLaunchParams p2{};
    p2.port = 26117;
    p2.game = "dofus";
    p2.release = "dofus3";
    p2.instance_id = 2;
    p2.hash = "account2_secret_hash";

    auto r2 = secondary_client.ElectOrRelay(pipe_name.c_str(), mutex_name.c_str(), p2, true);
    REQUIRE(r2.role == HostElectionRole::RelayedToHost);
    REQUIRE(r2.host_pid == pid);
    REQUIRE(r2.host_process_handle != nullptr);
    CloseHostProcessHandle(r2.host_process_handle);
    REQUIRE(r2.host_process_handle == nullptr);
    REQUIRE(!secondary_client.IsRunning());
    REQUIRE(!host_server.SealIfIdle());

    LaunchConnection connection;
    std::optional<ZaapLaunchParams> popped;
    for (int i = 0; i < 50 && !popped.has_value(); ++i) {
        popped = host_server.PopPendingLaunch(connection);
        if (!popped.has_value()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    REQUIRE(popped.has_value());
    REQUIRE(popped->port == 26117);
    REQUIRE(popped->game == "dofus");
    REQUIRE(popped->release == "dofus3");
    REQUIRE(popped->instance_id == 2);
    REQUIRE(popped->hash == "account2_secret_hash");
    popped->Scrub();
    REQUIRE(host_server.SealIfIdle());
    REQUIRE(!host_server.SealIfIdle());

    host_server.Stop();
    REQUIRE(!host_server.IsRunning());
#endif
}

void TestNeutralStagingAndPreClaimDecline() {
#ifdef _WIN32
    const unsigned long pid = GetCurrentProcessId();
    const std::wstring pipe_name =
        L"\\\\.\\pipe\\SingleWindowPipeNeutralTest_" + std::to_wstring(pid);
    const std::wstring mutex_name =
        L"Local\\SingleWindowPipeNeutralTestMutex_" + std::to_wstring(pid);

    ZaapLaunchParams p1{};
    p1.port = 26117;
    p1.game = "dofus";
    p1.release = "dofus3";
    p1.instance_id = 10;
    p1.hash = "neutral_first_account_hash";

    // Pre-claim returning false must fall back cleanly without creating the pipe.
    SingleWindowPipeServer declined_server{};
    int pre_claim_calls = 0;
    const auto declined = declined_server.ElectOrRelay(
        pipe_name.c_str(), mutex_name.c_str(), p1, true, true,
        [&]() {
            ++pre_claim_calls;
            return false;
        });
    REQUIRE(pre_claim_calls == 1);
    REQUIRE(declined.role == HostElectionRole::FallbackVanilla);
    REQUIRE(!declined_server.IsRunning());

    // A failed dedicated start must not turn the launcher into a player host.
    const auto failed = declined_server.ElectOrRelay(
        pipe_name.c_str(), mutex_name.c_str(), p1, true, false,
        [] { return true; }, []() -> void* { return nullptr; });
    REQUIRE(failed.role == HostElectionRole::LaunchFailed);
    REQUIRE(!failed.connection && !declined_server.IsRunning());

    // Neutral claim stages Account 1 ahead of any subsequently relayed Account 2.
    SingleWindowPipeServer neutral_server{};
    int accept_calls = 0;
    const auto claimed = neutral_server.ElectOrRelay(
        pipe_name.c_str(), mutex_name.c_str(), p1, true, true,
        [&]() {
            ++accept_calls;
            return true;
        });
    REQUIRE(accept_calls == 1);
    REQUIRE(claimed.role == HostElectionRole::ClaimedAsHost);
    REQUIRE(neutral_server.IsRunning());
    REQUIRE(neutral_server.PendingCount() == 1u);

    ZaapLaunchParams p2{};
    p2.port = 26117;
    p2.game = "dofus";
    p2.release = "dofus3";
    p2.instance_id = 11;
    p2.hash = "neutral_second_account_hash";

    SingleWindowPipeServer relay_client{};
    auto relayed = relay_client.ElectOrRelay(
        pipe_name.c_str(), mutex_name.c_str(), p2, true, true,
        []() { return false; });
    REQUIRE(relayed.role == HostElectionRole::RelayedToHost);
    CloseHostProcessHandle(relayed.host_process_handle);

    // Wait briefly for relay delivery, then verify strict FIFO ordering: p1 first, p2 second.
    for (int i = 0; i < 50 && neutral_server.PendingCount() < 2u; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(neutral_server.PendingCount() == 2u);
    LaunchConnection first_connection, second_connection;
    auto first = neutral_server.PopPendingLaunch(first_connection);
    auto second = neutral_server.PopPendingLaunch(second_connection);
    REQUIRE(first.has_value() && first->instance_id == 10 && first->hash == "neutral_first_account_hash");
    REQUIRE(second.has_value() && second->instance_id == 11 && second->hash == "neutral_second_account_hash");
    first->Scrub();
    second->Scrub();
    REQUIRE(neutral_server.SealIfIdle());
    neutral_server.Stop();
    REQUIRE(!neutral_server.IsRunning());
#endif
}

void TestIndependentClosures() {
#ifdef _WIN32
    const auto suffix = std::to_wstring(GetCurrentProcessId());
    const auto pipe = L"\\\\.\\pipe\\SingleWindowLifetime_" + suffix;
    const auto mutex = L"Local\\SingleWindowLifetime_" + suffix;
    SingleWindowPipeServer server;
    REQUIRE(server.StartListening(pipe.c_str()));
    auto launch = [&](int id) {
        ZaapLaunchParams params{};
        params.port = 26117;
        params.game = "dofus";
        params.release = "dofus3";
        params.instance_id = id;
        params.hash = "test_lifetime";
        SingleWindowPipeServer client;
        auto result = client.ElectOrRelay(pipe.c_str(), mutex.c_str(), params);
        REQUIRE(result.role == HostElectionRole::RelayedToHost);
        CloseHostProcessHandle(result.host_process_handle);
        return result.connection;
    };
    auto connected = [](const LaunchConnection& endpoint) {
        DWORD available = 0;
        return endpoint && PeekNamedPipe(endpoint.get(), nullptr, 0, nullptr, &available, nullptr);
    };
    auto a = launch(1);
    auto b = launch(2);
    LaunchConnection slot_a, slot_b;
    auto receive = [&](LaunchConnection& target, int id) {
        auto item = server.PopPendingLaunch(target);
        REQUIRE(item && item->instance_id == id);
        item->Scrub();
    };
    receive(slot_a, 1);
    receive(slot_b, 2);
    REQUIRE(connected(a) && connected(b));
    for (int i = 0; i < 20; ++i) {
        slot_a.reset();
        REQUIRE(WaitForAccountClosure(a));
        REQUIRE(server.IsRunning() && connected(b));
        a = launch(3 + i);
        receive(slot_a, 3 + i);
        REQUIRE(connected(a) && connected(b));
    }
    slot_b.reset();
    REQUIRE(WaitForAccountClosure(b));
    REQUIRE(server.IsRunning() && connected(a));
    slot_a.reset();
    REQUIRE(WaitForAccountClosure(a));
    auto queued = launch(30);
    server.Stop();
    REQUIRE(WaitForAccountClosure(queued));
#endif
}

void TestDefaultPipeNameIsSessionScopedAndStalledPeerCancelsCleanly() {
#ifdef _WIN32
    const std::wstring name_a = ResolveDefaultPipeName();
    const std::wstring name_b = ResolveDefaultPipeName();
    REQUIRE(name_a == name_b);
    REQUIRE(name_a.rfind(kDefaultPipeName, 0) == 0);
    REQUIRE(name_a.size() > std::wcslen(kDefaultPipeName) + 4u);
    REQUIRE(name_a.find(L"_s", std::wcslen(kDefaultPipeName)) == std::wcslen(kDefaultPipeName));

    // A stalled client that connects and never writes must cancel overlapped I/O cleanly on Stop().
    const std::wstring stall_pipe =
        L"\\\\.\\pipe\\SingleWindowPipeStallTest_" + std::to_wstring(GetCurrentProcessId());
    SingleWindowPipeServer server{};
    REQUIRE(server.StartListening(stall_pipe.c_str(), true));

    HANDLE silent_client = CreateFileW(
        stall_pipe.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_EXISTING,
        SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS,
        nullptr);
    REQUIRE(silent_client != INVALID_HANDLE_VALUE);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    server.Stop();
    REQUIRE(!server.IsRunning());
    CloseHandle(silent_client);
#endif
}

}  // namespace

int main() {
    TestDefaultPipeNameIsSessionScopedAndStalledPeerCancelsCleanly();
    TestIndependentClosures();
    TestElectAndRelayLoopback();
    TestNeutralStagingAndPreClaimDecline();
    std::cout << "PASS: experiments_single_window_pipe\n";
    return 0;
}
