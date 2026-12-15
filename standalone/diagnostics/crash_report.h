#pragma once

#include <windows.h>

namespace shared_engine::standalone {

bool StartCrashReporting(HMODULE module, const wchar_t* directory) noexcept;
void RefreshCrashFilter() noexcept;

} // namespace shared_engine::standalone
