#include "Runtime/Adapters/Presentation/Unity/UnityViewProjection.h"

#include <atomic>

namespace single_window::adapters::presentation::unity {

namespace {

std::atomic<UnityViewProjectionBackend*> g_active_render_observer{nullptr};

// Invoked by Unity's RenderPipelineManager.beginCameraRendering C# event before URP runs
// AddRenderPasses for this camera.
void OnBeginCameraRenderingDelegate(
    void* /*method_code*/,
    void* /*render_context_ptr*/,
    void* camera,
    const void* /*method_info*/) noexcept {
    if (auto* backend = g_active_render_observer.load(std::memory_order_acquire)) {
        backend->HandleBeginCameraRenderingEvent(camera);
    }
}

// Invoked by Unity's RenderPipelineManager.endCameraRendering C# event (both single-subscriber
// and MulticastDelegate dispatch pass (method_code, &context, camera, method)).
void OnEndCameraRenderingDelegate(
    void* /*method_code*/,
    void* /*render_context_ptr*/,
    void* camera,
    const void* /*method_info*/) noexcept {
    if (auto* backend = g_active_render_observer.load(std::memory_order_acquire)) {
        backend->HandleEndCameraRenderingEvent(camera);
    }
}

bool SubscribeCameraRenderingDelegate(
    const UnityViewProjectionBindings& bindings,
    const void* signature_mi,
    const void* add_mi,
    void* callback_ptr,
    std::uintptr_t& out_handle) noexcept {
    out_handle = 0u;
    if (!signature_mi || !add_mi || !callback_ptr) {
        return false;
    }
    // Construct a real Action<ScriptableRenderContext, Camera> via its normal .ctor so IL2CPP
    // initializes MulticastDelegate dispatch (extra_arg / method_code) without patching any code.
    void* delegate_obj = bindings.object_new(bindings.rpm_end_camera_delegate_class);
    if (delegate_obj == nullptr) {
        return false;
    }

    const void* signature_token = signature_mi;
    void* ctor_params[2] = {nullptr, const_cast<void**>(&signature_token)};
    void* exc = nullptr;
    bindings.runtime_invoke(bindings.rpm_end_camera_delegate_ctor_mi, delegate_obj, ctor_params, &exc);
    if (exc != nullptr) {
        return false;
    }

    bindings.field_set_value(delegate_obj, bindings.delegate_invoke_impl_field, &callback_ptr);
    void* readback_ptr = nullptr;
    bindings.field_get_value(delegate_obj, bindings.delegate_invoke_impl_field, &readback_ptr);
    if (readback_ptr != callback_ptr) {
        return false;
    }

    const std::uintptr_t handle = bindings.gchandle_new(delegate_obj, false);
    if (handle == 0u) {
        return false;
    }

    void* add_params[1] = {delegate_obj};
    exc = nullptr;
    bindings.runtime_invoke(add_mi, nullptr, add_params, &exc);
    if (exc != nullptr) {
        bindings.gchandle_free(handle);
        return false;
    }

    out_handle = handle;
    return true;
}

void UnsubscribeCameraRenderingDelegate(
    const UnityViewProjectionBindings& bindings,
    const void* remove_mi,
    std::uintptr_t& handle) noexcept {
    if (handle == 0u) {
        return;
    }
    if (bindings.gchandle_get_target && bindings.runtime_invoke && remove_mi) {
        if (void* delegate_obj = bindings.gchandle_get_target(handle)) {
            void* remove_params[1] = {delegate_obj};
            void* exc = nullptr;
            bindings.runtime_invoke(remove_mi, nullptr, remove_params, &exc);
        }
    }
    if (bindings.gchandle_free) {
        bindings.gchandle_free(handle);
    }
    handle = 0u;
}

}  // namespace

bool UnityViewProjectionBackend::EnableRunInBackground() const noexcept {
    if (!resolved_ || bindings_.app_set_run_in_background == nullptr) {
        return false;
    }
    bindings_.app_set_run_in_background(true);
    return true;
}

void UnityViewProjectionBackend::SetBeginCameraRenderingCallback(
    BeginCameraRenderingCallback callback, void* user_data) noexcept {
    begin_camera_callback_ = callback;
    begin_camera_user_data_ = callback != nullptr ? user_data : nullptr;
}

void UnityViewProjectionBackend::HandleBeginCameraRenderingEvent(void* camera) noexcept {
    if (camera != nullptr && begin_camera_callback_ != nullptr) {
        begin_camera_callback_(camera, begin_camera_user_data_);
    }
}

void UnityViewProjectionBackend::HandleEndCameraRenderingEvent(void* camera) noexcept {
    if (camera != nullptr) {
        RecordCameraRendered(camera, observed_frame_token_);
    }
}

bool UnityViewProjectionBackend::InstallRenderObserver() noexcept {
    if (render_observer_active_) {
        return true;
    }
    if (!resolved_ || !bindings_.object_new || !bindings_.runtime_invoke ||
        !bindings_.gchandle_new || !bindings_.gchandle_free ||
        !bindings_.field_get_value || !bindings_.field_set_value ||
        !bindings_.rpm_add_end_camera_mi || !bindings_.rpm_remove_end_camera_mi ||
        !bindings_.rpm_end_camera_signature_mi || !bindings_.rpm_end_camera_delegate_class ||
        !bindings_.rpm_end_camera_delegate_ctor_mi || !bindings_.delegate_invoke_impl_field) {
        return false;
    }

    UnityViewProjectionBackend* expected = nullptr;
    if (!g_active_render_observer.compare_exchange_strong(expected, this, std::memory_order_acq_rel)) {
        return false;
    }

    std::uintptr_t end_handle = 0u;
    if (!SubscribeCameraRenderingDelegate(
            bindings_,
            bindings_.rpm_end_camera_signature_mi,
            bindings_.rpm_add_end_camera_mi,
            reinterpret_cast<void*>(&OnEndCameraRenderingDelegate),
            end_handle)) {
        g_active_render_observer.store(nullptr, std::memory_order_release);
        return false;
    }

    std::uintptr_t begin_handle = 0u;
    const bool has_begin_bindings =
        bindings_.rpm_add_begin_camera_mi != nullptr &&
        bindings_.rpm_remove_begin_camera_mi != nullptr &&
        bindings_.rpm_begin_camera_signature_mi != nullptr;
    if (has_begin_bindings &&
        !SubscribeCameraRenderingDelegate(
            bindings_,
            bindings_.rpm_begin_camera_signature_mi,
            bindings_.rpm_add_begin_camera_mi,
            reinterpret_cast<void*>(&OnBeginCameraRenderingDelegate),
            begin_handle)) {
        UnsubscribeCameraRenderingDelegate(bindings_, bindings_.rpm_remove_end_camera_mi, end_handle);
        g_active_render_observer.store(nullptr, std::memory_order_release);
        return false;
    }

    begin_camera_delegate_gchandle_ = begin_handle;
    render_observer_delegate_gchandle_ = end_handle;
    render_observer_active_ = true;
    return true;
}

void UnityViewProjectionBackend::UninstallRenderObserver() noexcept {
    UnsubscribeCameraRenderingDelegate(bindings_, bindings_.rpm_remove_begin_camera_mi, begin_camera_delegate_gchandle_);
    UnsubscribeCameraRenderingDelegate(bindings_, bindings_.rpm_remove_end_camera_mi, render_observer_delegate_gchandle_);
    UnityViewProjectionBackend* expected = this;
    g_active_render_observer.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    render_observer_active_ = false;
}

}  // namespace single_window::adapters::presentation::unity
