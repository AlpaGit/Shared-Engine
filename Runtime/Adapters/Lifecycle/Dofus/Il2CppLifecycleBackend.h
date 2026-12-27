#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "Runtime/Adapters/Lifecycle/Dofus/HostBoundary.h"
#include "Runtime/Adapters/Lifecycle/Dofus/InlineDetour.h"
#include "Runtime/Core/Diagnostics/CapabilityContract.h"

namespace single_window::adapters::lifecycle::dofus {

// Concrete symbol names supplied by Bootstrap from the startup-validated catalog.
// Keeps Lifecycle/Dofus decoupled from Adapters/Compatibility/Dofus and free of
// hardcoded client symbol literals.
struct LifecycleTargetSymbols {
    std::string compositor_base_namespace{};
    std::string compositor_base_type{};
    std::string compositor_update_method{};

    std::string game_compositor_namespace{};
    std::string game_compositor_type{};
    std::string game_compositor_quit_method{};

    std::string time_namespace{};
    std::string time_type{};
    std::string time_frame_count_method{};

    std::string sync_context_namespace{};
    std::string sync_context_type{};
    std::string sync_context_get_current_method{};

    std::string unity_sync_context_namespace{};
    std::string unity_sync_context_type{};
    std::string unity_sync_context_main_thread_id_method{};

    std::string thread_namespace{};
    std::string thread_type{};
    std::string thread_get_current_method{};
    std::string thread_managed_id_method{};
};

// Public Unity/.NET main-thread verification bindings resolved dynamically via IL2CPP.
// Confirms independently that the current thread's SynchronizationContext is Unity's
// UnitySynchronizationContext and its MainThreadId matches Thread.CurrentThread.ManagedThreadId.
struct MainThreadCheckBindings {
    void* (*object_get_class)(void*) = nullptr;
    bool (*is_assignable_from)(void*, void*) = nullptr;
    void* unity_sync_context_class = nullptr;
    const void* sync_context_get_current_method = nullptr;
    void* (*sync_context_get_current_fn)(const void*) = nullptr;
    const void* unity_sync_context_main_thread_id_method = nullptr;
    std::int32_t (*unity_sync_context_main_thread_id_fn)(void*, const void*) = nullptr;
    const void* thread_get_current_method = nullptr;
    void* (*thread_get_current_fn)(const void*) = nullptr;
    const void* thread_managed_id_method = nullptr;
    std::int32_t (*thread_managed_id_fn)(void*, const void*) = nullptr;

    bool Complete() const noexcept;
    bool VerifyCurrentThread() const noexcept;
};

struct LifecycleBackendResolveResult {
    bool ok = false;
    std::uint32_t resolved_capabilities_mask = 0;
    std::string detail{};
};

// Concrete Windows x64 IL2CPP backend for Dofus lifecycle hooks.
// Resolves classes and methods exclusively via GameAssembly.dll exported IL2CPP
// C APIs (zero UnityPlayer.dll internals, zero hardcoded RVAs, zero on-disk patching).
class Il2CppLifecycleBackend {
public:
    using CompositorPassSink = std::function<void(
        void* compositor_instance,
        bool is_game_compositor,
        bool main_thread_confirmed,
        core::diagnostics::MainThreadProofSource proof_source,
        const core::diagnostics::FrameObservationInput&)>;
    using ClientQuitSink = std::function<void()>;
    using ClientQuitOriginalFilter = std::function<bool(void* compositor_instance)>;

    // Optional provider-agnostic RAII scope callbacks invoked around the original
    // Compositor.Update call so a host can isolate per-compositor context without
    // double-detouring Update or coupling Lifecycle to Sessions.
    struct CompositorUpdateContextHooks {
        std::uintptr_t (*enter)(void* compositor_instance, void* user_data) = nullptr;
        void (*leave)(std::uintptr_t token, void* user_data) = nullptr;
        void* user_data = nullptr;
    };

    Il2CppLifecycleBackend(
        void* game_assembly_module,
        LifecycleTargetSymbols targets,
        CompositorPassSink on_compositor_pass,
        ClientQuitSink on_client_quit,
        ClientQuitSink on_client_post_quit = {});
    ~Il2CppLifecycleBackend();

    Il2CppLifecycleBackend(const Il2CppLifecycleBackend&) = delete;
    Il2CppLifecycleBackend& operator=(const Il2CppLifecycleBackend&) = delete;

    // Resolves IL2CPP exports, target classes, method pointers, and validates safe prologues.
    LifecycleBackendResolveResult ResolveSymbols();

    bool InstallHooks();
    void UninstallHooks();

    bool IsResolved() const noexcept { return resolved_; }
    bool AreHooksInstalled() const noexcept { return hooks_installed_; }
    std::uint32_t ResolvedCapabilitiesMask() const noexcept { return resolved_capabilities_mask_; }

    // Requests a normal Unity shutdown via public UnityEngine.Application.Quit on the main thread.
    bool RequestApplicationQuit(std::int32_t exit_code = 0) const noexcept;

    void SetUpdateContextHooks(CompositorUpdateContextHooks hooks) noexcept {
        update_context_hooks_ = hooks;
    }

    void SetPostClientQuitSink(ClientQuitSink on_client_post_quit) noexcept {
        on_client_post_quit_ = std::move(on_client_post_quit);
    }

    // Optional predicate deciding whether the given GameCompositor instance should run
    // its original OnApplicationQuit and trigger on_client_post_quit_. Secondary
    // compositors already saved and torn down during on_client_quit_ return false so
    // session option-save guards remain armed until the primary/neutral compositor quits.
    void SetClientQuitOriginalFilter(ClientQuitOriginalFilter filter) noexcept {
        should_run_original_quit_ = std::move(filter);
    }

    // Builds the DofusLifecycleHooks callback pair consumed by HostBoundary.
    DofusLifecycleHooks BuildHooks();

    // Invoked by the x64 trampoline stubs (internal bridge).
    void HandleNativeCompositorUpdate(void* self, void* method_info);
    void HandleNativeApplicationQuit(void* self, void* method_info);

private:
    struct Il2CppApi;

    void* game_assembly_module_ = nullptr;
    LifecycleTargetSymbols targets_{};
    CompositorPassSink on_compositor_pass_{};
    ClientQuitSink on_client_quit_{};
    ClientQuitSink on_client_post_quit_{};
    ClientQuitOriginalFilter should_run_original_quit_{};
    CompositorUpdateContextHooks update_context_hooks_{};

    void* (*domain_get_)() = nullptr;
    const void** (*domain_get_assemblies_)(const void* domain, std::size_t* size) = nullptr;
    const void* (*assembly_get_image_)(const void* assembly) = nullptr;
    void* (*class_from_name_)(const void* image, const char* namespaze, const char* name) = nullptr;
    const void* (*class_get_method_from_name_)(void* klass, const char* name, int args_count) = nullptr;
    void* (*object_get_class_)(void* obj) = nullptr;
    bool (*class_is_assignable_from_)(void* klass, void* oklass) = nullptr;
    void* (*thread_current_)() = nullptr;

    void* compositor_base_class_ = nullptr;
    void* game_compositor_class_ = nullptr;
    void* compositor_update_fn_ = nullptr;
    void* game_compositor_quit_fn_ = nullptr;
    const void* time_frame_count_method_ = nullptr;
    std::int32_t (*time_frame_count_fn_)(const void* method_info) = nullptr;
    const void* app_quit_1_method_ = nullptr;
    void (*app_quit_1_fn_)(std::int32_t exit_code, const void* method_info) = nullptr;
    const void* app_quit_0_method_ = nullptr;
    void (*app_quit_0_fn_)(const void* method_info) = nullptr;
    MainThreadCheckBindings main_thread_check_{};
    std::optional<std::uint32_t> verified_os_thread_id_{};

    InlineDetour update_detour_{};
    InlineDetour quit_detour_{};

    bool resolved_ = false;
    bool hooks_installed_ = false;
    std::uint32_t resolved_capabilities_mask_ = 0u;
    std::uint64_t qpc_frequency_hz_ = 0u;
    std::uint64_t pass_counter_ = 0u;
    std::optional<std::uint32_t> cached_process_count_{};
    std::optional<std::uint32_t> cached_visible_windows_{};
    std::optional<std::uint32_t> cached_hidden_windows_{};
    std::atomic<bool> shutting_down_{false};
};

}  // namespace single_window::adapters::lifecycle::dofus
