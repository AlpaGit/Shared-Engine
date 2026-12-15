#include "world/scene_sweep_schedule.h"
#include "test_check.h"

#include <array>

int main() {
    shared_engine::SceneSweepSchedule<8> schedule;
    std::array<bool, 8> due{};
    CHECK(schedule.Select(0, due) == -1);
    due.fill(true);
    CHECK(schedule.Select(0, due) == -1);

    // Even when every scene needs work, one periodic sweep is allowed per frame.
    for (int frame = 1; frame <= 800; ++frame) {
        CHECK(schedule.Select(frame, due) == (frame - 1) % 8);
        CHECK(schedule.Select(frame, due) == -1);
    }

    due.fill(false);
    due[2] = true;
    due[6] = true;
    CHECK(schedule.Select(801, due) == 2);
    CHECK(schedule.Select(802, due) == 6);
    CHECK(schedule.Select(803, due) == 2);
}
