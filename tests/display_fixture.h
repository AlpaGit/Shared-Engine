#pragma once

#include "windows_api.h"
#include "test_check.h"

namespace shared_engine {

// The HWND and message dispatch are real. Only the active fixture supplies synthetic screen geometry.
struct DisplayFixture {
    HWND window{};
    RECT frame{100, 100, 900, 700};
    MONITORINFO primary{sizeof(MONITORINFO), {0, 0, 1920, 1080}, {0, 0, 1920, 1040}, MONITORINFOF_PRIMARY};
    MONITORINFO secondary{sizeof(MONITORINFO), {-2560, -360, 0, 1080}, {-2560, -360, 0, 1032}, 0};
    bool connected = true;
    bool minimized{}, maximized{}, failMonitor{}, failMove{};
    HWND capture{};
    ULONGLONG now = 10000;
    unsigned moves{};

    void resize(RECT bounds, WPARAM state = SIZE_RESTORED) {
        minimized = state == SIZE_MINIMIZED;
        maximized = state == SIZE_MAXIMIZED;
        if (!minimized) frame = bounds;
        SendMessageW(window, WM_SIZE, state, minimized ? 0 : MAKELPARAM(bounds.right - bounds.left, bounds.bottom - bounds.top));
    }

    void dpi(UINT value, RECT bounds) {
        SendMessageW(window, WM_DPICHANGED, MAKEWPARAM(value, value), reinterpret_cast<LPARAM>(&bounds));
    }

    void displayChanged() {
        SendMessageW(window, WM_DISPLAYCHANGE, 32, MAKELPARAM(primary.rcMonitor.right, primary.rcMonitor.bottom));
    }

    void expect(RECT bounds) const {
        CHECK(EqualRect(&frame, &bounds));
        CHECK(!IsWindowVisible(window));
    }
};

inline thread_local DisplayFixture display;

inline constexpr auto MonitorFromRect = [](const RECT* frame, DWORD mode) -> HMONITOR {
    if (!display.window) return ::MonitorFromRect(frame, mode);
    auto overlap = [&](const RECT& monitor) {
        RECT intersection{};
        if (!IntersectRect(&intersection, frame, &monitor)) return 0L;
        return (intersection.right - intersection.left) * (intersection.bottom - intersection.top);
    };
    const LONG mainArea = overlap(display.primary.rcMonitor);
    const LONG secondArea = display.connected ? overlap(display.secondary.rcMonitor) : 0;
    if (!mainArea && !secondArea && mode == MONITOR_DEFAULTTONULL) return nullptr;
    // Fully detached windows in these scenarios have just one remaining monitor.
    CHECK(mainArea || secondArea || !display.connected);
    return reinterpret_cast<HMONITOR>(secondArea > mainArea ? &display.secondary : &display.primary);
};

inline constexpr auto GetMonitorInfoW = [](HMONITOR monitor, MONITORINFO* result) -> BOOL {
    if (!display.window) return ::GetMonitorInfoW(monitor, result);
    CHECK(result->cbSize == sizeof(MONITORINFO));
    if (display.failMonitor) return FALSE;
    auto* screen = reinterpret_cast<MONITORINFO*>(monitor);
    CHECK(screen == &display.primary || (display.connected && screen == &display.secondary));
    *result = *screen;
    return TRUE;
};

inline constexpr auto IsIconic = [](HWND window) -> BOOL {
    return display.window && window == display.window ? display.minimized : ::IsIconic(window);
};
inline constexpr auto IsZoomed = [](HWND window) -> BOOL {
    return display.window && window == display.window ? display.maximized : ::IsZoomed(window);
};
inline constexpr auto GetWindowRect = [](HWND window, RECT* frame) -> BOOL {
    if (!display.window || window != display.window) return ::GetWindowRect(window, frame);
    *frame = display.frame;
    return TRUE;
};
inline constexpr auto SetWindowPos = [](HWND window, HWND after, int x, int y, int w, int h, UINT flags) -> BOOL {
    if (!display.window) return ::SetWindowPos(window, after, x, y, w, h, flags);
    CHECK(window == display.window && !after && flags == (SWP_NOZORDER | SWP_NOACTIVATE));
    if (display.failMove) return FALSE;
    ++display.moves;
    display.resize({x, y, x + w, y + h}, display.maximized ? SIZE_MAXIMIZED : SIZE_RESTORED);
    return TRUE;
};

// Synthetic client coordinates use zero insets. A separate native resize checks real window borders.
inline constexpr auto GetClientRect = [](HWND window, RECT* client) -> BOOL {
    if (!display.window || window != display.window) return ::GetClientRect(window, client);
    const auto& r = display.frame;
    *client = {0, 0, r.right - r.left, r.bottom - r.top};
    return TRUE;
};
inline constexpr auto ScreenToClient = [](HWND window, POINT* point) -> BOOL {
    if (!display.window || window != display.window) return ::ScreenToClient(window, point);
    point->x -= display.frame.left;
    point->y -= display.frame.top;
    return TRUE;
};

inline ULONGLONG GetTickCount64() { return display.window ? display.now : ::GetTickCount64(); }
inline HWND GetForegroundWindow() { return display.window ? display.window : ::GetForegroundWindow(); }
inline HWND GetCapture() { return display.window ? display.capture : ::GetCapture(); }
inline constexpr auto SetCapture = [](HWND window) {
    if (!display.window) return ::SetCapture(window);
    CHECK(window == display.window);
    HWND previous = display.capture;
    display.capture = window;
    return previous;
};
inline BOOL ReleaseCapture() {
    if (!display.window) return ::ReleaseCapture();
    display.capture = nullptr;
    return TRUE;
}

} // namespace shared_engine
