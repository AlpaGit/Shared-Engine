#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace shared_engine {

struct OcclusionRect {
    std::int32_t left = 0;
    std::int32_t top = 0;
    std::int32_t right = 0;
    std::int32_t bottom = 0;

    constexpr bool Empty() const noexcept { return right <= left || bottom <= top; }
};

// Tracks uncovered sub-rectangles of a target window as opaque windows above it
// in Z-order are subtracted. Uses a fixed stack buffer and falls back
// conservatively (retaining an unsplit piece) if fragmentation exceeds capacity,
// so a visible window is never falsely classified as covered.
class OcclusionCoverage {
public:
    static constexpr std::size_t MaxPieces = 64;

    explicit constexpr OcclusionCoverage(OcclusionRect target) noexcept {
        if (!target.Empty()) {
            pieces_[0] = target;
            count_ = 1;
        }
    }

    constexpr bool Covered() const noexcept { return count_ == 0; }

    constexpr bool AddOccluder(OcclusionRect occluder) noexcept {
        if (count_ == 0) return true;
        if (occluder.Empty()) return false;

        std::array<OcclusionRect, MaxPieces> next{};
        std::size_t nextCount = 0;
        for (std::size_t i = 0; i < count_; ++i) {
            const std::size_t remainingTail = count_ - 1 - i;
            const auto& r = pieces_[i];
            const std::int32_t ix0 = (std::max)(r.left, occluder.left);
            const std::int32_t iy0 = (std::max)(r.top, occluder.top);
            const std::int32_t ix1 = (std::min)(r.right, occluder.right);
            const std::int32_t iy1 = (std::min)(r.bottom, occluder.bottom);
            if (ix0 >= ix1 || iy0 >= iy1) {
                next[nextCount++] = r;
                continue;
            }
            std::array<OcclusionRect, 4> strips{};
            std::size_t stripCount = 0;
            if (iy0 > r.top) strips[stripCount++] = {r.left, r.top, r.right, iy0};
            if (iy1 < r.bottom) strips[stripCount++] = {r.left, iy1, r.right, r.bottom};
            if (ix0 > r.left) strips[stripCount++] = {r.left, iy0, ix0, iy1};
            if (ix1 < r.right) strips[stripCount++] = {ix1, iy0, r.right, iy1};

            if (nextCount + stripCount + remainingTail <= MaxPieces) {
                for (std::size_t k = 0; k < stripCount; ++k) next[nextCount++] = strips[k];
            } else {
                // Keep the original piece unsplit rather than dropping uncovered area.
                next[nextCount++] = r;
            }
        }
        pieces_ = next;
        count_ = nextCount;
        return count_ == 0;
    }

private:
    std::array<OcclusionRect, MaxPieces> pieces_{};
    std::size_t count_ = 0;
};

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
