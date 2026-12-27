#include "Runtime/Adapters/Lifecycle/Dofus/ClientSafetyGuards.h"

#include <array>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace single_window::adapters::lifecycle::dofus {

namespace {

bool IsAsciiLetter(wchar_t c) noexcept {
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
}

bool EqualsAsciiIgnoreCase(std::wstring_view a, std::wstring_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0u; i < a.size(); ++i) {
        const wchar_t ca = (a[i] >= L'A' && a[i] <= L'Z')
            ? static_cast<wchar_t>(a[i] + (L'a' - L'A'))
            : a[i];
        const wchar_t cb = (b[i] >= L'A' && b[i] <= L'Z')
            ? static_cast<wchar_t>(b[i] + (L'a' - L'A'))
            : b[i];
        if (ca != cb) {
            return false;
        }
    }
    return true;
}

std::wstring_view ExtractNormalizedFilename(std::wstring_view path) noexcept {
    const auto separator = path.find_last_of(L"/\\");
    auto name = separator == std::wstring_view::npos ? path : path.substr(separator + 1u);
    if (separator == std::wstring_view::npos && name.size() >= 2u &&
        IsAsciiLetter(name[0]) && name[1] == L':') {
        name.remove_prefix(2u);
    }
    // Win32/NTFS accepts alternate data streams (name::$DATA) and strips trailing
    // ASCII spaces and dots on the final path segment.
    const auto stream = name.find(L':');
    if (stream != std::wstring_view::npos) {
        name = name.substr(0u, stream);
    }
    while (!name.empty() && (name.back() == L' ' || name.back() == L'.')) {
        name.remove_suffix(1u);
    }
    return name;
}

bool IsBlockedCrashHelperPath(std::wstring_view path) noexcept {
    while (!path.empty() && (path.front() == L' ' || path.front() == L'\t')) {
        path.remove_prefix(1u);
    }
    while (!path.empty() && (path.back() == L' ' || path.back() == L'\t')) {
        path.remove_suffix(1u);
    }
    if (path.empty()) {
        return false;
    }

    const std::wstring_view name = ExtractNormalizedFilename(path);
    constexpr std::array<std::wstring_view, 3u> kBlockedNames = {
        L"UnityCrashHandler64.exe",
        L"UnityCrashHandler32.exe",
        L"crashpad_handler.exe",
    };
    for (const auto blocked : kBlockedNames) {
        if (EqualsAsciiIgnoreCase(name, blocked)) {
            return true;
        }
    }
    return false;
}

std::wstring_view ExtractFirstCommandToken(std::wstring_view command_line) noexcept {
    while (!command_line.empty() &&
           (command_line.front() == L' ' || command_line.front() == L'\t')) {
        command_line.remove_prefix(1u);
    }
    if (command_line.empty()) {
        return {};
    }
    if (command_line.front() == L'"') {
        command_line.remove_prefix(1u);
        const auto closing = command_line.find(L'"');
        return closing == std::wstring_view::npos
            ? command_line
            : command_line.substr(0u, closing);
    }
    const auto space = command_line.find_first_of(L" \t");
    return space == std::wstring_view::npos
        ? command_line
        : command_line.substr(0u, space);
}

bool MatchesUnquotedExePrefix(std::wstring_view command_line) noexcept {
    while (!command_line.empty() &&
           (command_line.front() == L' ' || command_line.front() == L'\t')) {
        command_line.remove_prefix(1u);
    }
    if (command_line.empty() || command_line.front() == L'"') {
        return false;
    }
    for (std::size_t i = 0u; i + 4u <= command_line.size(); ++i) {
        if (!EqualsAsciiIgnoreCase(command_line.substr(i, 4u), L".exe")) {
            continue;
        }
        const std::size_t end = i + 4u;
        if (end < command_line.size() &&
            command_line[end] != L' ' &&
            command_line[end] != L'\t' &&
            command_line[end] != L':') {
            continue;
        }
        if (IsBlockedCrashHelperPath(command_line.substr(0u, end))) {
            return true;
        }
        // Stop at the first executable boundary so arguments cannot affect the match.
        return false;
    }
    return false;
}

#ifdef _WIN32

template <typename Fn>
bool ResolveExport(HMODULE mod, const char* name, Fn& out) noexcept {
    out = nullptr;
    if (mod == nullptr || name == nullptr) {
        return false;
    }
    FARPROC proc = GetProcAddress(mod, name);
    if (proc == nullptr) {
        return false;
    }
    std::memcpy(&out, &proc, sizeof(out));
    return true;
}

bool IsWritableMethodInfoProtection(DWORD protect) noexcept {
    if ((protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0u) {
        return false;
    }
    const DWORD base = protect & 0xFFu;
    return base == PAGE_READWRITE ||
           base == PAGE_EXECUTE_READWRITE ||
           base == PAGE_WRITECOPY ||
           base == PAGE_EXECUTE_WRITECOPY;
}

bool TryExchangeIl2CppMethodPointer(
    void* method_info,
    std::uintptr_t image_base,
    std::size_t image_size,
    void* replacement) noexcept {
    __try {
        auto* slot = static_cast<PVOID*>(method_info);
        const auto current = reinterpret_cast<std::uintptr_t>(*slot);
        if (current == 0u) {
            return false;
        }
        if (image_base != 0u && image_size != 0u) {
            if (current < image_base || current >= image_base + image_size) {
                return false;
            }
        }
        InterlockedExchangePointer(slot, replacement);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool ReadPeImageBounds(HMODULE mod, std::uintptr_t& out_base, std::size_t& out_size) noexcept {
    out_base = 0u;
    out_size = 0u;
    if (mod == nullptr) {
        return false;
    }
    const auto* base = reinterpret_cast<const std::uint8_t*>(mod);
    __try {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 || dos->e_lfanew > 0x1000) {
            return false;
        }
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE ||
            nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
            return false;
        }
        out_base = reinterpret_cast<std::uintptr_t>(base);
        out_size = nt->OptionalHeader.SizeOfImage;
        return out_size >= 0x1000u;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool ReadPointerInImageBounds(
    const void* slot,
    std::uintptr_t image_base,
    std::size_t image_size,
    void*& out_target) noexcept {
    out_target = nullptr;
    if (slot == nullptr) {
        return false;
    }
    __try {
        void* raw = nullptr;
        std::memcpy(&raw, slot, sizeof(raw));
        const auto addr = reinterpret_cast<std::uintptr_t>(raw);
        if (addr == 0u) {
            return false;
        }
        if (image_base != 0u && image_size != 0u) {
            if (addr < image_base || addr >= image_base + image_size) {
                return false;
            }
        }
        out_target = raw;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void IgnoreSentryVoid0(const void*) noexcept {}
void IgnoreSentryVoid1(void*, const void*) noexcept {}
void IgnoreSentryVoid2(void*, void*, const void*) noexcept {}
bool IgnoreSentryBool2(void*, void*, const void*) noexcept { return false; }

std::atomic<bool> g_sentry_neutralized_once{false};

// FileCheck detour runtime state (lock-free read on every File.Exists call).
std::atomic<void*> g_file_exists_trampoline{nullptr};
std::atomic<Il2CppStringCharsFn> g_file_check_string_chars{nullptr};
std::atomic<Il2CppStringLengthFn> g_file_check_string_length{nullptr};
std::atomic<std::uint64_t> g_file_check_suppressed{0u};
std::atomic<FileCheckGuard*> g_active_file_check_guard{nullptr};

bool DetourFileExists(void* managed_path, const void* method_info) noexcept {
    void* original = g_file_exists_trampoline.load(std::memory_order_acquire);
    if (original == nullptr) {
        return false;
    }
    const auto chars_fn = g_file_check_string_chars.load(std::memory_order_acquire);
    const auto len_fn = g_file_check_string_length.load(std::memory_order_acquire);
    if (managed_path != nullptr && chars_fn != nullptr && len_fn != nullptr) {
        const auto length = len_fn(managed_path);
        const auto* characters = chars_fn(managed_path);
        if (length > 0 && characters != nullptr &&
            IsHiddenProxyFilename({characters, static_cast<std::size_t>(length)})) {
            g_file_check_suppressed.fetch_add(1u, std::memory_order_relaxed);
            return false;
        }
    }
    return reinterpret_cast<bool (*)(void*, const void*)>(original)(managed_path, method_info);
}

// CreateProcessW detour runtime state.
using CreateProcessWFn = BOOL(WINAPI*)(
    LPCWSTR,
    LPWSTR,
    LPSECURITY_ATTRIBUTES,
    LPSECURITY_ATTRIBUTES,
    BOOL,
    DWORD,
    LPVOID,
    LPCWSTR,
    LPSTARTUPINFOW,
    LPPROCESS_INFORMATION);

std::atomic<void*> g_orig_create_process_w{nullptr};
std::atomic<CrashHelperProcessGuard::BlockedCallback> g_on_first_blocked{nullptr};
std::atomic<bool> g_first_blocked_fired{false};
std::atomic<std::uint64_t> g_crash_helper_blocked_count{0u};
std::atomic<CrashHelperProcessGuard*> g_active_crash_helper_guard{nullptr};

BOOL WINAPI DetourCreateProcessW(
    LPCWSTR application_name,
    LPWSTR command_line,
    LPSECURITY_ATTRIBUTES process_attributes,
    LPSECURITY_ATTRIBUTES thread_attributes,
    BOOL inherit_handles,
    DWORD creation_flags,
    LPVOID environment,
    LPCWSTR current_directory,
    LPSTARTUPINFOW startup_info,
    LPPROCESS_INFORMATION process_information) {
    if (ShouldBlockCrashHelperProcess(application_name, command_line)) {
        g_crash_helper_blocked_count.fetch_add(1u, std::memory_order_relaxed);
        if (!g_first_blocked_fired.exchange(true, std::memory_order_acq_rel)) {
            if (const auto cb = g_on_first_blocked.load(std::memory_order_acquire)) {
                cb();
            }
        }
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    void* raw_orig = g_orig_create_process_w.load(std::memory_order_acquire);
    if (raw_orig == nullptr) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return FALSE;
    }
    CreateProcessWFn orig = nullptr;
    std::memcpy(&orig, &raw_orig, sizeof(orig));
    return orig(
        application_name,
        command_line,
        process_attributes,
        thread_attributes,
        inherit_handles,
        creation_flags,
        environment,
        current_directory,
        startup_info,
        process_information);
}

#endif  // _WIN32

}  // namespace

bool IsHiddenProxyFilename(std::wstring_view path) noexcept {
    constexpr std::wstring_view kExpected = L"version.dll";
    return EqualsAsciiIgnoreCase(ExtractNormalizedFilename(path), kExpected);
}

bool EvaluateFileCheckExists(
    void* managed_path,
    const void* original_fn,
    const void* method_info,
    Il2CppStringCharsFn string_chars,
    Il2CppStringLengthFn string_length) noexcept {
    if (managed_path != nullptr && string_chars != nullptr && string_length != nullptr) {
        const auto length = string_length(managed_path);
        const auto* characters = string_chars(managed_path);
        if (length > 0 && characters != nullptr &&
            IsHiddenProxyFilename({characters, static_cast<std::size_t>(length)})) {
            return false;
        }
    }
    if (original_fn == nullptr) {
        return false;
    }
    return reinterpret_cast<bool (*)(void*, const void*)>(original_fn)(managed_path, method_info);
}

bool ShouldBlockCrashHelperProcess(
    const wchar_t* application_name,
    const wchar_t* command_line) noexcept {
    if (application_name != nullptr && *application_name != L'\0' &&
        IsBlockedCrashHelperPath(application_name)) {
        return true;
    }
    if (command_line != nullptr && *command_line != L'\0') {
        const std::wstring_view cmd(command_line);
        if (IsBlockedCrashHelperPath(ExtractFirstCommandToken(cmd))) {
            return true;
        }
        if (MatchesUnquotedExePrefix(cmd)) {
            return true;
        }
    }
    return false;
}

bool NeutralizeIl2CppMethodPointer(
    void* method_info,
    std::uintptr_t image_base,
    std::size_t image_size,
    void* replacement) noexcept {
#ifdef _WIN32
    if (method_info == nullptr || replacement == nullptr) {
        return false;
    }
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(method_info, &mbi, sizeof(mbi)) == 0 ||
        mbi.State != MEM_COMMIT ||
        !IsWritableMethodInfoProtection(mbi.Protect)) {
        return false;
    }
    const auto address = reinterpret_cast<std::uintptr_t>(method_info);
    const auto region_end = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    if (address + sizeof(void*) > region_end) {
        return false;
    }
    return TryExchangeIl2CppMethodPointer(method_info, image_base, image_size, replacement);
#else
    (void)method_info;
    (void)image_base;
    (void)image_size;
    (void)replacement;
    return false;
#endif
}

const char* SentryNeutralizationStatusName(SentryNeutralizationStatus status) noexcept {
    switch (status) {
        case SentryNeutralizationStatus::Neutralized: return "neutralized";
        case SentryNeutralizationStatus::NotFound: return "not_found";
        case SentryNeutralizationStatus::ApiUnavailable: return "api_unavailable";
        case SentryNeutralizationStatus::InvalidPeHeader: return "invalid_pe_header";
        case SentryNeutralizationStatus::Il2CppSymbolMissing: return "il2cpp_symbol_missing";
        case SentryNeutralizationStatus::AlreadyExecuted: return "already_executed";
    }
    return "unknown";
}

SentryNeutralizationResult NeutralizeManagedSentry(void* game_assembly_module) noexcept {
    SentryNeutralizationResult result{};
#ifdef _WIN32
    if (g_sentry_neutralized_once.load(std::memory_order_acquire)) {
        result.status = SentryNeutralizationStatus::AlreadyExecuted;
        result.native_sentry_loaded = GetModuleHandleW(L"sentry.dll") != nullptr;
        return result;
    }
    auto* mod = static_cast<HMODULE>(game_assembly_module);
    if (mod == nullptr) {
        result.status = SentryNeutralizationStatus::ApiUnavailable;
        return result;
    }

    std::uintptr_t image_base = 0u;
    std::size_t image_size = 0u;
    if (!ReadPeImageBounds(mod, image_base, image_size)) {
        result.status = SentryNeutralizationStatus::InvalidPeHeader;
        return result;
    }

    void* (*domain_get)() = nullptr;
    const void** (*domain_get_assemblies)(const void*, std::size_t*) = nullptr;
    const void* (*assembly_get_image)(const void*) = nullptr;
    void* (*class_from_name)(const void*, const char*, const char*) = nullptr;
    const void* (*get_method_by_name)(void*, const char*, int) = nullptr;
    const void* (*get_methods)(void*, void**) = nullptr;
    const char* (*get_method_name)(const void*) = nullptr;
    std::uint32_t (*get_param_count)(const void*) = nullptr;

    if (!ResolveExport(mod, "il2cpp_domain_get", domain_get) ||
        !ResolveExport(mod, "il2cpp_domain_get_assemblies", domain_get_assemblies) ||
        !ResolveExport(mod, "il2cpp_assembly_get_image", assembly_get_image) ||
        !ResolveExport(mod, "il2cpp_class_from_name", class_from_name)) {
        result.status = SentryNeutralizationStatus::ApiUnavailable;
        return result;
    }
    if (!ResolveExport(mod, "il2cpp_class_get_method_from_name", get_method_by_name)) {
        result.status = SentryNeutralizationStatus::Il2CppSymbolMissing;
        return result;
    }
    ResolveExport(mod, "il2cpp_class_get_methods", get_methods);
    ResolveExport(mod, "il2cpp_method_get_name", get_method_name);
    ResolveExport(mod, "il2cpp_method_get_param_count", get_param_count);

    if (g_sentry_neutralized_once.exchange(true, std::memory_order_acq_rel)) {
        result.status = SentryNeutralizationStatus::AlreadyExecuted;
        result.native_sentry_loaded = GetModuleHandleW(L"sentry.dll") != nullptr;
        return result;
    }

    void* domain = domain_get();
    std::size_t assembly_count = 0u;
    const void** assemblies = domain != nullptr ? domain_get_assemblies(domain, &assembly_count) : nullptr;
    auto find_class = [&](const char* ns, const char* name) -> void* {
        if (assemblies == nullptr) {
            return nullptr;
        }
        for (std::size_t i = 0u; i < assembly_count; ++i) {
            const void* image = assembly_get_image(assemblies[i]);
            if (image != nullptr) {
                if (void* klass = class_from_name(image, ns, name)) {
                    return klass;
                }
            }
        }
        return nullptr;
    };

    unsigned neutralized = 0u;
    bool entry_point_neutralized = false;

    // SentryInitialization.Init runs before scene loading and can block the Unity main thread.
    if (void* init_class = find_class("Sentry.Unity", "SentryInitialization")) {
        if (const void* init_method = get_method_by_name(init_class, "Init", 0)) {
            if (NeutralizeIl2CppMethodPointer(
                    const_cast<void*>(init_method),
                    image_base,
                    image_size,
                    reinterpret_cast<void*>(&IgnoreSentryVoid0))) {
                entry_point_neutralized = true;
                ++neutralized;
            }
        }
    }

    if (void* native_class = find_class("Sentry.Unity", "SentryNative")) {
        if (const void* configure = get_method_by_name(native_class, "Configure", 2)) {
            if (NeutralizeIl2CppMethodPointer(
                    const_cast<void*>(configure),
                    image_base,
                    image_size,
                    reinterpret_cast<void*>(&IgnoreSentryVoid2))) {
                ++neutralized;
            }
        }
    }

    if (void* bridge_class = find_class("Sentry.Unity", "SentryNativeBridge")) {
        if (const void* init = get_method_by_name(bridge_class, "Init", 2)) {
            if (NeutralizeIl2CppMethodPointer(
                    const_cast<void*>(init),
                    image_base,
                    image_size,
                    reinterpret_cast<void*>(&IgnoreSentryBool2))) {
                ++neutralized;
            }
        }
    }

    if (void* unity_class = find_class("Sentry.Unity", "SentryUnity");
        unity_class != nullptr && get_methods != nullptr &&
        get_method_name != nullptr && get_param_count != nullptr) {
        void* iter = nullptr;
        while (const void* method = get_methods(unity_class, &iter)) {
            const char* name = get_method_name(method);
            if (name != nullptr && std::strcmp(name, "Init") == 0 && get_param_count(method) == 1u) {
                if (NeutralizeIl2CppMethodPointer(
                        const_cast<void*>(method),
                        image_base,
                        image_size,
                        reinterpret_cast<void*>(&IgnoreSentryVoid1))) {
                    ++neutralized;
                }
            }
        }
    }

    result.status = entry_point_neutralized
        ? SentryNeutralizationStatus::Neutralized
        : SentryNeutralizationStatus::NotFound;
    result.methods_neutralized = neutralized;
    result.native_sentry_loaded = GetModuleHandleW(L"sentry.dll") != nullptr;
    return result;
#else
    (void)game_assembly_module;
    result.status = SentryNeutralizationStatus::ApiUnavailable;
    return result;
#endif
}

FileCheckGuard::~FileCheckGuard() {
    Uninstall();
}

bool FileCheckGuard::Install(void* game_assembly_module) noexcept {
    if (installed_) {
        return true;
    }
#if defined(_WIN32) && defined(_M_X64)
    auto* mod = static_cast<HMODULE>(game_assembly_module);
    if (mod == nullptr) {
        return false;
    }
    std::uintptr_t image_base = 0u;
    std::size_t image_size = 0u;
    if (!ReadPeImageBounds(mod, image_base, image_size)) {
        return false;
    }

    void* (*domain_get)() = nullptr;
    const void** (*domain_get_assemblies)(const void*, std::size_t*) = nullptr;
    const void* (*assembly_get_image)(const void*) = nullptr;
    void* (*class_from_name)(const void*, const char*, const char*) = nullptr;
    const void* (*get_method_by_name)(void*, const char*, int) = nullptr;
    Il2CppStringCharsFn string_chars = nullptr;
    Il2CppStringLengthFn string_length = nullptr;

    if (!ResolveExport(mod, "il2cpp_domain_get", domain_get) ||
        !ResolveExport(mod, "il2cpp_domain_get_assemblies", domain_get_assemblies) ||
        !ResolveExport(mod, "il2cpp_assembly_get_image", assembly_get_image) ||
        !ResolveExport(mod, "il2cpp_class_from_name", class_from_name) ||
        !ResolveExport(mod, "il2cpp_class_get_method_from_name", get_method_by_name) ||
        !ResolveExport(mod, "il2cpp_string_chars", string_chars) ||
        !ResolveExport(mod, "il2cpp_string_length", string_length)) {
        return false;
    }

    void* domain = domain_get();
    std::size_t assembly_count = 0u;
    const void** assemblies = domain != nullptr ? domain_get_assemblies(domain, &assembly_count) : nullptr;
    if (assemblies == nullptr || assembly_count == 0u) {
        return false;
    }

    void* file_class = nullptr;
    for (std::size_t i = 0u; i < assembly_count; ++i) {
        const void* image = assembly_get_image(assemblies[i]);
        if (image != nullptr) {
            if (void* klass = class_from_name(image, "System.IO", "File")) {
                file_class = klass;
                break;
            }
        }
    }
    if (file_class == nullptr) {
        return false;
    }

    const void* exists_method = get_method_by_name(file_class, "Exists", 1);
    void* target_fn = nullptr;
    if (!ReadPointerInImageBounds(exists_method, image_base, image_size, target_fn)) {
        return false;
    }

    FileCheckGuard* expected = nullptr;
    if (!g_active_file_check_guard.compare_exchange_strong(expected, this, std::memory_order_acq_rel)) {
        return false;
    }

    g_file_check_string_chars.store(string_chars, std::memory_order_release);
    g_file_check_string_length.store(string_length, std::memory_order_release);
    g_file_check_suppressed.store(0u, std::memory_order_release);

    if (detour_.Install(
            target_fn,
            reinterpret_cast<void*>(&DetourFileExists),
            &g_file_exists_trampoline) != DetourStatus::Installed ||
        detour_.Trampoline() == nullptr) {
        g_file_exists_trampoline.store(nullptr, std::memory_order_release);
        g_file_check_string_chars.store(nullptr, std::memory_order_release);
        g_file_check_string_length.store(nullptr, std::memory_order_release);
        g_active_file_check_guard.store(nullptr, std::memory_order_release);
        return false;
    }

    installed_ = true;
    return true;
#else
    (void)game_assembly_module;
    return false;
#endif
}

void FileCheckGuard::Uninstall() noexcept {
    if (!installed_) {
        return;
    }
#if defined(_WIN32) && defined(_M_X64)
    detour_.Uninstall();
    g_file_exists_trampoline.store(nullptr, std::memory_order_release);
    g_file_check_string_chars.store(nullptr, std::memory_order_release);
    g_file_check_string_length.store(nullptr, std::memory_order_release);
    g_active_file_check_guard.store(nullptr, std::memory_order_release);
#endif
    installed_ = false;
}

std::uint64_t FileCheckGuard::SuppressedCount() const noexcept {
#ifdef _WIN32
    return g_file_check_suppressed.load(std::memory_order_relaxed);
#else
    return 0u;
#endif
}

CrashHelperProcessGuard::~CrashHelperProcessGuard() {
    Uninstall();
}

bool CrashHelperProcessGuard::Install(BlockedCallback on_first_blocked) noexcept {
    if (installed_) {
        return true;
    }
#if defined(_WIN32) && defined(_M_X64)
    CrashHelperProcessGuard* expected = nullptr;
    if (!g_active_crash_helper_guard.compare_exchange_strong(expected, this, std::memory_order_acq_rel)) {
        return false;
    }

    g_on_first_blocked.store(on_first_blocked, std::memory_order_release);
    g_first_blocked_fired.store(false, std::memory_order_release);
    g_crash_helper_blocked_count.store(0u, std::memory_order_release);

    // Prefer kernelbase.dll!CreateProcessW (kernel32.dll!CreateProcessW forwards into it),
    // catching UnityPlayer.dll and native Sentry callers without touching UnityPlayer.dll.
    const std::array<const wchar_t*, 2u> candidates = {L"kernelbase.dll", L"kernel32.dll"};
    for (const wchar_t* module_name : candidates) {
        HMODULE mod = GetModuleHandleW(module_name);
        if (mod == nullptr) {
            continue;
        }
        FARPROC proc = GetProcAddress(mod, "CreateProcessW");
        if (proc == nullptr) {
            continue;
        }
        void* target = nullptr;
        std::memcpy(&target, &proc, sizeof(target));
        if (detour_.Install(
                target,
                reinterpret_cast<void*>(&DetourCreateProcessW),
                &g_orig_create_process_w) == DetourStatus::Installed &&
            detour_.Trampoline() != nullptr) {
            installed_ = true;
            return true;
        }
        g_orig_create_process_w.store(nullptr, std::memory_order_release);
    }

    g_on_first_blocked.store(nullptr, std::memory_order_release);
    g_active_crash_helper_guard.store(nullptr, std::memory_order_release);
    return false;
#else
    (void)on_first_blocked;
    return false;
#endif
}

void CrashHelperProcessGuard::Uninstall() noexcept {
    if (!installed_) {
        return;
    }
#if defined(_WIN32) && defined(_M_X64)
    detour_.Uninstall();
    g_orig_create_process_w.store(nullptr, std::memory_order_release);
    g_on_first_blocked.store(nullptr, std::memory_order_release);
    g_active_crash_helper_guard.store(nullptr, std::memory_order_release);
#endif
    installed_ = false;
}

std::uint64_t CrashHelperProcessGuard::BlockedCount() const noexcept {
#ifdef _WIN32
    return g_crash_helper_blocked_count.load(std::memory_order_relaxed);
#else
    return 0u;
#endif
}

}  // namespace single_window::adapters::lifecycle::dofus
