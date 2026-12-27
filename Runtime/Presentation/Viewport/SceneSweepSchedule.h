#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace single_window::presentation::viewport {

// Several view passes can share one engine frame. Only one periodic child scan
// is due per frame; transition checks do not consume the next scene's turn.
template <std::size_t Capacity>
class SceneSweepSchedule final {
    static_assert(Capacity > 0);
public:
    std::optional<std::size_t> Select(
        std::uint64_t frame, const std::array<bool, Capacity>& due) noexcept {
        if (last_frame_ == frame) return std::nullopt;
        last_frame_ = frame;
        for (std::size_t offset = 0; offset < Capacity; ++offset) {
            const auto index = (next_ + offset) % Capacity;
            if (due[index]) {
                next_ = (index + 1) % Capacity;
                return index;
            }
        }
        return std::nullopt;
    }

private:
    std::optional<std::uint64_t> last_frame_;
    std::size_t next_ = 0;
};

}  // namespace single_window::presentation::viewport
