// Temporary external PoC trial loader (Windows x64 only).
// Completely decoupled from Core, Adapters, and Bootstrap: loads any DLL exporting
// SingleWindowTrialAttachFromJsonFile(const wchar_t*) into an authorized target process
// and passes the external JSON trial parameters file path.
// Designed to be discarded entirely in Ankama's native C# integration.

#include <charconv>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#if defined(_WIN32) && defined(_M_X64)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>

namespace {

std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

bool PathsEqualCaseInsensitive(const std::filesystem::path& a, const std::filesystem::path& b) {
    std::error_code ec_a;
    std::error_code ec_b;
    const auto ca = std::filesystem::weakly_canonical(a, ec_a);
    const auto cb = std::filesystem::weakly_canonical(b, ec_b);
    const std::wstring sa = (ec_a ? a : ca).wstring();
    const std::wstring sb = (ec_b ? b : cb).wstring();
    return _wcsicmp(sa.c_str(), sb.c_str()) == 0;
}

void* WriteRemoteWideString(HANDLE process, const std::wstring& text) {
    const std::size_t byte_len = (text.size() + 1u) * sizeof(wchar_t);
    void* remote_mem = VirtualAllocEx(process, nullptr, byte_len, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (remote_mem == nullptr) {
        return nullptr;
    }
    SIZE_T written = 0;
    if (WriteProcessMemory(process, remote_mem, text.c_str(), byte_len, &written) == 0 ||
        written != byte_len) {
        VirtualFreeEx(process, remote_mem, 0u, MEM_RELEASE);
        return nullptr;
    }
    return remote_mem;
}

std::uintptr_t FindRemoteModuleBase(HANDLE process, const std::filesystem::path& dll_path) {
    DWORD bytes_needed = 0;
    if (EnumProcessModulesEx(process, nullptr, 0, &bytes_needed, LIST_MODULES_64BIT) == 0 ||
        bytes_needed == 0) {
        return 0u;
    }
    std::vector<HMODULE> modules(bytes_needed / sizeof(HMODULE));
    if (EnumProcessModulesEx(
            process, modules.data(), bytes_needed, &bytes_needed, LIST_MODULES_64BIT) == 0) {
        return 0u;
    }
    const std::size_t count = bytes_needed / sizeof(HMODULE);
    wchar_t name_buf[MAX_PATH * 2]{};
    for (std::size_t i = 0; i < count; ++i) {
        const DWORD len = GetModuleFileNameExW(
            process, modules[i], name_buf, static_cast<DWORD>(std::size(name_buf)));
        if (len == 0u) {
            continue;
        }
        if (PathsEqualCaseInsensitive(std::filesystem::path(name_buf), dll_path)) {
            return reinterpret_cast<std::uintptr_t>(modules[i]);
        }
    }
    return 0u;
}

bool ComputeExportRva(const std::filesystem::path& dll_path, const char* export_name, std::uintptr_t& out_rva) {
    // Load without running DllMain or resolving imports solely to measure the export RVA.
    HMODULE local_img = LoadLibraryExW(
        dll_path.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (local_img == nullptr) {
        return false;
    }
    FARPROC proc = GetProcAddress(local_img, export_name);
    if (proc == nullptr) {
        FreeLibrary(local_img);
        return false;
    }
    out_rva = reinterpret_cast<std::uintptr_t>(proc) - reinterpret_cast<std::uintptr_t>(local_img);
    FreeLibrary(local_img);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    DWORD target_pid = 0;
    std::filesystem::path dll_path{};
    std::filesystem::path params_path{};

    for (int i = 1; i < argc; ++i) {
        const std::string arg(argv[i]);
        if (arg == "--pid" && i + 1 < argc) {
            const char* raw_pid = argv[++i];
            unsigned long parsed_pid = 0;
            const auto res = std::from_chars(raw_pid, raw_pid + std::strlen(raw_pid), parsed_pid);
            if (res.ec != std::errc{} || res.ptr != raw_pid + std::strlen(raw_pid) || parsed_pid == 0ul) {
                std::cerr << "FAIL: Invalid --pid value.\n";
                return 2;
            }
            target_pid = static_cast<DWORD>(parsed_pid);
        } else if (arg == "--dll" && i + 1 < argc) {
            dll_path = std::filesystem::path(Utf8ToWide(argv[++i]));
        } else if (arg == "--params" && i + 1 < argc) {
            params_path = std::filesystem::path(Utf8ToWide(argv[++i]));
        } else if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: sw03_external_loader --pid <PID> --dll <trial.dll> --params <params.json>\n";
            return 0;
        }
    }

    if (target_pid == 0u || dll_path.empty() || params_path.empty()) {
        std::cerr << "FAIL: Missing required --pid, --dll, or --params argument.\n";
        return 2;
    }

    std::error_code ec;
    dll_path = std::filesystem::absolute(dll_path, ec);
    params_path = std::filesystem::absolute(params_path, ec);
    if (!std::filesystem::is_regular_file(dll_path)) {
        std::cerr << "FAIL: Trial DLL not found: " << dll_path.string() << "\n";
        return 3;
    }
    if (!std::filesystem::is_regular_file(params_path)) {
        std::cerr << "FAIL: Params JSON not found: " << params_path.string() << "\n";
        return 4;
    }

    std::uintptr_t attach_rva = 0u;
    if (!ComputeExportRva(dll_path, "SingleWindowTrialAttachFromJsonFile", attach_rva)) {
        std::cerr << "FAIL: Trial DLL does not export SingleWindowTrialAttachFromJsonFile.\n";
        return 5;
    }

    HANDLE process = OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION |
            PROCESS_VM_WRITE | PROCESS_VM_READ,
        FALSE,
        target_pid);
    if (process == nullptr) {
        std::cerr << "FAIL: OpenProcess failed for PID " << target_pid
                  << " (Win32 error " << GetLastError() << ").\n";
        return 6;
    }

    BOOL is_wow64 = FALSE;
    if (IsWow64Process(process, &is_wow64) != 0 && is_wow64 != FALSE) {
        CloseHandle(process);
        std::cerr << "FAIL: Target process is 32-bit WOW64; x64 target required.\n";
        return 7;
    }

    // Load the trial DLL into the authorized target process.
    void* remote_dll_str = WriteRemoteWideString(process, dll_path.wstring());
    if (remote_dll_str == nullptr) {
        CloseHandle(process);
        std::cerr << "FAIL: Could not write DLL path into target process.\n";
        return 8;
    }

    HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    auto load_library_w =
        reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(kernel32, "LoadLibraryW"));
    if (load_library_w == nullptr) {
        VirtualFreeEx(process, remote_dll_str, 0u, MEM_RELEASE);
        CloseHandle(process);
        std::cerr << "FAIL: Could not resolve kernel32!LoadLibraryW.\n";
        return 9;
    }

    HANDLE load_thread = CreateRemoteThread(
        process, nullptr, 0u, load_library_w, remote_dll_str, 0u, nullptr);
    if (load_thread == nullptr) {
        const DWORD err = GetLastError();
        VirtualFreeEx(process, remote_dll_str, 0u, MEM_RELEASE);
        CloseHandle(process);
        std::cerr << "FAIL: CreateRemoteThread(LoadLibraryW) failed (Win32 error " << err << ").\n";
        return 10;
    }

    const DWORD load_wait = WaitForSingleObject(load_thread, 15000u);
    DWORD load_exit = 0u;
    GetExitCodeThread(load_thread, &load_exit);
    CloseHandle(load_thread);
    VirtualFreeEx(process, remote_dll_str, 0u, MEM_RELEASE);

    if (load_wait != WAIT_OBJECT_0 || load_exit == 0u) {
        CloseHandle(process);
        std::cerr << "FAIL: Remote LoadLibraryW failed or timed out (wait=" << load_wait
                  << ", exit=" << load_exit << ").\n";
        return 11;
    }

    const std::uintptr_t remote_base = FindRemoteModuleBase(process, dll_path);
    if (remote_base == 0u) {
        CloseHandle(process);
        std::cerr << "FAIL: Could not locate loaded trial DLL base in target process.\n";
        return 12;
    }

    void* remote_params_str = WriteRemoteWideString(process, params_path.wstring());
    if (remote_params_str == nullptr) {
        CloseHandle(process);
        std::cerr << "FAIL: Could not write params JSON path into target process.\n";
        return 13;
    }

    auto remote_attach_fn =
        reinterpret_cast<LPTHREAD_START_ROUTINE>(remote_base + attach_rva);
    HANDLE attach_thread = CreateRemoteThread(
        process, nullptr, 0u, remote_attach_fn, remote_params_str, 0u, nullptr);
    if (attach_thread == nullptr) {
        const DWORD err = GetLastError();
        VirtualFreeEx(process, remote_params_str, 0u, MEM_RELEASE);
        CloseHandle(process);
        std::cerr << "FAIL: CreateRemoteThread(Attach) failed (Win32 error " << err << ").\n";
        return 14;
    }

    const DWORD attach_wait = WaitForSingleObject(attach_thread, 15000u);
    DWORD attach_exit_raw = 0xFFFFFFFFu;
    GetExitCodeThread(attach_thread, &attach_exit_raw);
    CloseHandle(attach_thread);
    VirtualFreeEx(process, remote_params_str, 0u, MEM_RELEASE);
    CloseHandle(process);

    if (attach_wait != WAIT_OBJECT_0) {
        std::cerr << "FAIL: SingleWindowTrialAttachFromJsonFile timed out (wait=" << attach_wait << ").\n";
        return 15;
    }

    const std::int32_t attach_rc = static_cast<std::int32_t>(attach_exit_raw);
    if (attach_rc != 0) {
        std::cerr << "FAIL: SingleWindowTrialAttachFromJsonFile rejected attach with code "
                  << attach_rc << ".\n";
        return 16;
    }

    std::cout << "PASS: Trial DLL attached cleanly to PID " << target_pid
              << " (deferred engine-thread observation active).\n";
    return 0;
}

#else
int main() {
    std::cerr << "sw03_external_loader is supported only on Windows x64.\n";
    return 1;
}
#endif
