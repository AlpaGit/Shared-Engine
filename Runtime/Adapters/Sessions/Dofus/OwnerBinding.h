#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

#include "Runtime/Core/Diagnostics/CapabilityContract.h"
#include "Runtime/Core/Sessions/SessionKey.h"

namespace single_window::adapters::sessions::dofus {

// Only an explicit owner can delegate these objects. The provider keeps their
// addresses stable and rooted for the lifetime of the lease, including drain.
struct OwnedSessionObjects {
    void* compositor = nullptr;
    void* connection = nullptr;
    void* event_bus = nullptr;
    void* registry = nullptr;
    void* transport = nullptr;
    void* channel = nullptr;
    void* options = nullptr;
    void* game_options = nullptr;
    void* preset_options = nullptr;
    core::sessions::OwnerTag owner{};
    core::sessions::SessionKey key{};
    std::shared_ptr<const void> lease{};

    std::array<void*, 9> Identities() const noexcept {
        return {compositor, connection, event_bus, registry, transport, channel,
                options, game_options, preset_options};
    }
};

enum class BindingStatus : std::uint8_t {
    Bound = 0,
    InvalidKey = 1,
    AlreadyBound = 2,
    MissingRequiredMutableHandle = 3,
    SharedMutableHandleConflict = 4,
};

// Tracks exclusive ownership of mutable client service handles per SessionKey
// and independent reference-counted leases on shared immutable resource handles.
// Confined strictly to Runtime/Adapters/Sessions/Dofus/.
class OwnerBindingTable {
public:
    BindingStatus Bind(
        core::sessions::SessionKey key,
        const core::diagnostics::SessionServiceHandles& handles,
        const OwnedSessionObjects& objects = {});

    // Idempotent release of a session's mutable service ownership and immutable
    // resource leases. Never releases an immutable resource still held by another session.
    bool Unbind(core::sessions::SessionKey key);

    bool IsBound(core::sessions::SessionKey key) const noexcept;
    void MarkPublished(core::sessions::SessionKey key) noexcept;
    bool WasPublished(core::sessions::SessionKey key) const noexcept;
    std::size_t ActiveBoundCount() const noexcept { return bindings_.size(); }
    std::size_t ImmutableLeaseCount(std::uint64_t resource_handle) const noexcept;

    // Returns the owning SessionKey for a mutable handle if currently bound.
    std::optional<core::sessions::SessionKey> OwnerOfMutableHandle(
        std::uint64_t handle) const noexcept;

private:
    struct BoundEntry {
        OwnedSessionObjects objects{};
        bool published = false;
        core::diagnostics::SessionServiceHandles handles{};
        std::vector<std::uint64_t> owned_mutable_handles{};
    };

    std::unordered_map<core::sessions::SessionKey, BoundEntry, core::sessions::SessionKeyHash>
        bindings_{};
    std::unordered_map<std::uint64_t, core::sessions::SessionKey> mutable_owners_{};
    std::unordered_map<std::uint64_t, std::size_t> immutable_leases_{};
};

}  // namespace single_window::adapters::sessions::dofus
