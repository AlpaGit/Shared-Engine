#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <memory>

#include "Runtime/Adapters/Sessions/Dofus/OwnerBinding.h"
#include "Runtime/Core/Diagnostics/CapabilityContract.h"

namespace single_window::adapters::sessions::dofus {

struct ObservedCompositorSession {
    std::uint64_t compositor_handle = 0;
    std::uint64_t event_bus_handle = 0;
    std::uint64_t mutable_registry_handle = 0;
    // Observation-only backend never creates or tears down a Dofus network connection.
    bool has_connection_control = false;
};

using ResolveOwnedObjects = std::function<OwnedSessionObjects(
    core::sessions::SessionKey, const core::diagnostics::SessionServiceHandles&)>;

struct SessionObjectBindings {
    void (*field_get_value)(void*, void*, void*) = nullptr;
    void* (*object_get_class)(void*) = nullptr;
    bool (*is_assignable_from)(void*, void*) = nullptr;
    void* compositor_class = nullptr;
    void* connection_class = nullptr;
    void* event_bus_class = nullptr;
    void* compositor_bus_field = nullptr;
    void* registry_field = nullptr;
    void* running_field = nullptr;
    void* connection_bus_field = nullptr;
    void* transport_class = nullptr;
    void* transport_bus_field = nullptr;
    void* transport_channel_field = nullptr;
    void* channel_class = nullptr;
    void* options_class = nullptr;
    void* options_bus_field = nullptr;
    void* game_options_field = nullptr;
    void* preset_options_field = nullptr;

    std::optional<ObservedCompositorSession> Inspect(void* compositor) const noexcept;
    std::optional<ObservedCompositorSession> InspectRunning(void* compositor) const noexcept;
    bool Matches(const OwnedSessionObjects& objects) const noexcept;
    bool Complete() const noexcept;
};

// Concrete IL2CPP GC-rooting and session control method bindings resolved when control symbols
// are requested. Never grants session creation authority on its own; an embedded
// owner must still delegate the session and confirm persistence/teardown.
// Unity 6000.3 IL2CPP (x64) uses pointer-sized 64-bit GC handles (Il2CppGCHandle = void*).
struct SessionControlBindings {
    std::uintptr_t (*gchandle_new)(void* obj, bool pinned) = nullptr;
    void (*gchandle_free)(std::uintptr_t handle) = nullptr;
    void* (*runtime_invoke)(const void* method, void* obj, void** params, void** exc) = nullptr;
    void* (*object_get_class)(void*) = nullptr;
    bool (*is_assignable_from)(void*, void*) = nullptr;
    void* transport_class = nullptr;
    void* options_class = nullptr;
    const void* transport_is_connected_method = nullptr;
    bool (*transport_is_connected_fn)(void*, const void*) = nullptr;
    const void* transport_disconnect_method = nullptr;
    void* transport_disconnect_fn = nullptr;
    const void* options_save_all_method = nullptr;
    void (*options_save_all_fn)(void*, bool, const void*) = nullptr;

    bool Complete() const noexcept;
    // Roots all 9 distinct OwnedSessionObjects with strong IL2CPP GC handles and
    // releases every handle in reverse order on lease destruction (or partial failure).
    std::shared_ptr<const void> CreateRootedLease(const OwnedSessionObjects& objects) const;
    std::optional<bool> IsTransportConnected(void* transport) const noexcept;
    // Invokes SaveAllOptionsManager(create_backup) via il2cpp_runtime_invoke so managed
    // exceptions are captured and reported as failure instead of aborting the host.
    bool SaveOptions(void* options, bool create_backup) const noexcept;
    // Invokes transport DisconnectAsync via il2cpp_runtime_invoke with managed exception isolation.
    bool RequestTransportDisconnect(void* transport) const noexcept;
};

enum class SessionDiscoveryStatus : std::uint8_t {
    Discovered = 0,
    BindingsIncomplete = 1,
    CompositorInspectFailed = 2,
    CompositorNotRunning = 3,
    RegistryReadFailed = 4,
    ConnectionOrOptionsMissing = 5,
    NetworkManagerMissing = 6,
    TransportMissing = 7,
    ChannelMissing = 8,
    ValidationMismatch = 9,
};

inline constexpr const char* SessionDiscoveryStatusName(SessionDiscoveryStatus status) noexcept {
    switch (status) {
        case SessionDiscoveryStatus::Discovered: return "discovered";
        case SessionDiscoveryStatus::BindingsIncomplete: return "bindings_incomplete";
        case SessionDiscoveryStatus::CompositorInspectFailed: return "compositor_inspect_failed";
        case SessionDiscoveryStatus::CompositorNotRunning: return "compositor_not_running";
        case SessionDiscoveryStatus::RegistryReadFailed: return "registry_read_failed";
        case SessionDiscoveryStatus::ConnectionOrOptionsMissing: return "connection_or_options_missing";
        case SessionDiscoveryStatus::NetworkManagerMissing: return "network_manager_missing";
        case SessionDiscoveryStatus::TransportMissing: return "transport_missing";
        case SessionDiscoveryStatus::ChannelMissing: return "channel_missing";
        case SessionDiscoveryStatus::ValidationMismatch: return "validation_mismatch";
    }
    return "unknown";
}

struct SessionDiscoveryResult {
    SessionDiscoveryStatus status = SessionDiscoveryStatus::BindingsIncomplete;
    std::optional<OwnedSessionObjects> objects{};
};

// Read-only reflection bindings that discover all 9 distinct OwnedSessionObjects from
// a live running compositor using public collection interfaces and catalog-resolved
// fields. Never mutates session state or disconnects any transport.
struct SessionDiscoveryBindings {
    void* (*runtime_invoke)(const void* method, void* obj, void** params, void** exc) = nullptr;
    const void* (*object_get_virtual_method)(void* obj, const void* method) = nullptr;
    void* (*object_unbox)(void* obj) = nullptr;
    void* (*array_new)(void* element_type_info, std::uintptr_t length) = nullptr;
    std::uint32_t (*array_length)(void* array) = nullptr;
    std::uint32_t (*array_header_size)() = nullptr;
    bool (*class_is_valuetype)(const void* klass) = nullptr;
    void* (*method_get_class)(const void* method) = nullptr;
    void* (*object_get_class)(void* obj) = nullptr;
    bool (*is_assignable_from)(void* base_klass, void* derived_klass) = nullptr;
    void (*field_get_value)(void* obj, void* field, void* out_value) = nullptr;

    void* object_class = nullptr;
    void* dictionary_class = nullptr;
    const void* dictionary_get_values_method = nullptr;
    void* collection_class = nullptr;
    const void* collection_get_count_method = nullptr;
    const void* collection_copy_to_method = nullptr;

    void* connection_network_manager_field = nullptr;
    void* network_manager_class = nullptr;
    void* network_manager_game_transport_field = nullptr;

    static constexpr std::int32_t kMaxRegistryServices = 4096;

    bool Complete() const noexcept;
    // Discovers and cross-validates all 9 session objects via objects.Matches().
    // Returns detailed status alongside the optional objects so callers can distinguish
    // login-screen/disconnected states from incomplete bindings.
    SessionDiscoveryResult DiscoverWithStatus(
        void* compositor,
        const SessionObjectBindings& objects) const noexcept;
    std::optional<OwnedSessionObjects> Discover(
        void* compositor,
        const SessionObjectBindings& objects) const noexcept;
};

}  // namespace single_window::adapters::sessions::dofus
