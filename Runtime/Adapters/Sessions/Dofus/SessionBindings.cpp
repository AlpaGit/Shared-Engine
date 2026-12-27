#include "Runtime/Adapters/Sessions/Dofus/SessionBindings.h"

#include <algorithm>
#include <cstring>
#include <memory>

namespace single_window::adapters::sessions::dofus {

std::optional<ObservedCompositorSession> SessionObjectBindings::Inspect(void* compositor) const noexcept {
    if (!compositor || !object_get_class || !field_get_value || !compositor_class ||
        !compositor_bus_field || !registry_field || object_get_class(compositor) != compositor_class) {
        return std::nullopt;
    }

    void* bus_ptr = nullptr;
    void* registry_ptr = nullptr;
    field_get_value(compositor, compositor_bus_field, &bus_ptr);
    field_get_value(compositor, registry_field, &registry_ptr);
    if (bus_ptr == nullptr || registry_ptr == nullptr) {
        return std::nullopt;
    }

    ObservedCompositorSession observed{};
    observed.compositor_handle = reinterpret_cast<std::uintptr_t>(compositor);
    observed.event_bus_handle = reinterpret_cast<std::uintptr_t>(bus_ptr);
    observed.mutable_registry_handle = reinterpret_cast<std::uintptr_t>(registry_ptr);
    observed.has_connection_control = false;
    return observed;
}

std::optional<ObservedCompositorSession> SessionObjectBindings::InspectRunning(void* compositor) const noexcept {
    const auto identity = Inspect(compositor);
    if (!identity || !running_field) return std::nullopt;
    bool running = false;
    field_get_value(compositor, running_field, &running);
    return running ? identity : std::nullopt;
}

bool SessionObjectBindings::Matches(const OwnedSessionObjects& objects) const noexcept {
    if (!Complete()) {
        return false;
    }
    const auto identities = objects.Identities();
    for (auto it = identities.begin(); it != identities.end(); ++it) {
        if (!*it || std::find(identities.begin(), it, *it) != it) {
            return false;
        }
    }
    const auto observed = Inspect(objects.compositor);
    if (!observed ||
        observed->mutable_registry_handle != reinterpret_cast<std::uintptr_t>(objects.registry) ||
        observed->event_bus_handle != reinterpret_cast<std::uintptr_t>(objects.event_bus) ||
        object_get_class(objects.connection) != connection_class ||
        object_get_class(objects.event_bus) != event_bus_class ||
        object_get_class(objects.options) != options_class ||
        !is_assignable_from(transport_class, object_get_class(objects.transport)) ||
        !is_assignable_from(channel_class, object_get_class(objects.channel))) {
        return false;
    }
    // Update can already be observed while asynchronous composition is still pending.
    bool running = false;
    field_get_value(objects.compositor, running_field, &running);
    if (!running) {
        return false;
    }
    void* connection_bus = nullptr;
    field_get_value(objects.connection, connection_bus_field, &connection_bus);
    void* transport_bus = nullptr;
    void* channel = nullptr;
    field_get_value(objects.transport, transport_bus_field, &transport_bus);
    field_get_value(objects.transport, transport_channel_field, &channel);
    void* options_bus = nullptr;
    void* game = nullptr;
    void* presets = nullptr;
    field_get_value(objects.options, options_bus_field, &options_bus);
    field_get_value(objects.options, game_options_field, &game);
    field_get_value(objects.options, preset_options_field, &presets);
    return connection_bus == objects.event_bus && transport_bus == objects.event_bus && channel == objects.channel &&
        options_bus == objects.event_bus && game == objects.game_options && presets == objects.preset_options;
}

bool SessionObjectBindings::Complete() const noexcept {
    return field_get_value && object_get_class && compositor_class && connection_class && event_bus_class &&
        compositor_bus_field && registry_field && running_field && connection_bus_field &&
        is_assignable_from && transport_class && transport_bus_field && transport_channel_field && channel_class &&
        options_class && options_bus_field && game_options_field && preset_options_field;
}

bool SessionControlBindings::Complete() const noexcept {
    return gchandle_new && gchandle_free && runtime_invoke && object_get_class && is_assignable_from &&
        transport_class && options_class &&
        transport_is_connected_method && transport_is_connected_fn &&
        transport_disconnect_method && transport_disconnect_fn &&
        options_save_all_method && options_save_all_fn;
}

std::shared_ptr<const void> SessionControlBindings::CreateRootedLease(
    const OwnedSessionObjects& objects) const {
    if (!gchandle_new || !gchandle_free) {
        return {};
    }
    const auto identities = objects.Identities();
    for (auto it = identities.begin(); it != identities.end(); ++it) {
        if (*it == nullptr || std::find(identities.begin(), it, *it) != it) {
            return {};
        }
    }

    struct RootedHandles {
        std::array<std::uintptr_t, 9> handles{};
        std::size_t count = 0;
        void (*free_fn)(std::uintptr_t) = nullptr;

        ~RootedHandles() {
            while (count > 0u) {
                --count;
                if (handles[count] != 0u && free_fn != nullptr) {
                    free_fn(handles[count]);
                }
            }
        }
    };

    auto lease = std::make_shared<RootedHandles>();
    lease->free_fn = gchandle_free;
    for (void* obj : identities) {
        const std::uintptr_t handle = gchandle_new(obj, false);
        if (handle == 0u) {
            return {};
        }
        lease->handles[lease->count++] = handle;
    }
    return lease;
}

std::optional<bool> SessionControlBindings::IsTransportConnected(void* transport) const noexcept {
    if (!Complete() || transport == nullptr) {
        return std::nullopt;
    }
    void* klass = object_get_class(transport);
    if (klass == nullptr || !is_assignable_from(transport_class, klass)) {
        return std::nullopt;
    }
    return transport_is_connected_fn(transport, transport_is_connected_method);
}

bool SessionControlBindings::SaveOptions(void* options, bool create_backup) const noexcept {
    if (!Complete() || options == nullptr) {
        return false;
    }
    void* klass = object_get_class(options);
    if (klass == nullptr || klass != options_class) {
        return false;
    }
    std::uint8_t backup_flag = create_backup ? 1u : 0u;
    void* params[1] = {&backup_flag};
    void* exc = nullptr;
    runtime_invoke(options_save_all_method, options, params, &exc);
    return exc == nullptr;
}

bool SessionControlBindings::RequestTransportDisconnect(void* transport) const noexcept {
    if (!Complete() || transport == nullptr) {
        return false;
    }
    void* klass = object_get_class(transport);
    if (klass == nullptr || !is_assignable_from(transport_class, klass)) {
        return false;
    }
    void* exc = nullptr;
    runtime_invoke(transport_disconnect_method, transport, nullptr, &exc);
    return exc == nullptr;
}

bool SessionDiscoveryBindings::Complete() const noexcept {
    return runtime_invoke && object_get_virtual_method && object_unbox && array_new &&
        array_length && array_header_size && class_is_valuetype && method_get_class &&
        object_get_class && is_assignable_from && field_get_value &&
        object_class && dictionary_class && dictionary_get_values_method &&
        collection_class && collection_get_count_method && collection_copy_to_method &&
        connection_network_manager_field && network_manager_class &&
        network_manager_game_transport_field;
}

SessionDiscoveryResult SessionDiscoveryBindings::DiscoverWithStatus(
    void* compositor,
    const SessionObjectBindings& objects) const noexcept {
    SessionDiscoveryResult out{};
    if (!Complete() || !objects.Complete() || compositor == nullptr) {
        out.status = SessionDiscoveryStatus::BindingsIncomplete;
        return out;
    }

    const auto observed = objects.Inspect(compositor);
    if (!observed.has_value()) {
        out.status = SessionDiscoveryStatus::CompositorInspectFailed;
        return out;
    }

    bool running = false;
    field_get_value(compositor, objects.running_field, &running);
    if (!running) {
        out.status = SessionDiscoveryStatus::CompositorNotRunning;
        return out;
    }

    auto invoke_ref_virtual = [&](void* obj, const void* iface_method, void** params, bool& ok) noexcept -> void* {
        ok = false;
        if (obj == nullptr || iface_method == nullptr) {
            return nullptr;
        }
        const void* concrete = object_get_virtual_method(obj, iface_method);
        if (concrete == nullptr) {
            return nullptr;
        }
        // Only invoke methods declared on reference types; boxed value-type methods expect
        // an unboxed payload pointer and are outside the collection-copy contract.
        const void* declaring = method_get_class(concrete);
        if (declaring == nullptr || class_is_valuetype(declaring)) {
            return nullptr;
        }
        void* exc = nullptr;
        void* ret = runtime_invoke(concrete, obj, params, &exc);
        if (exc != nullptr) {
            return nullptr;
        }
        ok = true;
        return ret;
    };

    void* const event_bus =
        reinterpret_cast<void*>(static_cast<std::uintptr_t>(observed->event_bus_handle));
    void* const registry =
        reinterpret_cast<void*>(static_cast<std::uintptr_t>(observed->mutable_registry_handle));

    void* const reg_class = object_get_class(registry);
    if (reg_class == nullptr || !is_assignable_from(dictionary_class, reg_class)) {
        out.status = SessionDiscoveryStatus::RegistryReadFailed;
        return out;
    }

    bool ok = false;
    void* const values_coll = invoke_ref_virtual(registry, dictionary_get_values_method, nullptr, ok);
    if (!ok || values_coll == nullptr) {
        out.status = SessionDiscoveryStatus::RegistryReadFailed;
        return out;
    }

    void* const coll_class = object_get_class(values_coll);
    if (coll_class == nullptr || !is_assignable_from(collection_class, coll_class)) {
        out.status = SessionDiscoveryStatus::RegistryReadFailed;
        return out;
    }

    void* const boxed_count = invoke_ref_virtual(values_coll, collection_get_count_method, nullptr, ok);
    if (!ok || boxed_count == nullptr) {
        out.status = SessionDiscoveryStatus::RegistryReadFailed;
        return out;
    }
    void* const unboxed_count = object_unbox(boxed_count);
    if (unboxed_count == nullptr) {
        out.status = SessionDiscoveryStatus::RegistryReadFailed;
        return out;
    }
    std::int32_t count = 0;
    std::memcpy(&count, unboxed_count, sizeof(count));
    if (count <= 0 || count > kMaxRegistryServices) {
        out.status = SessionDiscoveryStatus::RegistryReadFailed;
        return out;
    }

    void* const array = array_new(object_class, static_cast<std::uintptr_t>(count));
    if (array == nullptr) {
        out.status = SessionDiscoveryStatus::RegistryReadFailed;
        return out;
    }
    std::int32_t start_index = 0;
    void* copy_params[2] = {array, &start_index};
    invoke_ref_virtual(values_coll, collection_copy_to_method, copy_params, ok);
    if (!ok) {
        out.status = SessionDiscoveryStatus::RegistryReadFailed;
        return out;
    }

    const std::uint32_t actual_len = array_length(array);
    const std::uint32_t header_bytes = array_header_size();
    if (actual_len < static_cast<std::uint32_t>(count) || header_bytes == 0u) {
        out.status = SessionDiscoveryStatus::RegistryReadFailed;
        return out;
    }

    const auto* const slots = reinterpret_cast<const std::uint8_t*>(array) + header_bytes;
    void* connection = nullptr;
    void* options = nullptr;
    for (std::int32_t i = 0; i < count; ++i) {
        void* entry = nullptr;
        std::memcpy(&entry, slots + static_cast<std::size_t>(i) * sizeof(void*), sizeof(void*));
        if (entry == nullptr) {
            continue;
        }
        void* const entry_class = object_get_class(entry);
        if (entry_class == objects.connection_class) {
            void* conn_bus = nullptr;
            field_get_value(entry, objects.connection_bus_field, &conn_bus);
            if (conn_bus == event_bus) {
                if (connection != nullptr && connection != entry) {
                    out.status = SessionDiscoveryStatus::ConnectionOrOptionsMissing;
                    return out;
                }
                connection = entry;
            }
        } else if (entry_class == objects.options_class) {
            void* opts_bus = nullptr;
            field_get_value(entry, objects.options_bus_field, &opts_bus);
            if (opts_bus == event_bus) {
                if (options != nullptr && options != entry) {
                    out.status = SessionDiscoveryStatus::ConnectionOrOptionsMissing;
                    return out;
                }
                options = entry;
            }
        }
    }

    if (connection == nullptr || options == nullptr) {
        out.status = SessionDiscoveryStatus::ConnectionOrOptionsMissing;
        return out;
    }

    void* network_manager = nullptr;
    field_get_value(connection, connection_network_manager_field, &network_manager);
    if (network_manager == nullptr) {
        out.status = SessionDiscoveryStatus::NetworkManagerMissing;
        return out;
    }
    void* const net_mgr_class = object_get_class(network_manager);
    if (net_mgr_class == nullptr || !is_assignable_from(network_manager_class, net_mgr_class)) {
        out.status = SessionDiscoveryStatus::NetworkManagerMissing;
        return out;
    }

    void* transport = nullptr;
    field_get_value(network_manager, network_manager_game_transport_field, &transport);
    if (transport == nullptr) {
        out.status = SessionDiscoveryStatus::TransportMissing;
        return out;
    }
    void* const transport_class = object_get_class(transport);
    if (transport_class == nullptr || !is_assignable_from(objects.transport_class, transport_class)) {
        out.status = SessionDiscoveryStatus::TransportMissing;
        return out;
    }

    void* channel = nullptr;
    field_get_value(transport, objects.transport_channel_field, &channel);
    if (channel == nullptr) {
        out.status = SessionDiscoveryStatus::ChannelMissing;
        return out;
    }

    void* game_options = nullptr;
    void* preset_options = nullptr;
    field_get_value(options, objects.game_options_field, &game_options);
    field_get_value(options, objects.preset_options_field, &preset_options);

    OwnedSessionObjects discovered{};
    discovered.compositor = compositor;
    discovered.connection = connection;
    discovered.event_bus = event_bus;
    discovered.registry = registry;
    discovered.transport = transport;
    discovered.channel = channel;
    discovered.options = options;
    discovered.game_options = game_options;
    discovered.preset_options = preset_options;

    if (!objects.Matches(discovered)) {
        out.status = SessionDiscoveryStatus::ValidationMismatch;
        return out;
    }
    out.status = SessionDiscoveryStatus::Discovered;
    out.objects = discovered;
    return out;
}

std::optional<OwnedSessionObjects> SessionDiscoveryBindings::Discover(
    void* compositor,
    const SessionObjectBindings& objects) const noexcept {
    return DiscoverWithStatus(compositor, objects).objects;
}

}  // namespace single_window::adapters::sessions::dofus
