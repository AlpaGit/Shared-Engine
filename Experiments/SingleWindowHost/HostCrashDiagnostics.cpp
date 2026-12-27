#include "Experiments/SingleWindowHost/HostCrashDiagnostics.h"

#ifdef _WIN32

#include <algorithm>
#include <atomic>
#include <bcrypt.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <fcntl.h>
#include <io.h>
#include <iterator>
#include <memory>
#include <new>
#include <psapi.h>
#include <sys/stat.h>
#include <vector>

#include <initguid.h>
#include <devguid.h>
#include <devpkey.h>
#include <setupapi.h>

#include <fci.h>

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4091)
#endif
#include <dbghelp.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace single_window::experiments::host::diagnostics {

namespace {

constexpr std::size_t kMaximumPathCharacters = 32767u;
constexpr std::size_t kMaxRetainedProcessLogs = 10u;
constexpr DWORD kCaptureTimeoutMs = 5000u;
constexpr unsigned kMaximumStackFrames = 64u;
constexpr int kMaxVehLogEntries = 12;

struct LogEntryInfo {
    std::wstring path;
    ULONGLONG last_write_time = 0u;
};

std::wstring ExtendedPath(std::wstring path) {
    if (path.compare(0u, 4u, L"\\\\?\\") != 0 && path.compare(0u, 4u, L"\\\\.\\") != 0) {
        if (path.compare(0u, 2u, L"\\\\") == 0) {
            path.replace(0u, 2u, L"\\\\?\\UNC\\");
        } else if (path.size() >= 3u && path[1] == L':' && path[2] == L'\\') {
            path.insert(0u, L"\\\\?\\");
        }
    }
    if (path.size() >= kMaximumPathCharacters) {
        return {};
    }
    return path;
}

void PruneOldProcessLogs(
    std::wstring_view directory,
    const wchar_t* filename_format,
    std::wstring_view active_path) noexcept {
    if (filename_format == nullptr || directory.empty()) {
        return;
    }
    try {
        const std::wstring_view fmt(filename_format);
        const auto percent_pos = fmt.find(L'%');
        if (percent_pos == std::wstring_view::npos || percent_pos == 0u) {
            return;
        }
        const auto dot_pos = fmt.rfind(L'.');
        const std::wstring_view prefix = fmt.substr(0u, percent_pos);
        const std::wstring_view suffix = (dot_pos != std::wstring_view::npos && dot_pos > percent_pos)
            ? fmt.substr(dot_pos)
            : std::wstring_view{};
        std::wstring pattern_name(prefix);
        pattern_name += L'*';
        pattern_name += suffix;
        const std::wstring pattern = LogPathInDirectory(directory, pattern_name);
        if (pattern.empty()) {
            return;
        }

        const auto active_sep = active_path.find_last_of(L'\\');
        const std::wstring active_name(
            active_sep == std::wstring_view::npos ? active_path : active_path.substr(active_sep + 1u));

        WIN32_FIND_DATAW data{};
        HANDLE find = FindFirstFileW(pattern.c_str(), &data);
        if (find == INVALID_HANDLE_VALUE) {
            return;
        }

        std::vector<LogEntryInfo> others;
        do {
            if ((data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
                continue;
            }
            const std::wstring_view name(data.cFileName);
            if (name.size() < prefix.size() + suffix.size()) {
                continue;
            }
            if (_wcsnicmp(data.cFileName, prefix.data(), prefix.size()) != 0) {
                continue;
            }
            if (!suffix.empty() &&
                _wcsicmp(data.cFileName + name.size() - suffix.size(), suffix.data()) != 0) {
                continue;
            }
            if (_wcsicmp(data.cFileName, active_name.c_str()) == 0) {
                continue;
            }
            auto full_path = LogPathInDirectory(directory, name);
            if (full_path.empty()) {
                continue;
            }
            const ULONGLONG write_time =
                (static_cast<ULONGLONG>(data.ftLastWriteTime.dwHighDateTime) << 32) |
                data.ftLastWriteTime.dwLowDateTime;
            others.push_back({std::move(full_path), write_time});
        } while (FindNextFileW(find, &data));
        FindClose(find);

        const std::size_t keep_others = kMaxRetainedProcessLogs > 0u ? kMaxRetainedProcessLogs - 1u : 0u;
        if (others.size() <= keep_others) {
            return;
        }
        std::sort(others.begin(), others.end(), [](const LogEntryInfo& a, const LogEntryInfo& b) {
            return a.last_write_time > b.last_write_time;
        });
        for (std::size_t i = keep_others; i < others.size(); ++i) {
            DeleteFileW(others[i].path.c_str());
        }
    } catch (...) {
    }
}

std::size_t FormatEnding(char (&ending)[48], bool timestamp) noexcept {
    if (timestamp) {
        SYSTEMTIME now{};
        GetSystemTime(&now);
        _snprintf_s(
            ending,
            sizeof(ending),
            _TRUNCATE,
            " utc=%04u-%02u-%02uT%02u:%02u:%02u.%03uZ\r\n",
            static_cast<unsigned>(now.wYear),
            static_cast<unsigned>(now.wMonth),
            static_cast<unsigned>(now.wDay),
            static_cast<unsigned>(now.wHour),
            static_cast<unsigned>(now.wMinute),
            static_cast<unsigned>(now.wSecond),
            static_cast<unsigned>(now.wMilliseconds));
    } else {
        std::memcpy(ending, "\r\n", 3u);
    }
    return std::strlen(ending);
}

struct DiagnosticHeader {
    char text[16 * 1024]{};
    DWORD size = 0u;

    template <typename... Args>
    void Append(const char* format, Args... args) noexcept {
        const int length = _snprintf_s(text + size, sizeof(text) - size, _TRUNCATE, format, args...);
        if (length > 0) {
            size += static_cast<DWORD>(length);
        }
    }
};

INIT_ONCE g_header_once = INIT_ONCE_STATIC_INIT;
DiagnosticHeader g_header{};

template <std::size_t Size>
void CopyLabel(const wchar_t* value, char (&output)[Size]) noexcept {
    if (value == nullptr || *value == L'\0' ||
        WideCharToMultiByte(
            CP_UTF8,
            WC_ERR_INVALID_CHARS,
            value,
            -1,
            output,
            static_cast<int>(Size),
            nullptr,
            nullptr) == 0) {
        strcpy_s(output, "unknown");
        return;
    }
    for (char* character = output; *character != '\0'; ++character) {
        const auto byte = static_cast<unsigned char>(*character);
        if (byte < 0x20u || byte == 0x7Fu) {
            *character = ' ';
        } else if (*character == '"') {
            *character = '\'';
        }
    }
}

template <std::size_t Size>
void ReadRegistryLabel(const wchar_t* key, const wchar_t* name, wchar_t (&output)[Size]) noexcept {
    DWORD bytes = sizeof(output);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ, nullptr, output, &bytes) != ERROR_SUCCESS) {
        output[0] = L'\0';
    }
}

void ReadModuleFingerprint(HMODULE module, char (&hex)[65]) noexcept {
    strcpy_s(hex, "unknown");
    const auto path = LogModulePath(module);
    if (path.empty()) {
        return;
    }

    const HANDLE file = CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }
    LARGE_INTEGER size{};
    HANDLE mapping = nullptr;
    if (GetFileSizeEx(file, &size) != FALSE && size.QuadPart > 0 && size.QuadPart <= MAXDWORD) {
        mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0u, 0u, nullptr);
    }
    CloseHandle(file);
    if (mapping == nullptr) {
        return;
    }

    void* bytes = MapViewOfFile(mapping, FILE_MAP_READ, 0u, 0u, 0u);
    CloseHandle(mapping);
    if (bytes == nullptr) {
        return;
    }

    UCHAR digest[32]{};
    const NTSTATUS status = BCryptHash(
        BCRYPT_SHA256_ALG_HANDLE,
        nullptr,
        0u,
        static_cast<PUCHAR>(bytes),
        static_cast<ULONG>(size.QuadPart),
        digest,
        sizeof(digest));
    UnmapViewOfFile(bytes);
    if (status < 0) {
        return;
    }

    constexpr char kDigits[] = "0123456789abcdef";
    for (std::size_t i = 0u; i < sizeof(digest); ++i) {
        hex[i * 2u] = kDigits[digest[i] >> 4u];
        hex[i * 2u + 1u] = kDigits[digest[i] & 15u];
    }
    hex[64] = '\0';
}

const char* ArchitectureName(WORD architecture) noexcept {
    switch (architecture) {
        case PROCESSOR_ARCHITECTURE_AMD64: return "x64";
        case PROCESSOR_ARCHITECTURE_ARM64: return "arm64";
        case PROCESSOR_ARCHITECTURE_INTEL: return "x86";
        default: return "unknown";
    }
}

void AppendSystemHeader() noexcept {
    constexpr wchar_t kWindowsKey[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    wchar_t release[64]{};
    wchar_t build[32]{};
    ReadRegistryLabel(kWindowsKey, L"DisplayVersion", release);
    ReadRegistryLabel(kWindowsKey, L"CurrentBuildNumber", build);
    DWORD revision = 0u;
    DWORD bytes = sizeof(revision);
    char revision_text[16] = "unknown";
    if (RegGetValueW(
            HKEY_LOCAL_MACHINE, kWindowsKey, L"UBR", RRF_RT_REG_DWORD, nullptr, &revision, &bytes) == ERROR_SUCCESS) {
        _snprintf_s(revision_text, sizeof(revision_text), _TRUNCATE, "%lu", revision);
    }
    char release_text[192]{};
    char build_text[96]{};
    CopyLabel(release, release_text);
    CopyLabel(build, build_text);
    SYSTEM_INFO system{};
    GetNativeSystemInfo(&system);
    g_header.Append(
        "diagnostic_os name=windows release=\"%s\" build=\"%s\" revision=%s arch=%s\r\n",
        release_text,
        build_text,
        revision_text,
        ArchitectureName(system.wProcessorArchitecture));

    wchar_t processor[160]{};
    char processor_text[480]{};
    ReadRegistryLabel(
        L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString", processor);
    CopyLabel(processor, processor_text);
    g_header.Append(
        "diagnostic_cpu model=\"%s\" logical_processors=%lu\r\n",
        processor_text,
        GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));

    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory) != FALSE) {
        constexpr unsigned long long kBytesPerMiB = 1024ull * 1024ull;
        g_header.Append(
            "diagnostic_ram total_mib=%llu available_mib=%llu\r\n",
            memory.ullTotalPhys / kBytesPerMiB,
            memory.ullAvailPhys / kBytesPerMiB);
    } else {
        g_header.Append("diagnostic_ram status=unavailable\r\n");
    }
}

void AppendGraphicsAdaptersHeader() noexcept {
    const HDEVINFO devices = SetupDiGetClassDevsW(&GUID_DEVCLASS_DISPLAY, nullptr, nullptr, DIGCF_PRESENT);
    if (devices == INVALID_HANDLE_VALUE) {
        g_header.Append("diagnostic_gpu status=unavailable\r\n");
        return;
    }

    DWORD index = 0u;
    for (;; ++index) {
        SP_DEVINFO_DATA device{};
        device.cbSize = sizeof(device);
        if (SetupDiEnumDeviceInfo(devices, index, &device) == FALSE) {
            break;
        }
        wchar_t name[256]{};
        auto* name_bytes = reinterpret_cast<PBYTE>(name);
        if (SetupDiGetDeviceRegistryPropertyW(
                devices, &device, SPDRP_FRIENDLYNAME, nullptr, name_bytes, sizeof(name), nullptr) == FALSE &&
            SetupDiGetDeviceRegistryPropertyW(
                devices, &device, SPDRP_DEVICEDESC, nullptr, name_bytes, sizeof(name), nullptr) == FALSE) {
            name[0] = L'\0';
        }
        name[255] = L'\0';
        wchar_t driver[64]{};
        DEVPROPTYPE type = 0u;
        if (SetupDiGetDevicePropertyW(
                devices,
                &device,
                &DEVPKEY_Device_DriverVersion,
                &type,
                reinterpret_cast<PBYTE>(driver),
                sizeof(driver),
                nullptr,
                0u) == FALSE ||
            type != DEVPROP_TYPE_STRING) {
            driver[0] = L'\0';
        }
        driver[63] = L'\0';
        char name_text[768]{};
        char driver_text[192]{};
        CopyLabel(name, name_text);
        CopyLabel(driver, driver_text);
        g_header.Append(
            "diagnostic_gpu index=%lu name=\"%s\" driver=\"%s\"\r\n",
            index,
            name_text,
            driver_text);
    }
    SetupDiDestroyDeviceInfoList(devices);
    if (index == 0u) {
        g_header.Append("diagnostic_gpu status=unavailable\r\n");
    }
}

BOOL CALLBACK CollectSessionHeader(PINIT_ONCE, PVOID parameter, PVOID*) noexcept {
    SYSTEMTIME start{};
    FILETIME creation{}, exit_time{}, kernel{}, user{};
    if (GetProcessTimes(GetCurrentProcess(), &creation, &exit_time, &kernel, &user) == FALSE ||
        FileTimeToSystemTime(&creation, &start) == FALSE) {
        GetSystemTime(&start);
    }
    char fingerprint[65]{};
    ReadModuleFingerprint(static_cast<HMODULE>(parameter), fingerprint);
    g_header.Append(
        "diagnostic_session schema=1 started_utc=%04u-%02u-%02uT%02u:%02u:%02u.%03uZ pid=%lu dll_sha256=%s\r\n",
        static_cast<unsigned>(start.wYear),
        static_cast<unsigned>(start.wMonth),
        static_cast<unsigned>(start.wDay),
        static_cast<unsigned>(start.wHour),
        static_cast<unsigned>(start.wMinute),
        static_cast<unsigned>(start.wSecond),
        static_cast<unsigned>(start.wMilliseconds),
        GetCurrentProcessId(),
        fingerprint);
    AppendSystemHeader();
    AppendGraphicsAdaptersHeader();
    return TRUE;
}

struct ReportPaths {
    std::wstring report;
    std::wstring dump;
    std::wstring temporary_dump;
};

struct CrashReporter {
    HMODULE module = nullptr;
    HANDLE request = nullptr;
    HANDLE complete = nullptr;
    std::atomic<bool> enabled{false};
    decltype(&MiniDumpWriteDump) write_dump = nullptr;
    const ReportPaths* paths = nullptr;
    std::atomic<DWORD> thread_id{0u};
    CONTEXT context{};
    EXCEPTION_RECORD exception{};
};

struct CrashStartParameters {
    HMODULE module = nullptr;
    const wchar_t* directory = nullptr;
};

CrashReporter g_reporter{};
INIT_ONCE g_crash_init_once = INIT_ONCE_STATIC_INIT;

bool UnwindFrame(CONTEXT& context) noexcept {
#if defined(_M_X64)
    const DWORD64 prior_stack = context.Rsp;
    __try {
        DWORD64 image_base = 0u;
        if (auto* function = RtlLookupFunctionEntry(context.Rip, &image_base, nullptr)) {
            PVOID handler_data = nullptr;
            DWORD64 establisher_frame = 0u;
            RtlVirtualUnwind(
                UNW_FLAG_NHANDLER,
                image_base,
                context.Rip,
                function,
                &context,
                &handler_data,
                &establisher_frame,
                nullptr);
        } else {
            DWORD64 return_address = 0u;
            SIZE_T read = 0u;
            if (ReadProcessMemory(
                    GetCurrentProcess(),
                    reinterpret_cast<LPCVOID>(context.Rsp),
                    &return_address,
                    sizeof(return_address),
                    &read) == FALSE ||
                read != sizeof(return_address)) {
                return false;
            }
            context.Rip = return_address;
            context.Rsp += sizeof(return_address);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return context.Rip != 0u && context.Rsp > prior_stack;
#else
    (void)context;
    return false;
#endif
}

void WriteCrashStack(HANDLE report, const CONTEXT& captured) noexcept {
#if defined(_M_X64)
    CONTEXT frame = captured;
    for (unsigned index = 0u; index < kMaximumStackFrames && frame.Rip != 0u; ++index) {
        MEMORY_BASIC_INFORMATION memory{};
        char module_name[256] = "unknown";
        DWORD64 relative = frame.Rip;
        if (VirtualQuery(reinterpret_cast<LPCVOID>(frame.Rip), &memory, sizeof(memory)) != 0u &&
            memory.AllocationBase != nullptr) {
            relative -= reinterpret_cast<DWORD64>(memory.AllocationBase);
            wchar_t path[MAX_PATH]{};
            const DWORD length =
                GetModuleFileNameW(static_cast<HMODULE>(memory.AllocationBase), path, MAX_PATH);
            if (length > 0u && length < MAX_PATH) {
                const wchar_t* separator = std::wcsrchr(path, L'\\');
                if (WideCharToMultiByte(
                        CP_UTF8,
                        WC_ERR_INVALID_CHARS,
                        separator ? separator + 1 : path,
                        -1,
                        module_name,
                        static_cast<int>(sizeof(module_name)),
                        nullptr,
                        nullptr) == 0) {
                    strcpy_s(module_name, "unknown");
                }
            }
        }
        char line[384]{};
        _snprintf_s(
            line,
            sizeof(line),
            _TRUNCATE,
            "crash_frame frame=%u module=\"%s\" rva=0x%llx pc=0x%llx",
            index,
            module_name,
            static_cast<unsigned long long>(relative),
            static_cast<unsigned long long>(frame.Rip));
        WriteLogLine(report, line, true);
        if (!UnwindFrame(frame)) {
            break;
        }
    }
#else
    (void)report;
    (void)captured;
#endif
}

bool WriteCrashMinidump(DWORD thread_id) noexcept {
    const auto& paths = *g_reporter.paths;
    const HANDLE file = CreateFileW(
        paths.temporary_dump.c_str(),
        GENERIC_WRITE,
        0u,
        nullptr,
        CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    EXCEPTION_POINTERS exception{&g_reporter.exception, &g_reporter.context};
    MINIDUMP_EXCEPTION_INFORMATION information{thread_id, &exception, FALSE};
    constexpr auto kDumpType = static_cast<MINIDUMP_TYPE>(
        MiniDumpWithThreadInfo |
        MiniDumpFilterMemory |
        MiniDumpFilterModulePaths |
        MiniDumpWithoutOptionalData);
    const bool saved = g_reporter.write_dump(
                           GetCurrentProcess(),
                           GetCurrentProcessId(),
                           file,
                           kDumpType,
                           &information,
                           nullptr,
                           nullptr) != FALSE &&
                       FlushFileBuffers(file) != FALSE;
    CloseHandle(file);
    if (saved &&
        MoveFileExW(paths.temporary_dump.c_str(), paths.dump.c_str(), MOVEFILE_WRITE_THROUGH) != FALSE) {
        return true;
    }
    DeleteFileW(paths.temporary_dump.c_str());
    return false;
}

DWORD WINAPI CrashReportWorker(void*) noexcept {
    if (WaitForSingleObject(g_reporter.request, INFINITE) != WAIT_OBJECT_0) {
        return 0u;
    }
    const DWORD thread_id = g_reporter.thread_id.load(std::memory_order_acquire);
    const HANDLE report = CreateFileW(
        g_reporter.paths->report.c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ,
        nullptr,
        CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (report != INVALID_HANDLE_VALUE) {
        WriteDiagnosticHeader(report, g_reporter.module);
        char event[128]{};
        _snprintf_s(
            event,
            sizeof(event),
            _TRUNCATE,
            "crash_unhandled code=0x%08lx thread=%lu",
            g_reporter.exception.ExceptionCode,
            thread_id);
        WriteLogLine(report, event, true);
        WriteCrashStack(report, g_reporter.context);
        FlushFileBuffers(report);
    }
    const bool dumped = WriteCrashMinidump(thread_id);
    if (report != INVALID_HANDLE_VALUE) {
        WriteLogLine(report, dumped ? "crash_minidump=written" : "crash_minidump=unavailable", true);
        FlushFileBuffers(report);
        CloseHandle(report);
    }
    SetEvent(g_reporter.complete);
    return 0u;
}

LONG WINAPI ReportUnhandledException(EXCEPTION_POINTERS* info) noexcept {
    const DWORD exit_code = (info != nullptr && info->ExceptionRecord != nullptr)
        ? info->ExceptionRecord->ExceptionCode
        : static_cast<DWORD>(ERROR_UNHANDLED_EXCEPTION);
    if (info != nullptr && info->ExceptionRecord != nullptr && info->ContextRecord != nullptr) {
        const DWORD thread_id = GetCurrentThreadId();
        DWORD expected = 0u;
        if (g_reporter.thread_id.compare_exchange_strong(expected, thread_id, std::memory_order_acq_rel)) {
            g_reporter.exception = *info->ExceptionRecord;
            g_reporter.exception.ExceptionRecord = nullptr;
            g_reporter.context = *info->ContextRecord;
            SetEvent(g_reporter.request);
        } else if (expected == thread_id) {
            TerminateProcess(GetCurrentProcess(), exit_code);
            return EXCEPTION_EXECUTE_HANDLER;
        }
        WaitForSingleObject(g_reporter.complete, kCaptureTimeoutMs);
    }
    // After flushing the local diagnostic, exit with the original exception code so
    // neither WER nor Unity/Sentry external crash reporters run.
    TerminateProcess(GetCurrentProcess(), exit_code);
    return EXCEPTION_EXECUTE_HANDLER;
}

BOOL CALLBACK InitializeCrashReporter(PINIT_ONCE, PVOID parameter, PVOID*) noexcept {
    const auto& start = *static_cast<const CrashStartParameters*>(parameter);
    std::unique_ptr<ReportPaths> paths(new (std::nothrow) ReportPaths{
        FormatProcessLogPath(start.directory, kCrashLogFormat),
        FormatProcessLogPath(start.directory, kCrashDumpFormat),
        FormatProcessLogPath(start.directory, kCrashTempDumpFormat),
    });
    if (!paths || paths->report.empty() || paths->dump.empty() || paths->temporary_dump.empty()) {
        return FALSE;
    }

    const HMODULE dbghelp = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (dbghelp == nullptr) {
        return FALSE;
    }
    const FARPROC writer = GetProcAddress(dbghelp, "MiniDumpWriteDump");
    static_assert(sizeof(writer) == sizeof(g_reporter.write_dump));
    std::memcpy(&g_reporter.write_dump, &writer, sizeof(writer));
    if (g_reporter.write_dump == nullptr) {
        FreeLibrary(dbghelp);
        return FALSE;
    }

    g_reporter.module = start.module;
    g_reporter.request = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_reporter.complete = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE worker = nullptr;
    if (g_reporter.request != nullptr && g_reporter.complete != nullptr) {
        HMODULE pinned = nullptr;
        // The installed process filter and its worker must remain valid until process exit.
        if (start.module == nullptr ||
            GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                reinterpret_cast<LPCWSTR>(&g_reporter),
                &pinned) != FALSE) {
            worker = CreateThread(nullptr, 0u, CrashReportWorker, nullptr, 0u, nullptr);
        }
    }
    if (worker == nullptr) {
        if (g_reporter.request != nullptr) {
            CloseHandle(g_reporter.request);
            g_reporter.request = nullptr;
        }
        if (g_reporter.complete != nullptr) {
            CloseHandle(g_reporter.complete);
            g_reporter.complete = nullptr;
        }
        FreeLibrary(dbghelp);
        return FALSE;
    }
    g_reporter.paths = paths.release();
    CloseHandle(worker);
    ULONG stack_reserve = 64u * 1024u;
    SetThreadStackGuarantee(&stack_reserve);
    SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetUnhandledExceptionFilter(ReportUnhandledException);
    g_reporter.enabled.store(true, std::memory_order_release);
    return TRUE;
}

std::atomic<PVOID> g_veh_handle{nullptr};
std::atomic<HANDLE> g_veh_log_handle{INVALID_HANDLE_VALUE};
std::atomic<int> g_veh_log_count{0};

LONG CALLBACK VehCrashDiagnostic(PEXCEPTION_POINTERS info) {
    if (info == nullptr || info->ExceptionRecord == nullptr) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    // Avoid extra stack use and the loader lock on stack overflow.
    if (code != EXCEPTION_ACCESS_VIOLATION &&
        code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (g_veh_log_count.fetch_add(1, std::memory_order_relaxed) >= kMaxVehLogEntries) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    const HANDLE log = g_veh_log_handle.load(std::memory_order_acquire);
    if (log == INVALID_HANDLE_VALUE) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    const auto rip = reinterpret_cast<std::uintptr_t>(info->ExceptionRecord->ExceptionAddress);
    char mod_name[128] = "?";
    std::uintptr_t rva = 0u;
    // Query the kernel for the UTF-16 module path without taking the loader lock.
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(rip), &mbi, sizeof(mbi)) != 0u &&
        mbi.Type == MEM_IMAGE &&
        mbi.AllocationBase != nullptr) {
        rva = rip - reinterpret_cast<std::uintptr_t>(mbi.AllocationBase);
        wchar_t full_w[512]{};
        const DWORD len = K32GetMappedFileNameW(
            GetCurrentProcess(), mbi.AllocationBase, full_w, static_cast<DWORD>(std::size(full_w)));
        if (len > 0u && len < std::size(full_w)) {
            full_w[len] = L'\0';
            const wchar_t* base_w = std::wcsrchr(full_w, L'\\');
            const wchar_t* wide_name = base_w ? base_w + 1 : full_w;
            const int utf8_len = WideCharToMultiByte(
                CP_UTF8, 0u, wide_name, -1, mod_name, static_cast<int>(sizeof(mod_name)), nullptr, nullptr);
            if (utf8_len <= 0) {
                mod_name[0] = '?';
                mod_name[1] = '\0';
            }
        }
    }
    const std::uintptr_t fault_addr = info->ExceptionRecord->NumberParameters >= 2u
        ? static_cast<std::uintptr_t>(info->ExceptionRecord->ExceptionInformation[1])
        : 0u;
    const unsigned long rw = info->ExceptionRecord->NumberParameters >= 1u
        ? static_cast<unsigned long>(info->ExceptionRecord->ExceptionInformation[0])
        : 0u;
    char msg[256]{};
    _snprintf_s(
        msg,
        sizeof(msg),
        _TRUNCATE,
        "exception_native=code=0x%08lx mod=%s rva=0x%llx rip=0x%llx rw=%lu addr=0x%llx tid=%lu",
        code,
        mod_name,
        static_cast<unsigned long long>(rva),
        static_cast<unsigned long long>(rip),
        rw,
        static_cast<unsigned long long>(fault_addr),
        GetCurrentThreadId());
    WriteLogLine(log, msg, true);
    return EXCEPTION_CONTINUE_SEARCH;
}

struct CabinetSource {
    const wchar_t* directory = nullptr;
    int file = -1;
    FILETIME last_write{};
    const char* staged_name = nullptr;
};

struct ArchiveTask {
    std::wstring directory;
    HANDLE log = INVALID_HANDLE_VALUE;

    ~ArchiveTask() {
        if (log != INVALID_HANDLE_VALUE) {
            CloseHandle(log);
        }
    }
};

int g_archive_module_anchor = 0;
volatile LONG g_temporary_sequence = 0;

std::wstring CabTempPath(const wchar_t* directory, const char* name) noexcept {
    const std::string_view token(name);
    wchar_t wide_name[CB_MAX_CABINET_NAME]{};
    if (token.size() < 8u || token.size() >= std::size(wide_name) ||
        token.substr(0u, 3u) != "swc" || token.substr(token.size() - 4u) != ".tmp" ||
        token.substr(3u, token.size() - 7u).find_first_not_of("0123456789abcdefABCDEF") !=
            std::string_view::npos) {
        return {};
    }
    for (std::size_t i = 0u; i < token.size(); ++i) {
        wide_name[i] = static_cast<wchar_t>(token[i]);
    }
    return LogPathInDirectory(directory, wide_name);
}

FNFCIALLOC(CabAllocate) { return std::malloc(cb); }
FNFCIFREE(CabFree) { std::free(memory); }
int DIAMONDAPI CabFilePlaced(PCCAB, LPSTR, long, BOOL f_continuation, void*) {
    return f_continuation ? -1 : 0;
}
BOOL DIAMONDAPI CabNext(PCCAB, ULONG, void*) { return FALSE; }
long DIAMONDAPI CabStatus(UINT type_status, ULONG, ULONG cb2, void*) {
    return type_status == statusCabinet ? static_cast<long>(cb2) : 0;
}

BOOL DIAMONDAPI CabTemp(char* name, int capacity, void*) {
    return _snprintf_s(
               name,
               static_cast<std::size_t>(capacity),
               _TRUNCATE,
               "swc%08lx%016llx%08lx.tmp",
               GetCurrentProcessId(),
               static_cast<unsigned long long>(GetTickCount64()),
               static_cast<unsigned long>(InterlockedIncrement(&g_temporary_sequence))) >= 0;
}

FNFCIOPEN(CabOpen) {
    const auto& source = *static_cast<CabinetSource*>(pv);
    const auto path = CabTempPath(source.directory, pszFile);
    if (path.empty()) {
        *err = EINVAL;
        return -1;
    }
    if (source.staged_name != nullptr && std::strcmp(pszFile, source.staged_name) == 0) {
        oflag &= ~_O_EXCL;
    }
    int file = -1;
    *err = _wsopen_s(&file, path.c_str(), oflag | _O_BINARY, _SH_DENYNO, pmode);
    return file;
}

UINT DIAMONDAPI CabRead(INT_PTR hf, void* memory, UINT cb, int* err, void*) {
    const int count = _read(static_cast<int>(hf), memory, cb);
    if (count < 0) {
        *err = errno;
    }
    return static_cast<UINT>(count);
}

UINT DIAMONDAPI CabWrite(INT_PTR hf, void* memory, UINT cb, int* err, void*) {
    const int count = _write(static_cast<int>(hf), memory, cb);
    if (count < 0) {
        *err = errno;
    }
    return static_cast<UINT>(count);
}

int DIAMONDAPI CabClose(INT_PTR hf, int* err, void*) {
    const int result = _close(static_cast<int>(hf));
    if (result < 0) {
        *err = errno;
    }
    return result;
}

long DIAMONDAPI CabSeek(INT_PTR hf, long dist, int seektype, int* err, void*) {
    const long result = _lseek(static_cast<int>(hf), dist, seektype);
    if (result < 0) {
        *err = errno;
    }
    return result;
}

FNFCIDELETE(CabDelete) {
    const auto path = CabTempPath(static_cast<CabinetSource*>(pv)->directory, pszFile);
    if (path.empty()) {
        *err = EINVAL;
        return -1;
    }
    const int result = _wremove(path.c_str());
    if (result < 0) {
        *err = errno;
    }
    return result;
}

INT_PTR DIAMONDAPI CabOpenSource(
    LPSTR, USHORT* pdate, USHORT* ptime, USHORT* pattribs, int* err, void* pv) {
    auto& source = *static_cast<CabinetSource*>(pv);
    *pdate = 0x21u;
    *ptime = 0u;
    FileTimeToDosDateTime(&source.last_write, pdate, ptime);
    *pattribs = _A_ARCH;
    if (_lseek(source.file, 0, SEEK_SET) < 0) {
        *err = errno;
        return -1;
    }
    const int duplicate = _dup(source.file);
    if (duplicate < 0) {
        *err = errno;
    }
    return duplicate;
}

bool CompressToCab(
    CabinetSource& source,
    const wchar_t* original_name,
    const wchar_t* archive_path,
    DWORD original_size) noexcept {
    char name[MAX_PATH]{};
    if (WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS, original_name, -1, name, sizeof(name), nullptr, nullptr) == 0) {
        return false;
    }
    CCAB settings{};
    settings.cb = MAXLONG;
    settings.cbFolderThresh = MAXLONG;
    settings.iCab = 1;
    settings.setID = 1;
    if (CabTemp(settings.szCab, static_cast<int>(sizeof(settings.szCab)), nullptr) == FALSE) {
        return false;
    }
    const auto staged = CabTempPath(source.directory, settings.szCab);
    if (staged.empty()) {
        return false;
    }
    const HANDLE reservation = CreateFileW(
        staged.c_str(), GENERIC_WRITE, 0u, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (reservation == INVALID_HANDLE_VALUE) {
        return false;
    }
    CloseHandle(reservation);
    source.staged_name = settings.szCab;

    ERF errors{};
    const HFCI cabinet = FCICreate(
        &errors,
        CabFilePlaced,
        CabAllocate,
        CabFree,
        CabOpen,
        CabRead,
        CabWrite,
        CabClose,
        CabSeek,
        CabDelete,
        CabTemp,
        &settings,
        &source);
    bool complete = false;
    if (cabinet != nullptr) {
        complete = FCIAddFile(
                       cabinet, name, name, FALSE, CabNext, CabStatus, CabOpenSource, tcompTYPE_MSZIP) != FALSE &&
                   FCIFlushCabinet(cabinet, FALSE, CabNext, CabStatus) != FALSE;
        complete = (FCIDestroy(cabinet) != FALSE) && complete;
    }
    if (complete) {
        const HANDLE staged_file = CreateFileW(
            staged.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (staged_file != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER size{};
            const bool smaller = GetFileSizeEx(staged_file, &size) != FALSE &&
                                 size.QuadPart > 0 &&
                                 static_cast<std::uint64_t>(size.QuadPart) < original_size;
            const bool ready = smaller && (FlushFileBuffers(staged_file) != FALSE);
            CloseHandle(staged_file);
            if (ready && MoveFileExW(staged.c_str(), archive_path, MOVEFILE_WRITE_THROUGH) != FALSE) {
                return true;
            }
        }
    }
    DeleteFileW(staged.c_str());
    return false;
}

void ArchiveOneFile(const wchar_t* directory, const wchar_t* name) noexcept {
    wchar_t archive_name[MAX_PATH]{};
    if (_snwprintf_s(archive_name, MAX_PATH, _TRUNCATE, L"%ls.cab", name) < 0) {
        return;
    }
    const auto original = LogPathInDirectory(directory, name);
    const auto archive = LogPathInDirectory(directory, archive_name);
    if (original.empty() || archive.empty()) {
        return;
    }
    if (GetFileAttributesW(archive.c_str()) != INVALID_FILE_ATTRIBUTES) {
        return;
    }
    // Exclusive open skips logs currently held open by an active process.
    const HANDLE file = CreateFileW(
        original.c_str(),
        GENERIC_READ | DELETE,
        0u,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileInformationByHandle(file, &info) == FALSE ||
        info.nNumberOfLinks != 1u ||
        info.nFileSizeHigh != 0u ||
        info.nFileSizeLow == 0u ||
        info.nFileSizeLow >= MAXLONG ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
        CloseHandle(file);
        return;
    }
    const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(file), _O_RDONLY | _O_BINARY);
    if (fd < 0) {
        CloseHandle(file);
        return;
    }
    CabinetSource source{directory, fd, info.ftLastWriteTime, nullptr};
    if (CompressToCab(source, name, archive.c_str(), info.nFileSizeLow)) {
        FILE_DISPOSITION_INFO layout{TRUE};
        SetFileInformationByHandle(file, FileDispositionInfo, &layout, sizeof(layout));
    }
    _close(fd);
}

DWORD WINAPI ArchiveWorker(void* parameter) noexcept {
    auto* task = static_cast<ArchiveTask*>(parameter);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    ArchiveClosedLogs(task->directory.c_str());
    if (task->log != INVALID_HANDLE_VALUE) {
        LogStorage usage{};
        if (MeasureLogStorage(task->directory.c_str(), usage)) {
            WriteStorageReport(task->log, usage);
        } else {
            WriteLogLine(task->log, "diagnostic_storage=unavailable", true);
        }
    }
    delete task;
    return 0u;
}

template <class Visitor>
bool VisitDiagnosticFiles(const wchar_t* directory, Visitor visit) noexcept {
    if (directory == nullptr || *directory == L'\0') {
        return false;
    }
    const DWORD attributes = GetFileAttributesW(directory);
    if (attributes == INVALID_FILE_ATTRIBUTES ||
        (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0u ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
        return false;
    }
    const auto pattern = LogPathInDirectory(directory, L"single-window-*");
    if (pattern.empty()) {
        return false;
    }
    WIN32_FIND_DATAW entry{};
    const HANDLE search = FindFirstFileW(pattern.c_str(), &entry);
    if (search == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    }
    do {
        if ((entry.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
            continue;
        }
        const auto type = ClassifyDiagnosticFile(entry.cFileName);
        if (type != DiagnosticFile::Unrelated && !visit(type, entry)) {
            FindClose(search);
            return false;
        }
    } while (FindNextFileW(search, &entry) != FALSE);
    const bool complete = GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(search);
    return complete;
}

INIT_ONCE g_session_once = INIT_ONCE_STATIC_INIT;
std::wstring g_session_log_directory{};
bool g_session_crash_reporting = false;
bool g_session_temporary_fallback = false;
std::atomic<HANDLE> g_session_log_handle{INVALID_HANDLE_VALUE};

struct SessionLogRequest {
    HMODULE module = nullptr;
    const wchar_t* filename_format = nullptr;
    HANDLE file = INVALID_HANDLE_VALUE;
};

BOOL CALLBACK InitializeSessionDiagnosticsOnce(PINIT_ONCE, PVOID parameter, PVOID*) noexcept {
    auto& request = *static_cast<SessionLogRequest*>(parameter);
    auto directory = OpenLogDirectory(request.module, kDiagnosticDirectory);
    request.file = OpenProcessLogInDirectory(directory, request.filename_format);
    if (request.file == INVALID_HANDLE_VALUE) {
        wchar_t temporary[MAX_PATH + 1]{};
        const DWORD length = GetTempPathW(MAX_PATH + 1u, temporary);
        if (length == 0u || length >= MAX_PATH + 1u) {
            return FALSE;
        }
        directory = CreateLogDirectory(temporary, kDiagnosticDirectory);
        request.file = OpenProcessLogInDirectory(directory, request.filename_format);
        if (request.file == INVALID_HANDLE_VALUE) {
            return FALSE;
        }
        g_session_temporary_fallback = true;
    }

    g_session_log_directory.swap(directory);
    WriteDiagnosticHeader(request.file, request.module);
    g_session_crash_reporting = StartCrashReporting(request.module, g_session_log_directory.c_str());
    ScheduleLogArchives(request.module, g_session_log_directory.c_str(), request.file);
    return TRUE;
}

}  // namespace

std::wstring LogModulePath(HMODULE module) noexcept {
    try {
        std::wstring path(MAX_PATH, L'\0');
        for (;;) {
            const DWORD length = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
            if (length == 0u) {
                return {};
            }
            if (length < path.size()) {
                path.resize(length);
                return ExtendedPath(std::move(path));
            }
            if (path.size() == kMaximumPathCharacters) {
                return {};
            }
            const auto grown = path.size() * 2u;
            path.resize(grown < kMaximumPathCharacters ? grown : kMaximumPathCharacters);
        }
    } catch (...) {
        return {};
    }
}

std::wstring LogPathInDirectory(std::wstring_view directory, std::wstring_view name) noexcept {
    if (directory.empty() || name.empty()) {
        return {};
    }
    try {
        std::wstring path(directory);
        if (path.back() != L'\\') {
            path += L'\\';
        }
        path += name;
        return ExtendedPath(std::move(path));
    } catch (...) {
        return {};
    }
}

std::wstring CreateLogDirectory(std::wstring_view parent, std::wstring_view name) noexcept {
    auto path = LogPathInDirectory(parent, name);
    if (path.empty()) {
        return {};
    }
    if (CreateDirectoryW(path.c_str(), nullptr) != FALSE) {
        return path;
    }
    if (GetLastError() != ERROR_ALREADY_EXISTS) {
        return {};
    }
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES ||
        (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0u ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
        return {};
    }
    return path;
}

std::wstring OpenLogDirectory(HMODULE module, const wchar_t* directory_name) noexcept {
    auto path = LogModulePath(module);
    const auto separator = path.find_last_of(L'\\');
    if (separator == std::wstring::npos) {
        return {};
    }
    path.resize(separator + 1u);
    if (directory_name == nullptr || *directory_name == L'\0') {
        return path;
    }
    return CreateLogDirectory(path, directory_name);
}

std::wstring FormatProcessLogPath(std::wstring_view directory, const wchar_t* filename_format) noexcept {
    static const ULONGLONG kStarted = [] {
        FILETIME creation{}, exit_time{}, kernel{}, user{};
        if (GetProcessTimes(GetCurrentProcess(), &creation, &exit_time, &kernel, &user) == FALSE) {
            GetSystemTimeAsFileTime(&creation);
        }
        return (static_cast<ULONGLONG>(creation.dwHighDateTime) << 32) | creation.dwLowDateTime;
    }();
    wchar_t filename[MAX_PATH]{};
    if (_snwprintf_s(filename, MAX_PATH, _TRUNCATE, filename_format, GetCurrentProcessId(), kStarted) < 0) {
        return {};
    }
    return LogPathInDirectory(directory, filename);
}

HANDLE OpenProcessLogInDirectory(std::wstring_view directory, const wchar_t* filename_format) noexcept {
    if (directory.empty()) {
        return INVALID_HANDLE_VALUE;
    }
    const std::wstring dir_path(directory);
    const DWORD dir_attr = GetFileAttributesW(dir_path.c_str());
    if (dir_attr == INVALID_FILE_ATTRIBUTES ||
        (dir_attr & FILE_ATTRIBUTE_DIRECTORY) == 0u ||
        (dir_attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
        return INVALID_HANDLE_VALUE;
    }
    const auto path = FormatProcessLogPath(directory, filename_format);
    if (path.empty()) {
        return INVALID_HANDLE_VALUE;
    }
    const HANDLE handle = CreateFileW(
        path.c_str(),
        FILE_APPEND_DATA | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return INVALID_HANDLE_VALUE;
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileInformationByHandle(handle, &info) == FALSE ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0u ||
        info.nNumberOfLinks != 1u) {
        CloseHandle(handle);
        return INVALID_HANDLE_VALUE;
    }
    PruneOldProcessLogs(directory, filename_format, path);
    return handle;
}

void WriteLogLine(HANDLE log, const char* message, bool timestamp) noexcept {
    if (log == INVALID_HANDLE_VALUE || message == nullptr) {
        return;
    }
    char ending[48]{};
    const auto ending_length = FormatEnding(ending, timestamp);
    const std::size_t length = std::strlen(message);
    char line[1024]{};
    DWORD written = 0u;
    if (length <= sizeof(line) - ending_length) {
        std::memcpy(line, message, length);
        std::memcpy(line + length, ending, ending_length);
        WriteFile(log, line, static_cast<DWORD>(length + ending_length), &written, nullptr);
    } else if (length <= MAXDWORD &&
               WriteFile(log, message, static_cast<DWORD>(length), &written, nullptr) != FALSE) {
        WriteFile(log, ending, static_cast<DWORD>(ending_length), &written, nullptr);
    }
}

void WriteDiagnosticHeader(HANDLE log, HMODULE module) noexcept {
    if (log == INVALID_HANDLE_VALUE) {
        return;
    }
    if (InitOnceExecuteOnce(&g_header_once, CollectSessionHeader, module, nullptr) != FALSE &&
        g_header.size > 0u) {
        DWORD written = 0u;
        WriteFile(log, g_header.text, g_header.size, &written, nullptr);
    }
}

bool StartCrashReporting(HMODULE module, const wchar_t* directory) noexcept {
    CrashStartParameters parameters{module, directory};
    return InitOnceExecuteOnce(&g_crash_init_once, InitializeCrashReporter, &parameters, nullptr) != FALSE;
}

void RefreshCrashFilter() noexcept {
    if (!g_reporter.enabled.load(std::memory_order_acquire)) {
        return;
    }
    SetUnhandledExceptionFilter(ReportUnhandledException);
}

bool InstallVehCrashDiagnostic(HANDLE log_handle) noexcept {
    g_veh_log_handle.store(log_handle, std::memory_order_release);
    if (g_veh_handle.load(std::memory_order_acquire) != nullptr) {
        return true;
    }
    PVOID handle = AddVectoredExceptionHandler(0u, VehCrashDiagnostic);
    if (handle == nullptr) {
        return false;
    }
    PVOID expected = nullptr;
    if (!g_veh_handle.compare_exchange_strong(expected, handle, std::memory_order_acq_rel)) {
        RemoveVectoredExceptionHandler(handle);
    }
    return true;
}

void RemoveVehCrashDiagnostic() noexcept {
    PVOID handle = g_veh_handle.exchange(nullptr, std::memory_order_acq_rel);
    if (handle != nullptr) {
        RemoveVectoredExceptionHandler(handle);
    }
    g_veh_log_handle.store(INVALID_HANDLE_VALUE, std::memory_order_release);
}

void ArchiveClosedLogs(const wchar_t* directory) noexcept {
    VisitDiagnosticFiles(directory, [directory](DiagnosticFile type, const WIN32_FIND_DATAW& entry) {
        if (type == DiagnosticFile::Raw) {
            ArchiveOneFile(directory, entry.cFileName);
        }
        return true;
    });
}

bool MeasureLogStorage(const wchar_t* directory, LogStorage& result) noexcept {
    LogStorage usage{};
    const bool complete = VisitDiagnosticFiles(
        directory, [&usage](DiagnosticFile type, const WIN32_FIND_DATAW& entry) {
            const auto bytes = (static_cast<std::uint64_t>(entry.nFileSizeHigh) << 32) | entry.nFileSizeLow;
            return usage.Count(type, bytes);
        });
    if (complete) {
        result = usage;
    }
    return complete;
}

void WriteStorageReport(HANDLE log, const LogStorage& usage) noexcept {
    char message[256]{};
    _snprintf_s(
        message,
        sizeof(message),
        _TRUNCATE,
        "diagnostic_storage=%s files=%llu total_bytes=%llu archive_bytes=%llu raw_bytes=%llu warning_bytes=%llu",
        usage.Warning() ? "warning" : "ok",
        static_cast<unsigned long long>(usage.files),
        static_cast<unsigned long long>(usage.TotalBytes()),
        static_cast<unsigned long long>(usage.archive_bytes),
        static_cast<unsigned long long>(usage.raw_bytes),
        static_cast<unsigned long long>(LogStorage::kWarningBytes));
    WriteLogLine(log, message, true);
}

void ScheduleLogArchives(HMODULE module, const wchar_t* directory, HANDLE log) noexcept {
    if (directory == nullptr || *directory == L'\0') {
        return;
    }
    ArchiveTask* task = nullptr;
    try {
        task = new (std::nothrow) ArchiveTask{directory, INVALID_HANDLE_VALUE};
    } catch (...) {
        return;
    }
    if (task == nullptr) {
        return;
    }
    HANDLE duplicate = INVALID_HANDLE_VALUE;
    if (log != nullptr && log != INVALID_HANDLE_VALUE &&
        DuplicateHandle(
            GetCurrentProcess(), log, GetCurrentProcess(), &duplicate, 0u, FALSE, DUPLICATE_SAME_ACCESS) != FALSE) {
        task->log = duplicate;
    }
    HMODULE pinned = nullptr;
    if (module == nullptr ||
        GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&g_archive_module_anchor),
            &pinned) != FALSE) {
        if (const HANDLE thread = CreateThread(nullptr, 0u, ArchiveWorker, task, 0u, nullptr)) {
            CloseHandle(thread);
            return;
        }
    }
    delete task;
}

HANDLE OpenSessionLog(HMODULE module, const wchar_t* filename_format) noexcept {
    SessionLogRequest request{module, filename_format, INVALID_HANDLE_VALUE};
    if (InitOnceExecuteOnce(&g_session_once, InitializeSessionDiagnosticsOnce, &request, nullptr) == FALSE) {
        return INVALID_HANDLE_VALUE;
    }
    HANDLE log = request.file;
    if (log == INVALID_HANDLE_VALUE) {
        log = OpenProcessLogInDirectory(g_session_log_directory, filename_format);
        if (log == INVALID_HANDLE_VALUE) {
            return log;
        }
        WriteDiagnosticHeader(log, module);
    }
    WriteLogLine(
        log,
        g_session_temporary_fallback ? "diagnostic_directory=temporary" : "diagnostic_directory=installation",
        true);
    WriteLogLine(
        log,
        g_session_crash_reporting ? "diagnostic_crash=enabled" : "diagnostic_crash=unavailable",
        true);
    return log;
}

SessionDiagnosticsResult StartSessionDiagnostics(HMODULE module) noexcept {
    SessionDiagnosticsResult res{};
    HANDLE existing = g_session_log_handle.load(std::memory_order_acquire);
    if (existing == INVALID_HANDLE_VALUE) {
        HANDLE opened = OpenSessionLog(module, kSessionLogFormat);
        if (opened != INVALID_HANDLE_VALUE) {
            HANDLE expected = INVALID_HANDLE_VALUE;
            if (!g_session_log_handle.compare_exchange_strong(
                    expected, opened, std::memory_order_acq_rel)) {
                CloseHandle(opened);
                existing = expected;
            } else {
                existing = opened;
            }
        }
    }
    res.log_opened = (existing != INVALID_HANDLE_VALUE);
    res.crash_reporting_enabled = g_session_crash_reporting;
    res.temporary_fallback = g_session_temporary_fallback;
    if (res.log_opened) {
        res.veh_installed = InstallVehCrashDiagnostic(existing);
    }
    return res;
}

void WriteSessionDiagnosticLine(const char* message, bool timestamp) noexcept {
    const HANDLE log = g_session_log_handle.load(std::memory_order_acquire);
    if (log != INVALID_HANDLE_VALUE && message != nullptr) {
        WriteLogLine(log, message, timestamp);
    }
}

void ShutdownSessionDiagnostics() noexcept {
    RemoveVehCrashDiagnostic();
    const HANDLE log = g_session_log_handle.exchange(INVALID_HANDLE_VALUE, std::memory_order_acq_rel);
    if (log != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(log);
        CloseHandle(log);
    }
}

}  // namespace single_window::experiments::host::diagnostics

#endif  // _WIN32
