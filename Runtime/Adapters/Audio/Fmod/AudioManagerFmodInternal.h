#pragma once

#include <cstdint>
#include <cstring>
#include <cwctype>
#include <string>

namespace single_window::adapters::audio::fmod::detail {

inline constexpr std::uint32_t kSyntheticMusicBit = 0x40000000u;

inline std::uint64_t PackMusicInstance(
    std::int32_t track_index, std::uint32_t music_identifier) noexcept {
    return static_cast<std::uint64_t>(static_cast<std::uint32_t>(track_index)) |
           (static_cast<std::uint64_t>(music_identifier) << 32u);
}

inline bool IsSyntheticMusicInstance(std::uint64_t packed) noexcept {
    const auto id = static_cast<std::uint32_t>(packed >> 32u);
    return (id & kSyntheticMusicBit) != 0u;
}

inline bool IsLegacyMultiWindowMuteSnapshot(const std::wstring& path) noexcept {
    if (path.empty()) {
        return false;
    }
    std::wstring lower;
    lower.reserve(path.size());
    for (wchar_t ch : path) {
        lower.push_back(static_cast<wchar_t>(std::towlower(ch)));
    }
    return lower.find(L"isnotmaster") != std::wstring::npos ||
           lower.find(L"hasnotfocus") != std::wstring::npos;
}

template <typename Fn>
inline Fn TrampolineAs(void* tramp) noexcept {
    Fn out = nullptr;
    if (tramp != nullptr) {
        std::memcpy(&out, &tramp, sizeof(out));
    }
    return out;
}

}  // namespace single_window::adapters::audio::fmod::detail
