#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace shared_engine {

struct FramePercentiles {
    std::uint32_t p50, p95, p99;
};

class FrameTimes {
public:
    static constexpr std::uint32_t WindowUs = 5'000'000;

    void Add(std::uint32_t us) noexcept {
        if (us < ShortLimitUs) {
            ++shortFrames_[us];
        } else if (longCount_ < longFrames_.size()) {
            longFrames_[longCount_++] = us;
        } else {
            // A caller that missed the reporting deadline must not publish a partial sample.
            invalid_ = true;
        }
        ++count_;
    }

    FramePercentiles Finish() noexcept {
        FramePercentiles result{};
        if (count_ && !invalid_) {
            std::sort(longFrames_.begin(), longFrames_.begin() + longCount_);
            result = {Percentile(50), Percentile(95), Percentile(99)};
        }
        shortFrames_.fill(0);
        count_ = longCount_ = 0;
        invalid_ = false;
        return result;
    }

private:
    // At most WindowUs / ShortLimitUs long frames fit before the frame that
    // closes the window. Shorter frames use exact microsecond bins at any FPS.
    static constexpr std::uint32_t ShortLimitUs = 2048;
    std::array<std::uint32_t, ShortLimitUs> shortFrames_{};
    std::array<std::uint32_t, WindowUs / ShortLimitUs + 1> longFrames_{};
    std::size_t count_ = 0;
    std::size_t longCount_ = 0;
    bool invalid_ = false;

    std::uint32_t Percentile(unsigned percent) const noexcept {
        auto rank = (count_ - 1) * percent / 100;
        const auto shortCount = count_ - longCount_;
        if (rank >= shortCount) return longFrames_[rank - shortCount];
        for (std::uint32_t us = 0; us < ShortLimitUs; ++us) {
            if (rank < shortFrames_[us]) return us;
            rank -= shortFrames_[us];
        }
        return 0;
    }
};

struct CpuUsage {
    double processPercent;
    double corePercent;
};

inline CpuUsage MeasureCpu(std::uint64_t previous100ns, std::uint64_t current100ns,
                           double seconds, unsigned processors) noexcept {
    if (!previous100ns || current100ns < previous100ns || !(seconds > 0) || !processors) {
        return {-1, -1};
    }
    const double cpuSeconds = static_cast<double>(current100ns - previous100ns) / 10'000'000.0;
    const double corePercent = cpuSeconds * 100.0 / seconds;
    return {(std::min)(100.0, corePercent / processors), corePercent};
}

} // namespace shared_engine
