#pragma once

#include <cstdint>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdio>
#include <iterator>
#endif

namespace single_window::experiments::host {

struct HostGcProfile {
    std::uint64_t initial_heap_mib = 384u;
    std::uint32_t free_space_divisor = 2u;
    std::uint32_t unmap_threshold = 3u;
    bool force_unmap_on_gcollect = true;

    std::uint64_t InitialHeapBytes() const noexcept {
        return initial_heap_mib * 1024ull * 1024ull;
    }
};

// Computes Boehm GC (bdwgc) startup parameters from physical RAM so the single-window host
// absorbs multi-account character-entry allocations (~650+ MiB for 2 accounts) without
// 16 MiB staircase stop-the-world pauses, while unmapping freed pages back to the OS.
inline HostGcProfile ComputeHostGcProfile(std::uint64_t total_physical_mib) noexcept {
    const std::uint64_t effective_mib = total_physical_mib > 0u ? total_physical_mib : 16384u;
    HostGcProfile profile{};
    profile.unmap_threshold = 3u;
    profile.force_unmap_on_gcollect = true;
    if (effective_mib <= 12288u) {
        profile.initial_heap_mib = 256u;
        profile.free_space_divisor = 3u;
    } else {
        // Keep initial heap at 512 MiB and free_space_divisor at 2 even on 32+ GiB hosts so
        // multi-account character entry avoids staircase pauses without letting Boehm GC double
        // the heap above 2 GiB before collecting.
        profile.initial_heap_mib = 512u;
        profile.free_space_divisor = 2u;
    }
    return profile;
}

#ifdef _WIN32
// Applies Boehm GC public environment variables before GameAssembly.dll calls GC_init,
// preserving any user-provided override. Never sets GC_USE_ENTIRE_HEAP (bdwgc treats any
// non-null value, including "0", as enabled, causing frequent stop-the-world pauses).
inline HostGcProfile ConfigureHostGcEnvironment() noexcept {
    const auto set_if_unset = [](const wchar_t* name, const wchar_t* value) noexcept {
        SetLastError(ERROR_SUCCESS);
        if (GetEnvironmentVariableW(name, nullptr, 0) == 0 &&
            GetLastError() == ERROR_ENVVAR_NOT_FOUND) {
            SetEnvironmentVariableW(name, value);
        }
    };

    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    const std::uint64_t total_mib = GlobalMemoryStatusEx(&memory)
        ? (memory.ullTotalPhys / (1024ull * 1024ull))
        : 16384ull;

    const HostGcProfile profile = ComputeHostGcProfile(total_mib);

    wchar_t heap_bytes[32]{};
    _snwprintf_s(heap_bytes, std::size(heap_bytes), _TRUNCATE, L"%llu",
                 static_cast<unsigned long long>(profile.InitialHeapBytes()));
    wchar_t divisor[16]{};
    _snwprintf_s(divisor, std::size(divisor), _TRUNCATE, L"%u",
                 static_cast<unsigned>(profile.free_space_divisor));
    wchar_t unmap_threshold[16]{};
    _snwprintf_s(unmap_threshold, std::size(unmap_threshold), _TRUNCATE, L"%u",
                 static_cast<unsigned>(profile.unmap_threshold));

    set_if_unset(L"GC_INITIAL_HEAP_SIZE", heap_bytes);
    set_if_unset(L"GC_FREE_SPACE_DIVISOR", divisor);
    set_if_unset(L"GC_UNMAP_THRESHOLD", unmap_threshold);
    if (profile.force_unmap_on_gcollect) {
        set_if_unset(L"GC_FORCE_UNMAP_ON_GCOLLECT", L"1");
    }
    return profile;
}
#endif

}  // namespace single_window::experiments::host
