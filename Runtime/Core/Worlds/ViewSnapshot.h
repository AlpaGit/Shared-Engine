#pragma once

#include <cstdint>
#include <vector>

#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Worlds/EntityIdentity.h"
#include "Runtime/Core/Worlds/WorldRevision.h"

namespace single_window::core::worlds {

// Minimal read-only snapshot derived from one session's world at the last applied event.
// Presentation reads snapshots for the selected session without copying or touching siblings.
struct ViewSnapshot {
    sessions::SessionKey owner{};
    WorldAvailability availability = WorldAvailability::Detached;
    RenderRight render_right = RenderRight::Revoked;
    MapInstance map{};
    std::uint64_t logical_clock_ns = 0;
    std::uint64_t snapshot_revision = 0;
    std::uint64_t completed_movements = 0;
    std::uint64_t physics_2d_steps_executed = 0;
    std::uint64_t physics_3d_steps_executed = 0;
    SessionPreferences preferences{};
    std::vector<WorldEntity> entities{};
};

}  // namespace single_window::core::worlds
