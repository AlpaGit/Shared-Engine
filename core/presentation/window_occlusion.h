#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace shared_engine {

template<class Window, std::size_t Count>
class WindowOcclusion {
public:
    using Windows = std::array<Window, Count>;

    template<class Probe>
    void Refresh(std::uint64_t nowMs, Window foreground, const Windows& windows, Probe probe) {
        // A newly drawable window can also cover other windows, even without taking focus.
        if (valid_ && nowMs - sampledAt_ < refreshMs && foreground == foreground_ && windows == windows_)
            return;

        valid_ = true;
        sampledAt_ = nowMs;
        foreground_ = foreground;
        windows_ = windows;
        for (std::size_t i = 0; i < Count; ++i)
            covered_[i] = windows[i] != Window{} && probe(windows[i], foreground);
    }

    void Invalidate() { valid_ = false; }

    bool Covered(std::size_t index) const {
        return index < Count && covered_[index];
    }

private:
    static constexpr std::uint64_t refreshMs = 200;
    Windows windows_{};
    std::array<bool, Count> covered_{};
    Window foreground_{};
    std::uint64_t sampledAt_ = 0;
    bool valid_ = false;
};

} // namespace shared_engine
