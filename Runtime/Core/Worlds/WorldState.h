#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <unordered_map>
#include <vector>

#include "Runtime/Core/Events/EventOrder.h"
#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionLifetime.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"
#include "Runtime/Core/Worlds/EntityIdentity.h"
#include "Runtime/Core/Worlds/ViewSnapshot.h"
#include "Runtime/Core/Worlds/WorldRevision.h"

namespace single_window::core::worlds {

enum class WorldMutationStatus : std::uint8_t {
    Applied = 0,
    RejectedWrongThread = 1,
    RejectedInvalidSession = 2,
    RejectedWorldNotActive = 3,
    RejectedStaleMapRevision = 4,
    RejectedStaleCombatRevision = 5,
    RejectedStaleEntity = 6,
    RejectedDuplicateEntity = 7,
    RejectedUnknownEntity = 8,
    RejectedInvalidArgument = 9,
};

struct PhysicsStepConfig {
    std::uint64_t fixed_step_2d_ns = 16666667ULL;
    std::uint64_t fixed_step_3d_ns = 16666667ULL;
    // Per-tick cap on executed fixed steps; any remainder stays in the accumulator
    // so long pauses catch up across subsequent ticks instead of dropping simulation time.
    std::size_t max_steps_per_tick = 8;
};

struct WorldStepReport {
    bool executed = false;
    RenderRight render_right_during_step = RenderRight::Revoked;
    std::size_t physics_2d_steps = 0;
    std::size_t physics_3d_steps = 0;
    std::uint64_t remaining_2d_accumulator_ns = 0;
    std::uint64_t remaining_3d_accumulator_ns = 0;
    std::size_t movements_completed = 0;
};

struct WorldProgressionRecord {
    sessions::SessionKey owner{};
    std::uint64_t map_id = 0;
    std::uint64_t map_revision = 0;
    std::uint64_t timestamp_ns = 0;
    RenderRight render_right = RenderRight::Revoked;
    events::EntityStamp entity{};
    std::uint32_t arrived_cell = 0;
};

using PreferenceSaveCallback = std::function<bool(sessions::SessionKey, const SessionPreferences&)>;

// Host-scoped registry of independent per-session logical worlds.
// Invariants:
// - Session existence, WorldAvailability, and RenderRight are strictly orthogonal.
// - At most one session holds RenderRight::Granted at any instant; revoking render right
//   or detaching a render target never pauses or closes a world.
// - Physics 2D and 3D steppers maintain independent accumulators with bounded per-tick
//   step counts that preserve surplus time for catch-up beyond 8 steps.
// - Closing any session (including the first) leaves all sibling worlds untouched and
//   rejects late mutations from the closed generation or prior map revisions.
class WorldRegistry final : private sessions::ISessionCloseParticipant {
public:
    explicit WorldRegistry(
        sessions::SessionRegistry& registry,
        PhysicsStepConfig physics_config = {},
        events::SessionMailbox* mailbox = nullptr);
    ~WorldRegistry() override;

    WorldRegistry(const WorldRegistry&) = delete;
    WorldRegistry& operator=(const WorldRegistry&) = delete;

    bool IsOnOwnerThread() const noexcept;
    void AttachMailbox(events::SessionMailbox* mailbox) noexcept { mailbox_ = mailbox; }
    events::SessionMailbox* Mailbox() const noexcept { return mailbox_; }

    void RegisterServiceDependency(const ServiceViewDependency& dep);
    const std::vector<ServiceViewDependency>& ServiceDependencies() const noexcept {
        return service_dependencies_;
    }

    // Explicit presentation right control (at most one session granted across the host).
    WorldMutationStatus GrantRenderRight(sessions::SessionKey key);
    WorldMutationStatus RevokeRenderRight(sessions::SessionKey key);
    std::optional<sessions::SessionKey> RenderedSession() const noexcept { return rendered_session_; }
    RenderRight RenderRightOf(sessions::SessionKey key) const noexcept;

    // Map/world lifecycle independent of RenderRight.
    WorldMutationStatus BeginMapLoad(sessions::SessionKey key, std::uint64_t map_id);
    WorldMutationStatus ActivateMap(
        sessions::SessionKey key,
        std::uint64_t map_id,
        std::uint64_t expected_map_revision);

    // Entity & movement progression (works identically when RenderRight::Revoked).
    WorldMutationStatus UpsertEntity(
        sessions::SessionKey key,
        std::uint64_t expected_map_revision,
        const WorldEntity& entity);
    WorldMutationStatus RemoveEntity(
        sessions::SessionKey key,
        std::uint64_t expected_map_revision,
        std::uint64_t entity_id);
    WorldMutationStatus StartMovement(
        sessions::SessionKey key,
        std::uint64_t expected_map_revision,
        events::EntityStamp entity,
        std::uint32_t target_cell_id,
        std::uint64_t duration_ns);

    // Advances one session's logical clock, separate 2D/3D physics accumulators, and
    // active movements regardless of RenderRight.
    WorldStepReport StepSessionWorld(sessions::SessionKey key, std::uint64_t delta_ns);

    // Per-session divergent preferences and isolated save failure handling.
    WorldMutationStatus UpdatePreferences(
        sessions::SessionKey key,
        std::uint32_t tactical_mode,
        std::uint32_t quality_tier,
        bool creature_mode);
    bool SavePreferences(sessions::SessionKey key, const PreferenceSaveCallback& save_fn);
    std::optional<SessionPreferences> PreferencesOf(sessions::SessionKey key) const noexcept;

    // Inspection & causal movement history.
    std::optional<WorldAvailability> AvailabilityOf(sessions::SessionKey key) const noexcept;
    std::optional<MapInstance> MapOf(sessions::SessionKey key) const noexcept;
    std::optional<ViewSnapshot> SnapshotOf(sessions::SessionKey key) const noexcept;
    const std::deque<WorldProgressionRecord>& MovementTimeline() const noexcept {
        return movement_timeline_;
    }
    std::size_t ActiveWorldCount() const noexcept { return worlds_.size(); }

private:
    void OnSessionClosing(sessions::SessionKey key) override;
    void OnHostShutdown() override;
    bool HasPendingWork(sessions::SessionKey key) const noexcept override;
    bool HasAnyPendingWork() const noexcept override;
    void OnRegistryDestroyed(sessions::SessionRegistry* registry) noexcept override;

    struct SessionWorld {
        sessions::SessionKey owner{};
        WorldAvailability availability = WorldAvailability::Detached;
        MapInstance current_map{};
        std::uint64_t next_map_revision = 1;
        std::uint64_t logical_clock_ns = 0;
        std::uint64_t snapshot_revision = 0;
        std::uint64_t physics_2d_accumulator_ns = 0;
        std::uint64_t physics_3d_accumulator_ns = 0;
        std::uint64_t physics_2d_steps_total = 0;
        std::uint64_t physics_3d_steps_total = 0;
        std::uint64_t completed_movements = 0;
        SessionPreferences preferences{};
        std::unordered_map<std::uint64_t, WorldEntity> entities{};
    };

    bool IsSessionLive(sessions::SessionKey key) const noexcept;
    SessionWorld* FindOrCreateLiveWorld(sessions::SessionKey key);

    static constexpr std::size_t kMaxMovementTimelineEntries = 256;

    sessions::SessionRegistry* registry_ = nullptr;
    PhysicsStepConfig physics_config_{};
    events::SessionMailbox* mailbox_ = nullptr;
    std::optional<sessions::SessionKey> rendered_session_{};
    std::vector<ServiceViewDependency> service_dependencies_{};
    std::deque<WorldProgressionRecord> movement_timeline_{};
    std::unordered_map<sessions::SessionKey, SessionWorld, sessions::SessionKeyHash> worlds_{};
};

}  // namespace single_window::core::worlds
