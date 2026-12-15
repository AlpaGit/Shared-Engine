#pragma once

#include "windows_api.h"
#include "window_geometry.h"

namespace shared_engine {

inline bool FitWindowToMonitor(RECT& frame, const RECT& area, bool borderless, bool center = false) noexcept {
    return PlaceWindow(frame, area, borderless, center ? WindowPosition::Center : WindowPosition::Constrain);
}

inline bool AdjustWindowForDisplay(HWND window, const RECT* suggested) {
    if (IsIconic(window)) return false;
    const auto style = GetWindowLongPtrW(window, GWL_STYLE);
    const bool borderless = (style & WS_POPUP) && !(style & WS_CAPTION);
    RECT frame{};
    if (suggested) {
        frame = *suggested;
        if (!HasWindowArea(frame)) return false;
    } else if (IsZoomed(window) || !GetWindowRect(window, &frame)) {
        return false;
    }

    MONITORINFO screen{sizeof(MONITORINFO)};
    if (!GetMonitorInfoW(MonitorFromRect(&frame, MONITOR_DEFAULTTONEAREST), &screen)) return false;
    const auto& area = borderless ? screen.rcMonitor : screen.rcWork;
    if (suggested) {
        // Preserve the suggested origin during DPI changes so the window stays under the cursor.
        if (!PlaceWindow(frame, area, borderless, WindowPosition::KeepOrigin)) return false;
    } else {
        const bool onAnyMonitor = MonitorFromRect(&frame, MONITOR_DEFAULTTONULL) != nullptr;
        if (!WindowNeedsDisplayAdjustment(frame, area, borderless, onAnyMonitor)) return false;
        if (!FitWindowToMonitor(frame, area, borderless, !onAnyMonitor)) return false;
    }
    return SetWindowPos(window, nullptr, frame.left, frame.top, frame.right - frame.left,
                        frame.bottom - frame.top, SWP_NOZORDER | SWP_NOACTIVATE) != FALSE;
}

} // namespace shared_engine
