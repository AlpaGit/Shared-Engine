#include "display_fixture.h"
#include "presentation/window_placement.h"
#include "test_check.h"

namespace {
void CheckDisplayFallback(HWND window) {
    using shared_engine::AdjustWindowForDisplay;
    using shared_engine::display;
    display.window = window;
    const RECT initial = display.frame;
    RECT suggested{-1400, -180, -200, 720};
    display.failMonitor = true;
    CHECK(!AdjustWindowForDisplay(window, &suggested));
    CHECK(!AdjustWindowForDisplay(window, nullptr));
    display.failMonitor = false;
    display.failMove = true;
    CHECK(!AdjustWindowForDisplay(window, &suggested));
    display.failMove = false;
    const auto work = display.secondary.rcWork;
    // Transient zero extents during a mode switch must leave the last usable frame intact.
    for (RECT invalid : {RECT{10, 10, 10, 400}, RECT{10, 10, 400, 10}}) {
        CHECK(!AdjustWindowForDisplay(window, &invalid));
        CHECK(!shared_engine::WindowNeedsDisplayAdjustment(invalid, work, false, false));
        CHECK(!shared_engine::WindowNeedsDisplayAdjustment(initial, invalid, false, false));
        RECT candidate = initial;
        CHECK(!shared_engine::FitWindowToMonitor(candidate, invalid, false));
        CHECK(EqualRect(&candidate, &initial));
        CHECK(!shared_engine::FitWindowToMonitor(invalid, work, true));
        display.secondary.rcWork = invalid;
        CHECK(!AdjustWindowForDisplay(window, &suggested));
    }
    display.expect(initial);
    CHECK(!display.moves);

    display.secondary.rcWork = work;
    CHECK(AdjustWindowForDisplay(window, &suggested));
    display.expect(suggested);
    CHECK(!AdjustWindowForDisplay(window, nullptr));
    // Keep the suggested origin during the drag. Repair inaccessible chrome on display change.
    RECT spanning{-240, 32, 960, 932};
    CHECK(AdjustWindowForDisplay(window, &spanning));
    display.expect(spanning);
    CHECK(!AdjustWindowForDisplay(window, nullptr));
    display.frame = {1856, 100, 2656, 700};
    CHECK(!AdjustWindowForDisplay(window, nullptr));
    OffsetRect(&display.frame, 1, 0);
    CHECK(AdjustWindowForDisplay(window, nullptr));
    display.expect({1120, 100, 1920, 700});

    display.secondary.rcMonitor = {1920, -480, 3000, 1440};
    display.secondary.rcWork = {1960, -480, 3000, 1440};
    RECT oversized{1920, -480, 3840, 1680};
    CHECK(AdjustWindowForDisplay(window, &oversized));
    display.expect({1920, -480, 2960, 1440});
    display.connected = false;
    const auto restoredWork = display.primary.rcWork;
    for (const RECT& invalid : {RECT{INT32_MIN, 0, INT32_MAX, 1080}, RECT{0, INT32_MIN, 1920, INT32_MAX}}) {
        display.primary.rcWork = invalid;
        CHECK(!AdjustWindowForDisplay(window, nullptr));
        CHECK(!AdjustWindowForDisplay(window, &initial));
        display.expect({1920, -480, 2960, 1440});
    }
    display.primary.rcWork = restoredWork;
    CHECK(AdjustWindowForDisplay(window, nullptr));
    display.expect({440, 0, 1480, 1040});
    CHECK(!AdjustWindowForDisplay(window, nullptr));
    display = {};
}
} // namespace

int main() {
    using shared_engine::FitWindowToMonitor;
    constexpr RECT leftMonitor{-2560, -360, 0, 1080};
    constexpr RECT workArea{-2560, -360, 0, 1032};
    RECT normal{-2300, -200, -900, 600};
    const RECT original = normal;
    CHECK(FitWindowToMonitor(normal, workArea, false));
    CHECK(EqualRect(&normal, &original));

    RECT scaled{-1600, 0, 200, 1200};
    CHECK(FitWindowToMonitor(scaled, workArea, false));
    CHECK(scaled.right == 0 && scaled.bottom == 1032);
    CHECK(scaled.left == -1800 && scaled.top == -168);
    CHECK(FitWindowToMonitor(scaled, leftMonitor, true));
    CHECK(EqualRect(&scaled, &leftMonitor));

    RECT large{0, 0, 3840, 2160};
    CHECK(FitWindowToMonitor(large, workArea, false));
    CHECK(EqualRect(&large, &workArea));
    RECT empty{};
    CHECK(!FitWindowToMonitor(empty, workArea, false));
    CHECK(!FitWindowToMonitor(normal, empty, true));

    RECT oversized{INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX};
    CHECK(!FitWindowToMonitor(normal, oversized, false));
    CHECK(EqualRect(&normal, &original));
    CHECK(FitWindowToMonitor(oversized, workArea, false));
    CHECK(EqualRect(&oversized, &workArea));
    for (LONG dpi : {96, 120, 144, 168, 192, 240, 288}) {
        for (const auto& area : {workArea, RECT{0, -2160, 3840, 0}, RECT{1920, 0, 3000, 1920}}) {
            const LONG width = MulDiv(800, dpi, 96);
            const LONG height = MulDiv(600, dpi, 96);
            RECT frame{8000, 8000, 8000 + width, 8000 + height};
            CHECK(FitWindowToMonitor(frame, area, false, true));
            CHECK(frame.left >= area.left && frame.top >= area.top);
            CHECK(frame.right <= area.right && frame.bottom <= area.bottom);
            CHECK(frame.right - frame.left == (std::min)(width, area.right - area.left));
            CHECK(frame.bottom - frame.top == (std::min)(height, area.bottom - area.top));
            CHECK((frame.left - area.left) == (area.right - frame.right));
            CHECK((frame.top - area.top) == (area.bottom - frame.bottom));
            const RECT centered = frame;
            CHECK(FitWindowToMonitor(frame, area, false));
            CHECK(EqualRect(&frame, &centered));
        }
    }

    using shared_engine::WindowNeedsDisplayAdjustment;
    constexpr RECT monitor1080{0, 0, 1920, 1080};
    constexpr RECT work1080{0, 0, 1920, 1040};
    CHECK(!WindowNeedsDisplayAdjustment(RECT{100, 100, 1100, 700}, work1080, false, true));
    // Borderless view after a resolution change from 4K to 1080p.
    CHECK(WindowNeedsDisplayAdjustment(RECT{0, 0, 3840, 2160}, monitor1080, true, true));
    CHECK(!WindowNeedsDisplayAdjustment(monitor1080, monitor1080, true, true));
    CHECK(WindowNeedsDisplayAdjustment(RECT{0, -120, 1920, 960}, monitor1080, true, true));
    CHECK(WindowNeedsDisplayAdjustment(work1080, monitor1080, true, true));
    CHECK(WindowNeedsDisplayAdjustment(monitor1080, work1080, false, true));
    // The window overlaps the monitor but its title bar is unreachable.
    CHECK(WindowNeedsDisplayAdjustment(RECT{100, -120, 900, 480}, work1080, false, true));
    CHECK(WindowNeedsDisplayAdjustment(RECT{0, 0, 2560, 1440}, work1080, false, true));
    // A reachable title bar allows a partial overhang.
    CHECK(!WindowNeedsDisplayAdjustment(RECT{1600, 80, 2400, 680}, work1080, false, true));
    CHECK(!WindowNeedsDisplayAdjustment(RECT{40, 1008, 840, 1608}, work1080, false, true));
    CHECK(WindowNeedsDisplayAdjustment(RECT{40, 1009, 840, 1609}, work1080, false, true));
    CHECK(WindowNeedsDisplayAdjustment(RECT{5000, 5000, 5800, 5600}, work1080, false, false));

    // Exercise SetWindowPos without taking focus.
    HWND window = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPEDWINDOW,
                                  0, 0, 300, 240, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    CHECK(window);
    RECT suggested{30, 30, 430, 330};
    CHECK(shared_engine::AdjustWindowForDisplay(window, &suggested));
    RECT actual{};
    CHECK(GetWindowRect(window, &actual));
    CHECK(actual.right - actual.left == 400 && actual.bottom - actual.top == 300);
    CHECK(!IsWindowVisible(window));
    // A captioned popup still uses the work area, unlike a borderless fullscreen view.
    CHECK(SetWindowLongPtrW(window, GWL_STYLE, WS_POPUP | WS_CAPTION));
    CheckDisplayFallback(window);
    CHECK(DestroyWindow(window));
    CHECK(!shared_engine::AdjustWindowForDisplay(nullptr, nullptr));
}
