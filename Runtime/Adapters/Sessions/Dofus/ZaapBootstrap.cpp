#include "Runtime/Adapters/Sessions/Dofus/ZaapBootstrap.h"

#include <charconv>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace single_window::adapters::sessions::dofus {

namespace {

void VolatileZero(std::string& s) noexcept {
    if (s.empty()) {
        return;
    }
    volatile char* p = s.data();
    for (std::size_t i = 0; i < s.size(); ++i) {
        p[i] = '\0';
    }
    s.clear();
}

bool HasControlChars(std::string_view v) noexcept {
    for (unsigned char c : v) {
        if (c < 0x20u || c == 0x7Fu) {
            return true;
        }
    }
    return false;
}

std::optional<std::int32_t> ParsePositiveInt32(std::string_view token) noexcept {
    if (token.empty() || token.size() > 11u) {
        return std::nullopt;
    }
    std::int32_t val = 0;
    const auto res = std::from_chars(token.data(), token.data() + token.size(), val);
    if (res.ec != std::errc{} || res.ptr != token.data() + token.size() || val <= 0) {
        return std::nullopt;
    }
    return val;
}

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

template <typename Fn>
bool BindMethodPointer(const void* method_info, Fn& out) noexcept {
    if (method_info == nullptr) {
        out = nullptr;
        return false;
    }
    void* ptr = nullptr;
    std::memcpy(&ptr, method_info, sizeof(ptr));
    if (ptr == nullptr) {
        out = nullptr;
        return false;
    }
    std::memcpy(&out, &ptr, sizeof(out));
    return true;
}
#endif

}  // namespace

ZaapLaunchParams::~ZaapLaunchParams() {
    Scrub();
}

bool ZaapLaunchParams::IsValid() const noexcept {
    return port > 0 && port <= 65535 &&
        instance_id > 0 &&
        !game.empty() && game.size() <= 128u && !HasControlChars(game) &&
        !release.empty() && release.size() <= 128u && !HasControlChars(release) &&
        !hash.empty() && hash.size() <= 256u && !HasControlChars(hash);
}

void ZaapLaunchParams::Scrub() noexcept {
    port = 0;
    instance_id = 0;
    VolatileZero(game);
    VolatileZero(release);
    VolatileZero(hash);
}

std::string ZaapLaunchParams::FormatPayload() const {
    if (!IsValid()) {
        return {};
    }
    std::string out;
    out.reserve(game.size() + release.size() + hash.size() + 32u);
    out += std::to_string(port);
    out.push_back('\n');
    out += game;
    out.push_back('\n');
    out += release;
    out.push_back('\n');
    out += std::to_string(instance_id);
    out.push_back('\n');
    out += hash;
    out.push_back('\n');
    return out;
}

std::optional<ZaapLaunchParams> ZaapLaunchParams::ParsePayload(std::string_view payload) {
    if (payload.empty() || payload.size() > 1024u) {
        return std::nullopt;
    }
    std::string_view fields[5]{};
    std::size_t pos = 0u;
    for (int i = 0; i < 5; ++i) {
        const std::size_t nl = payload.find('\n', pos);
        if (nl == std::string_view::npos) {
            return std::nullopt;
        }
        std::string_view part = payload.substr(pos, nl - pos);
        if (!part.empty() && part.back() == '\r') {
            part.remove_suffix(1u);
        }
        fields[i] = part;
        pos = nl + 1u;
    }
    if (pos != payload.size()) {
        return std::nullopt;
    }

    const auto port = ParsePositiveInt32(fields[0]);
    const auto instance_id = ParsePositiveInt32(fields[3]);
    if (!port.has_value() || !instance_id.has_value()) {
        return std::nullopt;
    }

    ZaapLaunchParams out{};
    out.port = *port;
    out.game = std::string(fields[1]);
    out.release = std::string(fields[2]);
    out.instance_id = *instance_id;
    out.hash = std::string(fields[4]);
    if (!out.IsValid()) {
        out.Scrub();
        return std::nullopt;
    }
    return out;
}

bool ZaapBootstrapBindings::Complete() const noexcept {
    return object_new && object_get_class && runtime_invoke && string_new &&
        field_get_value && field_set_value && field_set_value_object && field_static_get_value &&
        gchandle_new && gchandle_get_target && gchandle_free &&
        link_class && params_class && primary_link_static_field && link_worker_field &&
        params_port_field && params_name_field && params_release_field &&
        params_instance_id_field && params_hash_field &&
        params_ctor && link_ctor &&
        params_valid && link_is_open && link_start && link_stop;
}

ZaapBootstrapBackend::ZaapBootstrapBackend(void* game_assembly_module) noexcept
    : game_assembly_module_(game_assembly_module) {}

ZaapBootstrapBackend::ZaapBootstrapBackend(ZaapBootstrapBindings bindings) noexcept
    : bindings_(bindings), resolved_(bindings.Complete()) {}

ZaapBootstrapResolveResult ZaapBootstrapBackend::ResolveSymbols() {
    ZaapBootstrapResolveResult out{};
    if (game_assembly_module_ == nullptr && bindings_.Complete()) {
        resolved_ = true;
        out.ok = true;
        out.detail = "Using pre-bound ZaapBootstrap bindings.";
        return out;
    }

    resolved_ = false;
    bindings_ = {};

    if (game_assembly_module_ == nullptr) {
        out.detail = "GameAssembly module handle is null.";
        return out;
    }

#if defined(_WIN32) && defined(_M_X64)
    auto mod = reinterpret_cast<HMODULE>(game_assembly_module_);

    void* (*domain_get)() = nullptr;
    const void** (*domain_get_assemblies)(const void*, std::size_t*) = nullptr;
    const void* (*assembly_get_image)(const void*) = nullptr;
    void* (*class_from_name)(const void*, const char*, const char*) = nullptr;
    void* (*class_get_field)(void*, const char*) = nullptr;
    const void* (*class_get_method)(void*, const char*, int) = nullptr;
    const void* (*class_get_methods)(void*, void**) = nullptr;
    const char* (*method_get_name)(const void*) = nullptr;
    std::uint32_t (*method_get_param_count)(const void*) = nullptr;
    const void* (*method_get_param)(const void*, std::uint32_t) = nullptr;
    void* (*class_from_type)(const void*) = nullptr;
    const char* (*class_get_name)(void*) = nullptr;

    if (!LoadExport(mod, "il2cpp_domain_get", domain_get) ||
        !LoadExport(mod, "il2cpp_domain_get_assemblies", domain_get_assemblies) ||
        !LoadExport(mod, "il2cpp_assembly_get_image", assembly_get_image) ||
        !LoadExport(mod, "il2cpp_class_from_name", class_from_name) ||
        !LoadExport(mod, "il2cpp_class_get_field_from_name", class_get_field) ||
        !LoadExport(mod, "il2cpp_class_get_method_from_name", class_get_method) ||
        !LoadExport(mod, "il2cpp_class_get_methods", class_get_methods) ||
        !LoadExport(mod, "il2cpp_method_get_name", method_get_name) ||
        !LoadExport(mod, "il2cpp_method_get_param_count", method_get_param_count) ||
        !LoadExport(mod, "il2cpp_method_get_param", method_get_param) ||
        !LoadExport(mod, "il2cpp_class_from_type", class_from_type) ||
        !LoadExport(mod, "il2cpp_class_get_name", class_get_name) ||
        !LoadExport(mod, "il2cpp_object_new", bindings_.object_new) ||
        !LoadExport(mod, "il2cpp_object_get_class", bindings_.object_get_class) ||
        !LoadExport(mod, "il2cpp_runtime_invoke", bindings_.runtime_invoke) ||
        !LoadExport(mod, "il2cpp_string_new", bindings_.string_new) ||
        !LoadExport(mod, "il2cpp_field_get_value", bindings_.field_get_value) ||
        !LoadExport(mod, "il2cpp_field_set_value", bindings_.field_set_value) ||
        !LoadExport(mod, "il2cpp_field_set_value_object", bindings_.field_set_value_object) ||
        !LoadExport(mod, "il2cpp_field_static_get_value", bindings_.field_static_get_value) ||
        !LoadExport(mod, "il2cpp_gchandle_new", bindings_.gchandle_new) ||
        !LoadExport(mod, "il2cpp_gchandle_get_target", bindings_.gchandle_get_target) ||
        !LoadExport(mod, "il2cpp_gchandle_free", bindings_.gchandle_free)) {
        out.detail = "Required IL2CPP exports for ZaapBootstrap are missing.";
        return out;
    }

    void* domain = domain_get();
    if (domain == nullptr) {
        out.detail = "IL2CPP domain is not initialized.";
        return out;
    }
    std::size_t assembly_count = 0u;
    const void** assemblies = domain_get_assemblies(domain, &assembly_count);
    if (assemblies == nullptr || assembly_count == 0u) {
        out.detail = "IL2CPP domain returned zero assemblies.";
        return out;
    }

    auto find_class = [&](const char* ns, const char* name) -> void* {
        for (std::size_t i = 0; i < assembly_count; ++i) {
            const void* image = assembly_get_image(assemblies[i]);
            if (image != nullptr) {
                if (void* klass = class_from_name(image, ns, name)) {
                    return klass;
                }
            }
        }
        return nullptr;
    };

    bindings_.link_class = find_class("Ankama.Launcher", "ZaapLink");
    void* launcher_conn = find_class("Ankama.Launcher", "LauncherConnection");
    if (bindings_.link_class == nullptr || launcher_conn == nullptr) {
        out.detail = "Ankama.Launcher.ZaapLink or LauncherConnection not found.";
        return out;
    }

    bindings_.primary_link_static_field = class_get_field(launcher_conn, "s_zaapLink");
    bindings_.link_worker_field = class_get_field(bindings_.link_class, "m_worker");

    void* iter = nullptr;
    while (const void* m = class_get_methods(bindings_.link_class, &iter)) {
        if (std::strcmp(method_get_name(m), ".ctor") == 0 && method_get_param_count(m) == 1u) {
            void* p0 = class_from_type(method_get_param(m, 0u));
            if (p0 != nullptr && std::strcmp(class_get_name(p0), "ZaapClientParameters") == 0) {
                bindings_.params_class = p0;
                bindings_.link_ctor = m;
                break;
            }
        }
    }
    if (bindings_.params_class == nullptr || bindings_.link_ctor == nullptr) {
        out.detail = "ZaapLink(ZaapClientParameters) constructor not found.";
        return out;
    }

    bindings_.params_ctor = class_get_method(bindings_.params_class, ".ctor", 0);
    bindings_.params_port_field = class_get_field(bindings_.params_class, "port");
    bindings_.params_name_field = class_get_field(bindings_.params_class, "name");
    bindings_.params_release_field = class_get_field(bindings_.params_class, "release");
    bindings_.params_instance_id_field = class_get_field(bindings_.params_class, "instanceId");
    bindings_.params_hash_field = class_get_field(bindings_.params_class, "hash");

    BindMethodPointer(class_get_method(bindings_.params_class, "Valid", 0), bindings_.params_valid);
    BindMethodPointer(class_get_method(bindings_.link_class, "get_opened", 0), bindings_.link_is_open);
    BindMethodPointer(class_get_method(bindings_.link_class, "Start", 0), bindings_.link_start);
    BindMethodPointer(class_get_method(bindings_.link_class, "Stop", 0), bindings_.link_stop);

    out.ok = bindings_.Complete();
    resolved_ = out.ok;
    out.detail = out.ok
        ? "Public Ankama.Launcher.ZaapLink bindings resolved."
        : "One or more ZaapLink fields or methods could not be resolved.";
    return out;
#else
    out.detail = "ZaapBootstrapBackend IL2CPP resolution is supported only on Windows x64.";
    return out;
#endif
}

std::optional<SecondaryZaapLink> ZaapBootstrapBackend::OpenSecondaryLink(
    const ZaapLaunchParams& params,
    std::string* failure_detail) const {
    auto fail = [&](const char* reason, SecondaryZaapLink& partial) -> std::optional<SecondaryZaapLink> {
        if (failure_detail != nullptr) {
            *failure_detail = reason;
        }
        CloseSecondaryLink(partial);
        return std::nullopt;
    };

    SecondaryZaapLink out{};
    if (!resolved_ || !bindings_.Complete()) {
        return fail("zaap_bindings_incomplete", out);
    }
    if (!params.IsValid()) {
        return fail("zaap_params_invalid", out);
    }

    void* managed_params = bindings_.object_new(bindings_.params_class);
    if (managed_params == nullptr) {
        return fail("zaap_params_alloc_failed", out);
    }
    const std::uintptr_t params_gc = bindings_.gchandle_new(managed_params, false);
    if (params_gc == 0u) {
        return fail("zaap_params_root_failed", out);
    }

    struct ScopedGc {
        std::uintptr_t h = 0u;
        void (*free_fn)(std::uintptr_t) = nullptr;
        ~ScopedGc() {
            if (h != 0u && free_fn != nullptr) {
                free_fn(h);
            }
        }
    } params_guard{params_gc, bindings_.gchandle_free};

    void* exc = nullptr;
    bindings_.runtime_invoke(bindings_.params_ctor, managed_params, nullptr, &exc);
    if (exc != nullptr) {
        return fail("zaap_params_ctor_exception", out);
    }

    std::int32_t port_val = params.port;
    std::int32_t instance_val = params.instance_id;
    void* game_str = bindings_.string_new(params.game.c_str());
    void* rel_str = bindings_.string_new(params.release.c_str());
    void* hash_str = bindings_.string_new(params.hash.c_str());
    if (game_str == nullptr || rel_str == nullptr || hash_str == nullptr) {
        return fail("zaap_string_alloc_failed", out);
    }

    bindings_.field_set_value(managed_params, bindings_.params_port_field, &port_val);
    bindings_.field_set_value_object(managed_params, bindings_.params_name_field, game_str);
    bindings_.field_set_value_object(managed_params, bindings_.params_release_field, rel_str);
    bindings_.field_set_value(managed_params, bindings_.params_instance_id_field, &instance_val);
    bindings_.field_set_value_object(managed_params, bindings_.params_hash_field, hash_str);

    if (!bindings_.params_valid(managed_params, nullptr)) {
        return fail("zaap_params_rejected_by_client", out);
    }

    void* link = bindings_.object_new(bindings_.link_class);
    if (link == nullptr) {
        return fail("zaap_link_alloc_failed", out);
    }
    out.link_gchandle = bindings_.gchandle_new(link, false);
    if (out.link_gchandle == 0u) {
        return fail("zaap_link_root_failed", out);
    }

    void* ctor_args[1] = {managed_params};
    exc = nullptr;
    bindings_.runtime_invoke(bindings_.link_ctor, link, ctor_args, &exc);
    if (exc != nullptr) {
        return fail("zaap_link_ctor_exception", out);
    }

    out.start_task = {};
    bindings_.link_start(&out.start_task, link, nullptr);
    if (out.start_task.source != nullptr) {
        out.task_gchandle = bindings_.gchandle_new(out.start_task.source, false);
        if (out.task_gchandle == 0u) {
            return fail("zaap_task_root_failed", out);
        }
    }
    return out;
}

bool ZaapBootstrapBackend::PollLinkOpened(SecondaryZaapLink& handle) const noexcept {
    if (!resolved_ || !bindings_.Complete() || handle.link_gchandle == 0u) {
        return false;
    }
    void* link = bindings_.gchandle_get_target(handle.link_gchandle);
    if (link == nullptr || bindings_.object_get_class(link) != bindings_.link_class) {
        return false;
    }
    if (!bindings_.link_is_open(link, nullptr)) {
        return false;
    }

    void* primary_link = nullptr;
    bindings_.field_static_get_value(bindings_.primary_link_static_field, &primary_link);
    void* primary_worker = nullptr;
    void* secondary_worker = nullptr;
    if (primary_link != nullptr) {
        bindings_.field_get_value(primary_link, bindings_.link_worker_field, &primary_worker);
    }
    bindings_.field_get_value(link, bindings_.link_worker_field, &secondary_worker);

    handle.opened = true;
    handle.distinct_from_primary =
        (link != primary_link) && (secondary_worker != nullptr) && (secondary_worker != primary_worker);
    return handle.opened && handle.distinct_from_primary;
}

bool ZaapBootstrapBackend::CloseSecondaryLink(SecondaryZaapLink& handle) const noexcept {
    if (!handle.IsAllocated()) {
        return true;
    }
    if (!resolved_ || !bindings_.gchandle_get_target || !bindings_.gchandle_free) {
        return false;
    }

    if (handle.link_gchandle != 0u) {
        void* link = bindings_.gchandle_get_target(handle.link_gchandle);
        if (link != nullptr && bindings_.object_get_class &&
            bindings_.object_get_class(link) == bindings_.link_class &&
            bindings_.link_stop != nullptr) {
            bindings_.link_stop(link, nullptr);
        }
        bindings_.gchandle_free(handle.link_gchandle);
        handle.link_gchandle = 0u;
    }
    if (handle.task_gchandle != 0u) {
        bindings_.gchandle_free(handle.task_gchandle);
        handle.task_gchandle = 0u;
    }
    handle.start_task = {};
    handle.opened = false;
    handle.distinct_from_primary = false;
    return true;
}

}  // namespace single_window::adapters::sessions::dofus
