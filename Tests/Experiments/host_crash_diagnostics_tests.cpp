#include "Experiments/SingleWindowHost/HostCrashDiagnostics.h"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>

#ifdef _WIN32
#include <setupapi.h>
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4091)
#endif
#include <dbghelp.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif
#endif

namespace {

namespace fs = std::filesystem;
namespace diag = single_window::experiments::host::diagnostics;

#define REQUIRE(expr)                                                     \
    do {                                                                  \
        if (!(expr)) {                                                    \
            std::cerr << "FAIL at line " << __LINE__ << ": " #expr "\n"; \
            std::exit(1);                                                 \
        }                                                                 \
    } while (false)

void TestLogStorageClassification() {
    using diag::ClassifyDiagnosticFile;
    using diag::DiagnosticFile;
    using diag::LogStorage;

    REQUIRE(std::wstring_view(diag::kDiagnosticDirectory) == L"shared-engine-logs");

    REQUIRE(ClassifyDiagnosticFile(L"single-window-123-0123456789abcdef.log") == DiagnosticFile::Raw);
    REQUIRE(ClassifyDiagnosticFile(L"single-window-perf-92-0123456789abcdef.log") == DiagnosticFile::Raw);
    REQUIRE(ClassifyDiagnosticFile(L"single-window-crash-92-0123456789abcdef.log") == DiagnosticFile::Raw);
    REQUIRE(ClassifyDiagnosticFile(L"single-window-crash-92-0123456789abcdef.dmp") == DiagnosticFile::Raw);
    REQUIRE(ClassifyDiagnosticFile(L"single-window-123-0123456789abcdef.log.cab") == DiagnosticFile::Archive);
    REQUIRE(ClassifyDiagnosticFile(L"single-window-crash-92-0123456789abcdef.dmp.cab") == DiagnosticFile::Archive);

    // Reject non-matching, legacy, temporary, or wrong-extension names.
    REQUIRE(ClassifyDiagnosticFile(L"single-window-host.log") == DiagnosticFile::Unrelated);
    REQUIRE(ClassifyDiagnosticFile(L"single-window-93.log") == DiagnosticFile::Unrelated);
    REQUIRE(ClassifyDiagnosticFile(L"single-window-92-0123456789abcdef.dmp") == DiagnosticFile::Unrelated);
    REQUIRE(ClassifyDiagnosticFile(L"single-window-92-0123456789ABCDEF.log") == DiagnosticFile::Unrelated);
    REQUIRE(ClassifyDiagnosticFile(L"single-window-crash-92-0123456789abcdef.dmp.part") == DiagnosticFile::Unrelated);
    REQUIRE(ClassifyDiagnosticFile(L"shared-engine-92-0123456789abcdef.log") == DiagnosticFile::Unrelated);

    LogStorage storage{};
    REQUIRE(!storage.Warning());
    REQUIRE(storage.Count(DiagnosticFile::Unrelated, 9999999999ull));
    REQUIRE(storage.files == 0u && storage.TotalBytes() == 0u);
    REQUIRE(storage.Count(DiagnosticFile::Raw, LogStorage::kWarningBytes - 1u));
    REQUIRE(!storage.Warning());
    REQUIRE(storage.Count(DiagnosticFile::Archive, 1u));
    REQUIRE(storage.Warning());
    REQUIRE(storage.files == 2u);
    REQUIRE(!storage.Count(DiagnosticFile::Raw, UINT64_MAX));
}

#ifdef _WIN32

constexpr DWORD kTestCrashCode = 0xE0412031u;

std::string ReadFileContents(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    REQUIRE(stream.is_open());
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

int RaiseFixtureCrash() {
    __try {
        RaiseException(0xE0412030u, 0u, 0u, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    RaiseException(kTestCrashCode, EXCEPTION_NONCONTINUABLE, 0u, nullptr);
    return 1;
}

std::wstring g_previous_sentinel_path;

LONG WINAPI PreviousSentinelFilter(EXCEPTION_POINTERS*) noexcept {
    if (!g_previous_sentinel_path.empty()) {
        const HANDLE marker = CreateFileW(
            g_previous_sentinel_path.c_str(),
            GENERIC_WRITE,
            0u,
            nullptr,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (marker != INVALID_HANDLE_VALUE) {
            CloseHandle(marker);
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

int CrashChild(const wchar_t* directory_name) {
    const auto directory = diag::OpenLogDirectory(nullptr, directory_name);
    REQUIRE(!directory.empty());
    g_previous_sentinel_path =
        diag::LogPathInDirectory(directory.c_str(), L"previous-filter-called.marker");
    SetUnhandledExceptionFilter(PreviousSentinelFilter);
    REQUIRE(diag::StartCrashReporting(nullptr, directory.c_str()));
    return RaiseFixtureCrash();
}

int SessionChild() {
    REQUIRE(diag::OpenSessionLog(nullptr, diag::kSessionLogFormat) != INVALID_HANDLE_VALUE);
    return RaiseFixtureCrash();
}

void RunCrashingChild(
    const fs::path& executable,
    const std::wstring& arguments,
    const fs::path& temporary = {}) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    std::wstring command = L"\"" + executable.wstring() + L"\" " + arguments;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    wchar_t previous[MAX_PATH]{};
    DWORD length = 0u;
    if (!temporary.empty()) {
        length = GetEnvironmentVariableW(L"TMP", previous, MAX_PATH);
        REQUIRE(length < MAX_PATH);
        REQUIRE(SetEnvironmentVariableW(L"TMP", temporary.c_str()) != FALSE);
    }
    const BOOL started = CreateProcessW(
        executable.c_str(),
        command.data(),
        nullptr,
        nullptr,
        FALSE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &startup,
        &process);
    if (!temporary.empty()) {
        REQUIRE(SetEnvironmentVariableW(L"TMP", length > 0u ? previous : nullptr) != FALSE);
    }
    REQUIRE(started != FALSE);
    CloseHandle(process.hThread);
    const DWORD wait = WaitForSingleObject(process.hProcess, 12000u);
    if (wait != WAIT_OBJECT_0) {
        TerminateProcess(process.hProcess, 1u);
    }
    DWORD exit_code = 0u;
    REQUIRE(GetExitCodeProcess(process.hProcess, &exit_code) != FALSE);
    CloseHandle(process.hProcess);
    REQUIRE(wait == WAIT_OBJECT_0 && exit_code == kTestCrashCode);
}

std::wstring VerifyCrashReport(const fs::path& directory) {
    constexpr std::wstring_view kPrefix = L"single-window-crash-";
    fs::path report_path;
    fs::path dump_path;
    unsigned files = 0u;
    for (const auto& entry : fs::directory_iterator(directory)) {
        if (entry.path().filename().wstring().compare(0u, kPrefix.size(), kPrefix) != 0) {
            continue;
        }
        ++files;
        if (entry.path().extension() == L".log") {
            report_path = entry.path();
        }
        if (entry.path().extension() == L".dmp") {
            dump_path = entry.path();
        }
    }
    REQUIRE(files == 2u && !report_path.empty() && !dump_path.empty());
    const auto report = ReadFileContents(report_path);
    REQUIRE(report.find("diagnostic_session schema=1") != std::string::npos);
    REQUIRE(report.find("crash_unhandled code=0xe0412031 thread=") != std::string::npos);
    REQUIRE(report.find("crash_frame frame=0 ") != std::string::npos);
    REQUIRE(report.find("crash_frame frame=1 ") != std::string::npos);
    REQUIRE(report.find("crash_minidump=written utc=") != std::string::npos);
    REQUIRE(report.find("e0412030") == std::string::npos);

    auto dump = ReadFileContents(dump_path);
    REQUIRE(dump.size() > sizeof(MINIDUMP_HEADER));
    MINIDUMP_HEADER header{};
    std::memcpy(&header, dump.data(), sizeof(header));
    REQUIRE(header.Signature == MINIDUMP_SIGNATURE);
    REQUIRE((header.Flags & MiniDumpWithFullMemory) == 0u);
    REQUIRE((header.Flags & MiniDumpFilterMemory) != 0u);

    PMINIDUMP_DIRECTORY stream = nullptr;
    PVOID data = nullptr;
    ULONG size = 0u;
    REQUIRE(MiniDumpReadDumpStream(dump.data(), ExceptionStream, &stream, &data, &size) != FALSE);
    REQUIRE(size >= sizeof(MINIDUMP_EXCEPTION_STREAM));
    MINIDUMP_EXCEPTION_STREAM exception{};
    std::memcpy(&exception, data, sizeof(exception));
    REQUIRE(exception.ExceptionRecord.ExceptionCode == kTestCrashCode);
    REQUIRE(report_path.stem() == dump_path.stem());
    REQUIRE(fs::remove(report_path));
    REQUIRE(fs::remove(dump_path));
    return report_path.filename().wstring().substr(kPrefix.size());
}

void TestCrashReport(
    const fs::path& executable,
    const std::wstring& directory_name,
    const fs::path& directory) {
    RunCrashingChild(executable, L"--child " + directory_name);
    REQUIRE(!fs::exists(directory / L"previous-filter-called.marker"));
    VerifyCrashReport(directory);
    REQUIRE(fs::remove(directory));
}

void TestSessionFallback(const fs::path& executable, const fs::path& folder) {
    REQUIRE(fs::create_directory(folder));
    const auto temporary = folder / L"temp";
    REQUIRE(fs::create_directory(temporary));
    const auto child = folder / executable.filename();
    REQUIRE(fs::copy_file(executable, child));
    const auto blocked = folder / diag::kDiagnosticDirectory;
    {
        std::ofstream file(blocked);
        REQUIRE(file.is_open());
    }
    RunCrashingChild(child, L"--session", temporary);

    const auto directory = temporary / diag::kDiagnosticDirectory;
    const auto log_suffix = VerifyCrashReport(directory);
    const auto journal = directory / (L"single-window-" + log_suffix);
    const auto contents = ReadFileContents(journal);
    REQUIRE(contents.find("diagnostic_directory=temporary utc=") != std::string::npos);
    REQUIRE(contents.find("diagnostic_crash=enabled utc=") != std::string::npos);
    REQUIRE(fs::remove(journal));
    for (const auto* path : {&directory, &blocked, &child, &temporary, &folder}) {
        REQUIRE(fs::remove(*path));
    }
}

UINT CALLBACK ExtractOne(PVOID context, UINT notification, UINT_PTR first, UINT_PTR) {
    if (notification != SPFILENOTIFY_FILEINCABINET) {
        return NO_ERROR;
    }
    auto& file = *reinterpret_cast<FILE_IN_CABINET_INFO_W*>(first);
    if (std::wstring_view(file.NameInCabinet) != L"single-window-91-0123456789abcdef.log") {
        return FILEOP_ABORT;
    }
    const auto& target = *static_cast<const fs::path*>(context);
    return wcscpy_s(file.FullTargetName, target.c_str()) == 0 ? FILEOP_DOIT : FILEOP_ABORT;
}

void TestArchive(const fs::path& directory, const fs::path& verification) {
    REQUIRE(fs::create_directory(directory));
    REQUIRE(fs::create_directory(verification));
    const auto finished = directory / L"single-window-91-0123456789abcdef.log";
    const auto archive = directory / L"single-window-91-0123456789abcdef.log.cab";
    const auto active = directory / L"single-window-perf-92-0123456789abcdef.log";
    const auto legacy = directory / L"single-window-93.log";
    const auto copied_archive = verification / archive.filename();
    const auto extracted = verification / L"extracted.log";
    const std::string contents(65536u, 'a');
    for (const auto* path : {&finished, &active, &legacy}) {
        std::ofstream output(*path, std::ios::binary);
        output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        REQUIRE(output.good());
    }
    const HANDLE writer = CreateFileW(
        active.c_str(),
        FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    REQUIRE(writer != INVALID_HANDLE_VALUE);
    diag::ArchiveClosedLogs(directory.c_str());
    REQUIRE(CloseHandle(writer) != FALSE);
    REQUIRE(!fs::exists(finished));
    REQUIRE(fs::file_size(archive) < contents.size());
    REQUIRE(ReadFileContents(active) == contents);
    REQUIRE(ReadFileContents(legacy) == contents);

    diag::LogStorage usage{};
    REQUIRE(diag::MeasureLogStorage(directory.c_str(), usage));
    REQUIRE(usage.files == 2u);
    REQUIRE(usage.archive_bytes == fs::file_size(archive));
    REQUIRE(usage.raw_bytes == contents.size());

    REQUIRE(fs::copy_file(archive, copied_archive));
    REQUIRE(SetupIterateCabinetW(
                copied_archive.c_str(), 0u, ExtractOne, const_cast<fs::path*>(&extracted)) != FALSE);
    REQUIRE(ReadFileContents(extracted) == contents);
    for (const auto* path : {&archive, &active, &legacy, &extracted, &copied_archive, &verification}) {
        REQUIRE(fs::remove(*path));
    }
    REQUIRE(fs::remove(directory));
}

void TriggerCaughtDivideByZero() noexcept {
    __try {
        RaiseException(EXCEPTION_INT_DIVIDE_BY_ZERO, 0u, 0u, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void TestVehDiagnostic(const fs::path& folder) {
    REQUIRE(fs::create_directory(folder));
    const auto log_path = folder / L"veh.log";
    const HANDLE log = CreateFileW(
        log_path.c_str(),
        FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    REQUIRE(log != INVALID_HANDLE_VALUE);
    REQUIRE(diag::InstallVehCrashDiagnostic(log));
    TriggerCaughtDivideByZero();
    diag::RemoveVehCrashDiagnostic();
    FlushFileBuffers(log);
    CloseHandle(log);

    const auto text = ReadFileContents(log_path);
    REQUIRE(text.find("exception_native=code=0xc0000094 ") != std::string::npos);
    REQUIRE(fs::remove(log_path));
    REQUIRE(fs::remove(folder));
}

#endif  // _WIN32

}  // namespace

int wmain(int argc, wchar_t** argv) {
#ifdef _WIN32
    if (argc == 3 && std::wstring_view(argv[1]) == L"--child") {
        return CrashChild(argv[2]);
    }
    if (argc == 2 && std::wstring_view(argv[1]) == L"--session") {
        return SessionChild();
    }
    REQUIRE(argc == 1);
    TestLogStorageClassification();

    wchar_t executable[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, executable, MAX_PATH);
    REQUIRE(length > 0u && length < MAX_PATH);
    const auto parent = fs::path(executable).parent_path();
    const auto suffix =
        std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());

    TestVehDiagnostic(parent / (L"veh-" + suffix));

    const auto long_root_name = L"long-fixture-" + suffix + std::wstring(55u, L'x');
    const fs::path long_root(diag::LogPathInDirectory(parent.native(), long_root_name));
    REQUIRE(fs::create_directory(long_root));

    const auto crash_directory = long_root_name + L"\\crash-" + std::wstring(195u, L'x');
    const fs::path crash_path(diag::LogPathInDirectory(parent.native(), crash_directory));
    REQUIRE(crash_path.native().size() > MAX_PATH);
    TestCrashReport(executable, crash_directory, crash_path);

    const fs::path archive_path(
        diag::LogPathInDirectory(long_root.native(), L"archive-\u00e9-" + std::wstring(195u, L'x')));
    REQUIRE(archive_path.native().size() > MAX_PATH);
    TestArchive(archive_path, parent / (L"extract-" + suffix));

    REQUIRE(fs::remove(long_root));
    TestSessionFallback(executable, parent / (L"fallback-" + suffix));
    return 0;
#else
    (void)argc;
    (void)argv;
    TestLogStorageClassification();
    return 0;
#endif
}
