#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace single_window::adapters::sessions::dofus {

enum class SessionDetourStatus : std::uint8_t {
    Installed = 0,
    InvalidArguments = 1,
    UnsupportedPlatform = 2,
    AlreadyInstalled = 3,
    UnsupportedPrologue = 4,
    TrampolineAllocationFailed = 5,
    MemoryProtectFailed = 6,
};

struct RelocatedProloguePlan {
    std::size_t stolen_bytes = 0u;
    bool has_rip_cmp_imm8 = false;
    std::size_t rip_cmp_offset = 0u;
    std::int32_t original_disp32 = 0;
};

// Inspects an x64 function prologue and computes a safe relocation plan >= 5 bytes.
// Supports standard non-RIP prologues plus the 7-byte IL2CPP once-init guard
// (`80 3D <rel32> <imm8>`, cmp byte ptr [rip+rel32], imm8) when it appears inside
// the first 5 bytes. Returns stolen_bytes == 0 on any unrecognized or unsafe opcode.
RelocatedProloguePlan AnalyzeSafeX64Prologue(
    const std::uint8_t* target_code,
    std::size_t max_bytes) noexcept;

// Relocates the analyzed prologue from source_addr into dst_trampoline (at dst_addr),
// rebasing any RIP-relative displacement. Returns false if the rebased displacement
// overflows signed 32-bit range or arguments are invalid.
bool EmitRelocatedPrologue(
    const std::uint8_t* source_bytes,
    std::uintptr_t source_addr,
    const RelocatedProloguePlan& plan,
    std::uint8_t* dst_trampoline,
    std::uintptr_t dst_addr) noexcept;

// Minimal, reversible x64 inline method-entry detour confined to Adapters/Sessions/Dofus.
// Preserves original prologue bytes and restores them verbatim on Uninstall() or destruction.
class SessionMethodDetour {
public:
    SessionMethodDetour() noexcept = default;
    ~SessionMethodDetour();

    SessionMethodDetour(const SessionMethodDetour&) = delete;
    SessionMethodDetour& operator=(const SessionMethodDetour&) = delete;
    SessionMethodDetour(SessionMethodDetour&& other) noexcept;
    SessionMethodDetour& operator=(SessionMethodDetour&& other) noexcept;

    SessionDetourStatus Install(void* target, void* detour) noexcept;
    bool Uninstall() noexcept;

    bool IsInstalled() const noexcept { return installed_; }
    void* Target() const noexcept { return target_; }
    void* Trampoline() const noexcept { return trampoline_; }
    std::size_t StolenLength() const noexcept { return stolen_len_; }

private:
    static constexpr std::size_t kMaxStolenBytes = 16u;

    void* target_ = nullptr;
    void* stub_page_ = nullptr;
    void* trampoline_ = nullptr;
    std::array<std::uint8_t, kMaxStolenBytes> original_bytes_{};
    std::size_t stolen_len_ = 0u;
    bool installed_ = false;
};

}  // namespace single_window::adapters::sessions::dofus
