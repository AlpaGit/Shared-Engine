#pragma once

#include <array>
#include <cstddef>

namespace shared_engine {

template <std::size_t SceneCount>
class SceneSweepSchedule {
public:
    constexpr int Select(int frame, const std::array<bool, SceneCount>& due) {
        if (frame == lastFrame) return -1;
        lastFrame = frame;
        for (std::size_t offset = 0; offset < SceneCount; ++offset) {
            const auto scene = (nextScene + offset) % SceneCount;
            if (due[scene]) {
                nextScene = (scene + 1) % SceneCount;
                return static_cast<int>(scene);
            }
        }
        return -1;
    }

private:
    int lastFrame = -1;
    std::size_t nextScene = 0;
};

} // namespace shared_engine
