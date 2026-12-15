#include "world/animator_pool.h"
#include "test_check.h"
#include <iterator>

int main() {
    using namespace shared_engine;

    constexpr unsigned byCoreCount[] = {0, 0, 0, 1, 1, 2, 2, 2, 2, 3, 3, 3, 4, 4, 4};
    for (unsigned cores = 0; cores <= 32; ++cores) {
        const unsigned expected = cores < std::size(byCoreCount) ? byCoreCount[cores] : 5;
        CHECK(ComputeExtraAnimatorWorkers(cores) == expected);
    }

    // An explicit zero keeps only the native worker.
    CHECK(ComputeExtraAnimatorWorkers(20, 0u) == 0);
    CHECK(ComputeExtraAnimatorWorkers(2, 3u) == 3);
    CHECK(ComputeExtraAnimatorWorkers(20, 8u) == 8);
    CHECK(ComputeExtraAnimatorWorkers(20, 99u) == MaxOverrideAnimatorWorkers);

    // Quiet queues need no extra workers.
    CHECK(ComputeActiveExtraAnimatorWorkers(-1, 5) == 0);
    CHECK(ComputeActiveExtraAnimatorWorkers(0, 5) == 0);
    constexpr int wakeAt[] = {16, 48, 96, 160, 240, 320, 400, 480};
    static_assert(std::size(wakeAt) == MaxOverrideAnimatorWorkers);
    for (unsigned limit = 0; limit <= MaxOverrideAnimatorWorkers; ++limit) {
        for (unsigned i = 0; i < limit; ++i) {
            CHECK(ComputeActiveExtraAnimatorWorkers(wakeAt[i] - 1, limit) == i);
            CHECK(ComputeActiveExtraAnimatorWorkers(wakeAt[i], limit) == i + 1);
        }
        CHECK(ComputeActiveExtraAnimatorWorkers(1000, limit) == limit);
    }

    // Each worker sleeps below its wake threshold. Both thresholds increase with the worker index.
    for (unsigned i = 0; i < MaxOverrideAnimatorWorkers; ++i) {
        CHECK(AnimatorWorkerSleepThreshold(i) < AnimatorWorkerWakeThreshold(i));
        if (i > 0) {
            CHECK(AnimatorWorkerWakeThreshold(i) > AnimatorWorkerWakeThreshold(i - 1));
            CHECK(AnimatorWorkerSleepThreshold(i) > AnimatorWorkerSleepThreshold(i - 1));
        }
    }
}
