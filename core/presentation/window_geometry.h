#pragma once

#include <algorithm>
#include <cstdint>
#include <type_traits>

namespace shared_engine {

enum class WindowPosition { Constrain, Center, KeepOrigin };

// Adapters provide signed pixel edges in the same coordinate system.
// Monitors to the left of or above the primary one have negative origins.
template<class Rect>
constexpr bool HasWindowArea(const Rect& rect) noexcept {
    using Edge = decltype(rect.left);
    static_assert(std::is_signed_v<Edge> && std::is_integral_v<Edge> && sizeof(Edge) == 4);
    return rect.right > rect.left && rect.bottom > rect.top;
}

template<class Rect>
constexpr bool PlaceWindow(Rect& frame, const Rect& area, bool borderless, WindowPosition position) noexcept {
    if (!HasWindowArea(area) || !HasWindowArea(frame)) return false;
    const auto availableWidth = std::int64_t{area.right} - area.left;
    const auto availableHeight = std::int64_t{area.bottom} - area.top;
    // Native window placement accepts signed 32-bit sizes even on x64.
    if (availableWidth > INT32_MAX || availableHeight > INT32_MAX) return false;
    if (borderless) {
        frame = area;
        return true;
    }

    using Edge = decltype(frame.left);
    const auto width = static_cast<Edge>((std::min)(std::int64_t{frame.right} - frame.left, availableWidth));
    const auto height = static_cast<Edge>((std::min)(std::int64_t{frame.bottom} - frame.top, availableHeight));
    if (position == WindowPosition::Center) {
        frame.left = area.left + static_cast<Edge>((availableWidth - width) / 2);
        frame.top = area.top + static_cast<Edge>((availableHeight - height) / 2);
    } else if (position == WindowPosition::Constrain) {
        frame.left = std::clamp(frame.left, area.left, area.right - width);
        frame.top = std::clamp(frame.top, area.top, area.bottom - height);
    }
    frame.right = frame.left + width;
    frame.bottom = frame.top + height;
    return true;
}

template<class Rect>
constexpr bool WindowNeedsDisplayAdjustment(const Rect& frame, const Rect& area,
                                            bool borderless, bool onAnyMonitor) noexcept {
    if (!HasWindowArea(area) || !HasWindowArea(frame)) return false;
    if (!onAnyMonitor) return true;
    if (borderless) {
        return frame.left != area.left || frame.top != area.top
            || frame.right != area.right || frame.bottom != area.bottom;
    }
    const auto width = std::int64_t{frame.right} - frame.left;
    const auto height = std::int64_t{frame.bottom} - frame.top;
    if (width > std::int64_t{area.right} - area.left || height > std::int64_t{area.bottom} - area.top)
        return true;
    // Widen before subtracting near the negative limit of the desktop.
    constexpr std::int64_t minTitleVisible = 32;
    if (frame.top < area.top || std::int64_t{area.bottom} - frame.top < minTitleVisible) return true;
    const auto overlap = std::int64_t{(std::min)(frame.right, area.right)} - (std::max)(frame.left, area.left);
    return overlap < (std::min)(width, std::int64_t{64});
}

} // namespace shared_engine
