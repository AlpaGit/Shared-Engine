#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_set>

#include "Runtime/Adapters/Sessions/Dofus/SessionBindings.h"

namespace single_window::adapters::sessions::dofus {

// Concrete symbol names supplied by Bootstrap from the startup-validated catalog.
// Keeps Sessions/Dofus decoupled from Adapters/Compatibility/Dofus and free of
// hardcoded obfuscated symbol literals.
struct SessionTargetSymbols {
    std::string game_compositor_namespace{};
    std::string game_compositor_type{};
    std::string compositor_base_namespace{};
    std::string compositor_base_type{};
    std::string compositor_running_field{};
    std::string compositor_bus_field{};
    std::string compositor_registry_field{};

    std::string event_bus_namespace{};
    std::string event_bus_type{};
    std::string connection_namespace{};
    std::string connection_type{};
    std::string connection_bus_field{};
    std::string connection_network_manager_field{};
    std::string network_manager_namespace{};
    std::string network_manager_type{};
    std::string network_manager_game_transport_field{};
    std::string object_namespace{};
    std::string object_type{};
    std::string dictionary_namespace{};
    std::string dictionary_type{};
    std::string dictionary_get_values_method{};
    std::string collection_namespace{};
    std::string collection_type{};
    std::string collection_get_count_method{};
    std::string collection_copy_to_method{};
    std::string transport_namespace{};
    std::string transport_type{};
    std::string transport_bus_field{};
    std::string transport_channel_field{};
    std::string transport_is_connected_method{};
    std::string transport_disconnect_method{};
    std::string channel_namespace{};
    std::string channel_type{};
    std::string options_namespace{};
    std::string options_type{};
    std::string options_bus_field{};
    std::string game_options_field{};
    std::string preset_options_field{};
    std::string options_save_all_method{};
};

struct SessionBackendResolveResult {
    bool ok = false;
    std::uint32_t resolved_capabilities_mask = 0;
    std::string detail{};
};

// Observing a session and binding its owner do not grant creation or teardown rights.
class Il2CppSessionBackend {
public:
    static constexpr std::uint32_t SupportedCapabilitiesMask() noexcept {
        return static_cast<std::uint32_t>(core::diagnostics::CapabilityId::SessionObservation) |
               static_cast<std::uint32_t>(core::diagnostics::CapabilityId::ExclusiveOwnerBinding);
    }

    Il2CppSessionBackend(void* game_assembly_module, SessionTargetSymbols targets);
    Il2CppSessionBackend(
        SessionObjectBindings objects,
        SessionControlBindings control_bindings,
        SessionDiscoveryBindings discovery_bindings = {}) noexcept;

    Il2CppSessionBackend(const Il2CppSessionBackend&) = delete;
    Il2CppSessionBackend& operator=(const Il2CppSessionBackend&) = delete;

    // Resolves IL2CPP exports and verifies all required session types and fields live.
    SessionBackendResolveResult ResolveSymbols(bool require_control_fields = false);

    bool IsResolved() const noexcept { return resolved_; }
    // Static bindings never grant authority to take over an observed session.
    const SessionObjectBindings* ResolvedObjects() const noexcept { return resolved_ ? &objects_ : nullptr; }
    const SessionControlBindings* ResolvedControlBindings() const noexcept {
        return resolved_ && control_bindings_.Complete() ? &control_bindings_ : nullptr;
    }
    const SessionDiscoveryBindings* ResolvedDiscoveryBindings() const noexcept {
        return resolved_ && objects_.Complete() && discovery_bindings_.Complete()
            ? &discovery_bindings_
            : nullptr;
    }
    std::uint32_t ResolvedCapabilitiesMask() const noexcept { return resolved_capabilities_mask_; }

    // Inspects a live GameCompositor instance on the main thread and extracts its
    // mutable bus/registry pointers as opaque handles (returns nullopt if not yet ready).
    std::optional<ObservedCompositorSession> InspectCompositorSession(
        void* game_compositor_instance) const noexcept;

    // Read-only discovery of all 9 distinct OwnedSessionObjects from a live running compositor.
    SessionDiscoveryResult DiscoverCompositorSessionWithStatus(
        void* game_compositor_instance) const noexcept;
    std::optional<OwnedSessionObjects> DiscoverCompositorSession(
        void* game_compositor_instance) const noexcept;

    // Records a newly observed compositor instance for read-only diagnostics.
    // Returns true on first observation of this compositor handle.
    bool RecordObservedCompositor(const ObservedCompositorSession& observed);
    bool HasDiscoveredCompositor(std::uint64_t compositor_handle) const noexcept {
        return discovered_compositors_.find(compositor_handle) != discovered_compositors_.end();
    }
    bool RecordDiscoveredSession(const OwnedSessionObjects& objects);
    void ClearObservations() noexcept {
        observed_compositors_.clear();
        discovered_compositors_.clear();
    }

    std::size_t ObservedCompositorCount() const noexcept { return observed_compositors_.size(); }
    std::size_t DiscoveredSessionCount() const noexcept { return discovered_compositors_.size(); }

private:
    void* game_assembly_module_ = nullptr;
    SessionTargetSymbols targets_{};

    void* (*domain_get_)() = nullptr;
    const void** (*domain_get_assemblies_)(const void* domain, std::size_t* size) = nullptr;
    const void* (*assembly_get_image_)(const void* assembly) = nullptr;
    void* (*class_from_name_)(const void* image, const char* namespaze, const char* name) = nullptr;
    void* (*class_get_field_from_name_)(void* klass, const char* name) = nullptr;
    SessionObjectBindings objects_{};
    SessionControlBindings control_bindings_{};
    SessionDiscoveryBindings discovery_bindings_{};

    bool resolved_ = false;
    std::uint32_t resolved_capabilities_mask_ = 0u;
    std::unordered_set<std::uint64_t> observed_compositors_{};
    std::unordered_set<std::uint64_t> discovered_compositors_{};
};

}  // namespace single_window::adapters::sessions::dofus
