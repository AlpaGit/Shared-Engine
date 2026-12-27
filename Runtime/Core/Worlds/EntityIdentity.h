#pragma once

#include <cstdint>

#include "Runtime/Core/Events/EventOrder.h"
#include "Runtime/Core/Sessions/SessionKey.h"

namespace single_window::core::worlds {

enum class MovementState : std::uint8_t {
    Idle = 0,
    Moving = 1,
    Arrived = 2,
    Cancelled = 3,
};

// Per-session entity logical state. Owned strictly by one SessionKey so two sessions
// on the same map_id maintain independent visibility, permissions, and positions.
struct WorldEntity {
    events::EntityStamp stamp{};
    sessions::SessionKey owner{};
    std::uint32_t cell_id = 0;
    std::uint32_t target_cell_id = 0;
    MovementState movement = MovementState::Idle;
    std::uint64_t movement_end_ns = 0;
    std::uint64_t state_revision = 0;
    bool controllable_by_owner = false;
};

// Per-session preferences isolated from sibling sessions and global player settings.
struct SessionPreferences {
    std::uint64_t revision = 0;
    std::uint32_t tactical_mode = 0;
    std::uint32_t quality_tier = 0;
    bool creature_mode = false;
    bool last_save_failed = false;
    std::uint64_t failed_save_count = 0;
};

}  // namespace single_window::core::worlds
