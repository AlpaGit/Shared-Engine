#pragma once

#include <atomic>
#include <cstdint>

namespace shared_engine {

struct PresentationExtent {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

constexpr PresentationExtent FitViewRenderExtent(int width, int height) noexcept {
    constexpr std::uint32_t maximumDimension = 4096;
    constexpr std::uint64_t maximumPixels = 3840 * 2160;
    if (width <= 0 || height <= 0) return {};
    const auto w = static_cast<std::uint32_t>(width);
    const auto h = static_cast<std::uint32_t>(height);
    if (w <= maximumDimension && h <= maximumDimension && std::uint64_t{w} * h <= maximumPixels) {
        return {w, h};
    }

    const bool landscape = w >= h;
    const auto longest = landscape ? w : h;
    const auto shortest = landscape ? h : w;
    const auto shorterAt = [longest, shortest](std::uint32_t longer) {
        const auto scaled = static_cast<std::uint32_t>(std::uint64_t{longer} * shortest / longest);
        return scaled == 0 ? 1u : scaled;
    };

    // Keep the aspect ratio within a pixel while respecting both texture limits.
    std::uint32_t lower = 1;
    auto upper = longest < maximumDimension ? longest : maximumDimension;
    while (lower < upper) {
        const auto middle = (lower + upper + 1) / 2;
        if (std::uint64_t{middle} * shorterAt(middle) <= maximumPixels) {
            lower = middle;
        } else {
            upper = middle - 1;
        }
    }
    const auto shorter = shorterAt(lower);
    return landscape ? PresentationExtent{lower, shorter} : PresentationExtent{shorter, lower};
}

class SharedPresentationExtent {
public:
    void Store(std::uint32_t width, std::uint32_t height) noexcept {
        value_.store((static_cast<std::uint64_t>(width) << 32) | height, std::memory_order_relaxed);
    }

    [[nodiscard]] PresentationExtent Load() const noexcept {
        // The size carries no other state. One load prevents mixing two resize events.
        const auto value = value_.load(std::memory_order_relaxed);
        return {static_cast<std::uint32_t>(value >> 32), static_cast<std::uint32_t>(value)};
    }

private:
    std::atomic<std::uint64_t> value_{0};
};

} // namespace shared_engine
