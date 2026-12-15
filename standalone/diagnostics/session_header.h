#pragma once

#include <windows.h>

namespace shared_engine::standalone {

void WriteDiagnosticHeader(HANDLE log, HMODULE module) noexcept;

} // namespace shared_engine::standalone
