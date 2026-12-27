#pragma once

#include <cstdint>
#include <filesystem>

#include "Runtime/Adapters/Lifecycle/Dofus/InlineDetour.h"

namespace single_window::adapters::lifecycle::dofus {

struct Il2CppGcSnapshot {
    int incremental = -1;
    int strict_wbarriers = -1;
    std::int64_t max_time_slice_ns = -1;
    std::int64_t heap_bytes = -1;
    std::int64_t used_bytes = -1;
};

// Confines IL2CPP GC telemetry export lookups to Adapters/Lifecycle/Dofus.
class Il2CppGcProbe {
public:
    void Bind(void* game_assembly_module) noexcept;
    Il2CppGcSnapshot Sample() const noexcept;
    std::int64_t HeapBytes() const noexcept;
    std::int64_t UsedBytes() const noexcept;

private:
    bool (*is_incremental_)() = nullptr;
    bool (*has_strict_wbarriers_)() = nullptr;
    std::int64_t (*get_heap_size_)() = nullptr;
    std::int64_t (*get_used_size_)() = nullptr;
    std::int64_t (*get_max_time_slice_ns_)() = nullptr;
};

struct UnityNativeMemorySnapshot {
    std::int64_t total_used_bytes = -1;
    std::int64_t total_reserved_bytes = -1;
    std::int64_t system_used_bytes = -1;
    std::int64_t gfx_used_bytes = -1;
    std::int64_t texture_bytes = -1;
    std::int64_t texture_count = -1;
    std::int64_t mesh_bytes = -1;
    std::int64_t audio_used_bytes = -1;
    std::int64_t object_count = -1;
    bool available = false;
};

// Reads Unity's public Unity.Profiling.ProfilerRecorder memory counters (zero obfuscated
// symbols, zero UnityPlayer internals) to break down native RSS/Private memory by subsystem.
class UnityProfilerMemoryProbe final {
public:
    UnityProfilerMemoryProbe() = default;
    ~UnityProfilerMemoryProbe();

    UnityProfilerMemoryProbe(const UnityProfilerMemoryProbe&) = delete;
    UnityProfilerMemoryProbe& operator=(const UnityProfilerMemoryProbe&) = delete;

    bool Bind(void* game_assembly_module) noexcept;
    void Release() noexcept;
    UnityNativeMemorySnapshot Sample() const noexcept;
    bool IsAvailable() const noexcept { return bound_; }

private:
    using GetByNameUnmanagedFn = std::uint64_t (*)(
        std::uint16_t category, const char* name, std::int32_t name_len, const void* method_info);
    using CreateRecorderFn = std::uint64_t (*)(
        std::uint64_t stat_handle, std::int32_t max_sample_count, std::int32_t options, const void* method_info);
    using GetValidFn = bool (*)(std::uint64_t recorder_handle, const void* method_info);
    using GetLastValueFn = std::int64_t (*)(std::uint64_t recorder_handle, const void* method_info);
    using ControlFn = void (*)(std::uint64_t recorder_handle, std::int32_t options, const void* method_info);

    std::uint64_t OpenCounter(std::uint16_t category, const char* name) noexcept;
    std::int64_t ReadCounter(std::uint64_t recorder) const noexcept;

    GetByNameUnmanagedFn get_by_name_fn_ = nullptr;
    CreateRecorderFn create_fn_ = nullptr;
    GetValidFn get_valid_fn_ = nullptr;
    GetLastValueFn get_last_value_fn_ = nullptr;
    ControlFn control_fn_ = nullptr;

    std::uint64_t rec_total_used_ = 0u;
    std::uint64_t rec_total_reserved_ = 0u;
    std::uint64_t rec_system_used_ = 0u;
    std::uint64_t rec_gfx_used_ = 0u;
    std::uint64_t rec_texture_mem_ = 0u;
    std::uint64_t rec_texture_count_ = 0u;
    std::uint64_t rec_mesh_mem_ = 0u;
    std::uint64_t rec_audio_used_ = 0u;
    std::uint64_t rec_object_count_ = 0u;
    bool bound_ = false;
};

// Owns preloading GameAssembly.dll and installing/uninstalling a reversible
// detour on its IL2CPP initialization entry point without touching UnityPlayer.dll.
class Il2CppInitHook final {
public:
    using InitCallback = int (*)(const char* domain_name);

    Il2CppInitHook() = default;
    ~Il2CppInitHook();

    Il2CppInitHook(const Il2CppInitHook&) = delete;
    Il2CppInitHook& operator=(const Il2CppInitHook&) = delete;

    bool PreloadAndInstall(const std::filesystem::path& client_root, InitCallback callback) noexcept;
    void UninstallDetour() noexcept;
    void UnloadPreloadedModule() noexcept;

    int InvokeOriginal(const char* domain_name) const noexcept;
    void* GameAssemblyModule() const noexcept { return game_assembly_; }
    bool IsInstalled() const noexcept { return installed_; }

private:
    InlineDetour detour_{};
    InitCallback orig_init_ = nullptr;
    void* game_assembly_ = nullptr;
    void* preloaded_module_ = nullptr;
    bool installed_ = false;
};

// Resolves the IL2CPP runtime initialization entry point on a loaded GameAssembly module.
void* ResolveIl2CppInitEntryPoint(void* game_assembly_module) noexcept;

// Supplies managed UTF-16 command-line arguments to IL2CPP before initialization runs.
bool ApplyIl2CppManagedCommandLineUtf16(
    void* game_assembly_module,
    int argc,
    const wchar_t* const* argv,
    const char* base_directory) noexcept;

}  // namespace single_window::adapters::lifecycle::dofus
