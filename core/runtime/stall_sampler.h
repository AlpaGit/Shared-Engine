#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#endif

namespace shared_engine {

struct StallSamplingPolicy {
    static constexpr std::uint64_t ThresholdMs = 40;
    static constexpr std::uint64_t MaxStallMs = 5000;
    static constexpr std::uint64_t SampleIntervalMs = 35;
    static constexpr std::uint64_t WindowMs = 10000;
    static constexpr std::uint32_t MaxSamplesPerFrame = 8;
    static constexpr std::uint32_t MaxSamplesPerWindow = 20;
    static constexpr std::uint32_t MaxTotalSamples = 600;
};

struct StallSamplingState {
    std::uint64_t lastFrameSeq = 0;
    std::uint64_t lastSampleMs = 0;
    std::uint64_t windowStartMs = 0;
    std::uint32_t samplesInFrame = 0;
    std::uint32_t samplesInWindow = 0;
    std::uint32_t totalSamples = 0;

    bool ShouldSample(std::uint64_t frameSeq, std::uint64_t stallMs, std::uint64_t nowMs) const noexcept {
        if (frameSeq == 0 || totalSamples >= StallSamplingPolicy::MaxTotalSamples) return false;
        if (stallMs < StallSamplingPolicy::ThresholdMs || stallMs > StallSamplingPolicy::MaxStallMs) return false;
        const bool sameWindow = windowStartMs != 0 && nowMs >= windowStartMs
            && (nowMs - windowStartMs) < StallSamplingPolicy::WindowMs;
        if (sameWindow && samplesInWindow >= StallSamplingPolicy::MaxSamplesPerWindow) return false;
        if (frameSeq == lastFrameSeq) {
            if (samplesInFrame >= StallSamplingPolicy::MaxSamplesPerFrame) return false;
            if (lastSampleMs != 0 && nowMs >= lastSampleMs
                && (nowMs - lastSampleMs) < StallSamplingPolicy::SampleIntervalMs) {
                return false;
            }
        }
        return true;
    }

    void RecordSample(std::uint64_t frameSeq, std::uint64_t nowMs) noexcept {
        if (windowStartMs == 0 || nowMs < windowStartMs
            || (nowMs - windowStartMs) >= StallSamplingPolicy::WindowMs) {
            windowStartMs = nowMs;
            samplesInWindow = 0;
        }
        if (frameSeq != lastFrameSeq) {
            lastFrameSeq = frameSeq;
            samplesInFrame = 0;
        }
        ++samplesInFrame;
        ++samplesInWindow;
        ++totalSamples;
        lastSampleMs = nowMs;
    }
};

struct StallModuleEntry {
    std::uintptr_t base = 0;
    std::uint32_t size = 0;
#ifdef _WIN64
    const RUNTIME_FUNCTION* pdata = nullptr;
#else
    const void* pdata = nullptr;
#endif
    std::size_t pdataCount = 0;
    char tag[24]{};
};

inline bool EqualsIgnoreCaseAscii(const char* a, const char* b) noexcept {
    if (!a || !b) return false;
    while (*a && *b) {
        const auto ca = static_cast<unsigned char>(*a++);
        const auto cb = static_cast<unsigned char>(*b++);
        if (std::tolower(ca) != std::tolower(cb)) return false;
    }
    return *a == '\0' && *b == '\0';
}

inline void MakeModuleTag(const char* baseName, bool isSelf, char (&out)[24]) noexcept {
    out[0] = '\0';
    if (isSelf) {
        std::memcpy(out, "SE", 3);
        return;
    }
    if (!baseName || !baseName[0]) {
        std::memcpy(out, "?", 2);
        return;
    }
    if (EqualsIgnoreCaseAscii(baseName, "GameAssembly.dll")) {
        std::memcpy(out, "GA", 3);
        return;
    }
    if (EqualsIgnoreCaseAscii(baseName, "UnityPlayer.dll")) {
        std::memcpy(out, "UP", 3);
        return;
    }
    std::size_t len = std::strlen(baseName);
    if (len > 4 && (EqualsIgnoreCaseAscii(baseName + len - 4, ".dll")
                    || EqualsIgnoreCaseAscii(baseName + len - 4, ".exe"))) {
        len -= 4;
    }
    constexpr std::size_t maxTag = sizeof(out) - 1;
    if (len > maxTag) len = maxTag;
    std::size_t dst = 0;
    for (std::size_t i = 0; i < len; ++i) {
        const char ch = baseName[i];
        out[dst++] = (ch == ' ' || ch == '>' || ch == '+') ? '_' : ch;
    }
    out[dst] = '\0';
    if (dst == 0) std::memcpy(out, "?", 2);
}

#ifdef _WIN64
inline bool ExtractModulePdata(std::uintptr_t base, std::uint32_t size,
                               const RUNTIME_FUNCTION*& outPdata, std::size_t& outCount) noexcept {
    outPdata = nullptr;
    outCount = 0;
    if (!base || size < sizeof(IMAGE_DOS_HEADER)) return false;
    __try {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
        if (dos->e_lfanew < 0
            || static_cast<std::uint64_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > size) {
            return false;
        }
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + static_cast<std::size_t>(dos->e_lfanew));
        if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
            return false;
        }
        if (nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_EXCEPTION) return false;
        const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
        if (dir.VirtualAddress == 0 || dir.Size < sizeof(RUNTIME_FUNCTION)) return false;
        if (static_cast<std::uint64_t>(dir.VirtualAddress) + dir.Size > size) return false;
        outPdata = reinterpret_cast<const RUNTIME_FUNCTION*>(base + dir.VirtualAddress);
        outCount = dir.Size / sizeof(RUNTIME_FUNCTION);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outPdata = nullptr;
        outCount = 0;
        return false;
    }
}
#endif

struct StallModuleTable {
    static constexpr std::size_t MaxModules = 160;
    std::array<StallModuleEntry, MaxModules> entries{};
    std::size_t count = 0;

    void AddForTest(std::uintptr_t base, std::uint32_t size, const char* tag) noexcept {
        if (count >= MaxModules || !base || !size) return;
        auto& e = entries[count++];
        e = {};
        e.base = base;
        e.size = size;
        MakeModuleTag(tag, false, e.tag);
        Sort();
    }

    void Sort() noexcept {
        std::sort(entries.begin(), entries.begin() + static_cast<std::ptrdiff_t>(count),
                  [](const StallModuleEntry& a, const StallModuleEntry& b) { return a.base < b.base; });
    }

#ifdef _WIN32
    void Refresh(HMODULE selfModule) noexcept {
        count = 0;
        HMODULE mods[MaxModules]{};
        DWORD needed = 0;
        const HANDLE proc = GetCurrentProcess();
        if (!K32EnumProcessModules(proc, mods, sizeof(mods), &needed)) return;
        const std::size_t total = (std::min)(static_cast<std::size_t>(needed / sizeof(HMODULE)), MaxModules);
        for (std::size_t i = 0; i < total; ++i) {
            MODULEINFO mi{};
            if (!K32GetModuleInformation(proc, mods[i], &mi, sizeof(mi)) || !mi.lpBaseOfDll || !mi.SizeOfImage) {
                continue;
            }
            char rawName[128]{};
            K32GetModuleBaseNameA(proc, mods[i], rawName, static_cast<DWORD>(sizeof(rawName)));
            auto& entry = entries[count++];
            entry = {};
            entry.base = reinterpret_cast<std::uintptr_t>(mi.lpBaseOfDll);
            entry.size = mi.SizeOfImage;
            MakeModuleTag(rawName, mods[i] == selfModule, entry.tag);
#ifdef _WIN64
            ExtractModulePdata(entry.base, entry.size, entry.pdata, entry.pdataCount);
#endif
        }
        Sort();
    }
#endif

    const StallModuleEntry* FindModule(std::uintptr_t pc) const noexcept {
        if (count == 0) return nullptr;
        std::size_t lo = 0;
        std::size_t hi = count;
        while (lo < hi) {
            const std::size_t mid = lo + (hi - lo) / 2;
            if (entries[mid].base <= pc) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        if (lo == 0) return nullptr;
        const auto& candidate = entries[lo - 1];
        if (pc >= candidate.base && (pc - candidate.base) < candidate.size) return &candidate;
        return nullptr;
    }

#ifdef _WIN64
    static const RUNTIME_FUNCTION* FindRuntimeFunction(const StallModuleEntry& mod, std::uintptr_t pc) noexcept {
        if (!mod.pdata || mod.pdataCount == 0 || pc < mod.base) return nullptr;
        const auto rva = static_cast<DWORD>(pc - mod.base);
        std::size_t lo = 0;
        std::size_t hi = mod.pdataCount;
        while (lo < hi) {
            const std::size_t mid = lo + (hi - lo) / 2;
            if (mod.pdata[mid].BeginAddress <= rva) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        if (lo == 0) return nullptr;
        const auto& fn = mod.pdata[lo - 1];
        if (rva >= fn.BeginAddress && rva < fn.EndAddress) return &fn;
        return nullptr;
    }
#endif
};

#ifdef _WIN64
// Use cached read-only unwind tables. The suspended thread may hold heap or loader locks.
inline std::size_t UnwindContextLockFree(const StallModuleTable& modules, CONTEXT& ctx,
                                         std::uintptr_t* outFrames, std::size_t maxFrames) noexcept {
    if (!outFrames || maxFrames == 0) return 0;
    const std::uintptr_t initialRsp = ctx.Rsp;
    std::size_t depth = 0;
    __try {
        while (depth < maxFrames) {
            const std::uintptr_t pc = ctx.Rip;
            if (pc < 0x10000) break;
            outFrames[depth++] = pc;

            const std::uintptr_t lookupPc = depth > 1 ? (pc - 1) : pc;
            const auto* mod = modules.FindModule(lookupPc);
            if (!mod) break;

            const std::uintptr_t prevRsp = ctx.Rsp;
            const auto* rf = StallModuleTable::FindRuntimeFunction(*mod, lookupPc);
            if (rf) {
                void* handlerData = nullptr;
                DWORD64 establisherFrame = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, mod->base, lookupPc,
                                 const_cast<PRUNTIME_FUNCTION>(rf), &ctx,
                                 &handlerData, &establisherFrame, nullptr);
            } else if (depth == 1) {
                // An x64 leaf function without a .pdata entry keeps the return address at [Rsp].
                if ((ctx.Rsp & 7u) != 0 || ctx.Rsp < 0x10000) break;
                ctx.Rip = *reinterpret_cast<const std::uintptr_t*>(ctx.Rsp);
                ctx.Rsp += sizeof(std::uintptr_t);
            } else {
                break;
            }

            if (ctx.Rip < 0x10000 || ctx.Rsp < prevRsp || (ctx.Rsp - initialRsp) > 0x100000) break;
            if (ctx.Rip == pc && ctx.Rsp == prevRsp) break;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return depth;
}
#endif

inline void FormatStallStackLine(char* out, std::size_t outSize,
                                 std::uint64_t frameSeq, std::uint64_t stallMs, std::uint64_t elapsedMs,
                                 const StallModuleTable& modules,
                                 const std::uintptr_t* frames, std::size_t depth) noexcept {
    if (!out || outSize == 0) return;
    int pos = std::snprintf(out, outSize,
                            "PERF_STALL_STACK seq=%llu stall_ms=%llu elapsed_ms=%llu depth=%zu stack=",
                            static_cast<unsigned long long>(frameSeq),
                            static_cast<unsigned long long>(stallMs),
                            static_cast<unsigned long long>(elapsedMs),
                            depth);
    if (pos < 0 || static_cast<std::size_t>(pos) >= outSize) return;
    std::size_t used = static_cast<std::size_t>(pos);
    for (std::size_t i = 0; i < depth && used + 1 < outSize; ++i) {
        const std::uintptr_t pc = frames[i];
        const std::uintptr_t lookupPc = i > 0 && pc > 0 ? (pc - 1) : pc;
        const auto* mod = modules.FindModule(lookupPc);
        const char* sep = i > 0 ? ">" : "";
        int wrote = 0;
        if (mod) {
            wrote = std::snprintf(out + used, outSize - used, "%s%s+0x%llx",
                                  sep, mod->tag, static_cast<unsigned long long>(lookupPc - mod->base));
        } else {
            wrote = std::snprintf(out + used, outSize - used, "%s0x%llx",
                                  sep, static_cast<unsigned long long>(pc));
        }
        if (wrote <= 0) break;
        used += static_cast<std::size_t>(wrote);
        if (used >= outSize - 1) break;
    }
}

} // namespace shared_engine
