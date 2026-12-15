#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <windows.h>

#ifdef DOFUS_SHARED_ENGINE
#include "runtime/runtime_state.h"
#endif

namespace shared_engine {
namespace detail {

inline bool IsWritableMethodInfoProtection(DWORD protect) noexcept {
    if (protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
    const DWORD base = protect & 0xffu;
    return base == PAGE_READWRITE || base == PAGE_EXECUTE_READWRITE
        || base == PAGE_WRITECOPY || base == PAGE_EXECUTE_WRITECOPY;
}

inline bool TryExchangeIl2CppMethodPointer(void* methodInfo, std::uintptr_t imageBase,
                                           std::size_t imageSize, void* replacement) noexcept {
    __try {
        auto* slot = static_cast<PVOID*>(methodInfo);
        const auto current = reinterpret_cast<std::uintptr_t>(*slot);
        if (!current) return false;
        if (imageBase && imageSize) {
            if (current < imageBase || current >= imageBase + imageSize) return false;
        }
        InterlockedExchangePointer(slot, replacement);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

#ifdef DOFUS_SHARED_ENGINE
inline bool ReadPeImageBounds(HMODULE mod, std::uintptr_t& outBase, std::size_t& outSize) noexcept {
    outBase = 0;
    outSize = 0;
    if (!mod) return false;
    const auto* base = reinterpret_cast<const std::uint8_t*>(mod);
    __try {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 || dos->e_lfanew > 0x1000) return false;
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return false;
        outBase = reinterpret_cast<std::uintptr_t>(base);
        outSize = nt->OptionalHeader.SizeOfImage;
        return outSize >= 0x1000;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline void IgnoreSentryVoid0(const void*) noexcept {}
inline void IgnoreSentryVoid1(void*, const void*) noexcept {}
inline void IgnoreSentryVoid2(void*, void*, const void*) noexcept {}
inline bool IgnoreSentryBool2(void*, void*, const void*) noexcept { return false; }
#endif

} // namespace detail

inline bool NeutralizeIl2CppMethodPointerCore(void* methodInfo, std::uintptr_t imageBase,
                                              std::size_t imageSize, void* replacement) noexcept {
    if (!methodInfo || !replacement) return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(methodInfo, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT
        || !detail::IsWritableMethodInfoProtection(mbi.Protect)) {
        return false;
    }
    const auto address = reinterpret_cast<std::uintptr_t>(methodInfo);
    const auto regionEnd = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    if (address + sizeof(void*) > regionEnd) return false;
    return detail::TryExchangeIl2CppMethodPointer(methodInfo, imageBase, imageSize, replacement);
}

inline void NeutralizeManagedSentry(HMODULE gameAssembly) noexcept {
#ifdef DOFUS_SHARED_ENGINE
    static std::atomic<bool> executed{false};
    if (executed.exchange(true, std::memory_order_acq_rel)) return;

    if (!gameAssembly || !api.domainGet || !api.classFromName) {
        Log("sentry=api_unavailable");
        return;
    }

    std::uintptr_t imageBase = 0;
    std::size_t imageSize = 0;
    if (!detail::ReadPeImageBounds(gameAssembly, imageBase, imageSize)) {
        Log("sentry=invalid_pe_header");
        return;
    }

    const void* (*getMethodByName)(void*, const char*, int) = nullptr;
    const void* (*getMethods)(void*, void**) = nullptr;
    const char* (*getMethodName)(const void*) = nullptr;
    std::uint32_t (*getParamCount)(const void*) = nullptr;
    if (!Resolve(gameAssembly, "il2cpp_class_get_method_from_name", getMethodByName)) {
        Log("sentry=il2cpp_symbol_missing");
        return;
    }
    Resolve(gameAssembly, "il2cpp_class_get_methods", getMethods);
    Resolve(gameAssembly, "il2cpp_method_get_name", getMethodName);
    Resolve(gameAssembly, "il2cpp_method_get_param_count", getParamCount);

    unsigned neutralized = 0;
    bool entryPointNeutralized = false;

    // SentryInitialization.Init runs before scene loading and can block the Unity main thread.
    if (void* initClass = FindClass("Sentry.Unity", "SentryInitialization")) {
        if (const void* initMethod = getMethodByName(initClass, "Init", 0)) {
            if (NeutralizeIl2CppMethodPointerCore(const_cast<void*>(initMethod), imageBase, imageSize,
                                                   reinterpret_cast<void*>(&detail::IgnoreSentryVoid0))) {
                entryPointNeutralized = true;
                ++neutralized;
            }
        }
    }

    // Additional initialization entry points.
    if (void* nativeClass = FindClass("Sentry.Unity", "SentryNative")) {
        if (const void* configure = getMethodByName(nativeClass, "Configure", 2)) {
            if (NeutralizeIl2CppMethodPointerCore(const_cast<void*>(configure), imageBase, imageSize,
                                                   reinterpret_cast<void*>(&detail::IgnoreSentryVoid2))) {
                ++neutralized;
            }
        }
    }
    if (void* bridgeClass = FindClass("Sentry.Unity", "SentryNativeBridge")) {
        if (const void* init = getMethodByName(bridgeClass, "Init", 2)) {
            if (NeutralizeIl2CppMethodPointerCore(const_cast<void*>(init), imageBase, imageSize,
                                                   reinterpret_cast<void*>(&detail::IgnoreSentryBool2))) {
                ++neutralized;
            }
        }
    }
    if (void* unityClass = FindClass("Sentry.Unity", "SentryUnity");
        unityClass && getMethods && getMethodName && getParamCount) {
        void* iter = nullptr;
        while (const void* method = getMethods(unityClass, &iter)) {
            const char* name = getMethodName(method);
            if (name && std::strcmp(name, "Init") == 0 && getParamCount(method) == 1) {
                if (NeutralizeIl2CppMethodPointerCore(const_cast<void*>(method), imageBase, imageSize,
                                                       reinterpret_cast<void*>(&detail::IgnoreSentryVoid1))) {
                    ++neutralized;
                }
            }
        }
    }

    char line[128]{};
    _snprintf_s(line, sizeof(line), _TRUNCATE,
                "sentry=%s methods=%u native_loaded=%d",
                entryPointNeutralized ? "neutralized" : "not_found",
                neutralized,
                GetModuleHandleW(L"sentry.dll") != nullptr ? 1 : 0);
    Log(line);
#else
    (void)gameAssembly;
#endif
}

} // namespace shared_engine
