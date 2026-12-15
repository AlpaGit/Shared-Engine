#include "presentation/frame_sample.h"
#include "test_check.h"

int main() {
    shared_engine::FrameSample sample;
    CHECK(!sample.Observe(1, 0, 0));
    CHECK(!sample.Observe(0, 0, 1000));
    CHECK(!sample.Observe(1, 0, 1000));
    CHECK(!sample.Observe(118, 1180, 1000));
    sample.Interrupt();
    CHECK(!sample.Observe(1, 2000, 1000));
    CHECK(!sample.Observe(119, 2000, 1000));
    CHECK(!sample.Observe(60, 3000, 1000));
    CHECK(sample.Observe(60, 4000, 1000) == 60u);
    sample.Interrupt();
    CHECK(sample.Complete());
    CHECK(!sample.Observe(1, 5000, 1000));

    shared_engine::FrameSample software;
    for (int frame = 0; frame < 119; ++frame) CHECK(!software.Observe(1, frame * 10, 1000));
    CHECK(software.Observe(1, 1190, 1000) == 100u);
}
