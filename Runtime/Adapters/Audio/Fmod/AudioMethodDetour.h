#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace single_window::adapters::audio::fmod {

enum class AudioDetourStatus : std::uint8_t {
    Installed = 0,
    InvalidArguments = 1,
    UnsupportedPlatform = 2,
    AlreadyInstalled = 3,
    UnsupportedPrologue = 4,
    TrampolineAllocationFailed = 5,
    MemoryProtectFailed = 6,
};

// Computes the safe non-RIP-relative x64 prologue prefix length >= 5 bytes at target_code.
std::size_t MeasureSafeAudioPrologueBytes(const std::uint8_t* target_code, std::size_t max_bytes) noexcept;

// Reversible x64 inline detour confined strictly to Adapters/Audio/Fmod (zero cross-adapter links).
class AudioMethodDetour final {
public:
    AudioMethodDetour() noexcept = default;
    ~AudioMethodDetour();

    AudioMethodDetour(const AudioMethodDetour&) = delete;
    AudioMethodDetour& operator=(const AudioMethodDetour&) = delete;

    AudioDetourStatus Install(void* target, void* detour) noexcept;
    bool Uninstall() noexcept;

    bool IsInstalled() const noexcept { return installed_; }
    void* Target() const noexcept { return target_; }
    void* Trampoline() const noexcept { return trampoline_; }

private:
    static constexpr std::size_t kMaxStolenBytes = 16u;

    void* target_ = nullptr;
    void* stub_page_ = nullptr;
    void* trampoline_ = nullptr;
    std::array<std::uint8_t, kMaxStolenBytes> original_bytes_{};
    std::size_t stolen_len_ = 0u;
    bool installed_ = false;
};

}  // namespace single_window::adapters::audio::fmod
