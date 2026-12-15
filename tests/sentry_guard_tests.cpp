#include "standalone/diagnostics/sentry_guard.h"
#include "test_check.h"
#include <cstdint>

namespace {

void FakeOriginalTarget() noexcept {}
void FakeReplacementTarget() noexcept {}

void TestCrashHelperBlocking() {
    using shared_engine::standalone::ShouldBlockCrashHelperProcess;

    CHECK(ShouldBlockCrashHelperProcess(L"C:\\Ankama\\Dofus\\UnityCrashHandler64.exe", nullptr));
    CHECK(ShouldBlockCrashHelperProcess(L"D:/Games/Dofus/UNITYCRASHHANDLER64.EXE", nullptr));
    CHECK(ShouldBlockCrashHelperProcess(L"UnityCrashHandler32.exe", nullptr));
    CHECK(ShouldBlockCrashHelperProcess(L"C:\\Ankama\\Dofus\\crashpad_handler.exe", nullptr));
    CHECK(ShouldBlockCrashHelperProcess(L"C:\\Ankama\\Dofus\\crashpad_handler.exe::$DATA", nullptr));
    CHECK(ShouldBlockCrashHelperProcess(L"C:\\Ankama\\Dofus\\UnityCrashHandler64.exe. ", nullptr));

    CHECK(ShouldBlockCrashHelperProcess(nullptr, L"\"C:\\Users\\Test User\\AppData\\Local\\Ankama\\Dofus\\UnityCrashHandler64.exe\" --attach 1234 5678"));
    CHECK(ShouldBlockCrashHelperProcess(nullptr, L"  \"D:\\Dofus\\crashpad_handler.exe\" --database=foo  "));
    CHECK(ShouldBlockCrashHelperProcess(nullptr, L"C:\\Program Files\\Ankama\\Dofus\\UnityCrashHandler64.exe --attach 1 2"));
    CHECK(ShouldBlockCrashHelperProcess(nullptr, L"crashpad_handler.exe --url=https://sentry.io"));

    // Ignore helper names in arguments to unrelated programs.
    CHECK(!ShouldBlockCrashHelperProcess(nullptr, nullptr));
    CHECK(!ShouldBlockCrashHelperProcess(L"", L""));
    CHECK(!ShouldBlockCrashHelperProcess(L"C:\\Ankama\\Dofus\\Dofus.exe", L"\"C:\\Ankama\\Dofus\\Dofus.exe\" --port 1234"));
    CHECK(!ShouldBlockCrashHelperProcess(nullptr, L"\"C:\\Program Files\\Dofus\\Dofus.exe\" --note crashpad_handler.exe"));
    CHECK(!ShouldBlockCrashHelperProcess(nullptr, L"C:\\Program Files\\Dofus\\Dofus.exe --note UnityCrashHandler64.exe"));
    CHECK(!ShouldBlockCrashHelperProcess(L"C:\\Windows\\System32\\cmd.exe", L"cmd.exe /c echo ok"));
}

void TestMethodPointerNeutralization() {
    using shared_engine::standalone::NeutralizeIl2CppMethodPointer;

    auto* page = static_cast<void**>(VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    CHECK(page != nullptr);

    const auto origAddr = reinterpret_cast<std::uintptr_t>(&FakeOriginalTarget);
    const std::uintptr_t fakeBase = origAddr > 0x1000 ? origAddr - 0x1000 : 0;
    const std::size_t fakeSize = 0x4000;

    page[0] = reinterpret_cast<void*>(&FakeOriginalTarget);
    CHECK(NeutralizeIl2CppMethodPointer(page, fakeBase, fakeSize, reinterpret_cast<void*>(&FakeReplacementTarget)));
    CHECK(page[0] == reinterpret_cast<void*>(&FakeReplacementTarget));

    page[0] = nullptr;
    CHECK(!NeutralizeIl2CppMethodPointer(page, fakeBase, fakeSize, reinterpret_cast<void*>(&FakeReplacementTarget)));
    CHECK(page[0] == nullptr);

    page[0] = reinterpret_cast<void*>(&FakeOriginalTarget);
    CHECK(!NeutralizeIl2CppMethodPointer(page, fakeBase + 0x2000, 0x1000, reinterpret_cast<void*>(&FakeReplacementTarget)));
    CHECK(page[0] == reinterpret_cast<void*>(&FakeOriginalTarget));

    // Read-only descriptors must remain unchanged.
    DWORD oldProtect = 0;
    CHECK(VirtualProtect(page, 4096, PAGE_READONLY, &oldProtect) != FALSE);
    CHECK(!NeutralizeIl2CppMethodPointer(page, fakeBase, fakeSize, reinterpret_cast<void*>(&FakeReplacementTarget)));
    CHECK(page[0] == reinterpret_cast<void*>(&FakeOriginalTarget));

    CHECK(VirtualFree(page, 0, MEM_RELEASE) != FALSE);
    CHECK(!NeutralizeIl2CppMethodPointer(nullptr, fakeBase, fakeSize, reinterpret_cast<void*>(&FakeReplacementTarget)));
    CHECK(!NeutralizeIl2CppMethodPointer(page, fakeBase, fakeSize, nullptr));
}

} // namespace

int main() {
    TestCrashHelperBlocking();
    TestMethodPointerNeutralization();
    return 0;
}
