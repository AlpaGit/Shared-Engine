#include "session_header.h"
#include "runtime/log_files.h"
#include <bcrypt.h>
#include <initguid.h>
#include <devguid.h>
#include <devpkey.h>
#include <setupapi.h>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace shared_engine::standalone {
namespace {

struct DiagnosticHeader {
    char text[16 * 1024]{};
    DWORD size = 0;

    template <typename... Args>
    void Append(const char* format, Args... args) noexcept {
        const int length = _snprintf_s(text + size, sizeof(text) - size, _TRUNCATE, format, args...);
        if (length > 0) size += static_cast<DWORD>(length);
    }
};

INIT_ONCE headerOnce = INIT_ONCE_STATIC_INIT;
DiagnosticHeader header;

template <std::size_t Size>
void CopyLabel(const wchar_t* value, char (&output)[Size]) noexcept {
    if (!value || !*value
        || !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, -1,
                                output, static_cast<int>(Size), nullptr, nullptr)) {
        strcpy_s(output, "unknown");
        return;
    }
    for (char* character = output; *character; ++character) {
        const auto byte = static_cast<unsigned char>(*character);
        if (byte < 0x20 || byte == 0x7f) {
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
    if (path.empty()) return;

    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size{};
    HANDLE mapping = nullptr;
    if (GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= MAXDWORD) {
        mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    }
    CloseHandle(file);
    if (!mapping) return;

    void* bytes = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    CloseHandle(mapping);
    if (!bytes) return;

    UCHAR digest[32]{};
    const NTSTATUS status = BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, static_cast<PUCHAR>(bytes),
                                       static_cast<ULONG>(size.QuadPart), digest, sizeof(digest));
    UnmapViewOfFile(bytes);
    if (status < 0) return;

    constexpr char digits[] = "0123456789abcdef";
    for (std::size_t i = 0; i < sizeof(digest); ++i) {
        hex[i * 2] = digits[digest[i] >> 4];
        hex[i * 2 + 1] = digits[digest[i] & 15];
    }
    hex[64] = '\0';
}

const char* Architecture(WORD architecture) noexcept {
    switch (architecture) {
    case PROCESSOR_ARCHITECTURE_AMD64: return "x64";
    case PROCESSOR_ARCHITECTURE_ARM64: return "arm64";
    case PROCESSOR_ARCHITECTURE_INTEL: return "x86";
    default: return "unknown";
    }
}

void AppendSystem() noexcept {
    constexpr wchar_t windowsKey[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    wchar_t release[64]{};
    wchar_t build[32]{};
    ReadRegistryLabel(windowsKey, L"DisplayVersion", release);
    ReadRegistryLabel(windowsKey, L"CurrentBuildNumber", build);
    DWORD revision = 0;
    DWORD bytes = sizeof(revision);
    char revisionText[16] = "unknown";
    if (RegGetValueW(HKEY_LOCAL_MACHINE, windowsKey, L"UBR", RRF_RT_REG_DWORD,
                     nullptr, &revision, &bytes) == ERROR_SUCCESS) {
        _snprintf_s(revisionText, sizeof(revisionText), _TRUNCATE, "%lu", revision);
    }
    char releaseText[192]{};
    char buildText[96]{};
    CopyLabel(release, releaseText);
    CopyLabel(build, buildText);
    SYSTEM_INFO system{};
    GetNativeSystemInfo(&system);
    header.Append("diagnostic_os name=windows release=\"%s\" build=\"%s\" revision=%s arch=%s\r\n",
                  releaseText, buildText, revisionText, Architecture(system.wProcessorArchitecture));

    wchar_t processor[160]{};
    char processorText[480]{};
    ReadRegistryLabel(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString", processor);
    CopyLabel(processor, processorText);
    header.Append("diagnostic_cpu model=\"%s\" logical_processors=%lu\r\n",
                  processorText, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));

    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory)) {
        constexpr unsigned long long bytesPerMiB = 1024 * 1024;
        header.Append("diagnostic_ram total_mib=%llu available_mib=%llu\r\n",
                      memory.ullTotalPhys / bytesPerMiB, memory.ullAvailPhys / bytesPerMiB);
    } else {
        header.Append("diagnostic_ram status=unavailable\r\n");
    }
}

void AppendGraphicsAdapters() noexcept {
    const HDEVINFO devices = SetupDiGetClassDevsW(&GUID_DEVCLASS_DISPLAY, nullptr, nullptr, DIGCF_PRESENT);
    if (devices == INVALID_HANDLE_VALUE) {
        header.Append("diagnostic_gpu status=unavailable\r\n");
        return;
    }

    DWORD index = 0;
    for (;; ++index) {
        SP_DEVINFO_DATA device{};
        device.cbSize = sizeof(device);
        if (!SetupDiEnumDeviceInfo(devices, index, &device)) break;
        wchar_t name[256]{};
        auto* nameBytes = reinterpret_cast<PBYTE>(name);
        if (!SetupDiGetDeviceRegistryPropertyW(devices, &device, SPDRP_FRIENDLYNAME, nullptr,
                                               nameBytes, sizeof(name), nullptr)
            && !SetupDiGetDeviceRegistryPropertyW(devices, &device, SPDRP_DEVICEDESC, nullptr,
                                                 nameBytes, sizeof(name), nullptr)) {
            name[0] = L'\0';
        }
        name[255] = L'\0';
        wchar_t driver[64]{};
        DEVPROPTYPE type = 0;
        if (!SetupDiGetDevicePropertyW(devices, &device, &DEVPKEY_Device_DriverVersion, &type,
                                        reinterpret_cast<PBYTE>(driver), sizeof(driver), nullptr, 0)
            || type != DEVPROP_TYPE_STRING) {
            driver[0] = L'\0';
        }
        driver[63] = L'\0';
        char nameText[768]{};
        char driverText[192]{};
        CopyLabel(name, nameText);
        CopyLabel(driver, driverText);
        header.Append("diagnostic_gpu index=%lu name=\"%s\" driver=\"%s\"\r\n", index, nameText, driverText);
    }
    SetupDiDestroyDeviceInfoList(devices);
    if (!index) header.Append("diagnostic_gpu status=unavailable\r\n");
}

BOOL CALLBACK CollectSessionHeader(PINIT_ONCE, PVOID parameter, PVOID*) noexcept {
    SYSTEMTIME start{};
    FILETIME creation{}, exit{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user)
        || !FileTimeToSystemTime(&creation, &start)) {
        GetSystemTime(&start);
    }
    char fingerprint[65]{};
    ReadModuleFingerprint(static_cast<HMODULE>(parameter), fingerprint);
    header.Append("diagnostic_session schema=1 started_utc=%04u-%02u-%02uT%02u:%02u:%02u.%03uZ pid=%lu dll_sha256=%s\r\n",
                  static_cast<unsigned>(start.wYear), static_cast<unsigned>(start.wMonth),
                  static_cast<unsigned>(start.wDay), static_cast<unsigned>(start.wHour),
                  static_cast<unsigned>(start.wMinute), static_cast<unsigned>(start.wSecond),
                  static_cast<unsigned>(start.wMilliseconds), GetCurrentProcessId(), fingerprint);
    AppendSystem();
    AppendGraphicsAdapters();
    return TRUE;
}

} // namespace

void WriteDiagnosticHeader(HANDLE log, HMODULE module) noexcept {
    if (InitOnceExecuteOnce(&headerOnce, CollectSessionHeader, module, nullptr) && header.size) {
        DWORD written = 0;
        WriteFile(log, header.text, header.size, &written, nullptr);
    }
}

} // namespace shared_engine::standalone
