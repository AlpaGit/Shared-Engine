#include "Runtime/Adapters/Sessions/Dofus/Il2CppSessionBackend.h"

#include <algorithm>
#include <cstring>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace single_window::adapters::sessions::dofus {

namespace {

#ifdef _WIN32
template <typename Fn>
bool LoadExport(HMODULE mod, const char* name, Fn& out) noexcept {
    FARPROC proc = GetProcAddress(mod, name);
    if (proc == nullptr) {
        out = nullptr;
        return false;
    }
    std::memcpy(&out, &proc, sizeof(out));
    return true;
}
#endif

}  // namespace

Il2CppSessionBackend::Il2CppSessionBackend(
    void* game_assembly_module,
    SessionTargetSymbols targets)
    : game_assembly_module_(game_assembly_module), targets_(std::move(targets)) {}

Il2CppSessionBackend::Il2CppSessionBackend(
    SessionObjectBindings objects,
    SessionControlBindings control_bindings,
    SessionDiscoveryBindings discovery_bindings) noexcept
    : objects_(objects),
      control_bindings_(control_bindings),
      discovery_bindings_(discovery_bindings),
      resolved_(objects_.Complete() || control_bindings_.Complete()),
      resolved_capabilities_mask_(resolved_ ? SupportedCapabilitiesMask() : 0u) {}

SessionBackendResolveResult Il2CppSessionBackend::ResolveSymbols(bool require_control_fields) {
    SessionBackendResolveResult out{};
    resolved_ = false;
    resolved_capabilities_mask_ = 0u;
    control_bindings_ = {};
    discovery_bindings_ = {};

    if (game_assembly_module_ == nullptr) {
        out.detail = "GameAssembly module handle is null.";
        return out;
    }

    const bool has_extended_object_targets =
        !targets_.compositor_base_type.empty() && !targets_.compositor_running_field.empty() &&
        !targets_.transport_type.empty() && !targets_.transport_bus_field.empty() &&
        !targets_.transport_channel_field.empty() && !targets_.channel_type.empty() &&
        !targets_.options_bus_field.empty() && !targets_.game_options_field.empty() &&
        !targets_.preset_options_field.empty();
    const bool has_discovery_targets =
        !targets_.connection_network_manager_field.empty() && !targets_.network_manager_type.empty() &&
        !targets_.network_manager_game_transport_field.empty() && !targets_.object_type.empty() &&
        !targets_.dictionary_type.empty() && !targets_.dictionary_get_values_method.empty() &&
        !targets_.collection_type.empty() && !targets_.collection_get_count_method.empty() &&
        !targets_.collection_copy_to_method.empty();
    const bool has_control_method_targets =
        !targets_.transport_is_connected_method.empty() &&
        !targets_.transport_disconnect_method.empty() &&
        !targets_.options_save_all_method.empty();

    if (require_control_fields &&
        (!has_extended_object_targets || !has_discovery_targets || !has_control_method_targets)) {
        out.detail = "Incomplete session control or discovery symbols.";
        return out;
    }
    if (targets_.game_compositor_type.empty() ||
        targets_.compositor_bus_field.empty() ||
        targets_.compositor_registry_field.empty() ||
        targets_.event_bus_type.empty() ||
        targets_.connection_type.empty() ||
        targets_.connection_bus_field.empty() ||
        targets_.options_type.empty()) {
        out.detail = "SessionTargetSymbols is missing one or more required symbol names.";
        return out;
    }

#if defined(_WIN32) && defined(_M_X64)
    auto mod = reinterpret_cast<HMODULE>(game_assembly_module_);
    SessionObjectBindings objects{};
    if (!LoadExport(mod, "il2cpp_domain_get", domain_get_) ||
        !LoadExport(mod, "il2cpp_domain_get_assemblies", domain_get_assemblies_) ||
        !LoadExport(mod, "il2cpp_assembly_get_image", assembly_get_image_) ||
        !LoadExport(mod, "il2cpp_class_from_name", class_from_name_) ||
        !LoadExport(mod, "il2cpp_class_get_field_from_name", class_get_field_from_name_) ||
        !LoadExport(mod, "il2cpp_field_get_value", objects.field_get_value) ||
        !LoadExport(mod, "il2cpp_object_get_class", objects.object_get_class)) {
        out.detail = "Required IL2CPP C API exports were not found on the provided module.";
        return out;
    }

    void* domain = domain_get_();
    if (domain == nullptr) {
        out.detail = "IL2CPP domain is not initialized yet.";
        return out;
    }

    std::size_t assembly_count = 0u;
    const void** assemblies = domain_get_assemblies_(domain, &assembly_count);
    if (assemblies == nullptr || assembly_count == 0u) {
        out.detail = "IL2CPP domain returned zero assemblies.";
        return out;
    }

    auto find_class = [&](const std::string& ns, const std::string& name) -> void* {
        for (std::size_t i = 0; i < assembly_count; ++i) {
            const void* image = assembly_get_image_(assemblies[i]);
            if (image != nullptr) {
                if (void* klass = class_from_name_(image, ns.c_str(), name.c_str())) {
                    return klass;
                }
            }
        }
        return nullptr;
    };

    objects.compositor_class = find_class(targets_.game_compositor_namespace, targets_.game_compositor_type);
    objects.event_bus_class = find_class(targets_.event_bus_namespace, targets_.event_bus_type);
    objects.connection_class = find_class(targets_.connection_namespace, targets_.connection_type);
    objects.options_class = find_class(targets_.options_namespace, targets_.options_type);

    if (objects.compositor_class == nullptr ||
        objects.event_bus_class == nullptr ||
        objects.connection_class == nullptr ||
        objects.options_class == nullptr) {
        out.detail = "One or more required session classes could not be resolved via IL2CPP.";
        return out;
    }

    objects.compositor_bus_field = class_get_field_from_name_(objects.compositor_class, targets_.compositor_bus_field.c_str());
    objects.registry_field =
        class_get_field_from_name_(objects.compositor_class, targets_.compositor_registry_field.c_str());
    objects.connection_bus_field =
        class_get_field_from_name_(objects.connection_class, targets_.connection_bus_field.c_str());

    if (objects.compositor_bus_field == nullptr || objects.registry_field == nullptr || objects.connection_bus_field == nullptr) {
        out.detail = "One or more required session fields could not be resolved via IL2CPP.";
        return out;
    }
    if (require_control_fields || has_extended_object_targets) {
        void* (*class_parent)(void*) = nullptr;
        void* (*field_parent)(void*) = nullptr;
        int (*field_flags)(void*) = nullptr;
        const void* (*field_type)(void*) = nullptr;
        int (*type_kind)(const void*) = nullptr;
        void* (*class_from_type)(const void*) = nullptr;
        const void* (*class_get_method)(void*, const char*, int) = nullptr;

        auto resolve_extended = [&](std::string& err) -> bool {
            if (!LoadExport(mod, "il2cpp_class_get_parent", class_parent) ||
                !LoadExport(mod, "il2cpp_field_get_parent", field_parent) ||
                !LoadExport(mod, "il2cpp_field_get_flags", field_flags) ||
                !LoadExport(mod, "il2cpp_field_get_type", field_type) ||
                !LoadExport(mod, "il2cpp_class_from_type", class_from_type) ||
                !LoadExport(mod, "il2cpp_class_is_assignable_from", objects.is_assignable_from) ||
                !LoadExport(mod, "il2cpp_type_get_type", type_kind) ||
                !LoadExport(mod, "il2cpp_class_get_method_from_name", class_get_method)) {
                err = "Cannot validate compositor field declarations.";
                return false;
            }
            void* base = find_class(targets_.compositor_base_namespace, targets_.compositor_base_type);
            if (!base || class_parent(objects.compositor_class) != base || field_parent(objects.registry_field) != base ||
                field_parent(objects.compositor_bus_field) != objects.compositor_class ||
                field_parent(objects.connection_bus_field) != objects.connection_class) {
                err = "Unexpected declaring class for a session service.";
                return false;
            }
            // The field API copies the declared size. Validate before reading into a bool.
            constexpr int kFieldAttributeStatic = 0x10;
            constexpr int kIl2CppTypeBoolean = 0x02;
            void* running = class_get_field_from_name_(base, targets_.compositor_running_field.c_str());
            const void* type = running ? field_type(running) : nullptr;
            if (!type || field_parent(running) != base || (field_flags(running) & kFieldAttributeStatic) ||
                type_kind(type) != kIl2CppTypeBoolean) {
                err = "Compositor readiness must be an instance Boolean on the compositor base.";
                return false;
            }
            objects.running_field = running;

            objects.transport_class = find_class(targets_.transport_namespace, targets_.transport_type);
            objects.channel_class = find_class(targets_.channel_namespace, targets_.channel_type);
            if (!objects.transport_class || !objects.channel_class) {
                err = "Cannot resolve the transport and channel types.";
                return false;
            }
            objects.transport_bus_field =
                class_get_field_from_name_(objects.transport_class, targets_.transport_bus_field.c_str());
            objects.transport_channel_field =
                class_get_field_from_name_(objects.transport_class, targets_.transport_channel_field.c_str());
            auto reference_class = [&](void* field) -> void* {
                if (!field || (field_flags(field) & kFieldAttributeStatic)) {
                    return nullptr;
                }
                const auto* declared = field_type(field);
                constexpr int kIl2CppTypeClass = 0x12;
                return declared && type_kind(declared) == kIl2CppTypeClass ? class_from_type(declared) : nullptr;
            };
            void* bus_interface = reference_class(objects.compositor_bus_field);
            if (!bus_interface || !objects.is_assignable_from(bus_interface, objects.event_bus_class) ||
                reference_class(objects.connection_bus_field) != bus_interface ||
                reference_class(objects.transport_bus_field) != bus_interface ||
                reference_class(objects.transport_channel_field) != objects.channel_class ||
                field_parent(objects.transport_bus_field) != objects.transport_class ||
                field_parent(objects.transport_channel_field) != objects.transport_class) {
                err = "Transport channel or bus declarations do not match this session.";
                return false;
            }
            auto option_field = [&](const std::string& name) -> void* {
                void* field = class_get_field_from_name_(objects.options_class, name.c_str());
                return reference_class(field) && field_parent(field) == objects.options_class ? field : nullptr;
            };
            objects.options_bus_field = option_field(targets_.options_bus_field);
            objects.game_options_field = option_field(targets_.game_options_field);
            objects.preset_options_field = option_field(targets_.preset_options_field);
            if (reference_class(objects.options_bus_field) != bus_interface ||
                !objects.game_options_field || !objects.preset_options_field ||
                objects.game_options_field == objects.preset_options_field) {
                err = "Missing or incompatible per-session options containers.";
                return false;
            }

            if (has_discovery_targets) {
                SessionDiscoveryBindings disc{};
                disc.object_get_class = objects.object_get_class;
                disc.is_assignable_from = objects.is_assignable_from;
                disc.field_get_value = objects.field_get_value;
                const bool exports_ok =
                    LoadExport(mod, "il2cpp_runtime_invoke", disc.runtime_invoke) &&
                    LoadExport(mod, "il2cpp_object_get_virtual_method", disc.object_get_virtual_method) &&
                    LoadExport(mod, "il2cpp_object_unbox", disc.object_unbox) &&
                    LoadExport(mod, "il2cpp_array_new", disc.array_new) &&
                    LoadExport(mod, "il2cpp_array_length", disc.array_length) &&
                    LoadExport(mod, "il2cpp_array_object_header_size", disc.array_header_size) &&
                    LoadExport(mod, "il2cpp_class_is_valuetype", disc.class_is_valuetype) &&
                    LoadExport(mod, "il2cpp_method_get_class", disc.method_get_class);
                if (!exports_ok) {
                    if (require_control_fields) {
                        err = "Missing IL2CPP reflection or array exports for session discovery.";
                        return false;
                    }
                } else {
                    disc.object_class = find_class(targets_.object_namespace, targets_.object_type);
                    disc.dictionary_class = find_class(targets_.dictionary_namespace, targets_.dictionary_type);
                    disc.collection_class = find_class(targets_.collection_namespace, targets_.collection_type);
                    disc.network_manager_class =
                        find_class(targets_.network_manager_namespace, targets_.network_manager_type);
                    if (disc.dictionary_class != nullptr) {
                        disc.dictionary_get_values_method = class_get_method(
                            disc.dictionary_class, targets_.dictionary_get_values_method.c_str(), 0);
                    }
                    if (disc.collection_class != nullptr) {
                        disc.collection_get_count_method = class_get_method(
                            disc.collection_class, targets_.collection_get_count_method.c_str(), 0);
                        disc.collection_copy_to_method = class_get_method(
                            disc.collection_class, targets_.collection_copy_to_method.c_str(), 2);
                    }
                    disc.connection_network_manager_field = class_get_field_from_name_(
                        objects.connection_class, targets_.connection_network_manager_field.c_str());
                    if (disc.network_manager_class != nullptr) {
                        disc.network_manager_game_transport_field = class_get_field_from_name_(
                            disc.network_manager_class, targets_.network_manager_game_transport_field.c_str());
                    }

                    void* net_mgr_field_ref = reference_class(disc.connection_network_manager_field);
                    void* game_trans_field_ref = reference_class(disc.network_manager_game_transport_field);
                    const bool fields_valid =
                        disc.Complete() &&
                        net_mgr_field_ref != nullptr &&
                        field_parent(disc.connection_network_manager_field) == objects.connection_class &&
                        objects.is_assignable_from(net_mgr_field_ref, disc.network_manager_class) &&
                        game_trans_field_ref != nullptr &&
                        field_parent(disc.network_manager_game_transport_field) == disc.network_manager_class &&
                        objects.is_assignable_from(objects.transport_class, game_trans_field_ref);
                    if (fields_valid) {
                        discovery_bindings_ = disc;
                    } else if (require_control_fields) {
                        err = "Missing or incompatible session discovery reflection bindings.";
                        return false;
                    }
                }
            }

            if (require_control_fields) {
                SessionControlBindings ctrl{};
                ctrl.object_get_class = objects.object_get_class;
                ctrl.is_assignable_from = objects.is_assignable_from;
                ctrl.transport_class = objects.transport_class;
                ctrl.options_class = objects.options_class;
                if (!LoadExport(mod, "il2cpp_gchandle_new", ctrl.gchandle_new) ||
                    !LoadExport(mod, "il2cpp_gchandle_free", ctrl.gchandle_free) ||
                    !LoadExport(mod, "il2cpp_runtime_invoke", ctrl.runtime_invoke)) {
                    err = "Missing IL2CPP GC-handle or runtime_invoke exports for session control.";
                    return false;
                }
                ctrl.transport_is_connected_method =
                    class_get_method(objects.transport_class, targets_.transport_is_connected_method.c_str(), 0);
                ctrl.transport_disconnect_method =
                    class_get_method(objects.transport_class, targets_.transport_disconnect_method.c_str(), 0);
                ctrl.options_save_all_method =
                    class_get_method(objects.options_class, targets_.options_save_all_method.c_str(), 1);
                if (!ctrl.transport_is_connected_method || !ctrl.transport_disconnect_method ||
                    !ctrl.options_save_all_method) {
                    err = "Missing required transport or options control methods.";
                    return false;
                }
                auto load_method_ptr = [](const void* mi, auto& fn) noexcept {
                    void* raw = *reinterpret_cast<void* const*>(mi);
                    std::memcpy(&fn, &raw, sizeof(fn));
                };
                load_method_ptr(ctrl.transport_is_connected_method, ctrl.transport_is_connected_fn);
                ctrl.transport_disconnect_fn = *reinterpret_cast<void* const*>(ctrl.transport_disconnect_method);
                load_method_ptr(ctrl.options_save_all_method, ctrl.options_save_all_fn);
                if (!ctrl.Complete()) {
                    err = "One or more session control methods have a null native methodPointer.";
                    return false;
                }
                control_bindings_ = ctrl;
            }
            return true;
        };

        std::string ext_err{};
        if (!resolve_extended(ext_err)) {
            if (require_control_fields) {
                out.detail = ext_err;
                return out;
            }
            // Observation-only fallback: keep base observation bindings intact without failing startup.
            discovery_bindings_ = {};
        }
    }
    objects_ = objects;

    resolved_ = true;
    resolved_capabilities_mask_ = SupportedCapabilitiesMask();
    out.ok = true;
    out.resolved_capabilities_mask = resolved_capabilities_mask_;
    out.detail = "IL2CPP session observation classes and fields resolved (observation-only, no session control).";
    return out;
#else
    out.detail = "Il2CppSessionBackend is supported only on Windows x64.";
    return out;
#endif
}

std::optional<ObservedCompositorSession> Il2CppSessionBackend::InspectCompositorSession(
    void* game_compositor_instance) const noexcept {
    return resolved_ ? objects_.Inspect(game_compositor_instance) : std::nullopt;
}

SessionDiscoveryResult Il2CppSessionBackend::DiscoverCompositorSessionWithStatus(
    void* game_compositor_instance) const noexcept {
    if (!resolved_ || !discovery_bindings_.Complete()) {
        return SessionDiscoveryResult{SessionDiscoveryStatus::BindingsIncomplete, std::nullopt};
    }
    return discovery_bindings_.DiscoverWithStatus(game_compositor_instance, objects_);
}

std::optional<OwnedSessionObjects> Il2CppSessionBackend::DiscoverCompositorSession(
    void* game_compositor_instance) const noexcept {
    return DiscoverCompositorSessionWithStatus(game_compositor_instance).objects;
}

bool Il2CppSessionBackend::RecordObservedCompositor(const ObservedCompositorSession& observed) {
    if (!resolved_ || observed.compositor_handle == 0u ||
        observed.event_bus_handle == 0u || observed.mutable_registry_handle == 0u) {
        return false;
    }
    return observed_compositors_.insert(observed.compositor_handle).second;
}

bool Il2CppSessionBackend::RecordDiscoveredSession(const OwnedSessionObjects& objects) {
    if (!resolved_ || objects.compositor == nullptr || !objects_.Matches(objects)) {
        return false;
    }
    return discovered_compositors_.insert(
               static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(objects.compositor)))
        .second;
}

}  // namespace single_window::adapters::sessions::dofus
