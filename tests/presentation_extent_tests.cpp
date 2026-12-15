#include "presentation/presentation_extent.h"
#include "test_check.h"

#include <atomic>
#include <limits>
#include <thread>

using shared_engine::SharedPresentationExtent;

namespace {
void CheckTextureLimits() {
    constexpr int edges[] = {1, 2, 1080, 2160, 2879, 2880, 2881, 3840, 4095, 4096, 4097,
                             7680, 16384, std::numeric_limits<int>::max()};
    for (const int width : edges) {
        for (const int height : edges) {
            const auto size = shared_engine::FitViewRenderExtent(width, height);
            CHECK(size.width > 0 && size.width <= 4096);
            CHECK(size.height > 0 && size.height <= 4096);
            CHECK(std::uint64_t{size.width} * size.height <= 8'294'400);
            const auto rotated = shared_engine::FitViewRenderExtent(height, width);
            CHECK(size.width == rotated.height && size.height == rotated.width);
            if (width <= 4096 && height <= 4096 && std::int64_t{width} * height <= 8'294'400) {
                CHECK(size.width == static_cast<unsigned>(width) && size.height == static_cast<unsigned>(height));
            }
            // Cross products measure the rounding error without floating-point division.
            const auto difference = std::int64_t{size.width} * height - std::int64_t{size.height} * width;
            const auto longest = width > height ? width : height;
            CHECK(difference > -longest && difference < longest);
        }
    }
}
} // namespace

int main() {
    CheckTextureLimits();
    using shared_engine::FitViewRenderExtent;
    constexpr auto invalid = FitViewRenderExtent(-1, 200);
    static_assert(invalid.width == 0 && invalid.height == 0);
    static_assert(FitViewRenderExtent(100, 0).width == 0 && FitViewRenderExtent(100, 0).height == 0);
    constexpr auto native = FitViewRenderExtent(3840, 2160);
    static_assert(native.width == 3840 && native.height == 2160);
    constexpr auto ultrawide = FitViewRenderExtent(5120, 1440);
    static_assert(ultrawide.width == 4096 && ultrawide.height == 1152);
    constexpr auto portrait = FitViewRenderExtent(1440, 5120);
    static_assert(portrait.width == 1152 && portrait.height == 4096);
    constexpr auto eightK = FitViewRenderExtent(7680, 4320);
    static_assert(eightK.width == 3840 && eightK.height == 2160);
    constexpr auto extreme = FitViewRenderExtent(std::numeric_limits<int>::max(), 1);
    static_assert(extreme.width == 4096 && extreme.height == 1);

    SharedPresentationExtent target;
    const auto empty = target.Load();
    CHECK(empty.width == 0 && empty.height == 0);

    constexpr auto maxDimension = std::numeric_limits<std::uint32_t>::max();
    target.Store(maxDimension, 4320);
    const auto wide = target.Load();
    CHECK(wide.width == maxDimension && wide.height == 4320);
    target.Store(1600, maxDimension);
    const auto tall = target.Load();
    CHECK(tall.width == 1600 && tall.height == maxDimension);

    // Observe both sizes across threads before the stress loop, even on a single core.
    std::atomic<unsigned> phase{0};
    std::atomic<bool> stop{false};
    std::thread resizer([&] {
        target.Store(1920, 1080);
        phase.store(1, std::memory_order_release);
        while (phase.load(std::memory_order_acquire) != 2) std::this_thread::yield();
        target.Store(800, 600);
        phase.store(3, std::memory_order_release);
        while (phase.load(std::memory_order_acquire) != 4) std::this_thread::yield();
        while (!stop.load(std::memory_order_acquire)) {
            target.Store(800, 600);
            target.Store(1920, 1080);
        }
    });
    while (phase.load(std::memory_order_acquire) != 1) std::this_thread::yield();
    const auto first = target.Load();
    CHECK(first.width == 1920 && first.height == 1080);
    phase.store(2, std::memory_order_release);
    while (phase.load(std::memory_order_acquire) != 3) std::this_thread::yield();
    const auto second = target.Load();
    CHECK(second.width == 800 && second.height == 600);
    phase.store(4, std::memory_order_release);
    for (int i = 0; i < 200000; ++i) {
        const auto size = target.Load();
        CHECK((size.width == 1920 && size.height == 1080) || (size.width == 800 && size.height == 600));
    }
    stop.store(true, std::memory_order_release);
    resizer.join();
}
