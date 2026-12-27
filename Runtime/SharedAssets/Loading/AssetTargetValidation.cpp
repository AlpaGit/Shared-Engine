#include "Runtime/SharedAssets/Loading/SharedLoad.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace single_window::shared_assets::loading {

bool SharedAssetHost::SetLocalWorldRevision(
    core::sessions::SessionKey key,
    core::events::WorldRevision revision) {
    if (!IsOnOwnerThread() || !key.IsValid()) {
        return false;
    }
    auto& local = local_revisions_[key];
    if (local.revision.map_revision != revision.map_revision) {
        local.entities.clear();
    }
    local.revision = revision;
    return true;
}

bool SharedAssetHost::SetLocalEntityIncarnation(
    core::sessions::SessionKey key,
    core::events::EntityStamp stamp) {
    if (!IsOnOwnerThread() || !key.IsValid() || !stamp.IsValid()) {
        return false;
    }
    local_revisions_[key].entities[stamp.entity_id] = stamp.incarnation;
    return true;
}

bool SharedAssetHost::RemoveLocalEntity(
    core::sessions::SessionKey key,
    std::uint64_t entity_id) {
    if (!IsOnOwnerThread() || !key.IsValid()) {
        return false;
    }
    const auto it = local_revisions_.find(key);
    if (it == local_revisions_.end()) {
        return false;
    }
    return it->second.entities.erase(entity_id) > 0;
}

SharedAssetHost::TargetValidation SharedAssetHost::ValidateTarget(
    core::sessions::SessionKey session,
    const core::events::RevisionGuard& guard) const noexcept {
    if (registry_ == nullptr || !session.IsValid() || session.host != registry_->Host()) {
        return TargetValidation::InvalidSession;
    }
    const auto state = registry_->StateOf(session);
    if (!state.has_value() ||
        (*state != core::sessions::SessionState::Opening &&
         *state != core::sessions::SessionState::Ready)) {
        return TargetValidation::InvalidSession;
    }

    if (guard.expected_map_revision.has_value() || guard.expected_combat_revision.has_value()) {
        std::optional<core::events::WorldRevision> current_rev{};
        if (mailbox_ != nullptr) {
            current_rev = mailbox_->WorldRevisionOf(session);
        } else {
            const auto it = local_revisions_.find(session);
            if (it != local_revisions_.end()) {
                current_rev = it->second.revision;
            }
        }
        if (!current_rev.has_value()) {
            return TargetValidation::StaleRevision;
        }
        if (guard.expected_map_revision.has_value() &&
            current_rev->map_revision != *guard.expected_map_revision) {
            return TargetValidation::StaleRevision;
        }
        if (guard.expected_combat_revision.has_value() &&
            current_rev->combat_revision != *guard.expected_combat_revision) {
            return TargetValidation::StaleRevision;
        }
    }

    if (guard.expected_entity.has_value()) {
        if (!guard.expected_entity->IsValid()) {
            return TargetValidation::StaleRevision;
        }
        std::optional<std::uint64_t> current_incarnation{};
        if (mailbox_ != nullptr) {
            current_incarnation =
                mailbox_->EntityIncarnationOf(session, guard.expected_entity->entity_id);
        } else {
            const auto it = local_revisions_.find(session);
            if (it != local_revisions_.end()) {
                const auto ent_it = it->second.entities.find(guard.expected_entity->entity_id);
                if (ent_it != it->second.entities.end()) {
                    current_incarnation = ent_it->second;
                }
            }
        }
        if (!current_incarnation.has_value() ||
            *current_incarnation != guard.expected_entity->incarnation) {
            return TargetValidation::StaleRevision;
        }
    }

    return TargetValidation::Valid;
}

}  // namespace single_window::shared_assets::loading
