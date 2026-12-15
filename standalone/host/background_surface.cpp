#include "background_surface.h"
#include <cwchar>
#include <memory>
#include <string_view>

namespace shared_engine::background_host {
namespace {

struct FreeEnvironment {
    void operator()(wchar_t* block) const { FreeEnvironmentStringsW(block); }
};

} // namespace

std::wstring BuildNoAccountEnvironment() {
    const std::unique_ptr<wchar_t, FreeEnvironment> inherited(GetEnvironmentStringsW());
    if (!inherited) return {};
    // The WPF loader only needs the ordinary environment, regardless of which process owns Unity.
    std::wstring block;
    for (const wchar_t* entry = inherited.get(); *entry; entry += std::wcslen(entry) + 1) {
        const std::wstring_view item = entry;
        const auto separator = item.find(L'=', 1);
        if (separator == item.npos) continue;
        const std::wstring name(item.substr(0, separator));
        if (_wcsnicmp(name.c_str(), L"ZAAP_", 5) == 0 || _wcsicmp(name.c_str(), L"ACCOUNT_ID") == 0
            || _wcsicmp(name.c_str(), HotAttachEnvironment) == 0) {
            continue;
        }
        block.append(item);
        block += L'\0';
    }
    if (block.empty()) block += L'\0';
    block += L'\0';
    return block;
}

bool HasReadySurface(DWORD pid) {
    HWND window = nullptr;
    while ((window = FindWindowExW(nullptr, window, L"UnityWndClass", nullptr)) != nullptr) {
        DWORD owner = 0;
        if (GetWindowThreadProcessId(window, &owner) && owner == pid && GetPropW(window, ReadyProperty)) return true;
    }
    return false;
}

} // namespace shared_engine::background_host
