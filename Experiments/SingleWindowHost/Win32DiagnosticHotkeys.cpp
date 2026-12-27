#include "Experiments/SingleWindowHost/Win32DiagnosticHotkeys.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <utility>

namespace single_window::experiments::host {

Win32DiagnosticHotkeys::Win32DiagnosticHotkeys(SlotLookupFn lookup, ActiveLookupFn active_lookup)
    : lookup_(std::move(lookup)), active_lookup_(std::move(active_lookup)) {}

bool Win32DiagnosticHotkeys::IsProcessWindowForeground() noexcept {
#ifdef _WIN32
    HWND fg = GetForegroundWindow();
    if (fg == nullptr) {
        return false;
    }
    DWORD fg_pid = 0;
    GetWindowThreadProcessId(fg, &fg_pid);
    return fg_pid == GetCurrentProcessId();
#else
    return false;
#endif
}

std::optional<core::sessions::SessionKey> Win32DiagnosticHotkeys::PollRequestedSession() {
#ifdef _WIN32
    if (!lookup_ || !IsProcessWindowForeground()) {
        return std::nullopt;
    }
    const bool alt_down = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    const bool ctrl_down = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    for (std::size_t i = 0; i < kMaxSlots; ++i) {
        const bool key_down = alt_down && !ctrl_down &&
            ((GetAsyncKeyState(static_cast<int>('1' + i)) & 0x8000) != 0);
        const bool edge = key_down && !prev_switch_down_[i];
        prev_switch_down_[i] = key_down;
        if (edge) {
            if (auto key = lookup_(i); key.has_value() && key->IsValid()) {
                return key;
            }
        }
    }
#endif
    return std::nullopt;
}

std::optional<core::sessions::SessionKey> Win32DiagnosticHotkeys::PollRequestedClose() {
#ifdef _WIN32
    if (!IsProcessWindowForeground()) {
        return std::nullopt;
    }
    const bool alt_down = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
    const bool ctrl_down = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    const bool close_active_down = ctrl_down && alt_down && ((GetAsyncKeyState('W') & 0x8000) != 0);
    const bool close_active_edge = close_active_down && !prev_close_active_down_;
    prev_close_active_down_ = close_active_down;
    if (close_active_edge && active_lookup_) {
        if (auto key = active_lookup_(); key.has_value() && key->IsValid()) {
            return key;
        }
    }
    if (lookup_) {
        for (std::size_t i = 0; i < kMaxSlots; ++i) {
            const bool key_down = ctrl_down && alt_down &&
                ((GetAsyncKeyState(static_cast<int>('1' + i)) & 0x8000) != 0);
            const bool edge = key_down && !prev_close_slot_down_[i];
            prev_close_slot_down_[i] = key_down;
            if (edge) {
                if (auto key = lookup_(i); key.has_value() && key->IsValid()) {
                    return key;
                }
            }
        }
    }
#endif
    return std::nullopt;
}

}  // namespace single_window::experiments::host
