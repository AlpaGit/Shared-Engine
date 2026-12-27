#include "Runtime/Adapters/Sessions/Dofus/OwnerBinding.h"

#include <algorithm>

namespace single_window::adapters::sessions::dofus {

BindingStatus OwnerBindingTable::Bind(
    core::sessions::SessionKey key,
    const core::diagnostics::SessionServiceHandles& handles,
    const OwnedSessionObjects& objects) {
    if (!key.IsValid()) {
        return BindingStatus::InvalidKey;
    }
    if (bindings_.find(key) != bindings_.end()) {
        return BindingStatus::AlreadyBound;
    }

    // Sharing a numeric identity across service roles would bypass exclusivity.
    if (handles.connection_handle == 0 ||
        handles.event_bus_handle == 0 ||
        handles.mutable_registry_handle == 0 ||
        handles.options_store_handle == 0) {
        return BindingStatus::MissingRequiredMutableHandle;
    }

    std::vector<std::uint64_t> mutable_handles{handles.connection_handle, handles.event_bus_handle,
                                               handles.mutable_registry_handle, handles.options_store_handle};
    std::sort(mutable_handles.begin(), mutable_handles.end());
    if (std::adjacent_find(mutable_handles.begin(), mutable_handles.end()) != mutable_handles.end()) {
        return BindingStatus::SharedMutableHandleConflict;
    }

    // Reject if ANY mutable handle is already owned by another session.
    // Preserves the existing session's ownership intact.
    for (std::uint64_t handle : mutable_handles) {
        auto it = mutable_owners_.find(handle);
        if (it != mutable_owners_.end() || immutable_leases_.count(handle) != 0) {
            return BindingStatus::SharedMutableHandleConflict;
        }
    }
    for (const auto handle : handles.immutable_resource_handles) {
        if (mutable_owners_.count(handle) != 0 ||
            std::binary_search(mutable_handles.begin(), mutable_handles.end(), handle)) {
            return BindingStatus::SharedMutableHandleConflict;
        }
    }

    // Opaque service IDs alone cannot detect two wrappers for the same object.
    if (objects.lease) {
        const auto incoming = objects.Identities();
        for (const auto& pair : bindings_) {
            const auto prior = pair.second.objects.Identities();
            for (void* object : incoming) {
                if (std::find(prior.begin(), prior.end(), object) != prior.end()) {
                    return BindingStatus::SharedMutableHandleConflict;
                }
            }
        }
    }

    // Commit mutable ownership + immutable leases atomically.
    for (std::uint64_t handle : mutable_handles) {
        mutable_owners_.emplace(handle, key);
    }
    for (std::uint64_t imm_handle : handles.immutable_resource_handles) {
        if (imm_handle != 0) {
            ++immutable_leases_[imm_handle];
        }
    }

    BoundEntry entry{};
    entry.objects = objects;
    entry.handles = handles;
    entry.owned_mutable_handles = std::move(mutable_handles);
    bindings_.emplace(key, std::move(entry));
    return BindingStatus::Bound;
}

bool OwnerBindingTable::Unbind(core::sessions::SessionKey key) {
    auto it = bindings_.find(key);
    if (it == bindings_.end()) {
        return false;
    }

    for (std::uint64_t handle : it->second.owned_mutable_handles) {
        auto owner_it = mutable_owners_.find(handle);
        if (owner_it != mutable_owners_.end() && owner_it->second == key) {
            mutable_owners_.erase(owner_it);
        }
    }

    for (std::uint64_t imm_handle : it->second.handles.immutable_resource_handles) {
        if (imm_handle == 0) {
            continue;
        }
        auto lease_it = immutable_leases_.find(imm_handle);
        if (lease_it != immutable_leases_.end()) {
            if (lease_it->second <= 1) {
                immutable_leases_.erase(lease_it);
            } else {
                --lease_it->second;
            }
        }
    }

    // A provider's final lease release may synchronously enter the host.
    auto lease = std::move(it->second.objects.lease);
    bindings_.erase(it);
    return true;
}

void OwnerBindingTable::MarkPublished(core::sessions::SessionKey key) noexcept {
    const auto it = bindings_.find(key);
    if (it != bindings_.end()) {
        it->second.published = true;
    }
}

bool OwnerBindingTable::WasPublished(core::sessions::SessionKey key) const noexcept {
    const auto it = bindings_.find(key);
    return it != bindings_.end() && it->second.published;
}

bool OwnerBindingTable::IsBound(core::sessions::SessionKey key) const noexcept {
    return bindings_.find(key) != bindings_.end();
}

std::size_t OwnerBindingTable::ImmutableLeaseCount(std::uint64_t resource_handle) const noexcept {
    auto it = immutable_leases_.find(resource_handle);
    return it == immutable_leases_.end() ? 0 : it->second;
}

std::optional<core::sessions::SessionKey> OwnerBindingTable::OwnerOfMutableHandle(
    std::uint64_t handle) const noexcept {
    auto it = mutable_owners_.find(handle);
    if (it == mutable_owners_.end()) {
        return std::nullopt;
    }
    return it->second;
}

}  // namespace single_window::adapters::sessions::dofus
