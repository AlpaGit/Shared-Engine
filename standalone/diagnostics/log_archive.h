#pragma once

#include "log_storage.h"
#include <windows.h>

namespace shared_engine::standalone {

void ArchiveClosedLogs(const wchar_t* directory) noexcept;
bool MeasureLogStorage(const wchar_t* directory, LogStorage& result) noexcept;
void WriteStorageReport(HANDLE log, const LogStorage& usage) noexcept;
void ScheduleLogArchives(HMODULE module, const wchar_t* directory, HANDLE log) noexcept;

} // namespace shared_engine::standalone
