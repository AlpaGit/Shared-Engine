#pragma once

#include <array>
#include "windows_api.h"

// Only the two input fixtures see this desktop. Focus and capture stay local to the test process.
namespace shared_engine {

struct InputDesktop {
    HWND foreground{};
    HWND capture{};
    std::array<SHORT, 256> keys{};
    ULONGLONG now = 100;
    UINT dpi = 96;
    bool conversionFails = false;
};
inline InputDesktop desktop{};

inline HWND GetForegroundWindow() { return desktop.foreground; }
inline SHORT GetKeyState(int key) { return desktop.keys.at(key); }
inline HWND GetCapture() { return desktop.capture; }
// Callable objects suppress argument-dependent lookup of the real Win32 functions.
inline constexpr auto SetCapture = [](HWND window) {
    HWND previous = desktop.capture;
    desktop.capture = window;
    return previous;
};
inline BOOL ReleaseCapture() { desktop.capture = nullptr; return TRUE; }
inline constexpr auto GetClientRect = [](HWND, RECT* bounds) { *bounds = {0, 0, 240, 120}; return TRUE; };
inline constexpr auto ScreenToClient = [](HWND, POINT* point) {
    if (desktop.conversionFails) return FALSE;
    point->x -= 300;
    point->y -= 200;
    return TRUE;
};
inline constexpr auto TrackMouseEvent = [](TRACKMOUSEEVENT* track) { return track->dwFlags == TME_LEAVE; };
inline ULONGLONG GetTickCount64() { return desktop.now; }
inline UINT GetDoubleClickTime() { return 500; }
inline constexpr auto GetDpiForWindow = [](HWND) { return desktop.dpi; };
inline int GetSystemMetricsForDpi(int, UINT dpi) { return MulDiv(8, static_cast<int>(dpi), 96); }

} // namespace shared_engine
