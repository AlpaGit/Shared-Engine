#include "Runtime/Adapters/Lifecycle/Dofus/Il2CppRuntimeBridge.h"

#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace single_window::adapters::lifecycle::dofus {

namespace {

template <typename Fn>
void ResolveExport(void* module_handle, const char* export_name, Fn& out) noexcept {
    out = nullptr;
#ifdef _WIN32
    if (module_handle == nullptr || export_name == nullptr) {
        return;
    }
    if (FARPROC p = GetProcAddress(static_cast<HMODULE>(module_handle), export_name)) {
        std::memcpy(&out, &p, sizeof(out));
    }
#else
    (void)module_handle;
    (void)export_name;
#endif
}

}  // namespace

void Il2CppGcProbe::Bind(void* game_assembly_module) noexcept {
    ResolveExport(game_assembly_module, "il2cpp_gc_is_incremental", is_incremental_);
    ResolveExport(game_assembly_module, "il2cpp_gc_has_strict_wbarriers", has_strict_wbarriers_);
    ResolveExport(game_assembly_module, "il2cpp_gc_get_heap_size", get_heap_size_);
    ResolveExport(game_assembly_module, "il2cpp_gc_get_used_size", get_used_size_);
    ResolveExport(game_assembly_module, "il2cpp_gc_get_max_time_slice_ns", get_max_time_slice_ns_);
}

Il2CppGcSnapshot Il2CppGcProbe::Sample() const noexcept {
    Il2CppGcSnapshot snap{};
    if (is_incremental_ != nullptr) snap.incremental = is_incremental_() ? 1 : 0;
    if (has_strict_wbarriers_ != nullptr) snap.strict_wbarriers = has_strict_wbarriers_() ? 1 : 0;
    if (get_max_time_slice_ns_ != nullptr) snap.max_time_slice_ns = get_max_time_slice_ns_();
    if (get_heap_size_ != nullptr) snap.heap_bytes = get_heap_size_();
    if (get_used_size_ != nullptr) snap.used_bytes = get_used_size_();
    return snap;
}

std::int64_t Il2CppGcProbe::HeapBytes() const noexcept {
    return get_heap_size_ != nullptr ? get_heap_size_() : 0;
}

std::int64_t Il2CppGcProbe::UsedBytes() const noexcept {
    return get_used_size_ != nullptr ? get_used_size_() : 0;
}

UnityProfilerMemoryProbe::~UnityProfilerMemoryProbe() {
    Release();
}

std::uint64_t UnityProfilerMemoryProbe::OpenCounter(std::uint16_t category, const char* name) noexcept {
    if (!get_by_name_fn_ || !create_fn_ || !get_valid_fn_ || !name) {
        return 0u;
    }
    const std::int32_t len = static_cast<std::int32_t>(std::strlen(name));
    if (len <= 0) {
        return 0u;
    }
    const std::uint64_t stat_handle = get_by_name_fn_(category, name, len, nullptr);
    if (stat_handle == 0u || stat_handle == ~0ull) {
        return 0u;
    }
    // ProfilerRecorderOptions.Default (24) does NOT include StartImmediately (1).
    // Pass Default | StartImmediately (25) and explicitly Start so counters sample live values.
    constexpr std::int32_t kRecorderStartAndDefault = 25;
    constexpr std::int32_t kControlStart = 0;
    constexpr std::int32_t kControlRelease = 4;
    const std::uint64_t rec = create_fn_(stat_handle, 1, kRecorderStartAndDefault, nullptr);
    if (rec == 0u) {
        return 0u;
    }
    if (!get_valid_fn_(rec, nullptr)) {
        if (control_fn_ != nullptr) {
            control_fn_(rec, kControlRelease, nullptr);
        }
        return 0u;
    }
    if (control_fn_ != nullptr) {
        control_fn_(rec, kControlStart, nullptr);
    }
    return rec;
}

std::int64_t UnityProfilerMemoryProbe::ReadCounter(std::uint64_t recorder) const noexcept {
    if (recorder == 0u || !get_valid_fn_ || !get_last_value_fn_) {
        return -1;
    }
    if (!get_valid_fn_(recorder, nullptr)) {
        return -1;
    }
    return get_last_value_fn_(recorder, nullptr);
}

bool UnityProfilerMemoryProbe::Bind(void* game_assembly_module) noexcept {
    Release();
#if defined(_WIN32) && defined(_M_X64)
    if (game_assembly_module == nullptr) {
        return false;
    }
    void* (*domain_get)() = nullptr;
    const void** (*domain_get_assemblies)(const void*, std::size_t*) = nullptr;
    const void* (*assembly_get_image)(const void*) = nullptr;
    void* (*class_from_name)(const void*, const char*, const char*) = nullptr;
    const void* (*class_get_method)(void*, const char*, int) = nullptr;

    ResolveExport(game_assembly_module, "il2cpp_domain_get", domain_get);
    ResolveExport(game_assembly_module, "il2cpp_domain_get_assemblies", domain_get_assemblies);
    ResolveExport(game_assembly_module, "il2cpp_assembly_get_image", assembly_get_image);
    ResolveExport(game_assembly_module, "il2cpp_class_from_name", class_from_name);
    ResolveExport(game_assembly_module, "il2cpp_class_get_method_from_name", class_get_method);
    if (!domain_get || !domain_get_assemblies || !assembly_get_image || !class_from_name || !class_get_method) {
        return false;
    }
    void* domain = domain_get();
    std::size_t asm_count = 0u;
    const void** asms = domain ? domain_get_assemblies(domain, &asm_count) : nullptr;
    if (!asms || asm_count == 0u) {
        return false;
    }
    auto find_class = [&](const char* ns, const char* name) -> void* {
        for (std::size_t i = 0u; i < asm_count; ++i) {
            const void* img = assembly_get_image(asms[i]);
            if (img != nullptr) {
                if (void* cls = class_from_name(img, ns, name)) {
                    return cls;
                }
            }
        }
        return nullptr;
    };
    auto load_method_ptr = [](const void* mi, auto& out_fn) -> bool {
        out_fn = nullptr;
        if (mi == nullptr) return false;
        void* raw = nullptr;
        std::memcpy(&raw, mi, sizeof(raw));
        if (raw == nullptr) return false;
        std::memcpy(&out_fn, &raw, sizeof(out_fn));
        return true;
    };

    void* handle_cls = find_class("Unity.Profiling.LowLevel.Unsafe", "ProfilerRecorderHandle");
    void* rec_cls = find_class("Unity.Profiling", "ProfilerRecorder");
    if (!handle_cls || !rec_cls) {
        return false;
    }
    if (!load_method_ptr(class_get_method(handle_cls, "GetByName__Unmanaged", 3), get_by_name_fn_) ||
        !load_method_ptr(class_get_method(rec_cls, "Create", 3), create_fn_) ||
        !load_method_ptr(class_get_method(rec_cls, "GetValid", 1), get_valid_fn_) ||
        !load_method_ptr(class_get_method(rec_cls, "GetLastValue", 1), get_last_value_fn_) ||
        !load_method_ptr(class_get_method(rec_cls, "Control", 2), control_fn_)) {
        Release();
        return false;
    }

    // Discover Unity's built-in Memory ProfilerCategory id dynamically without hardcoding category indices.
    constexpr const char kProbeName[] = "Total Used Memory";
    std::uint16_t mem_cat = 0xFFFFu;
    for (std::uint16_t cat = 0u; cat < 64u; ++cat) {
        const std::uint64_t h = get_by_name_fn_(
            cat, kProbeName, static_cast<std::int32_t>(sizeof(kProbeName) - 1u), nullptr);
        if (h != 0u && h != ~0ull) {
            mem_cat = cat;
            break;
        }
    }
    if (mem_cat == 0xFFFFu) {
        Release();
        return false;
    }

    rec_total_used_ = OpenCounter(mem_cat, "Total Used Memory");
    rec_total_reserved_ = OpenCounter(mem_cat, "Total Reserved Memory");
    rec_system_used_ = OpenCounter(mem_cat, "System Used Memory");
    rec_gfx_used_ = OpenCounter(mem_cat, "Gfx Used Memory");
    rec_texture_mem_ = OpenCounter(mem_cat, "Texture Memory");
    rec_texture_count_ = OpenCounter(mem_cat, "Texture Count");
    rec_mesh_mem_ = OpenCounter(mem_cat, "Mesh Memory");
    rec_audio_used_ = OpenCounter(mem_cat, "Audio Used Memory");
    rec_object_count_ = OpenCounter(mem_cat, "Object Count");
    bound_ = (rec_total_used_ != 0u || rec_total_reserved_ != 0u || rec_system_used_ != 0u ||
              rec_gfx_used_ != 0u || rec_texture_mem_ != 0u || rec_audio_used_ != 0u ||
              rec_object_count_ != 0u);
    return bound_;
#else
    (void)game_assembly_module;
    return false;
#endif
}

void UnityProfilerMemoryProbe::Release() noexcept {
    constexpr std::int32_t kControlRelease = 4;
    auto release_one = [&](std::uint64_t& rec) noexcept {
        if (rec != 0u && control_fn_ != nullptr) {
            control_fn_(rec, kControlRelease, nullptr);
        }
        rec = 0u;
    };
    release_one(rec_total_used_);
    release_one(rec_total_reserved_);
    release_one(rec_system_used_);
    release_one(rec_gfx_used_);
    release_one(rec_texture_mem_);
    release_one(rec_texture_count_);
    release_one(rec_mesh_mem_);
    release_one(rec_audio_used_);
    release_one(rec_object_count_);
    get_by_name_fn_ = nullptr;
    create_fn_ = nullptr;
    get_valid_fn_ = nullptr;
    get_last_value_fn_ = nullptr;
    control_fn_ = nullptr;
    bound_ = false;
}

UnityNativeMemorySnapshot UnityProfilerMemoryProbe::Sample() const noexcept {
    UnityNativeMemorySnapshot snap{};
    if (!bound_) {
        return snap;
    }
    snap.available = true;
    snap.total_used_bytes = ReadCounter(rec_total_used_);
    snap.total_reserved_bytes = ReadCounter(rec_total_reserved_);
    snap.system_used_bytes = ReadCounter(rec_system_used_);
    snap.gfx_used_bytes = ReadCounter(rec_gfx_used_);
    snap.texture_bytes = ReadCounter(rec_texture_mem_);
    snap.texture_count = ReadCounter(rec_texture_count_);
    snap.mesh_bytes = ReadCounter(rec_mesh_mem_);
    snap.audio_used_bytes = ReadCounter(rec_audio_used_);
    snap.object_count = ReadCounter(rec_object_count_);
    return snap;
}

void* ResolveIl2CppInitEntryPoint(void* game_assembly_module) noexcept {
#ifdef _WIN32
    if (game_assembly_module == nullptr) {
        return nullptr;
    }
    FARPROC p = GetProcAddress(static_cast<HMODULE>(game_assembly_module), "il2cpp_init");
    void* out = nullptr;
    if (p != nullptr) {
        std::memcpy(&out, &p, sizeof(out));
    }
    return out;
#else
    (void)game_assembly_module;
    return nullptr;
#endif
}

bool ApplyIl2CppManagedCommandLineUtf16(
    void* game_assembly_module,
    int argc,
    const wchar_t* const* argv,
    const char* base_directory) noexcept {
    if (game_assembly_module == nullptr || argc <= 0 || argv == nullptr || base_directory == nullptr) {
        return false;
    }
    using Setter = void (*)(int, const wchar_t* const*, const char*);
    Setter setter = nullptr;
    ResolveExport(game_assembly_module, "il2cpp_set_commandline_arguments_utf16", setter);
    if (setter == nullptr) {
        return false;
    }
    setter(argc, argv, base_directory);
    return true;
}

Il2CppInitHook::~Il2CppInitHook() {
    UninstallDetour();
    UnloadPreloadedModule();
}

bool Il2CppInitHook::PreloadAndInstall(
    const std::filesystem::path& client_root,
    InitCallback callback) noexcept {
#ifdef _WIN32
    if (installed_) {
        return true;
    }
    if (callback == nullptr || client_root.empty()) {
        return false;
    }
    const auto ga_path = client_root / L"GameAssembly.dll";
    HMODULE ga = LoadLibraryExW(ga_path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (ga == nullptr) {
        return false;
    }
    void* target = ResolveIl2CppInitEntryPoint(reinterpret_cast<void*>(ga));
    if (target == nullptr) {
        FreeLibrary(ga);
        return false;
    }
    if (detour_.Install(target, reinterpret_cast<void*>(callback)) != DetourStatus::Installed ||
        detour_.Trampoline() == nullptr) {
        FreeLibrary(ga);
        return false;
    }
    void* tramp = detour_.Trampoline();
    std::memcpy(&orig_init_, &tramp, sizeof(orig_init_));
    game_assembly_ = reinterpret_cast<void*>(ga);
    preloaded_module_ = reinterpret_cast<void*>(ga);
    installed_ = true;
    return true;
#else
    (void)client_root;
    (void)callback;
    return false;
#endif
}

void Il2CppInitHook::UninstallDetour() noexcept {
    if (installed_) {
        detour_.Uninstall();
        orig_init_ = nullptr;
        installed_ = false;
    }
}

void Il2CppInitHook::UnloadPreloadedModule() noexcept {
    UninstallDetour();
#ifdef _WIN32
    if (preloaded_module_ != nullptr) {
        HMODULE mod = reinterpret_cast<HMODULE>(preloaded_module_);
        preloaded_module_ = nullptr;
        game_assembly_ = nullptr;
        FreeLibrary(mod);
    }
#else
    preloaded_module_ = nullptr;
    game_assembly_ = nullptr;
#endif
}

int Il2CppInitHook::InvokeOriginal(const char* domain_name) const noexcept {
    return orig_init_ != nullptr ? orig_init_(domain_name) : 0;
}

}  // namespace single_window::adapters::lifecycle::dofus
