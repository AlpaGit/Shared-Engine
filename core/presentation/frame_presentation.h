#pragma once

#include <algorithm>
#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>

namespace shared_engine {

enum class ViewPresentation { Inactive, Loading, Foreground, Covered, VisibleBackground };

template <std::size_t ViewCount>
struct FramePresentation {
    std::bitset<ViewCount> render;
    std::size_t visibleCount = 0;
};

inline constexpr std::size_t CoveredPreviewFrameInterval = 12;
inline constexpr std::uint64_t CoveredPreviewMinIntervalMs = 150;
inline constexpr std::uint64_t NeutralHostMinIntervalMs = 1000;

// Frame counts alone let previews run too often at high refresh rates.
// At 60 Hz, leave room for GetTickCount64 rounding within the 200 ms preview interval.
inline bool AllowThrottledRender(std::uint64_t nowMs, std::uint64_t& lastRenderMs,
                                 std::uint64_t minIntervalMs) noexcept {
    if (lastRenderMs != 0 && (nowMs - lastRenderMs) < minIntervalMs) return false;
    lastRenderMs = nowMs;
    return true;
}

template <std::size_t ViewCount>
FramePresentation<ViewCount> SchedulePresentation(std::uint64_t frame,
                                                 const std::array<ViewPresentation, ViewCount>& views,
                                                 bool primaryVisible) {
    constexpr std::size_t previewInterval = CoveredPreviewFrameInterval;
    static_assert(ViewCount > 0 && ViewCount <= previewInterval);

    FramePresentation<ViewCount> result;
    result.visibleCount = primaryVisible ? 1 : 0;
    std::array<std::size_t, ViewCount> background{};
    std::size_t backgroundCount = 0;

    for (std::size_t i = 0; i < ViewCount; ++i) {
        switch (views[i]) {
        case ViewPresentation::Loading:
            result.render.set(i);
            break;
        case ViewPresentation::Foreground:
            ++result.visibleCount;
            result.render.set(i);
            break;
        case ViewPresentation::Covered:
            // Stagger the previews across all slots so two covered views cannot share a phase.
            if (frame % previewInterval == i * previewInterval / ViewCount) result.render.set(i);
            break;
        case ViewPresentation::VisibleBackground:
            ++result.visibleCount;
            background[backgroundCount++] = i;
            break;
        case ViewPresentation::Inactive:
            break;
        }
    }

    const std::size_t baseInterval = result.visibleCount >= 4 ? 4 : 2;
    const auto turn = frame % (std::max)(baseInterval, backgroundCount);
    if (turn < backgroundCount) result.render.set(background[static_cast<std::size_t>(turn)]);
    return result;
}

} // namespace shared_engine
