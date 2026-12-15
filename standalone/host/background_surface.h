#pragma once

#include <windows.h>
#include <string>

namespace shared_engine::background_host {

inline constexpr wchar_t ReadyProperty[] = L"Dofus.SharedEngine.BackgroundReady";
inline constexpr wchar_t HotAttachEnvironment[] = L"DOFUS_SHARED_HOT_ATTACH";

std::wstring BuildNoAccountEnvironment();
bool HasReadySurface(DWORD pid);

} // namespace shared_engine::background_host
