#include "Runtime/Adapters/Lifecycle/Dofus/ClientSafetyGuards.h"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

#define REQUIRE(expr)                                                     \
    do {                                                                  \
        if (!(expr)) {                                                    \
            std::cerr << "FAIL at line " << __LINE__ << ": " #expr "\n"; \
            std::exit(1);                                                 \
        }                                                                 \
    } while (false)

unsigned g_original_calls = 0u;
bool g_original_result = true;
void* g_last_path = nullptr;
const void* g_last_method = nullptr;

bool FakeOriginalFileExists(void* path, const void* method) {
    ++g_original_calls;
    g_last_path = path;
    g_last_method = method;
    return g_original_result;
}

const wchar_t* FakeStringChars(void* path) {
    return static_cast<std::wstring*>(path)->data();
}

std::int32_t FakeStringLength(void* path) {
    return static_cast<std::int32_t>(static_cast<std::wstring*>(path)->size());
}

void FakeOriginalTarget() noexcept {}
void FakeReplacementTarget() noexcept {}

std::atomic<unsigned> g_first_blocked_callbacks{0u};

void OnFirstBlockedCallback() noexcept {
    g_first_blocked_callbacks.fetch_add(1u, std::memory_order_relaxed);
}

void TestFileCheckVersionDllHiding() {
    using single_window::adapters::lifecycle::dofus::EvaluateFileCheckExists;
    const auto* original = reinterpret_cast<const void*>(&FakeOriginalFileExists);
    const auto* method = &g_original_calls;

    for (const auto* target : {
             L"version.dll",
             L"VERSION.DLL",
             L"Version.Dll",
             L"C:\\Client\\Dofus_Data\\..\\version.dll",
             L"C:/Client/Dofus_Data/../VERSION.DLL",
             L"C:\\Client\\Dofus_Data/..\\Version.dll",
             L"version.dll.",
             L"version.dll...",
             L"version.dll ",
             L"version.dll . ",
             L"C:/Client/Dofus_Data/../version.dll.",
             L"C:\\Client\\Dofus_Data\\..\\VERSION.DLL ",
             L"version.dll::$DATA",
             L"VERSION.DLL::$data",
             L"version.dll:stream",
             L"C:/Client/Dofus_Data/../version.dll::$DATA",
             L"version.dll.::$DATA",
             L"version.dll :$DATA",
             L"C:version.dll",
             L"c:VERSION.DLL::$DATA",
         }) {
        std::wstring path(target);
        g_original_calls = 0u;
        REQUIRE(!EvaluateFileCheckExists(&path, original, method, &FakeStringChars, &FakeStringLength));
        REQUIRE(g_original_calls == 0u);
    }

    for (const auto* target : {
             L"GameAssembly.dll",
             L"AnotherExtension.dll",
             L"global-metadata.dat",
             L"C:/Client/Dofus_Data/StreamingAssets/Content/Data/table.asset.bundle",
             L"myversion.dll",
             L"version.dll.bak",
             L"version.dll2",
             L"version.dll/other.dll",
             L"version.dll/",
             L"version.dll\\",
             L"",
             L"versions.dll",
             L"version.dll.bak::$DATA",
             L"myversion.dll.",
             L"version.dll2 ",
             L"::$DATA",
             L"C:",
         }) {
        std::wstring path(target);
        for (const bool exists : {false, true}) {
            g_original_result = exists;
            g_original_calls = 0u;
            REQUIRE(EvaluateFileCheckExists(
                        &path, original, method, &FakeStringChars, &FakeStringLength) == exists);
            REQUIRE(g_original_calls == 1u);
            REQUIRE(g_last_path == &path);
            REQUIRE(g_last_method == method);
        }
    }

    g_original_calls = 0u;
    g_original_result = false;
    REQUIRE(!EvaluateFileCheckExists(nullptr, original, method, &FakeStringChars, &FakeStringLength));
    REQUIRE(g_original_calls == 1u && g_last_path == nullptr && g_last_method == method);

    std::wstring embedded_null(L"version.dll\0other.dll", 21u);
    g_original_result = true;
    g_original_calls = 0u;
    REQUIRE(EvaluateFileCheckExists(
        &embedded_null, original, method, &FakeStringChars, &FakeStringLength));
    REQUIRE(g_original_calls == 1u);

    // An unavailable string API must delegate instead of changing every result.
    std::wstring target(L"version.dll");
    g_original_result = true;
    g_original_calls = 0u;
    REQUIRE(EvaluateFileCheckExists(&target, original, method, nullptr, &FakeStringLength));
    REQUIRE(g_original_calls == 1u);
    g_original_calls = 0u;
    REQUIRE(EvaluateFileCheckExists(&target, original, method, &FakeStringChars, nullptr));
    REQUIRE(g_original_calls == 1u);
}

void TestCrashHelperBlockingPolicy() {
    using single_window::adapters::lifecycle::dofus::ShouldBlockCrashHelperProcess;

    REQUIRE(ShouldBlockCrashHelperProcess(L"C:\\Ankama\\Dofus\\UnityCrashHandler64.exe", nullptr));
    REQUIRE(ShouldBlockCrashHelperProcess(L"D:/Games/Dofus/UNITYCRASHHANDLER64.EXE", nullptr));
    REQUIRE(ShouldBlockCrashHelperProcess(L"UnityCrashHandler32.exe", nullptr));
    REQUIRE(ShouldBlockCrashHelperProcess(L"C:\\Ankama\\Dofus\\crashpad_handler.exe", nullptr));
    REQUIRE(ShouldBlockCrashHelperProcess(L"C:\\Ankama\\Dofus\\crashpad_handler.exe::$DATA", nullptr));
    REQUIRE(ShouldBlockCrashHelperProcess(L"C:\\Ankama\\Dofus\\UnityCrashHandler64.exe. ", nullptr));
    REQUIRE(ShouldBlockCrashHelperProcess(L"C:crashpad_handler.exe", nullptr));

    REQUIRE(ShouldBlockCrashHelperProcess(
        nullptr,
        L"\"C:\\Users\\Test User\\AppData\\Local\\Ankama\\Dofus\\UnityCrashHandler64.exe\" --attach 1234 5678"));
    REQUIRE(ShouldBlockCrashHelperProcess(
        nullptr, L"  \"D:\\Dofus\\crashpad_handler.exe\" --database=foo  "));
    REQUIRE(ShouldBlockCrashHelperProcess(
        nullptr, L"C:\\Program Files\\Ankama\\Dofus\\UnityCrashHandler64.exe --attach 1 2"));
    REQUIRE(ShouldBlockCrashHelperProcess(
        nullptr, L"crashpad_handler.exe --url=https://sentry.io"));

    // Ignore helper names in arguments to unrelated programs.
    REQUIRE(!ShouldBlockCrashHelperProcess(nullptr, nullptr));
    REQUIRE(!ShouldBlockCrashHelperProcess(L"", L""));
    REQUIRE(!ShouldBlockCrashHelperProcess(
        L"C:\\Ankama\\Dofus\\Dofus.exe", L"\"C:\\Ankama\\Dofus\\Dofus.exe\" --port 1234"));
    REQUIRE(!ShouldBlockCrashHelperProcess(
        nullptr, L"\"C:\\Program Files\\Dofus\\Dofus.exe\" --note crashpad_handler.exe"));
    REQUIRE(!ShouldBlockCrashHelperProcess(
        nullptr, L"C:\\Program Files\\Dofus\\Dofus.exe --note UnityCrashHandler64.exe"));
    REQUIRE(!ShouldBlockCrashHelperProcess(
        L"C:\\Windows\\System32\\cmd.exe", L"cmd.exe /c echo ok"));
}

void TestMethodPointerNeutralization() {
#ifdef _WIN32
    using single_window::adapters::lifecycle::dofus::NeutralizeIl2CppMethodPointer;

    auto* page = static_cast<void**>(
        VirtualAlloc(nullptr, 4096u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    REQUIRE(page != nullptr);

    const auto orig_addr = reinterpret_cast<std::uintptr_t>(&FakeOriginalTarget);
    const std::uintptr_t fake_base = orig_addr > 0x1000u ? orig_addr - 0x1000u : 0u;
    const std::size_t fake_size = 0x4000u;

    page[0] = reinterpret_cast<void*>(&FakeOriginalTarget);
    REQUIRE(NeutralizeIl2CppMethodPointer(
        page, fake_base, fake_size, reinterpret_cast<void*>(&FakeReplacementTarget)));
    REQUIRE(page[0] == reinterpret_cast<void*>(&FakeReplacementTarget));

    page[0] = nullptr;
    REQUIRE(!NeutralizeIl2CppMethodPointer(
        page, fake_base, fake_size, reinterpret_cast<void*>(&FakeReplacementTarget)));
    REQUIRE(page[0] == nullptr);

    page[0] = reinterpret_cast<void*>(&FakeOriginalTarget);
    REQUIRE(!NeutralizeIl2CppMethodPointer(
        page, fake_base + 0x2000u, 0x1000u, reinterpret_cast<void*>(&FakeReplacementTarget)));
    REQUIRE(page[0] == reinterpret_cast<void*>(&FakeOriginalTarget));

    DWORD old_protect = 0u;
    REQUIRE(VirtualProtect(page, 4096u, PAGE_READONLY, &old_protect) != FALSE);
    REQUIRE(!NeutralizeIl2CppMethodPointer(
        page, fake_base, fake_size, reinterpret_cast<void*>(&FakeReplacementTarget)));
    REQUIRE(page[0] == reinterpret_cast<void*>(&FakeOriginalTarget));

    REQUIRE(VirtualFree(page, 0u, MEM_RELEASE) != FALSE);
    REQUIRE(!NeutralizeIl2CppMethodPointer(
        nullptr, fake_base, fake_size, reinterpret_cast<void*>(&FakeReplacementTarget)));
    REQUIRE(!NeutralizeIl2CppMethodPointer(page, fake_base, fake_size, nullptr));
#endif
}

void TestNeutralizeManagedSentrySafety() {
    using single_window::adapters::lifecycle::dofus::NeutralizeManagedSentry;
    using single_window::adapters::lifecycle::dofus::SentryNeutralizationStatus;

    const auto null_res = NeutralizeManagedSentry(nullptr);
    REQUIRE(null_res.status == SentryNeutralizationStatus::ApiUnavailable);
    REQUIRE(null_res.methods_neutralized == 0u);

    int bogus_module = 0;
    const auto invalid_res = NeutralizeManagedSentry(&bogus_module);
    REQUIRE(invalid_res.status == SentryNeutralizationStatus::InvalidPeHeader);
    REQUIRE(invalid_res.methods_neutralized == 0u);
}

void TestLiveCrashHelperProcessGuard() {
#if defined(_WIN32) && defined(_M_X64)
    using single_window::adapters::lifecycle::dofus::CrashHelperProcessGuard;

    g_first_blocked_callbacks.store(0u, std::memory_order_relaxed);
    CrashHelperProcessGuard guard{};
    REQUIRE(guard.Install(&OnFirstBlockedCallback));
    REQUIRE(guard.IsInstalled());

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};

    SetLastError(ERROR_SUCCESS);
    REQUIRE(CreateProcessW(
                L"C:\\NonExistentDir\\UnityCrashHandler64.exe",
                nullptr,
                nullptr,
                nullptr,
                FALSE,
                0u,
                nullptr,
                nullptr,
                &si,
                &pi) == FALSE);
    REQUIRE(GetLastError() == ERROR_ACCESS_DENIED);
    REQUIRE(guard.BlockedCount() == 1u);
    REQUIRE(g_first_blocked_callbacks.load(std::memory_order_relaxed) == 1u);

    std::wstring crashpad_cmd = L"\"C:\\NonExistentDir\\crashpad_handler.exe\" --database=test";
    SetLastError(ERROR_SUCCESS);
    REQUIRE(CreateProcessW(
                nullptr,
                crashpad_cmd.data(),
                nullptr,
                nullptr,
                FALSE,
                0u,
                nullptr,
                nullptr,
                &si,
                &pi) == FALSE);
    REQUIRE(GetLastError() == ERROR_ACCESS_DENIED);
    REQUIRE(guard.BlockedCount() == 2u);
    REQUIRE(g_first_blocked_callbacks.load(std::memory_order_relaxed) == 1u);

    // Unrelated executable must still pass through to Windows CreateProcessW.
    SetLastError(ERROR_SUCCESS);
    REQUIRE(CreateProcessW(
                L"C:\\NonExistentDir\\NotACrashHelper.exe",
                nullptr,
                nullptr,
                nullptr,
                FALSE,
                0u,
                nullptr,
                nullptr,
                &si,
                &pi) == FALSE);
    REQUIRE(GetLastError() != ERROR_ACCESS_DENIED);
    REQUIRE(guard.BlockedCount() == 2u);

    guard.Uninstall();
    REQUIRE(!guard.IsInstalled());

    // After uninstall, original CreateProcessW behavior is restored.
    SetLastError(ERROR_SUCCESS);
    REQUIRE(CreateProcessW(
                L"C:\\NonExistentDir\\UnityCrashHandler64.exe",
                nullptr,
                nullptr,
                nullptr,
                FALSE,
                0u,
                nullptr,
                nullptr,
                &si,
                &pi) == FALSE);
    REQUIRE(GetLastError() != ERROR_ACCESS_DENIED);
#endif
}

}  // namespace

int main() {
    TestFileCheckVersionDllHiding();
    TestCrashHelperBlockingPolicy();
    TestMethodPointerNeutralization();
    TestNeutralizeManagedSentrySafety();
    TestLiveCrashHelperProcessGuard();
    return 0;
}
