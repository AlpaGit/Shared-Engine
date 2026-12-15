#include "file_check.h"
#include "runtime_state.h"
#include <string_view>

namespace shared_engine {

namespace {

bool IsAsciiLetter(wchar_t character) {
    return (character >= L'A' && character <= L'Z') || (character >= L'a' && character <= L'z');
}

bool IsVersionDll(std::wstring_view path) {
    const auto separator = path.find_last_of(L"/\\");
    auto name = separator == std::wstring_view::npos ? path : path.substr(separator + 1);
    if (separator == std::wstring_view::npos && name.size() >= 2 && IsAsciiLetter(name[0]) && name[1] == L':') {
        name.remove_prefix(2);
    }
    // Win32/NTFS accepts alternate data streams (version.dll::$DATA) and strips
    // trailing ASCII spaces and dots (version.dll., version.dll ) on the final segment.
    const auto stream = name.find(L':');
    if (stream != std::wstring_view::npos) {
        name = name.substr(0, stream);
    }
    while (!name.empty() && (name.back() == L' ' || name.back() == L'.')) {
        name.remove_suffix(1);
    }
    constexpr std::wstring_view expected = L"version.dll";
    if (name.size() != expected.size()) return false;
    for (std::size_t i = 0; i < name.size(); ++i) {
        const wchar_t character = name[i] >= L'A' && name[i] <= L'Z'
            ? static_cast<wchar_t>(name[i] + (L'a' - L'A')) : name[i];
        if (character != expected[i]) return false;
    }
    return true;
}

} // namespace

bool FileCheckFileExists(void* path, const void* original, const void* method) {
    if (path && api.stringChars && api.stringLength) {
        const auto length = api.stringLength(path);
        const auto* characters = api.stringChars(path);
        if (length > 0 && characters && IsVersionDll({characters, static_cast<std::size_t>(length)})) {
            // Only the FileCheck call site is redirected here. Its existing missing-file
            // branch sends "-1" for both LENGTH and HASH without reading version.dll.
            return false;
        }
    }
    return reinterpret_cast<bool (*)(void*, const void*)>(original)(path, method);
}

} // namespace shared_engine
