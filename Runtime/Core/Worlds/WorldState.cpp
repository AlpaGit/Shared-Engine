#include "Runtime/Core/Worlds/WorldState.h"

#include <algorithm>
#include <limits>

namespace single_window::core::worlds {

namespace {

std::uint64_t SaturatingAdd(std::uint64_t a, std::uint64_t b) noexcept {
    if (a > std::numeric_limits<std::uint64_t>::max() - b) {
        return std::numeric_limits<std::uint64_t>::max();
    }
    return a + b;
}

}  // namespace

WorldRegistry::WorldRegistry(
    sessions::SessionRegistry& registry,
    PhysicsStepConfig physics_config,
    events::SessionMailbox* mailbox)
    : registry_(&registry),
      physics_config_(physics_config),
      mailbox_(mailbox) {
    registry_->AttachCloseParticipant(this);
}

WorldRegistry::~WorldRegistry() {
    if (registry_ != nullptr) {
        registry_->DetachCloseParticipant(this);
        registry_ = nullptr;
    }
}

bool WorldRegistry::IsOnOwnerThread() const noexcept {
    return registry_ != nullptr && registry_->IsOnOwnerThread();
}

bool WorldRegistry::IsSessionLive(sessions::SessionKey key) const noexcept {
    if (registry_ == nullptr || !key.IsValid() || key.host != registry_->Host()) {
        return false;
    }
    const auto state = registry_->StateOf(key);
    return state.has_value() &&
           (*state == sessions::SessionState::Opening || *state == sessions::SessionState::Ready);
}

WorldRegistry::SessionWorld* WorldRegistry::FindOrCreateLiveWorld(sessions::SessionKey key) {
    if (!IsSessionLive(key)) {
        return nullptr;
    }
    auto it = worlds_.find(key);
    if (it == worlds_.end()) {
        SessionWorld world{};
        world.owner = key;
        it = worlds_.emplace(key, std::move(world)).first;
    }
    return &it->second;
}

void WorldRegistry::RegisterServiceDependency(const ServiceViewDependency& dep) {
    if (!IsOnOwnerThread()) {
        return;
    }
    for (auto& existing : service_dependencies_) {
        if (existing.service_id == dep.service_id) {
            existing = dep;
            return;
        }
    }
    service_dependencies_.push_back(dep);
}

WorldMutationStatus WorldRegistry::GrantRenderRight(sessions::SessionKey key) {
    if (!IsOnOwnerThread()) {
        return WorldMutationStatus::RejectedWrongThread;
    }
    if (!IsSessionLive(key)) {
        return WorldMutationStatus::RejectedInvalidSession;
    }
    // Exclusivity invariant: granting render right to key implicitly revokes any previous holder
    // without touching the previous holder's WorldAvailability or entities.
    rendered_session_ = key;
    return WorldMutationStatus::Applied;
}

WorldMutationStatus WorldRegistry::RevokeRenderRight(sessions::SessionKey key) {
    if (!IsOnOwnerThread()) {
        return WorldMutationStatus::RejectedWrongThread;
    }
    if (!key.IsValid()) {
        return WorldMutationStatus::RejectedInvalidSession;
    }
    if (rendered_session_.has_value() && *rendered_session_ == key) {
        rendered_session_.reset();
    }
    return WorldMutationStatus::Applied;
}

RenderRight WorldRegistry::RenderRightOf(sessions::SessionKey key) const noexcept {
    if (rendered_session_.has_value() && *rendered_session_ == key) {
        return RenderRight::Granted;
    }
    return RenderRight::Revoked;
}

WorldMutationStatus WorldRegistry::BeginMapLoad(sessions::SessionKey key, std::uint64_t map_id) {
    if (!IsOnOwnerThread()) {
        return WorldMutationStatus::RejectedWrongThread;
    }
    if (map_id == 0) {
        return WorldMutationStatus::RejectedInvalidArgument;
    }
    SessionWorld* world = FindOrCreateLiveWorld(key);
    if (world == nullptr) {
        return WorldMutationStatus::RejectedInvalidSession;
    }

    // Changing map always increments map_revision even when returning to the same map_id,
    // immediately invalidating any pending mutations or assets from the prior visit.
    const std::uint64_t new_rev = world->next_map_revision++;
    world->availability = world->current_map.IsValid() ? WorldAvailability::Transitioning
                                                       : WorldAvailability::LoadingMap;
    world->current_map.map_id = map_id;
    world->current_map.revision.map_revision = new_rev;
    world->entities.clear();
    ++world->snapshot_revision;
    if (mailbox_ != nullptr) {
        mailbox_->SetMapRevision(key, new_rev);
    }
    return WorldMutationStatus::Applied;
}

WorldMutationStatus WorldRegistry::ActivateMap(
    sessions::SessionKey key,
    std::uint64_t map_id,
    std::uint64_t expected_map_revision) {
    if (!IsOnOwnerThread()) {
        return WorldMutationStatus::RejectedWrongThread;
    }
    if (map_id == 0 || expected_map_revision == 0) {
        return WorldMutationStatus::RejectedInvalidArgument;
    }
    if (!IsSessionLive(key)) {
        return WorldMutationStatus::RejectedInvalidSession;
    }
    const auto it = worlds_.find(key);
    if (it == worlds_.end()) {
        return WorldMutationStatus::RejectedWorldNotActive;
    }
    SessionWorld& world = it->second;
    if (world.current_map.map_id != map_id ||
        world.current_map.revision.map_revision != expected_map_revision) {
        return WorldMutationStatus::RejectedStaleMapRevision;
    }
    world.availability = WorldAvailability::Active;
    ++world.snapshot_revision;
    return WorldMutationStatus::Applied;
}

WorldMutationStatus WorldRegistry::UpsertEntity(
    sessions::SessionKey key,
    std::uint64_t expected_map_revision,
    const WorldEntity& entity) {
    if (!IsOnOwnerThread()) {
        return WorldMutationStatus::RejectedWrongThread;
    }
    if (!entity.stamp.IsValid() || entity.owner != key) {
        return WorldMutationStatus::RejectedInvalidArgument;
    }
    if (!IsSessionLive(key)) {
        return WorldMutationStatus::RejectedInvalidSession;
    }
    const auto it = worlds_.find(key);
    if (it == worlds_.end() || it->second.availability != WorldAvailability::Active) {
        return WorldMutationStatus::RejectedWorldNotActive;
    }
    SessionWorld& world = it->second;
    if (world.current_map.revision.map_revision != expected_map_revision) {
        return WorldMutationStatus::RejectedStaleMapRevision;
    }

    const auto existing = world.entities.find(entity.stamp.entity_id);
    if (existing != world.entities.end() &&
        existing->second.stamp.incarnation > entity.stamp.incarnation) {
        return WorldMutationStatus::RejectedStaleEntity;
    }

    WorldEntity stored = entity;
    stored.state_revision = ++world.snapshot_revision;
    world.entities[entity.stamp.entity_id] = stored;
    if (mailbox_ != nullptr) {
        mailbox_->SetEntityIncarnation(key, entity.stamp);
    }
    return WorldMutationStatus::Applied;
}

WorldMutationStatus WorldRegistry::RemoveEntity(
    sessions::SessionKey key,
    std::uint64_t expected_map_revision,
    std::uint64_t entity_id) {
    if (!IsOnOwnerThread()) {
        return WorldMutationStatus::RejectedWrongThread;
    }
    if (!IsSessionLive(key)) {
        return WorldMutationStatus::RejectedInvalidSession;
    }
    const auto it = worlds_.find(key);
    if (it == worlds_.end() || it->second.availability != WorldAvailability::Active) {
        return WorldMutationStatus::RejectedWorldNotActive;
    }
    SessionWorld& world = it->second;
    if (world.current_map.revision.map_revision != expected_map_revision) {
        return WorldMutationStatus::RejectedStaleMapRevision;
    }
    if (world.entities.erase(entity_id) == 0) {
        return WorldMutationStatus::RejectedUnknownEntity;
    }
    ++world.snapshot_revision;
    if (mailbox_ != nullptr) {
        mailbox_->RemoveEntity(key, entity_id);
    }
    return WorldMutationStatus::Applied;
}

WorldMutationStatus WorldRegistry::StartMovement(
    sessions::SessionKey key,
    std::uint64_t expected_map_revision,
    events::EntityStamp entity,
    std::uint32_t target_cell_id,
    std::uint64_t duration_ns) {
    if (!IsOnOwnerThread()) {
        return WorldMutationStatus::RejectedWrongThread;
    }
    if (!entity.IsValid()) {
        return WorldMutationStatus::RejectedInvalidArgument;
    }
    if (!IsSessionLive(key)) {
        return WorldMutationStatus::RejectedInvalidSession;
    }
    const auto it = worlds_.find(key);
    if (it == worlds_.end() || it->second.availability != WorldAvailability::Active) {
        return WorldMutationStatus::RejectedWorldNotActive;
    }
    SessionWorld& world = it->second;
    if (world.current_map.revision.map_revision != expected_map_revision) {
        return WorldMutationStatus::RejectedStaleMapRevision;
    }
    const auto ent_it = world.entities.find(entity.entity_id);
    if (ent_it == world.entities.end()) {
        return WorldMutationStatus::RejectedUnknownEntity;
    }
    if (ent_it->second.stamp != entity) {
        return WorldMutationStatus::RejectedStaleEntity;
    }

    ent_it->second.target_cell_id = target_cell_id;
    ent_it->second.movement = MovementState::Moving;
    ent_it->second.movement_end_ns = SaturatingAdd(world.logical_clock_ns, duration_ns);
    ent_it->second.state_revision = ++world.snapshot_revision;
    return WorldMutationStatus::Applied;
}

WorldStepReport WorldRegistry::StepSessionWorld(sessions::SessionKey key, std::uint64_t delta_ns) {
    WorldStepReport report{};
    if (!IsOnOwnerThread() || !IsSessionLive(key)) {
        return report;
    }
    const auto it = worlds_.find(key);
    if (it == worlds_.end() || it->second.availability != WorldAvailability::Active) {
        return report;
    }

    SessionWorld& world = it->second;
    report.executed = true;
    report.render_right_during_step = RenderRightOf(key);

    world.logical_clock_ns = SaturatingAdd(world.logical_clock_ns, delta_ns);

    // Separate 2D and 3D fixed-step accumulators preserve surplus time across ticks
    // instead of discarding elapsed simulation time when more than max_steps_per_tick accrue.
    const std::size_t step_cap =
        physics_config_.max_steps_per_tick == 0 ? 8u : physics_config_.max_steps_per_tick;

    if (physics_config_.fixed_step_2d_ns > 0) {
        world.physics_2d_accumulator_ns =
            SaturatingAdd(world.physics_2d_accumulator_ns, delta_ns);
        while (report.physics_2d_steps < step_cap &&
               world.physics_2d_accumulator_ns >= physics_config_.fixed_step_2d_ns) {
            world.physics_2d_accumulator_ns -= physics_config_.fixed_step_2d_ns;
            ++report.physics_2d_steps;
            ++world.physics_2d_steps_total;
        }
        report.remaining_2d_accumulator_ns = world.physics_2d_accumulator_ns;
    }

    if (physics_config_.fixed_step_3d_ns > 0) {
        world.physics_3d_accumulator_ns =
            SaturatingAdd(world.physics_3d_accumulator_ns, delta_ns);
        while (report.physics_3d_steps < step_cap &&
               world.physics_3d_accumulator_ns >= physics_config_.fixed_step_3d_ns) {
            world.physics_3d_accumulator_ns -= physics_config_.fixed_step_3d_ns;
            ++report.physics_3d_steps;
            ++world.physics_3d_steps_total;
        }
        report.remaining_3d_accumulator_ns = world.physics_3d_accumulator_ns;
    }

    // Complete arrived movements deterministically even when RenderRight::Revoked.
    for (auto& [ent_id, entity] : world.entities) {
        if (entity.movement == MovementState::Moving &&
            world.logical_clock_ns >= entity.movement_end_ns) {
            entity.cell_id = entity.target_cell_id;
            entity.movement = MovementState::Arrived;
            entity.state_revision = ++world.snapshot_revision;
            ++world.completed_movements;
            ++report.movements_completed;

            movement_timeline_.push_back(WorldProgressionRecord{
                key,
                world.current_map.map_id,
                world.current_map.revision.map_revision,
                world.logical_clock_ns,
                report.render_right_during_step,
                entity.stamp,
                entity.cell_id,
            });
            while (movement_timeline_.size() > kMaxMovementTimelineEntries) {
                movement_timeline_.pop_front();
            }
        }
    }

    return report;
}

WorldMutationStatus WorldRegistry::UpdatePreferences(
    sessions::SessionKey key,
    std::uint32_t tactical_mode,
    std::uint32_t quality_tier,
    bool creature_mode) {
    if (!IsOnOwnerThread()) {
        return WorldMutationStatus::RejectedWrongThread;
    }
    SessionWorld* world = FindOrCreateLiveWorld(key);
    if (world == nullptr) {
        return WorldMutationStatus::RejectedInvalidSession;
    }
    world->preferences.tactical_mode = tactical_mode;
    world->preferences.quality_tier = quality_tier;
    world->preferences.creature_mode = creature_mode;
    ++world->preferences.revision;
    ++world->snapshot_revision;
    return WorldMutationStatus::Applied;
}

bool WorldRegistry::SavePreferences(
    sessions::SessionKey key,
    const PreferenceSaveCallback& save_fn) {
    if (!IsOnOwnerThread() || !save_fn) {
        return false;
    }
    const auto it = worlds_.find(key);
    if (it == worlds_.end()) {
        return false;
    }
    bool ok = false;
    try {
        ok = save_fn(key, it->second.preferences);
    } catch (...) {
        ok = false;
    }
    it->second.preferences.last_save_failed = !ok;
    if (!ok) {
        ++it->second.preferences.failed_save_count;
    }
    return ok;
}

std::optional<SessionPreferences> WorldRegistry::PreferencesOf(
    sessions::SessionKey key) const noexcept {
    const auto it = worlds_.find(key);
    if (it == worlds_.end()) {
        return std::nullopt;
    }
    return it->second.preferences;
}

std::optional<WorldAvailability> WorldRegistry::AvailabilityOf(
    sessions::SessionKey key) const noexcept {
    const auto it = worlds_.find(key);
    if (it == worlds_.end()) {
        return std::nullopt;
    }
    return it->second.availability;
}

std::optional<MapInstance> WorldRegistry::MapOf(sessions::SessionKey key) const noexcept {
    const auto it = worlds_.find(key);
    if (it == worlds_.end()) {
        return std::nullopt;
    }
    return it->second.current_map;
}

std::optional<ViewSnapshot> WorldRegistry::SnapshotOf(sessions::SessionKey key) const noexcept {
    const auto it = worlds_.find(key);
    if (it == worlds_.end()) {
        return std::nullopt;
    }
    const SessionWorld& world = it->second;
    ViewSnapshot snap{};
    snap.owner = world.owner;
    snap.availability = world.availability;
    snap.render_right = RenderRightOf(key);
    snap.map = world.current_map;
    snap.logical_clock_ns = world.logical_clock_ns;
    snap.snapshot_revision = world.snapshot_revision;
    snap.completed_movements = world.completed_movements;
    snap.physics_2d_steps_executed = world.physics_2d_steps_total;
    snap.physics_3d_steps_executed = world.physics_3d_steps_total;
    snap.preferences = world.preferences;
    snap.entities.reserve(world.entities.size());
    for (const auto& [ent_id, entity] : world.entities) {
        snap.entities.push_back(entity);
    }
    std::sort(
        snap.entities.begin(),
        snap.entities.end(),
        [](const WorldEntity& a, const WorldEntity& b) {
            return a.stamp.entity_id < b.stamp.entity_id;
        });
    return snap;
}

void WorldRegistry::OnSessionClosing(sessions::SessionKey key) {
    if (rendered_session_.has_value() && *rendered_session_ == key) {
        rendered_session_.reset();
    }
    worlds_.erase(key);
}

void WorldRegistry::OnHostShutdown() {
    rendered_session_.reset();
    worlds_.clear();
}

bool WorldRegistry::HasPendingWork(sessions::SessionKey /*key*/) const noexcept { return false; }

bool WorldRegistry::HasAnyPendingWork() const noexcept { return false; }

void WorldRegistry::OnRegistryDestroyed(sessions::SessionRegistry* registry) noexcept {
    if (registry == registry_) {
        registry_ = nullptr;
    }
}

}  // namespace single_window::core::worlds
