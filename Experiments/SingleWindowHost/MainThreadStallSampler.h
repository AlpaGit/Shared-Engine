#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define PSAPI_VERSION 2
#include <windows.h>
#include <psapi.h>
#endif

namespace single_window::experiments::host {

// Experimental-only, strictly opt-in main-thread stall stack sampler.
// Disabled by default so profiling never perturbs normal runs or frame benchmarks.
// Uses pre-cached read-only PE .pdata tables for non-Player modules only; UnityPlayer.dll
// PE headers, unwind metadata, and internal offsets are explicitly excluded.
class MainThreadStallSampler {
    static constexpr std::size_t kModuleNameCapacity = 128u;

public:
    using LogFn = std::function<void(const std::string&)>;

    static bool ShouldInspectModuleUnwind(const char* name) noexcept {
        if (!name || !name[0]) return false;
        std::size_t length = 0u;
        while (length < kModuleNameCapacity && name[length]) ++length;
        if (length == kModuleNameCapacity) return false;
        return !EqualsIgnoreCase(name, "UnityPlayer.dll");
    }

    static bool IsOptInEnabledByEnv() noexcept {
#ifdef _WIN32
        char val[16]{};
        const DWORD n = GetEnvironmentVariableA(
            "SINGLE_WINDOW_ENABLE_STALL_SAMPLER", val, static_cast<DWORD>(sizeof(val)));
        return n == 1u && val[0] == '1';
#else
        return false;
#endif
    }

    bool IsRunning() const noexcept {
#ifdef _WIN64
        return thread_ != nullptr;
#else
        return false;
#endif
    }

    ~MainThreadStallSampler() { Stop(); }

    void Start(LogFn log_fn) noexcept {
#ifdef _WIN64
        if (thread_ != nullptr) return;
        log_fn_ = std::move(log_fn);
        LARGE_INTEGER f{};
        if (!QueryPerformanceFrequency(&f) || f.QuadPart <= 0) return;
        qpc_freq_ = static_cast<std::uint64_t>(f.QuadPart);
        RefreshModules();
        main_thread_ = OpenThread(
            THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION,
            FALSE,
            GetCurrentThreadId());
        if (main_thread_ == nullptr) return;
        stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (stop_event_ == nullptr) {
            CloseHandle(main_thread_);
            main_thread_ = nullptr;
            return;
        }
        stop_.store(false, std::memory_order_release);
        thread_ = CreateThread(nullptr, 0, &ThreadEntry, this, 0, nullptr);
        if (thread_ == nullptr) {
            CloseHandle(stop_event_);
            CloseHandle(main_thread_);
            stop_event_ = nullptr;
            main_thread_ = nullptr;
        }
#else
        (void)log_fn;
#endif
    }

    void Stop() noexcept {
#ifdef _WIN64
        stop_.store(true, std::memory_order_release);
        if (stop_event_ != nullptr) {
            SetEvent(stop_event_);
        }
        if (thread_ != nullptr) {
            // Wait unconditionally so RunLoop cannot dereference `this` or closed handles after Stop().
            WaitForSingleObject(thread_, INFINITE);
            CloseHandle(thread_);
            thread_ = nullptr;
        }
        if (stop_event_ != nullptr) {
            CloseHandle(stop_event_);
            stop_event_ = nullptr;
        }
        if (main_thread_ != nullptr) {
            CloseHandle(main_thread_);
            main_thread_ = nullptr;
        }
#endif
    }

    void MarkFrameBegin(std::uint64_t engine_frame) noexcept {
#ifdef _WIN64
        if (thread_ == nullptr) return;
        LARGE_INTEGER c{};
        QueryPerformanceCounter(&c);
        frame_start_ticks_.store(static_cast<std::uint64_t>(c.QuadPart), std::memory_order_release);
        frame_token_.store(engine_frame, std::memory_order_release);
#else
        (void)engine_frame;
#endif
    }

private:
#ifdef _WIN64
    struct ModuleEntry {
        std::uintptr_t base = 0u;
        std::uint32_t size = 0u;
        const RUNTIME_FUNCTION* pdata = nullptr;
        std::size_t pdata_count = 0u;
        bool excluded_player = false;
        char tag[24]{};
    };

    static bool EqualsIgnoreCase(const char* a, const char* b) noexcept {
        if (!a || !b) return false;
        while (*a && *b) {
            if (std::tolower(static_cast<unsigned char>(*a++)) !=
                std::tolower(static_cast<unsigned char>(*b++))) {
                return false;
            }
        }
        return *a == '\0' && *b == '\0';
    }

    static void FormatModuleTag(const char* name, char (&out)[24]) noexcept {
        out[0] = '\0';
        if (!name || !name[0]) {
            std::memcpy(out, "?", 2);
            return;
        }
        if (EqualsIgnoreCase(name, "GameAssembly.dll")) {
            std::memcpy(out, "GA", 3);
            return;
        }
        if (!ShouldInspectModuleUnwind(name)) {
            std::memcpy(out, "<player>", 9);
            return;
        }
        if (EqualsIgnoreCase(name, "version.dll")) {
            std::memcpy(out, "SW", 3);
            return;
        }
        std::size_t len = std::strlen(name);
        if (len > 4u && (EqualsIgnoreCase(name + len - 4u, ".dll") || EqualsIgnoreCase(name + len - 4u, ".exe"))) {
            len -= 4u;
        }
        if (len >= sizeof(out)) len = sizeof(out) - 1u;
        std::memcpy(out, name, len);
        out[len] = '\0';
    }

    static bool ExtractPdata(
        std::uintptr_t base, std::uint32_t size,
        const RUNTIME_FUNCTION*& out_pdata, std::size_t& out_count) noexcept {
        out_pdata = nullptr;
        out_count = 0u;
        if (!base || size < sizeof(IMAGE_DOS_HEADER)) return false;
        __try {
            const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
            if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
                static_cast<std::uint64_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > size) {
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
            out_pdata = reinterpret_cast<const RUNTIME_FUNCTION*>(base + dir.VirtualAddress);
            out_count = dir.Size / sizeof(RUNTIME_FUNCTION);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            out_pdata = nullptr;
            out_count = 0u;
            return false;
        }
    }

    void RefreshModules() noexcept {
        module_count_ = 0u;
        HMODULE mods[kMaxModules]{};
        DWORD needed = 0u;
        const HANDLE proc = GetCurrentProcess();
        if (!K32EnumProcessModules(proc, mods, sizeof(mods), &needed)) return;
        const std::size_t total = (std::min)(static_cast<std::size_t>(needed / sizeof(HMODULE)), kMaxModules);
        for (std::size_t i = 0u; i < total; ++i) {
            if (!mods[i]) continue;
            MODULEINFO mi{};
            if (!K32GetModuleInformation(proc, mods[i], &mi, sizeof(mi)) || !mi.lpBaseOfDll || !mi.SizeOfImage) {
                continue;
            }
            char raw_name[kModuleNameCapacity]{};
            const DWORD copied = K32GetModuleBaseNameA(
                proc, mods[i], raw_name, static_cast<DWORD>(sizeof(raw_name)));
            // A missing or truncated name cannot establish the module's identity.
            if (copied == 0u || copied >= sizeof(raw_name)) continue;
            raw_name[copied] = '\0';
            auto& entry = modules_[module_count_++];
            entry = {};
            entry.base = reinterpret_cast<std::uintptr_t>(mi.lpBaseOfDll);
            entry.size = mi.SizeOfImage;
            entry.excluded_player = !ShouldInspectModuleUnwind(raw_name);
            FormatModuleTag(raw_name, entry.tag);
            if (!entry.excluded_player) {
                ExtractPdata(entry.base, entry.size, entry.pdata, entry.pdata_count);
            }
        }
        std::sort(modules_.begin(), modules_.begin() + static_cast<std::ptrdiff_t>(module_count_),
                  [](const ModuleEntry& a, const ModuleEntry& b) { return a.base < b.base; });
    }

    const ModuleEntry* FindModule(std::uintptr_t pc) const noexcept {
        if (module_count_ == 0u) return nullptr;
        std::size_t lo = 0u;
        std::size_t hi = module_count_;
        while (lo < hi) {
            const std::size_t mid = lo + (hi - lo) / 2u;
            if (modules_[mid].base <= pc) lo = mid + 1u;
            else hi = mid;
        }
        if (lo == 0u) return nullptr;
        const auto& cand = modules_[lo - 1u];
        return (pc >= cand.base && (pc - cand.base) < cand.size) ? &cand : nullptr;
    }

    static const RUNTIME_FUNCTION* FindRuntimeFunction(const ModuleEntry& mod, std::uintptr_t pc) noexcept {
        if (!mod.pdata || mod.pdata_count == 0u || pc < mod.base) return nullptr;
        const auto rva = static_cast<DWORD>(pc - mod.base);
        std::size_t lo = 0u;
        std::size_t hi = mod.pdata_count;
        while (lo < hi) {
            const std::size_t mid = lo + (hi - lo) / 2u;
            if (mod.pdata[mid].BeginAddress <= rva) lo = mid + 1u;
            else hi = mid;
        }
        if (lo == 0u) return nullptr;
        const auto& fn = mod.pdata[lo - 1u];
        return (rva >= fn.BeginAddress && rva < fn.EndAddress) ? &fn : nullptr;
    }

    std::size_t UnwindLockFree(CONTEXT& ctx, std::uintptr_t* out, std::size_t max_frames) const noexcept {
        const std::uintptr_t initial_rsp = ctx.Rsp;
        std::size_t depth = 0u;
        __try {
            while (depth < max_frames) {
                const std::uintptr_t pc = ctx.Rip;
                if (pc < 0x10000u) break;
                out[depth++] = pc;
                const std::uintptr_t lookup_pc = depth > 1u ? (pc - 1u) : pc;
                const auto* mod = FindModule(lookup_pc);
                if (!mod || mod->excluded_player) break;
                const std::uintptr_t prev_rsp = ctx.Rsp;
                const auto* rf = FindRuntimeFunction(*mod, lookup_pc);
                if (rf) {
                    void* handler_data = nullptr;
                    DWORD64 establisher = 0u;
                    RtlVirtualUnwind(
                        UNW_FLAG_NHANDLER, mod->base, lookup_pc,
                        const_cast<PRUNTIME_FUNCTION>(rf), &ctx, &handler_data, &establisher, nullptr);
                } else if (depth == 1u) {
                    if ((ctx.Rsp & 7u) != 0u || ctx.Rsp < 0x10000u) break;
                    ctx.Rip = *reinterpret_cast<const std::uintptr_t*>(ctx.Rsp);
                    ctx.Rsp += sizeof(std::uintptr_t);
                } else {
                    break;
                }
                if (ctx.Rip < 0x10000u || ctx.Rsp < prev_rsp || (ctx.Rsp - initial_rsp) > 0x100000u) break;
                if (ctx.Rip == pc && ctx.Rsp == prev_rsp) break;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return depth;
    }

    std::size_t CaptureStack(std::uint64_t expected_frame, std::uintptr_t* out, std::size_t max_frames) const noexcept {
        if (SuspendThread(main_thread_) == static_cast<DWORD>(-1)) return 0u;
        std::size_t depth = 0u;
        __try {
            if (frame_token_.load(std::memory_order_acquire) == expected_frame) {
                alignas(16) CONTEXT ctx{};
                ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
                if (GetThreadContext(main_thread_, &ctx)) {
                    depth = UnwindLockFree(ctx, out, max_frames);
                }
            }
        } __finally {
            ResumeThread(main_thread_);
        }
        return depth;
    }

    static DWORD WINAPI ThreadEntry(LPVOID param) noexcept {
        static_cast<MainThreadStallSampler*>(param)->RunLoop();
        return 0;
    }

    void RunLoop() noexcept {
        constexpr std::uint64_t kThresholdMs = 55u;
        constexpr std::uint64_t kMaxStallMs = 5000u;
        constexpr std::uint64_t kIntervalMs = 45u;
        constexpr std::uint32_t kMaxPerFrame = 4u;
        constexpr std::uint32_t kMaxTotal = 60u;

        std::uint64_t last_frame = 0u;
        std::uint64_t last_sample_ms = 0u;
        std::uint32_t frame_samples = 0u;
        std::uint32_t total_samples = 0u;
        std::array<std::uintptr_t, 12> frames{};
        char buf[512]{};

        for (;;) {
            if (WaitForSingleObject(stop_event_, 15) == WAIT_OBJECT_0 ||
                stop_.load(std::memory_order_acquire)) {
                break;
            }
            if (total_samples >= kMaxTotal) {
                continue;
            }
            const std::uint64_t start_ticks = frame_start_ticks_.load(std::memory_order_acquire);
            const std::uint64_t frame = frame_token_.load(std::memory_order_acquire);
            if (start_ticks == 0u || frame == 0u) continue;
            LARGE_INTEGER now_c{};
            QueryPerformanceCounter(&now_c);
            const std::uint64_t now_ticks = static_cast<std::uint64_t>(now_c.QuadPart);
            if (now_ticks <= start_ticks) continue;
            const std::uint64_t stall_ms = ((now_ticks - start_ticks) * 1000ull) / qpc_freq_;
            if (stall_ms < kThresholdMs || stall_ms > kMaxStallMs) continue;

            const std::uint64_t now_ms = GetTickCount64();
            if (frame == last_frame) {
                if (frame_samples >= kMaxPerFrame) continue;
                if (last_sample_ms != 0u && now_ms >= last_sample_ms && (now_ms - last_sample_ms) < kIntervalMs) {
                    continue;
                }
            }

            const std::size_t depth = CaptureStack(frame, frames.data(), frames.size());
            if (depth == 0u) continue;
            if (frame != last_frame) {
                last_frame = frame;
                frame_samples = 0u;
            }
            ++frame_samples;
            ++total_samples;
            last_sample_ms = now_ms;

            int pos = std::snprintf(
                buf, sizeof(buf),
                "perf_stall_stack frame=%llu stall_ms=%llu depth=%zu stack=",
                static_cast<unsigned long long>(frame),
                static_cast<unsigned long long>(stall_ms),
                depth);
            if (pos <= 0 || static_cast<std::size_t>(pos) >= sizeof(buf)) continue;
            std::size_t used = static_cast<std::size_t>(pos);
            for (std::size_t i = 0u; i < depth && used + 1u < sizeof(buf); ++i) {
                const std::uintptr_t pc = frames[i];
                const std::uintptr_t lookup_pc = i > 0u && pc > 0u ? (pc - 1u) : pc;
                const auto* mod = FindModule(lookup_pc);
                const char* sep = i > 0u ? ">" : "";
                const int w = mod
                    ? (mod->excluded_player
                           ? std::snprintf(buf + used, sizeof(buf) - used, "%s%s", sep, mod->tag)
                           : std::snprintf(buf + used, sizeof(buf) - used, "%s%s+0x%llx",
                                           sep, mod->tag, static_cast<unsigned long long>(lookup_pc - mod->base)))
                    : std::snprintf(buf + used, sizeof(buf) - used, "%s0x%llx",
                                    sep, static_cast<unsigned long long>(pc));
                if (w <= 0) break;
                used += static_cast<std::size_t>(w);
                if (used >= sizeof(buf) - 1u) break;
            }
            if (log_fn_) {
                try {
                    log_fn_(buf);
                } catch (...) {
                }
            }
        }
    }

    static constexpr std::size_t kMaxModules = 160u;
    std::array<ModuleEntry, kMaxModules> modules_{};
    std::size_t module_count_ = 0u;
    HANDLE main_thread_ = nullptr;
    HANDLE stop_event_ = nullptr;
    HANDLE thread_ = nullptr;
    std::atomic<bool> stop_{false};
    std::atomic<std::uint64_t> frame_start_ticks_{0u};
    std::atomic<std::uint64_t> frame_token_{0u};
    std::uint64_t qpc_freq_ = 1u;
    LogFn log_fn_{};
#endif
};

}  // namespace single_window::experiments::host
