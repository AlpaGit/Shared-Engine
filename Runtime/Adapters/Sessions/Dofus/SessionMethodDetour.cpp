#include "Runtime/Adapters/Sessions/Dofus/SessionMethodDetour.h"

#include <climits>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace single_window::adapters::sessions::dofus {

namespace {

std::size_t DecodeSafeX64Insn(
    const std::uint8_t* code,
    std::size_t avail,
    bool& is_rip_cmp_imm8,
    std::int32_t& out_disp32) noexcept {
    is_rip_cmp_imm8 = false;
    out_disp32 = 0;
    if (code == nullptr || avail == 0u) {
        return 0u;
    }

    // IL2CPP once-init guard: cmp byte ptr [rip + disp32], imm8 (80 3D xx xx xx xx imm8).
    if (avail >= 7u && code[0] == 0x80u && code[1] == 0x3Du) {
        std::memcpy(&out_disp32, code + 2u, sizeof(out_disp32));
        is_rip_cmp_imm8 = true;
        return 7u;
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
        if (modrm == 0xECu || modrm == 0xC4u) {
            return i + 3u;
        }
        return 0u;
    }
    if (rex_w && op == 0x81u && i + 6u <= avail && code[i + 1u] == 0xECu) {
        return i + 6u;
    }
    if (op == 0x88u || op == 0x89u || op == 0x8Bu || op == 0x8Du || op == 0x31u || op == 0x33u) {
        if (i + 2u > avail) {
            return 0u;
        }
        const std::uint8_t modrm = code[i + 1u];
        const std::uint8_t mod = (modrm >> 6u) & 0x03u;
        const std::uint8_t rm = modrm & 0x07u;
        if (mod == 3u) {
            // LEA requires a memory operand; mod == 3 is #UD on x64.
            return (op == 0x8Du) ? 0u : (i + 2u);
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

    // Stay within +/- 1.5 GiB so 32-bit signed rel32 JMP and rebased RIP disp32 never overflow.
    constexpr std::uintptr_t kMaxSpan = 0x60000000ULL;
    const std::uintptr_t lo = (target_addr > kMaxSpan + min_addr) ? (target_addr - kMaxSpan) : min_addr;
    const std::uintptr_t hi = (max_addr > target_addr + kMaxSpan) ? (target_addr + kMaxSpan) : max_addr;

    for (std::uintptr_t offset = gran; offset < kMaxSpan; offset += gran) {
        if (target_addr + offset <= hi) {
            const std::uintptr_t cand = (target_addr + offset) & ~(gran - 1u);
            if (void* mem = VirtualAlloc(
                    reinterpret_cast<void*>(cand),
                    0x1000u,
                    MEM_COMMIT | MEM_RESERVE,
                    PAGE_READWRITE)) {
                return mem;
            }
        }
        if (target_addr >= offset + lo) {
            const std::uintptr_t cand = (target_addr - offset) & ~(gran - 1u);
            if (void* mem = VirtualAlloc(
                    reinterpret_cast<void*>(cand),
                    0x1000u,
                    MEM_COMMIT | MEM_RESERVE,
                    PAGE_READWRITE)) {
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

RelocatedProloguePlan AnalyzeSafeX64Prologue(
    const std::uint8_t* target_code,
    std::size_t max_bytes) noexcept {
    RelocatedProloguePlan plan{};
    if (target_code == nullptr || max_bytes < 5u) {
        return plan;
    }

    std::size_t total = 0u;
    while (total < 5u) {
        bool is_rip_cmp = false;
        std::int32_t disp32 = 0;
        const std::size_t insn = DecodeSafeX64Insn(
            target_code + total, max_bytes - total, is_rip_cmp, disp32);
        if (insn == 0u || total + insn > max_bytes) {
            return {};
        }
        if (is_rip_cmp) {
            if (plan.has_rip_cmp_imm8) {
                return {};
            }
            plan.has_rip_cmp_imm8 = true;
            plan.rip_cmp_offset = total;
            plan.original_disp32 = disp32;
        }
        total += insn;
    }
    plan.stolen_bytes = total;
    return plan;
}

bool EmitRelocatedPrologue(
    const std::uint8_t* source_bytes,
    std::uintptr_t source_addr,
    const RelocatedProloguePlan& plan,
    std::uint8_t* dst_trampoline,
    std::uintptr_t dst_addr) noexcept {
    if (source_bytes == nullptr || dst_trampoline == nullptr ||
        plan.stolen_bytes < 5u || plan.stolen_bytes > 16u) {
        return false;
    }
    std::memcpy(dst_trampoline, source_bytes, plan.stolen_bytes);
    if (plan.has_rip_cmp_imm8) {
        if (plan.rip_cmp_offset + 7u > plan.stolen_bytes) {
            return false;
        }
        // Instruction is 7 bytes; RIP points to instruction end during execution.
        const std::intptr_t old_next_rip =
            static_cast<std::intptr_t>(source_addr + plan.rip_cmp_offset + 7u);
        const std::intptr_t abs_target =
            old_next_rip + static_cast<std::intptr_t>(plan.original_disp32);
        const std::intptr_t new_next_rip =
            static_cast<std::intptr_t>(dst_addr + plan.rip_cmp_offset + 7u);
        const std::intptr_t new_disp = abs_target - new_next_rip;
        if (new_disp < INT32_MIN || new_disp > INT32_MAX) {
            return false;
        }
        const std::int32_t rebased = static_cast<std::int32_t>(new_disp);
        std::memcpy(dst_trampoline + plan.rip_cmp_offset + 2u, &rebased, sizeof(rebased));
    }
    return true;
}

SessionMethodDetour::~SessionMethodDetour() {
    Uninstall();
}

SessionMethodDetour::SessionMethodDetour(SessionMethodDetour&& other) noexcept
    : target_(other.target_),
      stub_page_(other.stub_page_),
      trampoline_(other.trampoline_),
      original_bytes_(other.original_bytes_),
      stolen_len_(other.stolen_len_),
      installed_(other.installed_) {
    other.target_ = nullptr;
    other.stub_page_ = nullptr;
    other.trampoline_ = nullptr;
    other.stolen_len_ = 0u;
    other.installed_ = false;
}

SessionMethodDetour& SessionMethodDetour::operator=(SessionMethodDetour&& other) noexcept {
    if (this != &other) {
        Uninstall();
        target_ = other.target_;
        stub_page_ = other.stub_page_;
        trampoline_ = other.trampoline_;
        original_bytes_ = other.original_bytes_;
        stolen_len_ = other.stolen_len_;
        installed_ = other.installed_;
        other.target_ = nullptr;
        other.stub_page_ = nullptr;
        other.trampoline_ = nullptr;
        other.stolen_len_ = 0u;
        other.installed_ = false;
    }
    return *this;
}

SessionDetourStatus SessionMethodDetour::Install(void* target, void* detour) noexcept {
    if (installed_) {
        return SessionDetourStatus::AlreadyInstalled;
    }
    if (target == nullptr || detour == nullptr) {
        return SessionDetourStatus::InvalidArguments;
    }

#if defined(_WIN32) && defined(_M_X64)
    auto* target_bytes = reinterpret_cast<std::uint8_t*>(target);
    const auto plan = AnalyzeSafeX64Prologue(target_bytes, kMaxStolenBytes);
    if (plan.stolen_bytes < 5u || plan.stolen_bytes > kMaxStolenBytes) {
        return SessionDetourStatus::UnsupportedPrologue;
    }

    void* page = AllocateNearTrampolinePage(target);
    if (page == nullptr) {
        return SessionDetourStatus::TrampolineAllocationFailed;
    }

    auto* stub = reinterpret_cast<std::uint8_t*>(page);
    WriteAbsJump(stub, detour);
    auto* tramp = stub + 32u;
    if (!EmitRelocatedPrologue(
            target_bytes,
            reinterpret_cast<std::uintptr_t>(target_bytes),
            plan,
            tramp,
            reinterpret_cast<std::uintptr_t>(tramp))) {
        VirtualFree(page, 0u, MEM_RELEASE);
        return SessionDetourStatus::TrampolineAllocationFailed;
    }
    WriteAbsJump(tramp + plan.stolen_bytes, target_bytes + plan.stolen_bytes);

    const std::intptr_t rel = reinterpret_cast<std::intptr_t>(stub) -
                              reinterpret_cast<std::intptr_t>(target_bytes + 5u);
    if (rel < INT32_MIN || rel > INT32_MAX) {
        VirtualFree(page, 0u, MEM_RELEASE);
        return SessionDetourStatus::TrampolineAllocationFailed;
    }

    // Seal trampoline page read+execute (W^X) before exposing it via the target jump.
    DWORD stub_old_protect = 0;
    if (VirtualProtect(page, 0x1000u, PAGE_EXECUTE_READ, &stub_old_protect) == 0) {
        VirtualFree(page, 0u, MEM_RELEASE);
        return SessionDetourStatus::MemoryProtectFailed;
    }
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000u);

    DWORD old_protect = 0;
    if (VirtualProtect(target_bytes, plan.stolen_bytes, PAGE_EXECUTE_READWRITE, &old_protect) == 0) {
        VirtualFree(page, 0u, MEM_RELEASE);
        return SessionDetourStatus::MemoryProtectFailed;
    }

    std::memcpy(original_bytes_.data(), target_bytes, plan.stolen_bytes);
    target_bytes[0] = 0xE9u;
    const std::int32_t rel32 = static_cast<std::int32_t>(rel);
    std::memcpy(target_bytes + 1u, &rel32, sizeof(rel32));
    for (std::size_t i = 5u; i < plan.stolen_bytes; ++i) {
        target_bytes[i] = 0x90u;
    }

    DWORD ignored_protect = 0;
    VirtualProtect(target_bytes, plan.stolen_bytes, old_protect, &ignored_protect);
    FlushInstructionCache(GetCurrentProcess(), target_bytes, plan.stolen_bytes);

    target_ = target;
    stub_page_ = page;
    trampoline_ = tramp;
    stolen_len_ = plan.stolen_bytes;
    installed_ = true;
    return SessionDetourStatus::Installed;
#else
    return SessionDetourStatus::UnsupportedPlatform;
#endif
}

bool SessionMethodDetour::Uninstall() noexcept {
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

}  // namespace single_window::adapters::sessions::dofus
