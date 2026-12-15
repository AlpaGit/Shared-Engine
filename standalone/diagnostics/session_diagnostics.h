#pragma once

#include <windows.h>

namespace shared_engine::standalone {

inline constexpr wchar_t DiagnosticDirectory[] = L"shared-engine-logs";

HANDLE OpenSessionLog(HMODULE module, const wchar_t* filenameFormat) noexcept;

} // namespace shared_engine::standalone
