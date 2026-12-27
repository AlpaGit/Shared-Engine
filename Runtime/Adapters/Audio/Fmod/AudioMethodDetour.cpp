#include "Runtime/Adapters/Audio/Fmod/AudioMethodDetour.h"

#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace single_window::adapters::audio::fmod {

namespace {

std::size_t DecodeSingleSafePrologueInsn(const std::uint8_t* code, std::size_t avail) noexcept {
    if (code == nullptr || avail == 0u) {
        return 0u;
    }

    std::size_t i = 0u;
    bool has_rex = false;
    bool rex_w = false;

    if (code[i] >= 0x40u && code[i] <= 0x4Fu) {
        has_rex = true;
        rex_w = (code[i] & 0x08u) != 0u;
        ++i;
        if (i >= avail) {
            return 0u;
        }
    }

    const std::uint8_t op = code[i];

    if (!has_rex && op == 0x90u) {
        return 1u;
    }
    if (!has_rex && op == 0x66u && avail >= 2u && code[1] == 0x90u) {
        return 2u;
    }
    if (op >= 0x50u && op <= 0x57u) {
        return i + 1u;
    }
    if (rex_w && op == 0x83u && i + 3u <= avail) {
        const std::uint8_t modrm = code[i + 1u];
        return (modrm == 0xECu || modrm == 0xC4u) ? (i + 3u) : 0u;
    }
    if (rex_w && op == 0x81u && i + 6u <= avail && code[i + 1u] == 0xECu) {
        return i + 6u;
    }
    if (op == 0x89u || op == 0x8Bu || op == 0x31u || op == 0x33u) {
        if (i + 2u > avail) {
            return 0u;
        }
        const std::uint8_t modrm = code[i + 1u];
        const std::uint8_t mod = (modrm >> 6u) & 0x03u;
        const std::uint8_t rm = modrm & 0x07u;

        if (mod == 3u) {
            return i + 2u;
        }
        if (mod == 0u && rm == 5u) {
            return 0u;
        }
        if (rm == 4u) {
            if (i + 3u > avail) {
                return 0u;
            }
            const std::uint8_t sib = code[i + 2u];
            const std::uint8_t base = sib & 0x07u;
            if (mod == 0u && base == 5u) {
                return 0u;
            }
            if (mod == 0u) return i + 3u;
            if (mod == 1u) return (i + 4u <= avail) ? (i + 4u) : 0u;
            if (mod == 2u) return (i + 7u <= avail) ? (i + 7u) : 0u;
        } else {
            if (mod == 0u) return i + 2u;
            if (mod == 1u) return (i + 3u <= avail) ? (i + 3u) : 0u;
            if (mod == 2u) return (i + 6u <= avail) ? (i + 6u) : 0u;
        }
    }
    return 0u;
}

#if defined(_WIN32) && defined(_M_X64)
void* AllocateNearTrampolinePage(void* target) noexcept {
    SYSTEM_INFO sys_info{};
    GetSystemInfo(&sys_info);
    const std::uintptr_t gran = sys_info.dwAllocationGranularity ? sys_info.dwAllocationGranularity : 0x10000u;
    const std::uintptr_t target_addr = reinterpret_cast<std::uintptr_t>(target);
    const std::uintptr_t min_addr = reinterpret_cast<std::uintptr_t>(sys_info.lpMinimumApplicationAddress);
    const std::uintptr_t max_addr = reinterpret_cast<std::uintptr_t>(sys_info.lpMaximumApplicationAddress);

    constexpr std::uintptr_t kMaxSpan = 0x60000000ULL;
    const std::uintptr_t lo = (target_addr > kMaxSpan + min_addr) ? (target_addr - kMaxSpan) : min_addr;
    const std::uintptr_t hi = (max_addr > target_addr + kMaxSpan) ? (target_addr + kMaxSpan) : max_addr;

    for (std::uintptr_t offset = gran; offset < kMaxSpan; offset += gran) {
        if (target_addr + offset <= hi) {
            const std::uintptr_t cand = (target_addr + offset) & ~(gran - 1u);
            if (void* mem = VirtualAlloc(
                    reinterpret_cast<void*>(cand), 0x1000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)) {
                return mem;
            }
        }
        if (target_addr >= offset + lo) {
            const std::uintptr_t cand = (target_addr - offset) & ~(gran - 1u);
            if (void* mem = VirtualAlloc(
                    reinterpret_cast<void*>(cand), 0x1000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)) {
                return mem;
            }
        }
    }
    return nullptr;
}

void WriteAbsJump(std::uint8_t* dst, void* target_addr) noexcept {
    dst[0] = 0xFFu;
    dst[1] = 0x25u;
    dst[2] = 0x00u;
    dst[3] = 0x00u;
    dst[4] = 0x00u;
    dst[5] = 0x00u;
    const std::uint64_t addr = reinterpret_cast<std::uintptr_t>(target_addr);
    std::memcpy(dst + 6u, &addr, sizeof(addr));
}
#endif

}  // namespace

std::size_t MeasureSafeAudioPrologueBytes(const std::uint8_t* target_code, std::size_t max_bytes) noexcept {
    if (target_code == nullptr || max_bytes < 5u) {
        return 0u;
    }
    std::size_t total = 0u;
    while (total < 5u) {
        const std::size_t insn = DecodeSingleSafePrologueInsn(target_code + total, max_bytes - total);
        if (insn == 0u || total + insn > max_bytes) {
            return 0u;
        }
        total += insn;
    }
    return total;
}

AudioMethodDetour::~AudioMethodDetour() {
    Uninstall();
}

AudioDetourStatus AudioMethodDetour::Install(void* target, void* detour) noexcept {
    if (installed_) {
        return AudioDetourStatus::AlreadyInstalled;
    }
    if (target == nullptr || detour == nullptr) {
        return AudioDetourStatus::InvalidArguments;
    }

#if defined(_WIN32) && defined(_M_X64)
    auto* target_bytes = reinterpret_cast<std::uint8_t*>(target);
    const std::size_t stolen = MeasureSafeAudioPrologueBytes(target_bytes, kMaxStolenBytes);
    if (stolen < 5u || stolen > kMaxStolenBytes) {
        return AudioDetourStatus::UnsupportedPrologue;
    }

    void* page = AllocateNearTrampolinePage(target);
    if (page == nullptr) {
        return AudioDetourStatus::TrampolineAllocationFailed;
    }

    auto* stub = reinterpret_cast<std::uint8_t*>(page);
    WriteAbsJump(stub, detour);
    auto* tramp = stub + 32u;
    std::memcpy(tramp, target_bytes, stolen);
    WriteAbsJump(tramp + stolen, target_bytes + stolen);

    const std::intptr_t rel = reinterpret_cast<std::intptr_t>(stub) -
                              reinterpret_cast<std::intptr_t>(target_bytes + 5u);
    if (rel < INT32_MIN || rel > INT32_MAX) {
        VirtualFree(page, 0u, MEM_RELEASE);
        return AudioDetourStatus::TrampolineAllocationFailed;
    }

    // Seal trampoline page read+execute (W^X) before exposing it via the target jump.
    DWORD stub_old_protect = 0;
    if (VirtualProtect(page, 0x1000u, PAGE_EXECUTE_READ, &stub_old_protect) == 0) {
        VirtualFree(page, 0u, MEM_RELEASE);
        return AudioDetourStatus::MemoryProtectFailed;
    }
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000u);

    DWORD old_protect = 0;
    if (VirtualProtect(target_bytes, stolen, PAGE_EXECUTE_READWRITE, &old_protect) == 0) {
        VirtualFree(page, 0u, MEM_RELEASE);
        return AudioDetourStatus::MemoryProtectFailed;
    }

    std::memcpy(original_bytes_.data(), target_bytes, stolen);
    target_bytes[0] = 0xE9u;
    const std::int32_t rel32 = static_cast<std::int32_t>(rel);
    std::memcpy(target_bytes + 1u, &rel32, sizeof(rel32));
    for (std::size_t i = 5u; i < stolen; ++i) {
        target_bytes[i] = 0x90u;
    }

    DWORD ignored_protect = 0;
    VirtualProtect(target_bytes, stolen, old_protect, &ignored_protect);
    FlushInstructionCache(GetCurrentProcess(), target_bytes, stolen);

    target_ = target;
    stub_page_ = page;
    trampoline_ = tramp;
    stolen_len_ = stolen;
    installed_ = true;
    return AudioDetourStatus::Installed;
#else
    return AudioDetourStatus::UnsupportedPlatform;
#endif
}

bool AudioMethodDetour::Uninstall() noexcept {
    if (!installed_) {
        return false;
    }

#if defined(_WIN32) && defined(_M_X64)
    auto* target_bytes = reinterpret_cast<std::uint8_t*>(target_);
    DWORD old_protect = 0;
    if (VirtualProtect(target_bytes, stolen_len_, PAGE_EXECUTE_READWRITE, &old_protect) != 0) {
        std::memcpy(target_bytes, original_bytes_.data(), stolen_len_);
        DWORD ignored_protect = 0;
        VirtualProtect(target_bytes, stolen_len_, old_protect, &ignored_protect);
        FlushInstructionCache(GetCurrentProcess(), target_bytes, stolen_len_);
    }
    if (stub_page_ != nullptr) {
        VirtualFree(stub_page_, 0u, MEM_RELEASE);
    }
#endif

    target_ = nullptr;
    stub_page_ = nullptr;
    trampoline_ = nullptr;
    stolen_len_ = 0u;
    installed_ = false;
    return true;
}

}  // namespace single_window::adapters::audio::fmod
