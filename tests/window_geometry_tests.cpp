#include "presentation/window_geometry.h"
#include "test_check.h"

namespace {
using shared_engine::PlaceWindow;
using shared_engine::WindowNeedsDisplayAdjustment;
using shared_engine::WindowPosition;

struct Bounds {
    std::int32_t left, top, right, bottom;
};

constexpr bool Same(Bounds a, Bounds b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

void CheckPlacement() {
    constexpr Bounds area{-1920, -180, 0, 900};
    Bounds frame{-240, 32, 960, 1232};
    CHECK(PlaceWindow(frame, area, false, WindowPosition::KeepOrigin));
    CHECK(Same(frame, {-240, 32, 960, 1112}));
    CHECK(PlaceWindow(frame, area, false, WindowPosition::Constrain));
    CHECK(Same(frame, {-1200, -180, 0, 900}));
    CHECK(PlaceWindow(frame, area, true, WindowPosition::KeepOrigin));
    CHECK(Same(frame, area));

    for (const Bounds screen : {area, Bounds{1920, 0, 3000, 1920}, Bounds{0, -2160, 3840, 0}}) {
        for (const int dpi : {96, 120, 144, 168, 192, 240, 288}) {
            frame = {8000, 8000, 8000 + 800 * dpi / 96, 8000 + 600 * dpi / 96};
            CHECK(PlaceWindow(frame, screen, false, WindowPosition::Center));
            CHECK(frame.left >= screen.left && frame.top >= screen.top);
            CHECK(frame.right <= screen.right && frame.bottom <= screen.bottom);
            CHECK(frame.left - screen.left == screen.right - frame.right);
            CHECK(frame.top - screen.top == screen.bottom - frame.bottom);
            CHECK(frame.right - frame.left == (std::min)(800 * dpi / 96, screen.right - screen.left));
            CHECK(frame.bottom - frame.top == (std::min)(600 * dpi / 96, screen.bottom - screen.top));
            CHECK(!WindowNeedsDisplayAdjustment(frame, screen, false, true));
            const auto centered = frame;
            CHECK(PlaceWindow(frame, screen, false, WindowPosition::Constrain));
            CHECK(Same(frame, centered));
        }
    }
}

void CheckVisibility() {
    constexpr Bounds screen{0, 0, 1920, 1040};
    CHECK(!WindowNeedsDisplayAdjustment(Bounds{1856, 1008, 2256, 1308}, screen, false, true));
    CHECK(WindowNeedsDisplayAdjustment(Bounds{1857, 1008, 2257, 1308}, screen, false, true));
    CHECK(WindowNeedsDisplayAdjustment(Bounds{1856, 1009, 2256, 1309}, screen, false, true));
    CHECK(WindowNeedsDisplayAdjustment(screen, screen, false, false));
    CHECK(!WindowNeedsDisplayAdjustment(screen, screen, true, true));
    CHECK(WindowNeedsDisplayAdjustment(Bounds{0, 0, 1920, 1080}, screen, true, true));
}

void CheckCoordinateLimits() {
    constexpr Bounds full{INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX};
    constexpr Bounds screen{-1920, 0, 0, 1080};
    Bounds frame = screen;
    for (const auto invalid : {full, Bounds{}, Bounds{0, 10, 12, 4}}) {
        CHECK(!PlaceWindow(frame, invalid, false, WindowPosition::Center));
        CHECK(Same(frame, screen));
    }
    frame = full;
    CHECK(PlaceWindow(frame, screen, false, WindowPosition::Constrain));
    CHECK(Same(frame, screen));
    constexpr Bounds tiny{0, INT32_MIN, 100, INT32_MIN + 16};
    CHECK(WindowNeedsDisplayAdjustment(tiny, tiny, false, true));
}
} // namespace

int main() {
    CheckPlacement();
    CheckVisibility();
    CheckCoordinateLimits();
}
