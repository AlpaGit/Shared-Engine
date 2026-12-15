#pragma once

#include <cstdint>
#include <optional>

namespace shared_engine {

// Each measurement covers one continuous interval. A focus change discards
// an incomplete interval, but a completed sample is only reported once.
class FrameSample {
public:
    bool Complete() const noexcept { return frames_ >= targetFrames; }
    void Interrupt() noexcept {
        if (!Complete()) frames_ = 0;
    }

    std::optional<unsigned> Observe(std::uint64_t count, std::int64_t now, std::int64_t frequency) noexcept {
        if (!count || Complete() || frequency <= 0) return std::nullopt;
        if (!frames_) {
            start_ = now;
            frames_ = 1;
            return std::nullopt;
        }
        if (now <= start_) return std::nullopt;
        frames_ += count;
        if (!Complete()) return std::nullopt;
        return static_cast<unsigned>((frames_ - 1) * frequency / (now - start_));
    }

private:
    static constexpr unsigned targetFrames = 120;
    std::int64_t start_ = 0;
    std::uint64_t frames_ = 0;
};

} // namespace shared_engine
