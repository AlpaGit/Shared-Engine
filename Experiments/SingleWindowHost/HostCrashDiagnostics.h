#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace single_window::experiments::host::diagnostics {

inline constexpr wchar_t kDiagnosticDirectory[] = L"single-window-logs";
inline constexpr wchar_t kSessionLogFormat[] = L"single-window-%lu-%016llx.log";
inline constexpr wchar_t kCrashLogFormat[] = L"single-window-crash-%lu-%016llx.log";
inline constexpr wchar_t kCrashDumpFormat[] = L"single-window-crash-%lu-%016llx.dmp";
inline constexpr wchar_t kCrashTempDumpFormat[] = L"single-window-crash-%lu-%016llx.dmp.part";

enum class DiagnosticFile : std::uint8_t {
    Unrelated = 0,
    Raw = 1,
    Archive = 2,
};

// Compression and storage accounting share one filename classification rule.
constexpr DiagnosticFile ClassifyDiagnosticFile(std::wstring_view name) noexcept {
    constexpr std::wstring_view kPrefix = L"single-window-";
    if (name.substr(0u, kPrefix.size()) != kPrefix) {
        return DiagnosticFile::Unrelated;
    }
    name.remove_prefix(kPrefix.size());
    bool crash = false;
    if (name.substr(0u, 5u) == L"perf-") {
        name.remove_prefix(5u);
    } else if (name.substr(0u, 6u) == L"crash-") {
        name.remove_prefix(6u);
        crash = true;
    }
    const auto separator = name.find(L'-');
    if (separator == std::wstring_view::npos || separator == 0u || separator > 10u ||
        name.substr(0u, separator).find_first_not_of(L"0123456789") != std::wstring_view::npos) {
        return DiagnosticFile::Unrelated;
    }
    name.remove_prefix(separator + 1u);
    const bool archived = name.size() == 24u && name.substr(20u) == L".cab";
    if (archived) {
        name.remove_suffix(4u);
    }
    if (name.size() != 20u ||
        name.substr(0u, 16u).find_first_not_of(L"0123456789abcdef") != std::wstring_view::npos) {
        return DiagnosticFile::Unrelated;
    }
    const auto extension = name.substr(16u);
    if (extension != L".log" && !(crash && extension == L".dmp")) {
        return DiagnosticFile::Unrelated;
    }
    return archived ? DiagnosticFile::Archive : DiagnosticFile::Raw;
}

struct LogStorage {
    static constexpr std::uint64_t kWarningBytes = 512ull * 1024ull * 1024ull;
    std::uint64_t raw_bytes = 0u;
    std::uint64_t archive_bytes = 0u;
    std::uint64_t files = 0u;

    constexpr std::uint64_t TotalBytes() const noexcept { return raw_bytes + archive_bytes; }
    constexpr bool Warning() const noexcept { return TotalBytes() >= kWarningBytes; }

    constexpr bool Count(DiagnosticFile type, std::uint64_t bytes) noexcept {
        if (type == DiagnosticFile::Unrelated) {
            return true;
        }
        if (bytes > UINT64_MAX - TotalBytes()) {
            return false;
        }
        if (type == DiagnosticFile::Archive) {
            archive_bytes += bytes;
        } else {
            raw_bytes += bytes;
        }
        ++files;
        return true;
    }
};

#ifdef _WIN32

struct SessionDiagnosticsResult {
    bool log_opened = false;
    bool crash_reporting_enabled = false;
    bool veh_installed = false;
    bool temporary_fallback = false;
};

std::wstring LogModulePath(HMODULE module) noexcept;
std::wstring LogPathInDirectory(std::wstring_view directory, std::wstring_view name) noexcept;
std::wstring CreateLogDirectory(std::wstring_view parent, std::wstring_view name) noexcept;
std::wstring OpenLogDirectory(HMODULE module, const wchar_t* directory_name) noexcept;
std::wstring FormatProcessLogPath(std::wstring_view directory, const wchar_t* filename_format) noexcept;
HANDLE OpenProcessLogInDirectory(std::wstring_view directory, const wchar_t* filename_format) noexcept;
void WriteLogLine(HANDLE log, const char* message, bool timestamp) noexcept;
void WriteDiagnosticHeader(HANDLE log, HMODULE module) noexcept;

// Initializes unhandled crash reporting (filtered minidump + 64-frame stack unwind)
// into the given directory and suppresses Windows/Unity/Sentry error dialogs.
bool StartCrashReporting(HMODULE module, const wchar_t* directory) noexcept;
void RefreshCrashFilter() noexcept;

// Installs/removes the last-chance VEH logging access violations, illegal instructions,
// and integer divide-by-zero faults without taking the loader lock.
bool InstallVehCrashDiagnostic(HANDLE log_handle) noexcept;
void RemoveVehCrashDiagnostic() noexcept;

// Compresses closed diagnostic logs into MSZIP CAB archives and reports storage usage.
void ArchiveClosedLogs(const wchar_t* directory) noexcept;
bool MeasureLogStorage(const wchar_t* directory, LogStorage& result) noexcept;
void WriteStorageReport(HANDLE log, const LogStorage& usage) noexcept;
void ScheduleLogArchives(HMODULE module, const wchar_t* directory, HANDLE log) noexcept;

// One-time process initializer used by VersionProxy / host startup.
// Opens <module_dir>\single-window-logs\ (falling back to %TEMP%\single-window-logs\),
// writes the diagnostic header, enables local crash reporting + VEH, and schedules archiving.
SessionDiagnosticsResult StartSessionDiagnostics(HMODULE module) noexcept;
void WriteSessionDiagnosticLine(const char* message, bool timestamp = true) noexcept;
void ShutdownSessionDiagnostics() noexcept;
HANDLE OpenSessionLog(HMODULE module, const wchar_t* filename_format) noexcept;

#endif  // _WIN32

}  // namespace single_window::experiments::host::diagnostics
