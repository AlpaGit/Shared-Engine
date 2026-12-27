#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace single_window::adapters::lifecycle::dofus {

enum class DetourStatus : std::uint8_t {
    Installed = 0,
    InvalidArguments = 1,
    UnsupportedPlatform = 2,
    AlreadyInstalled = 3,
    UnsupportedPrologue = 4,
    TrampolineAllocationFailed = 5,
    MemoryProtectFailed = 6,
};

// Computes the safe non-RIP-relative x64 prologue prefix length >= 5 bytes
// at target_code. Returns 0 if the prologue cannot be relocated safely without
// rewriting RIP-relative displacements.
std::size_t MeasureSafeX64PrologueBytes(const std::uint8_t* target_code, std::size_t max_bytes) noexcept;

// Minimal, reversible x64 inline detour confined strictly to Lifecycle/Dofus.
// Allocates a near-module trampoline page, preserves original prologue bytes,
// and restores them verbatim on Uninstall() or destruction.
class InlineDetour {
public:
    InlineDetour() noexcept = default;
    ~InlineDetour();

    InlineDetour(const InlineDetour&) = delete;
    InlineDetour& operator=(const InlineDetour&) = delete;

    // Optional publish_trampoline receives the trampoline address with release
    // ordering BEFORE the target prologue is patched, preventing concurrent
    // callers from observing a null trampoline on first entry.
    DetourStatus Install(
        void* target,
        void* detour,
        std::atomic<void*>* publish_trampoline = nullptr) noexcept;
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

}  // namespace single_window::adapters::lifecycle::dofus
