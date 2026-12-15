#include "runtime/file_check.h"
#include "runtime/runtime_state.h"
#include "test_check.h"
#include <string>
#include <string_view>

namespace {

unsigned originalCalls = 0;
bool originalResult = true;
void* lastPath = nullptr;
const void* lastMethod = nullptr;

bool OriginalExists(void* path, const void* method) {
    ++originalCalls;
    lastPath = path;
    lastMethod = method;
    return originalResult;
}

} // namespace

int main() {
    using namespace shared_engine;
    api.stringChars = [](void* path) -> const wchar_t* { return static_cast<std::wstring*>(path)->data(); };
    api.stringLength = [](void* path) { return static_cast<std::int32_t>(static_cast<std::wstring*>(path)->size()); };
    const auto* original = reinterpret_cast<const void*>(&OriginalExists);
    const auto* method = &originalCalls;

    for (const auto* target : {
        L"version.dll", L"VERSION.DLL", L"Version.Dll",
        L"C:\\Client\\Dofus_Data\\..\\version.dll",
        L"C:/Client/Dofus_Data/../VERSION.DLL",
        L"C:\\Client\\Dofus_Data/..\\Version.dll",
        L"version.dll.", L"version.dll...", L"version.dll ", L"version.dll . ",
        L"C:/Client/Dofus_Data/../version.dll.",
        L"C:\\Client\\Dofus_Data\\..\\VERSION.DLL ",
        L"version.dll::$DATA", L"VERSION.DLL::$data", L"version.dll:stream",
        L"C:/Client/Dofus_Data/../version.dll::$DATA",
        L"version.dll.::$DATA", L"version.dll :$DATA",
        L"C:version.dll", L"c:VERSION.DLL::$DATA",
    }) {
        std::wstring path(target);
        originalCalls = 0;
        CHECK(!FileCheckFileExists(&path, original, method));
        CHECK(originalCalls == 0);
    }

    // Both existing and missing unrelated files must retain the original result,
    // including the exact managed path and MethodInfo passed by the caller.
    for (const auto* target : {
        L"GameAssembly.dll", L"AnotherExtension.dll", L"global-metadata.dat",
        L"C:/Client/Dofus_Data/StreamingAssets/Content/Data/table.asset.bundle",
        L"myversion.dll", L"version.dll.bak", L"version.dll2", L"version.dll/other.dll",
        L"version.dll/", L"version.dll\\", L"", L"versions.dll",
        L"version.dll.bak::$DATA", L"myversion.dll.", L"version.dll2 ", L"::$DATA", L"C:",
    }) {
        std::wstring path(target);
        for (const bool exists : {false, true}) {
            originalResult = exists;
            originalCalls = 0;
            CHECK(FileCheckFileExists(&path, original, method) == exists);
            CHECK(originalCalls == 1 && lastPath == &path && lastMethod == method);
        }
    }

    originalCalls = 0;
    originalResult = false;
    CHECK(!FileCheckFileExists(nullptr, original, method));
    CHECK(originalCalls == 1 && lastPath == nullptr && lastMethod == method);

    std::wstring embeddedNull(L"version.dll\0other.dll", 21);
    originalResult = true;
    originalCalls = 0;
    CHECK(FileCheckFileExists(&embeddedNull, original, method));
    CHECK(originalCalls == 1);

    // An unavailable string API must delegate instead of changing every result.
    std::wstring target(L"version.dll");
    const auto chars = api.stringChars;
    api.stringChars = nullptr;
    originalCalls = 0;
    CHECK(FileCheckFileExists(&target, original, method));
    CHECK(originalCalls == 1);
    api.stringChars = chars;
    api.stringLength = nullptr;
    originalCalls = 0;
    CHECK(FileCheckFileExists(&target, original, method));
    CHECK(originalCalls == 1);
}
