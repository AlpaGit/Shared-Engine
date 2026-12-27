#include "Runtime/Adapters/Worlds/Dofus/WorldReader.h"

#include <vector>

namespace single_window::adapters::worlds::dofus {

WorldReader::WorldReader(
    core::sessions::SessionRegistry& registry,
    core::worlds::WorldRegistry& worlds,
    core::events::SessionMailbox* mailbox)
    : registry_(&registry),
      worlds_(worlds),
      mailbox_(mailbox) {
    registry_->AttachCloseParticipant(this);
}

WorldReader::~WorldReader() {
    if (registry_ != nullptr) {
        registry_->DetachCloseParticipant(this);
        registry_ = nullptr;
    }
}

void WorldReader::PopulateBaselineDependencyInventory() {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return;
    }

    using core::worlds::DependencyDisposition;
    using core::worlds::ServiceViewDependency;

    // Skipping an unclassified service can stall a hidden session.
    worlds_.RegisterServiceDependency(ServiceViewDependency{
        static_cast<std::uint32_t>(AuditedClientService::WorldUpdateLoop),
        /*requires_panel=*/false,
        /*requires_camera=*/false,
        /*requires_physics_2d=*/true,
        /*requires_physics_3d=*/true,
        /*requires_animation_milestone=*/true,
        /*requires_view_update=*/false,
        DependencyDisposition::VerifiedCausalRequired,
    });
    worlds_.RegisterServiceDependency(ServiceViewDependency{
        static_cast<std::uint32_t>(AuditedClientService::MapLifecycleController),
        /*requires_panel=*/true,
        /*requires_camera=*/true,
        /*requires_physics_2d=*/false,
        /*requires_physics_3d=*/true,
        /*requires_animation_milestone=*/false,
        /*requires_view_update=*/true,
        DependencyDisposition::UnexplainedMustPreserve,
    });
    worlds_.RegisterServiceDependency(ServiceViewDependency{
        static_cast<std::uint32_t>(AuditedClientService::EntityMovementStepper),
        /*requires_panel=*/false,
        /*requires_camera=*/false,
        /*requires_physics_2d=*/true,
        /*requires_physics_3d=*/false,
        /*requires_animation_milestone=*/true,
        /*requires_view_update=*/false,
        DependencyDisposition::VerifiedCausalRequired,
    });
    worlds_.RegisterServiceDependency(ServiceViewDependency{
        static_cast<std::uint32_t>(AuditedClientService::Physics2DSimulation),
        /*requires_panel=*/false,
        /*requires_camera=*/false,
        /*requires_physics_2d=*/true,
        /*requires_physics_3d=*/false,
        /*requires_animation_milestone=*/false,
        /*requires_view_update=*/false,
        DependencyDisposition::UnexplainedMustPreserve,
    });
    worlds_.RegisterServiceDependency(ServiceViewDependency{
        static_cast<std::uint32_t>(AuditedClientService::Physics3DSimulation),
        /*requires_panel=*/false,
        /*requires_camera=*/false,
        /*requires_physics_2d=*/false,
        /*requires_physics_3d=*/true,
        /*requires_animation_milestone=*/false,
        /*requires_view_update=*/false,
        DependencyDisposition::UnexplainedMustPreserve,
    });
    worlds_.RegisterServiceDependency(ServiceViewDependency{
        static_cast<std::uint32_t>(AuditedClientService::CausalAnimationMilestones),
        /*requires_panel=*/false,
        /*requires_camera=*/false,
        /*requires_physics_2d=*/false,
        /*requires_physics_3d=*/false,
        /*requires_animation_milestone=*/true,
        /*requires_view_update=*/false,
        DependencyDisposition::UnexplainedMustPreserve,
    });
    worlds_.RegisterServiceDependency(ServiceViewDependency{
        static_cast<std::uint32_t>(AuditedClientService::DecorativeAmbientAnimations),
        /*requires_panel=*/false,
        /*requires_camera=*/true,
        /*requires_physics_2d=*/false,
        /*requires_physics_3d=*/false,
        /*requires_animation_milestone=*/false,
        /*requires_view_update=*/true,
        DependencyDisposition::VerifiedDecorativeSkippable,
    });
    worlds_.RegisterServiceDependency(ServiceViewDependency{
        static_cast<std::uint32_t>(AuditedClientService::UiPanelLayoutAndBinding),
        /*requires_panel=*/true,
        /*requires_camera=*/false,
        /*requires_physics_2d=*/false,
        /*requires_physics_3d=*/false,
        /*requires_animation_milestone=*/false,
        /*requires_view_update=*/true,
        DependencyDisposition::UnexplainedMustPreserve,
    });
    worlds_.RegisterServiceDependency(ServiceViewDependency{
        static_cast<std::uint32_t>(AuditedClientService::CameraAndViewportProjection),
        /*requires_panel=*/false,
        /*requires_camera=*/true,
        /*requires_physics_2d=*/false,
        /*requires_physics_3d=*/false,
        /*requires_animation_milestone=*/false,
        /*requires_view_update=*/true,
        DependencyDisposition::VerifiedDecorativeSkippable,
    });
}

WorldAdapterStatus WorldReader::RegisterWorldSource(
    WorldSourceId source_id,
    core::sessions::SessionKey owner) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return WorldAdapterStatus::RejectedWrongThread;
    }
    if (!source_id.IsValid()) {
        return WorldAdapterStatus::RejectedUnknownSource;
    }
    if (sources_.find(source_id) != sources_.end() ||
        used_bare_sources_.find(source_id) != used_bare_sources_.end()) {
        return WorldAdapterStatus::RejectedDuplicateSource;
    }
    const auto state = registry_->StateOf(owner);
    if (!state.has_value() ||
        (*state != core::sessions::SessionState::Opening &&
         *state != core::sessions::SessionState::Ready)) {
        return WorldAdapterStatus::RejectedInvalidSession;
    }
    sources_.emplace(source_id, SourceRecord{owner});
    used_bare_sources_.insert(source_id);
    return WorldAdapterStatus::Accepted;
}

std::optional<WorldSourceBinding> WorldReader::BindWorldSource(
    WorldSourceId source_id,
    core::sessions::SessionKey owner,
    WorldAdapterStatus* out_status) {
    auto finish = [&](WorldAdapterStatus status) -> std::optional<WorldSourceBinding> {
        if (out_status != nullptr) {
            *out_status = status;
        }
        return std::nullopt;
    };
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return finish(WorldAdapterStatus::RejectedWrongThread);
    }
    if (!source_id.IsValid()) {
        return finish(WorldAdapterStatus::RejectedUnknownSource);
    }
    if (sources_.find(source_id) != sources_.end()) {
        return finish(WorldAdapterStatus::RejectedDuplicateSource);
    }
    const auto binding = registry_->ReserveBinding(owner);
    if (!binding) return finish(WorldAdapterStatus::RejectedInvalidSession);
    sources_.emplace(source_id, *binding);
    if (out_status != nullptr) {
        *out_status = WorldAdapterStatus::Accepted;
    }
    return WorldSourceBinding{source_id, owner, binding->incarnation};
}

bool WorldReader::RevokeWorldSource(WorldSourceId source_id) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return false;
    }
    const auto it = sources_.find(source_id);
    if (it == sources_.end() || !it->second.IsBare()) return false;
    sources_.erase(it);
    return true;
}

bool WorldReader::RevokeWorldSourceBinding(const WorldSourceBinding& binding) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return false;
    }
    const auto it = sources_.find(binding.source_id);
    if (it == sources_.end() || !it->second.Accepts(&binding)) {
        return false;
    }
    sources_.erase(it);
    return true;
}

std::optional<core::sessions::SessionKey> WorldReader::OwnerOf(
    WorldSourceId source_id) const noexcept {
    const auto it = sources_.find(source_id);
    if (it == sources_.end()) {
        return std::nullopt;
    }
    return it->second.owner;
}

std::optional<core::sessions::SessionKey> WorldReader::ResolveOwner(
    WorldSourceId source_id,
    const WorldSourceBinding* expected_binding) {
    const auto it = sources_.find(source_id);
    if (it == sources_.end() || !it->second.Accepts(expected_binding)) {
        ++unknown_source_errors_;
        return std::nullopt;
    }
    return it->second.owner;
}

WorldAdapterStatus WorldReader::OnMapLoadStartedForOwner(
    core::sessions::SessionKey owner,
    std::uint64_t map_id,
    std::uint64_t* out_map_revision) {
    const auto status = worlds_.BeginMapLoad(owner, map_id);
    if (status != core::worlds::WorldMutationStatus::Applied) {
        return WorldAdapterStatus::RejectedByWorldRegistry;
    }
    const auto map = worlds_.MapOf(owner);
    if (map.has_value()) {
        if (out_map_revision != nullptr) {
            *out_map_revision = map->revision.map_revision;
        }
        if (mailbox_ != nullptr && worlds_.Mailbox() != mailbox_) {
            mailbox_->SetMapRevision(owner, map->revision.map_revision);
        }
    }
    return WorldAdapterStatus::Accepted;
}

WorldAdapterStatus WorldReader::OnMapLoadStarted(
    WorldSourceId source_id,
    std::uint64_t map_id,
    std::uint64_t* out_map_revision) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return WorldAdapterStatus::RejectedWrongThread;
    }
    const auto owner = ResolveOwner(source_id, nullptr);
    if (!owner.has_value()) {
        return WorldAdapterStatus::RejectedUnknownSource;
    }
    return OnMapLoadStartedForOwner(*owner, map_id, out_map_revision);
}

WorldAdapterStatus WorldReader::OnMapLoadStarted(
    const WorldSourceBinding& binding,
    std::uint64_t map_id,
    std::uint64_t* out_map_revision) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return WorldAdapterStatus::RejectedWrongThread;
    }
    const auto owner = ResolveOwner(binding.source_id, &binding);
    if (!owner.has_value()) {
        return WorldAdapterStatus::RejectedUnknownSource;
    }
    return OnMapLoadStartedForOwner(*owner, map_id, out_map_revision);
}

WorldAdapterStatus WorldReader::OnMapActivatedForOwner(
    core::sessions::SessionKey owner,
    std::uint64_t map_id,
    std::uint64_t expected_map_revision) {
    const auto status = worlds_.ActivateMap(owner, map_id, expected_map_revision);
    return status == core::worlds::WorldMutationStatus::Applied
               ? WorldAdapterStatus::Accepted
               : WorldAdapterStatus::RejectedByWorldRegistry;
}

WorldAdapterStatus WorldReader::OnMapActivated(
    WorldSourceId source_id,
    std::uint64_t map_id,
    std::uint64_t expected_map_revision) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return WorldAdapterStatus::RejectedWrongThread;
    }
    const auto owner = ResolveOwner(source_id, nullptr);
    if (!owner.has_value()) {
        return WorldAdapterStatus::RejectedUnknownSource;
    }
    return OnMapActivatedForOwner(*owner, map_id, expected_map_revision);
}

WorldAdapterStatus WorldReader::OnMapActivated(
    const WorldSourceBinding& binding,
    std::uint64_t map_id,
    std::uint64_t expected_map_revision) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return WorldAdapterStatus::RejectedWrongThread;
    }
    const auto owner = ResolveOwner(binding.source_id, &binding);
    if (!owner.has_value()) {
        return WorldAdapterStatus::RejectedUnknownSource;
    }
    return OnMapActivatedForOwner(*owner, map_id, expected_map_revision);
}

WorldAdapterStatus WorldReader::OnEntityObservedForOwner(
    core::sessions::SessionKey owner,
    std::uint64_t expected_map_revision,
    core::events::EntityStamp stamp,
    std::uint32_t cell_id,
    bool controllable_by_owner) {
    core::worlds::WorldEntity entity{};
    entity.stamp = stamp;
    entity.owner = owner;
    entity.cell_id = cell_id;
    entity.target_cell_id = cell_id;
    entity.movement = core::worlds::MovementState::Idle;
    entity.controllable_by_owner = controllable_by_owner;

    const auto status = worlds_.UpsertEntity(owner, expected_map_revision, entity);
    if (status != core::worlds::WorldMutationStatus::Applied) {
        return WorldAdapterStatus::RejectedByWorldRegistry;
    }
    if (mailbox_ != nullptr && worlds_.Mailbox() != mailbox_) {
        mailbox_->SetEntityIncarnation(owner, stamp);
    }
    return WorldAdapterStatus::Accepted;
}

WorldAdapterStatus WorldReader::OnEntityObserved(
    WorldSourceId source_id,
    std::uint64_t expected_map_revision,
    core::events::EntityStamp stamp,
    std::uint32_t cell_id,
    bool controllable_by_owner) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return WorldAdapterStatus::RejectedWrongThread;
    }
    const auto owner = ResolveOwner(source_id, nullptr);
    if (!owner.has_value()) {
        return WorldAdapterStatus::RejectedUnknownSource;
    }
    return OnEntityObservedForOwner(
        *owner, expected_map_revision, stamp, cell_id, controllable_by_owner);
}

WorldAdapterStatus WorldReader::OnEntityObserved(
    const WorldSourceBinding& binding,
    std::uint64_t expected_map_revision,
    core::events::EntityStamp stamp,
    std::uint32_t cell_id,
    bool controllable_by_owner) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return WorldAdapterStatus::RejectedWrongThread;
    }
    const auto owner = ResolveOwner(binding.source_id, &binding);
    if (!owner.has_value()) {
        return WorldAdapterStatus::RejectedUnknownSource;
    }
    return OnEntityObservedForOwner(
        *owner, expected_map_revision, stamp, cell_id, controllable_by_owner);
}

WorldAdapterStatus WorldReader::OnEntityRemovedForOwner(
    core::sessions::SessionKey owner,
    std::uint64_t expected_map_revision,
    std::uint64_t entity_id) {
    const auto status = worlds_.RemoveEntity(owner, expected_map_revision, entity_id);
    if (status != core::worlds::WorldMutationStatus::Applied) {
        return WorldAdapterStatus::RejectedByWorldRegistry;
    }
    if (mailbox_ != nullptr && worlds_.Mailbox() != mailbox_) {
        mailbox_->RemoveEntity(owner, entity_id);
    }
    return WorldAdapterStatus::Accepted;
}

WorldAdapterStatus WorldReader::OnEntityRemoved(
    WorldSourceId source_id,
    std::uint64_t expected_map_revision,
    std::uint64_t entity_id) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return WorldAdapterStatus::RejectedWrongThread;
    }
    const auto owner = ResolveOwner(source_id, nullptr);
    if (!owner.has_value()) {
        return WorldAdapterStatus::RejectedUnknownSource;
    }
    return OnEntityRemovedForOwner(*owner, expected_map_revision, entity_id);
}

WorldAdapterStatus WorldReader::OnEntityRemoved(
    const WorldSourceBinding& binding,
    std::uint64_t expected_map_revision,
    std::uint64_t entity_id) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return WorldAdapterStatus::RejectedWrongThread;
    }
    const auto owner = ResolveOwner(binding.source_id, &binding);
    if (!owner.has_value()) {
        return WorldAdapterStatus::RejectedUnknownSource;
    }
    return OnEntityRemovedForOwner(*owner, expected_map_revision, entity_id);
}

WorldAdapterStatus WorldReader::OnMovementStartedForOwner(
    core::sessions::SessionKey owner,
    std::uint64_t expected_map_revision,
    core::events::EntityStamp stamp,
    std::uint32_t target_cell_id,
    std::uint64_t duration_ns) {
    const auto status = worlds_.StartMovement(
        owner, expected_map_revision, stamp, target_cell_id, duration_ns);
    return status == core::worlds::WorldMutationStatus::Applied
               ? WorldAdapterStatus::Accepted
               : WorldAdapterStatus::RejectedByWorldRegistry;
}

WorldAdapterStatus WorldReader::OnMovementStarted(
    WorldSourceId source_id,
    std::uint64_t expected_map_revision,
    core::events::EntityStamp stamp,
    std::uint32_t target_cell_id,
    std::uint64_t duration_ns) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return WorldAdapterStatus::RejectedWrongThread;
    }
    const auto owner = ResolveOwner(source_id, nullptr);
    if (!owner.has_value()) {
        return WorldAdapterStatus::RejectedUnknownSource;
    }
    return OnMovementStartedForOwner(
        *owner, expected_map_revision, stamp, target_cell_id, duration_ns);
}

WorldAdapterStatus WorldReader::OnMovementStarted(
    const WorldSourceBinding& binding,
    std::uint64_t expected_map_revision,
    core::events::EntityStamp stamp,
    std::uint32_t target_cell_id,
    std::uint64_t duration_ns) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return WorldAdapterStatus::RejectedWrongThread;
    }
    const auto owner = ResolveOwner(binding.source_id, &binding);
    if (!owner.has_value()) {
        return WorldAdapterStatus::RejectedUnknownSource;
    }
    return OnMovementStartedForOwner(
        *owner, expected_map_revision, stamp, target_cell_id, duration_ns);
}

core::worlds::WorldStepReport WorldReader::StepBoundWorld(
    WorldSourceId source_id,
    std::uint64_t delta_ns) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return {};
    }
    const auto owner = ResolveOwner(source_id, nullptr);
    if (!owner.has_value()) {
        return {};
    }
    return worlds_.StepSessionWorld(*owner, delta_ns);
}

core::worlds::WorldStepReport WorldReader::StepBoundWorld(
    const WorldSourceBinding& binding,
    std::uint64_t delta_ns) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return {};
    }
    const auto owner = ResolveOwner(binding.source_id, &binding);
    if (!owner.has_value()) {
        return {};
    }
    return worlds_.StepSessionWorld(*owner, delta_ns);
}

void WorldReader::OnSessionClosing(core::sessions::SessionKey key) {
    std::vector<WorldSourceId> to_remove{};
    for (const auto& [src, rec] : sources_) {
        if (rec.owner == key) {
            to_remove.push_back(src);
        }
    }
    for (const WorldSourceId src : to_remove) {
        sources_.erase(src);
    }
}

void WorldReader::OnHostShutdown() { sources_.clear(); }

bool WorldReader::HasPendingWork(core::sessions::SessionKey /*key*/) const noexcept { return false; }

bool WorldReader::HasAnyPendingWork() const noexcept { return false; }

void WorldReader::OnRegistryDestroyed(core::sessions::SessionRegistry* registry) noexcept {
    if (registry == registry_) {
        registry_ = nullptr;
    }
}

}  // namespace single_window::adapters::worlds::dofus
