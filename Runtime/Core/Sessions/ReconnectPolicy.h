#pragma once

#include <cstdint>

namespace single_window::core::sessions {

inline constexpr std::uint64_t kReconnectGraceMs = 8000u;

constexpr bool ReconnectExpired(
    std::uint64_t started_ms, std::uint64_t now_ms, std::uint64_t grace_ms = kReconnectGraceMs) noexcept {
    return now_ms >= started_ms && now_ms - started_ms >= grace_ms;
}

struct LoginPresentation {
    bool auto_connect;
    bool show_login_ui;
    bool promoted;
};

// An empty login request normally keeps the loading view while credentials are pending.
constexpr LoginPresentation NormalizeAuthScreenFlags(
    bool auto_connect, bool show_login_ui, bool reconnect_expired) noexcept {
    const bool promote = reconnect_expired && !auto_connect && !show_login_ui;
    return {auto_connect, show_login_ui || promote, promote};
}

}  // namespace single_window::core::sessions
