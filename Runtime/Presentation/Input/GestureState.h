#pragma once

#include <cstdint>

#include "Runtime/Core/Sessions/SessionKey.h"

namespace single_window::presentation::input {

enum class GestureKind : std::uint8_t {
    None = 0,
    ClickHold = 1,
    Drag = 2,
    ContextMenu = 3,
};

enum class ModifierMask : std::uint8_t {
    None = 0,
    Shift = 1u << 0u,
    Ctrl = 1u << 1u,
    Alt = 1u << 2u,
    Meta = 1u << 3u,
};

struct PointerCaptureRecord {
    std::uint32_t pointer_id = 0;
    core::sessions::SessionKey owner{};
    GestureKind kind = GestureKind::None;
    std::uint32_t button_mask = 0;
    bool captured = false;
    // A held button stays with its original owner until release, even without capture.
    bool revoked_awaiting_release = false;
};

struct HeldControlRecord {
    std::uint32_t control_code = 0;
    core::sessions::SessionKey pressed_owner{};
    // Held keys/value controls must return to physical rest before acting on the next session.
    bool blocked_until_physical_release = false;
};

}  // namespace single_window::presentation::input
