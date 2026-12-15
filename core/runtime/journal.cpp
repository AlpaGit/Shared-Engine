#include "runtime_state.h"
#include "log_files.h"
#include "host/host_hooks.h"
#include "shared_core_build_generated.h"

namespace shared_engine {
namespace {

HANDLE journal = INVALID_HANDLE_VALUE;
SRWLOCK verrouJournal = SRWLOCK_INIT;
INIT_ONCE journalOnce = INIT_ONCE_STATIC_INIT;

BOOL CALLBACK InitializeJournal(PINIT_ONCE, PVOID, PVOID*) noexcept {
    wchar_t verboseValue[8]{};
    const DWORD verboseLen = GetEnvironmentVariableW(
        L"DOFUS_SHARED_LOG_VERBOSE", verboseValue, static_cast<DWORD>(std::size(verboseValue)));
    verboseLogging.store(verboseLen > 0 && verboseValue[0] == L'1', std::memory_order_relaxed);
    const auto& config = GetHostConfig();
    const HANDLE opened = OpenProcessLog(moduleHandle, config, config.journalFilenameFmt);
    if (opened == INVALID_HANDLE_VALUE) return FALSE;
    WriteLogLine(opened, CoreBuildLogLine, config.timestampLogEvents);
    AcquireSRWLockExclusive(&verrouJournal);
    journal = opened;
    ReleaseSRWLockExclusive(&verrouJournal);
    return TRUE;
}

} // namespace

void Log(const char* message) {
    if (!message) return;
    AcquireSRWLockExclusive(&verrouJournal);
    WriteLogLine(journal, message, GetHostConfig().timestampLogEvents);
    ReleaseSRWLockExclusive(&verrouJournal);
}

void TryLog(const char* message) noexcept {
    if (!TryAcquireSRWLockExclusive(&verrouJournal)) return;
    WriteLogLine(journal, message, GetHostConfig().timestampLogEvents);
    ReleaseSRWLockExclusive(&verrouJournal);
}

void OpenJournal() {
    InitOnceExecuteOnce(&journalOnce, InitializeJournal, nullptr, nullptr);
}

} // namespace shared_engine
