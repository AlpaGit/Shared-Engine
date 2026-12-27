#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Worlds/WorldRevision.h"

namespace single_window::core::combat {

struct SequenceId {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0; }
    constexpr bool operator==(const SequenceId& other) const noexcept { return value == other.value; }
    constexpr bool operator!=(const SequenceId& other) const noexcept { return value != other.value; }
    constexpr bool operator<(const SequenceId& other) const noexcept { return value < other.value; }
};

struct SequenceIdHash {
    std::size_t operator()(const SequenceId& id) const noexcept {
        return static_cast<std::size_t>(id.value * 0x9E3779B97F4A7C15ULL);
    }
};

enum class MilestoneKind : std::uint8_t {
    Placement = 0,
    TurnStart = 1,
    ActionTriggered = 2,
    ProjectileTravel = 3,
    AnimationMarker = 4,
    PhysicsContact2D = 5,
    PhysicsContact3D = 6,
    DependentMutation = 7,
    EndEffect = 8,
    TurnEnd = 9,
    CombatExit = 10,
};

struct MilestoneSpec {
    std::uint32_t milestone_id = 0;
    MilestoneKind kind = MilestoneKind::ActionTriggered;
    // Zero means no prerequisite; non-zero requires that milestone_id to have completed first.
    std::uint32_t prerequisite_id = 0;
    // A render dependency here can block combat progression in a hidden session.
    bool requires_render_frame = false;
    std::uint64_t deadline_ns = 0;
};

enum class SequenceState : std::uint8_t {
    InProgress = 0,
    Completed = 1,
    Cancelled = 2,
    BlockedOnRender = 3,
};

enum class MilestoneAdvanceStatus : std::uint8_t {
    Completed = 0,
    SequenceCompleted = 1,
    RejectedWrongThread = 2,
    RejectedInvalidSession = 3,
    RejectedUnknownSequence = 4,
    RejectedStaleRevision = 5,
    RejectedCancelled = 6,
    RejectedDuplicateCompletion = 7,
    RejectedUnknownMilestone = 8,
    RejectedMissingPrerequisite = 9,
    BlockedOnRenderFrame = 10,
};

struct CausalTimelineEntry {
    sessions::SessionKey owner{};
    std::uint64_t combat_revision = 0;
    SequenceId sequence_id{};
    std::uint32_t milestone_id = 0;
    MilestoneKind kind = MilestoneKind::ActionTriggered;
    std::uint64_t timestamp_ns = 0;
    // std::nullopt when no WorldRegistry was available to observe presentation right.
    std::optional<worlds::RenderRight> render_right{};
    bool missed_deadline = false;
};

}  // namespace single_window::core::combat
