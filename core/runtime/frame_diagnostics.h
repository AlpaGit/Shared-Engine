#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace shared_engine {

// Timers finish in chronological order on the frame thread. An outer call
// can finish after several disjoint inner calls have already been recorded.
// Share the fixed storage so a hot section can borrow space from idle ones.
template<std::size_t Sections, std::size_t Capacity = 4096>
class FrameIntervals {
    static_assert(Sections > 0 && Capacity > 0);
public:
    void Add(std::size_t section, std::uint64_t start, std::uint64_t end) noexcept {
        if (start >= end) return;
        auto& state = states_[section];
        while (state.head && ranges_[state.head - 1].end >= start) {
            auto& prior = ranges_[state.head - 1];
            state.total -= prior.end - prior.start;
            if (prior.start < start) start = prior.start;
            const auto index = state.head;
            state.head = prior.previous;
            prior.previous = free_;
            free_ = index;
        }
        std::size_t index = free_;
        if (index) {
            free_ = ranges_[index - 1].previous;
        } else if (used_ < Capacity) {
            index = ++used_;
        } else {
            // Retain a lower bound and mark the sample, never allocate in a frame.
            limited_ = true;
            return;
        }
        ranges_[index - 1] = {start, end, state.head};
        state.head = index;
        state.total += end - start;
    }

    std::uint64_t Total(std::size_t section) const noexcept { return states_[section].total; }
    bool Limited() const noexcept { return limited_; }
    void Reset() noexcept { states_ = {}; used_ = free_ = 0; limited_ = false; }

private:
    // One-based links make reset independent of capacity. Unlinked slots are never read.
    struct Range { std::uint64_t start, end; std::size_t previous; };
    struct State { std::uint64_t total; std::size_t head; };
    std::array<Range, Capacity> ranges_;
    std::array<State, Sections> states_{};
    std::size_t used_ = 0;
    std::size_t free_ = 0;
    bool limited_ = false;
};

struct SpikeBudget {
    unsigned regular = 0;
    unsigned extra = 0;
    unsigned omitted = 0;

    bool Admit(std::uint64_t elapsedUs, std::int64_t managedDeltaBytes) noexcept {
        if (regular < 8) {
            ++regular;
            return true;
        }
        // Keep a separate allowance for severe stalls late in a busy window.
        if (extra < 8 && (elapsedUs >= 150000 || managedDeltaBytes <= -64LL * 1024 * 1024)) {
            ++extra;
            return true;
        }
        ++omitted;
        return false;
    }
};

struct ManagedDrop {
    std::int64_t bytes = 0;
    std::int64_t remaining = 0;
    std::uint64_t frameUs = 0;
    double threadMs = -1;

    void Observe(std::int64_t before, std::int64_t after, std::uint64_t durationUs, double cpuMs) noexcept {
        if (after < 0 || before <= after || before - after < 64LL * 1024 * 1024 || before - after <= bytes)
            return;
        bytes = before - after;
        remaining = after;
        frameUs = durationUs;
        threadMs = cpuMs;
    }
};

// The phases on either side of the largest gap identify where unmeasured waits occur.
struct FrameWaitGap {
    static constexpr std::size_t FrameBoundary = static_cast<std::size_t>(-1);
    std::uint64_t lastTick = 0;
    std::size_t lastPhase = FrameBoundary;
    std::uint64_t maxGapTicks = 0;
    std::size_t gapAfter = FrameBoundary;
    std::size_t gapBefore = FrameBoundary;

    void BeginFrame(std::uint64_t now) noexcept {
        lastTick = now;
        lastPhase = FrameBoundary;
        maxGapTicks = 0;
        gapAfter = FrameBoundary;
        gapBefore = FrameBoundary;
    }

    void Observe(std::size_t phase, std::uint64_t start, std::uint64_t end) noexcept {
        if (lastTick && start > lastTick) {
            const auto gap = start - lastTick;
            if (gap > maxGapTicks) {
                maxGapTicks = gap;
                gapAfter = lastPhase;
                gapBefore = phase;
            }
        }
        if (end >= lastTick) {
            lastTick = end;
            lastPhase = phase;
        }
    }

    void EndFrame(std::uint64_t now) noexcept {
        if (lastTick && now > lastTick) {
            const auto gap = now - lastTick;
            if (gap > maxGapTicks) {
                maxGapTicks = gap;
                gapAfter = lastPhase;
                gapBefore = FrameBoundary;
            }
        }
    }
};

} // namespace shared_engine
