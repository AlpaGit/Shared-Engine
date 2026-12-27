#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "Runtime/Adapters/Lifecycle/Dofus/InlineDetour.h"

namespace single_window::adapters::lifecycle::dofus {

// Returns true when a managed path targets the drop-in version.dll proxy
// (accounting for Win32/NTFS case-insensitivity, separators, drive-relative
// prefixes, alternate data streams, and trailing ASCII spaces/dots).
bool IsHiddenProxyFilename(std::wstring_view path) noexcept;

// Evaluates a File.Exists call for FileCheck protection: returns false without
// invoking original_fn when managed_path refers to version.dll, otherwise
// delegates verbatim to original_fn(managed_path, method_info).
using Il2CppStringCharsFn = const wchar_t* (*)(void*);
using Il2CppStringLengthFn = std::int32_t (*)(void*);

bool EvaluateFileCheckExists(
    void* managed_path,
    const void* original_fn,
    const void* method_info,
    Il2CppStringCharsFn string_chars,
    Il2CppStringLengthFn string_length) noexcept;

// Returns true when CreateProcessW targets Unity's or Sentry's out-of-process
// crash helper executables (UnityCrashHandler64.exe, UnityCrashHandler32.exe,
// crashpad_handler.exe) while ignoring those names in unrelated arguments.
bool ShouldBlockCrashHelperProcess(
    const wchar_t* application_name,
    const wchar_t* command_line) noexcept;

// Atomically replaces an IL2CPP MethodInfo's method pointer when its page is
// committed and writable, its current target is non-null, and (when provided)
// the current target falls within [image_base, image_base + image_size).
bool NeutralizeIl2CppMethodPointer(
    void* method_info,
    std::uintptr_t image_base,
    std::size_t image_size,
    void* replacement) noexcept;

enum class SentryNeutralizationStatus : std::uint8_t {
    Neutralized = 0,
    NotFound = 1,
    ApiUnavailable = 2,
    InvalidPeHeader = 3,
    Il2CppSymbolMissing = 4,
    AlreadyExecuted = 5,
};

struct SentryNeutralizationResult {
    SentryNeutralizationStatus status = SentryNeutralizationStatus::NotFound;
    unsigned methods_neutralized = 0u;
    bool native_sentry_loaded = false;
};

const char* SentryNeutralizationStatusName(SentryNeutralizationStatus status) noexcept;

// Neutralizes managed Sentry.Unity initialization entry points right after
// il2cpp_init (before Unity's BeforeSceneLoad phase). Runs at most once for a
// valid PE image; subsequent calls report AlreadyExecuted.
SentryNeutralizationResult NeutralizeManagedSentry(void* game_assembly_module) noexcept;

// Reversible inline detour on System.IO.File.Exists(string) that hides
// version.dll from client integrity checks without touching GameAssembly on disk.
class FileCheckGuard final {
public:
    FileCheckGuard() noexcept = default;
    ~FileCheckGuard();

    FileCheckGuard(const FileCheckGuard&) = delete;
    FileCheckGuard& operator=(const FileCheckGuard&) = delete;

    bool Install(void* game_assembly_module) noexcept;
    void Uninstall() noexcept;

    bool IsInstalled() const noexcept { return installed_; }
    std::uint64_t SuppressedCount() const noexcept;

private:
    InlineDetour detour_{};
    bool installed_ = false;
};

// Reversible inline detour on Win32 CreateProcessW (via kernelbase.dll with
// fallback to kernel32.dll, never touching UnityPlayer.dll) that denies launch
// of out-of-process Unity/Sentry crash helper executables.
class CrashHelperProcessGuard final {
public:
    using BlockedCallback = void (*)() noexcept;

    CrashHelperProcessGuard() noexcept = default;
    ~CrashHelperProcessGuard();

    CrashHelperProcessGuard(const CrashHelperProcessGuard&) = delete;
    CrashHelperProcessGuard& operator=(const CrashHelperProcessGuard&) = delete;

    bool Install(BlockedCallback on_first_blocked = nullptr) noexcept;
    void Uninstall() noexcept;

    bool IsInstalled() const noexcept { return installed_; }
    std::uint64_t BlockedCount() const noexcept;

private:
    InlineDetour detour_{};
    bool installed_ = false;
};

}  // namespace single_window::adapters::lifecycle::dofus
