#pragma once

#include <cstdint>

#include "Runtime/Core/Events/EventOrder.h"

namespace single_window::core::worlds {

// Orthogonal session existence vs world availability vs presentation right.
// Removing presentation right or detaching a render target must never transition
// WorldAvailability to Closed or pause logical progression.
enum class WorldAvailability : std::uint8_t {
    Detached = 0,
    LoadingMap = 1,
    Active = 2,
    Transitioning = 3,
    Closed = 4,
};

enum class RenderRight : std::uint8_t {
    Revoked = 0,
    Granted = 1,
};

// Keep offscreen work active until its dependency is proven decorative.
enum class DependencyDisposition : std::uint8_t {
    UnexplainedMustPreserve = 0,
    VerifiedCausalRequired = 1,
    VerifiedDecorativeSkippable = 2,
};

struct ServiceViewDependency {
    std::uint32_t service_id = 0;
    bool requires_panel = false;
    bool requires_camera = false;
    bool requires_physics_2d = false;
    bool requires_physics_3d = false;
    bool requires_animation_milestone = false;
    bool requires_view_update = false;
    DependencyDisposition disposition = DependencyDisposition::UnexplainedMustPreserve;

    constexpr bool MustRunOffscreen() const noexcept {
        return disposition != DependencyDisposition::VerifiedDecorativeSkippable;
    }
};

// Identifies a map instance within one session. Even when two sessions occupy the
// same map_id, their WorldRevision and WorldInstanceKey remain independent.
struct MapInstance {
    std::uint64_t map_id = 0;
    events::WorldRevision revision{};

    constexpr bool IsValid() const noexcept { return map_id != 0 && revision.map_revision != 0; }
};

}  // namespace single_window::core::worlds
