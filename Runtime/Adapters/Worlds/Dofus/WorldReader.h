#pragma once

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionLifetime.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"
#include "Runtime/Core/Worlds/WorldState.h"

namespace single_window::adapters::worlds::dofus {

// Opaque handle identifying a per-session external world service instance.
struct WorldSourceId {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0; }
    constexpr bool operator==(const WorldSourceId& other) const noexcept {
        return value == other.value;
    }
    constexpr bool operator!=(const WorldSourceId& other) const noexcept {
        return value != other.value;
    }
};

struct WorldSourceIdHash {
    std::size_t operator()(const WorldSourceId& id) const noexcept {
        return static_cast<std::size_t>(id.value * 0x9E3779B97F4A7C15ULL);
    }
};

// Binding reference captured at registration time, pairing WorldSourceId with the full
// SessionKey and a monotonic binding incarnation so reused external IDs never alias stale calls.
struct WorldSourceBinding {
    WorldSourceId source_id{};
    core::sessions::SessionKey owner{};
    std::uint64_t binding_incarnation = 0;

    constexpr bool IsValid() const noexcept {
        return source_id.IsValid() && owner.IsValid() && binding_incarnation != 0;
    }
    constexpr bool operator==(const WorldSourceBinding& other) const noexcept {
        return source_id == other.source_id && owner == other.owner &&
               binding_incarnation == other.binding_incarnation;
    }
    constexpr bool operator!=(const WorldSourceBinding& other) const noexcept {
        return !(*this == other);
    }
};

enum class WorldAdapterStatus : std::uint8_t {
    Accepted = 0,
    RejectedWrongThread = 1,
    RejectedUnknownSource = 2,
    RejectedDuplicateSource = 3,
    RejectedInvalidSession = 4,
    RejectedByWorldRegistry = 5,
};

enum class AuditedClientService : std::uint32_t {
    WorldUpdateLoop = 1,
    MapLifecycleController = 2,
    EntityMovementStepper = 3,
    Physics2DSimulation = 4,
    Physics3DSimulation = 5,
    CausalAnimationMilestones = 6,
    DecorativeAmbientAnimations = 7,
    UiPanelLayoutAndBinding = 8,
    CameraAndViewportProjection = 9,
};

// Translates external Dofus world updates into Core::Worlds::WorldRegistry without
// any implicit dependency on a window, texture, or active focus.
class WorldReader final : private core::sessions::ISessionCloseParticipant {
public:
    WorldReader(
        core::sessions::SessionRegistry& registry,
        core::worlds::WorldRegistry& worlds,
        core::events::SessionMailbox* mailbox = nullptr);
    ~WorldReader() override;

    WorldReader(const WorldReader&) = delete;
    WorldReader& operator=(const WorldReader&) = delete;

    // Unverified dependencies remain active offscreen.
    void PopulateBaselineDependencyInventory();

    WorldAdapterStatus RegisterWorldSource(
        WorldSourceId source_id,
        core::sessions::SessionKey owner);
    std::optional<WorldSourceBinding> BindWorldSource(
        WorldSourceId source_id,
        core::sessions::SessionKey owner,
        WorldAdapterStatus* out_status = nullptr);
    bool RevokeWorldSource(WorldSourceId source_id);
    bool RevokeWorldSourceBinding(const WorldSourceBinding& binding);
    std::optional<core::sessions::SessionKey> OwnerOf(WorldSourceId source_id) const noexcept;

    // External world observation entrypoints (bare ID enforces permanent uniqueness;
    // WorldSourceBinding verifies SessionKey + binding_incarnation and allows ID reuse).
    WorldAdapterStatus OnMapLoadStarted(
        WorldSourceId source_id,
        std::uint64_t map_id,
        std::uint64_t* out_map_revision = nullptr);
    WorldAdapterStatus OnMapLoadStarted(
        const WorldSourceBinding& binding,
        std::uint64_t map_id,
        std::uint64_t* out_map_revision = nullptr);
    WorldAdapterStatus OnMapActivated(
        WorldSourceId source_id,
        std::uint64_t map_id,
        std::uint64_t expected_map_revision);
    WorldAdapterStatus OnMapActivated(
        const WorldSourceBinding& binding,
        std::uint64_t map_id,
        std::uint64_t expected_map_revision);
    WorldAdapterStatus OnEntityObserved(
        WorldSourceId source_id,
        std::uint64_t expected_map_revision,
        core::events::EntityStamp stamp,
        std::uint32_t cell_id,
        bool controllable_by_owner);
    WorldAdapterStatus OnEntityObserved(
        const WorldSourceBinding& binding,
        std::uint64_t expected_map_revision,
        core::events::EntityStamp stamp,
        std::uint32_t cell_id,
        bool controllable_by_owner);
    WorldAdapterStatus OnEntityRemoved(
        WorldSourceId source_id,
        std::uint64_t expected_map_revision,
        std::uint64_t entity_id);
    WorldAdapterStatus OnEntityRemoved(
        const WorldSourceBinding& binding,
        std::uint64_t expected_map_revision,
        std::uint64_t entity_id);
    WorldAdapterStatus OnMovementStarted(
        WorldSourceId source_id,
        std::uint64_t expected_map_revision,
        core::events::EntityStamp stamp,
        std::uint32_t target_cell_id,
        std::uint64_t duration_ns);
    WorldAdapterStatus OnMovementStarted(
        const WorldSourceBinding& binding,
        std::uint64_t expected_map_revision,
        core::events::EntityStamp stamp,
        std::uint32_t target_cell_id,
        std::uint64_t duration_ns);
    core::worlds::WorldStepReport StepBoundWorld(
        WorldSourceId source_id,
        std::uint64_t delta_ns);
    core::worlds::WorldStepReport StepBoundWorld(
        const WorldSourceBinding& binding,
        std::uint64_t delta_ns);

    std::uint64_t UnknownSourceErrorCount() const noexcept { return unknown_source_errors_; }

private:
    void OnSessionClosing(core::sessions::SessionKey key) override;
    void OnHostShutdown() override;
    bool HasPendingWork(core::sessions::SessionKey key) const noexcept override;
    bool HasAnyPendingWork() const noexcept override;
    void OnRegistryDestroyed(core::sessions::SessionRegistry* registry) noexcept override;

    using SourceRecord = core::sessions::SessionBinding;

    std::optional<core::sessions::SessionKey> ResolveOwner(
        WorldSourceId source_id,
        const WorldSourceBinding* expected_binding);

    WorldAdapterStatus OnMapLoadStartedForOwner(
        core::sessions::SessionKey owner,
        std::uint64_t map_id,
        std::uint64_t* out_map_revision);
    WorldAdapterStatus OnMapActivatedForOwner(
        core::sessions::SessionKey owner,
        std::uint64_t map_id,
        std::uint64_t expected_map_revision);
    WorldAdapterStatus OnEntityObservedForOwner(
        core::sessions::SessionKey owner,
        std::uint64_t expected_map_revision,
        core::events::EntityStamp stamp,
        std::uint32_t cell_id,
        bool controllable_by_owner);
    WorldAdapterStatus OnEntityRemovedForOwner(
        core::sessions::SessionKey owner,
        std::uint64_t expected_map_revision,
        std::uint64_t entity_id);
    WorldAdapterStatus OnMovementStartedForOwner(
        core::sessions::SessionKey owner,
        std::uint64_t expected_map_revision,
        core::events::EntityStamp stamp,
        std::uint32_t target_cell_id,
        std::uint64_t duration_ns);

    core::sessions::SessionRegistry* registry_ = nullptr;
    core::worlds::WorldRegistry& worlds_;
    core::events::SessionMailbox* mailbox_ = nullptr;
    std::uint64_t unknown_source_errors_ = 0;
    std::unordered_map<WorldSourceId, SourceRecord, WorldSourceIdHash> sources_{};
    std::unordered_set<WorldSourceId, WorldSourceIdHash> used_bare_sources_{};
};

}  // namespace single_window::adapters::worlds::dofus
