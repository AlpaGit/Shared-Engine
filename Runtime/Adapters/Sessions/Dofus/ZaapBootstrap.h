#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace single_window::adapters::sessions::dofus {

// Launch credentials forwarded from Ankama Launcher (ZAAP_* environment variables)
// when attaching a secondary account into the single-window Unity host.
struct ZaapLaunchParams {
    std::int32_t port = 0;
    std::string game{};
    std::string release{};
    std::int32_t instance_id = 0;
    std::string hash{};

    ~ZaapLaunchParams();
    ZaapLaunchParams() = default;
    ZaapLaunchParams(const ZaapLaunchParams&) = default;
    ZaapLaunchParams& operator=(const ZaapLaunchParams&) = default;
    ZaapLaunchParams(ZaapLaunchParams&&) noexcept = default;
    ZaapLaunchParams& operator=(ZaapLaunchParams&&) noexcept = default;

    bool IsValid() const noexcept;
    void Scrub() noexcept;

    // Wire format: 5 newline-separated fields (port, game, release, instance_id, hash).
    std::string FormatPayload() const;
    static std::optional<ZaapLaunchParams> ParsePayload(std::string_view payload);
};

// UniTask return buffer layout on x64 IL2CPP (Cysharp.Threading.Tasks.UniTask).
struct ZaapUniTaskBuffer {
    void* source = nullptr;
    std::int16_t token = 0;
};
static_assert(sizeof(ZaapUniTaskBuffer) == 16u);

// Owns a secondary ZaapLink rooted via 64-bit IL2CPP GC handles (Unity 6000.3 x64).
struct SecondaryZaapLink {
    std::uintptr_t link_gchandle = 0u;
    std::uintptr_t task_gchandle = 0u;
    ZaapUniTaskBuffer start_task{};
    bool opened = false;
    bool distinct_from_primary = false;

    bool IsAllocated() const noexcept {
        return link_gchandle != 0u || task_gchandle != 0u;
    }
};

struct ZaapBootstrapResolveResult {
    bool ok = false;
    std::string detail{};
};

// Public Ankama.Launcher IL2CPP binding table (populated from GameAssembly.dll or fakes).
struct ZaapBootstrapBindings {
    void* (*object_new)(void* klass) = nullptr;
    void* (*object_get_class)(void* obj) = nullptr;
    void* (*runtime_invoke)(const void* method, void* obj, void** params, void** exc) = nullptr;
    void* (*string_new)(const char* utf8) = nullptr;
    void (*field_get_value)(void* obj, void* field, void* out_val) = nullptr;
    void (*field_set_value)(void* obj, void* field, void* val) = nullptr;
    void (*field_set_value_object)(void* obj, void* field, void* val) = nullptr;
    void (*field_static_get_value)(void* field, void* out_val) = nullptr;
    std::uintptr_t (*gchandle_new)(void* obj, bool pinned) = nullptr;
    void* (*gchandle_get_target)(std::uintptr_t handle) = nullptr;
    void (*gchandle_free)(std::uintptr_t handle) = nullptr;

    void* link_class = nullptr;
    void* params_class = nullptr;
    void* primary_link_static_field = nullptr;
    void* link_worker_field = nullptr;

    void* params_port_field = nullptr;
    void* params_name_field = nullptr;
    void* params_release_field = nullptr;
    void* params_instance_id_field = nullptr;
    void* params_hash_field = nullptr;

    const void* params_ctor = nullptr;
    const void* link_ctor = nullptr;

    bool (*params_valid)(void* params, const void* method) = nullptr;
    bool (*link_is_open)(void* link, const void* method) = nullptr;
    void* (*link_start)(ZaapUniTaskBuffer* out_task, void* link, const void* method) = nullptr;
    void (*link_stop)(void* link, const void* method) = nullptr;

    bool Complete() const noexcept;
};

// Opens, monitors, and closes secondary Ankama.Launcher.ZaapLink instances on the
// Unity main thread without modifying LauncherConnection.s_zaapLink.
class ZaapBootstrapBackend {
public:
    explicit ZaapBootstrapBackend(void* game_assembly_module = nullptr) noexcept;
    explicit ZaapBootstrapBackend(ZaapBootstrapBindings bindings) noexcept;

    ZaapBootstrapBackend(const ZaapBootstrapBackend&) = delete;
    ZaapBootstrapBackend& operator=(const ZaapBootstrapBackend&) = delete;

    ZaapBootstrapResolveResult ResolveSymbols();
    bool IsResolved() const noexcept { return resolved_; }

    // Must be called on the Unity main thread.
    std::optional<SecondaryZaapLink> OpenSecondaryLink(
        const ZaapLaunchParams& params,
        std::string* failure_detail = nullptr) const;

    // Checks whether the secondary ZaapLink is open and distinct from the primary link.
    bool PollLinkOpened(SecondaryZaapLink& handle) const noexcept;

    // Stops the ZaapLink and frees all 64-bit GC handles. Idempotent.
    bool CloseSecondaryLink(SecondaryZaapLink& handle) const noexcept;

private:
    void* game_assembly_module_ = nullptr;
    ZaapBootstrapBindings bindings_{};
    bool resolved_ = false;
};

}  // namespace single_window::adapters::sessions::dofus
