#include "Runtime/Adapters/Presentation/Unity/UnityViewProjection.h"

#include <algorithm>
#include <cstring>
#include <functional>

namespace single_window::adapters::presentation::unity {

void* UnityViewProjectionBackend::EnsureScratchRootList() const noexcept {
    if (scratch_root_list_gchandle_ != 0u && bindings_.gchandle_get_target != nullptr) {
        if (void* existing = bindings_.gchandle_get_target(scratch_root_list_gchandle_)) {
            return existing;
        }
        bindings_.gchandle_free(scratch_root_list_gchandle_);
        scratch_root_list_gchandle_ = 0u;
    }
    if (!bindings_.object_new || !bindings_.runtime_invoke || !bindings_.gchandle_new ||
        !bindings_.game_object_list_class || !bindings_.game_object_list_ctor) {
        return nullptr;
    }
    void* list_obj = bindings_.object_new(bindings_.game_object_list_class);
    if (list_obj == nullptr) {
        return nullptr;
    }
    void* exc = nullptr;
    bindings_.runtime_invoke(bindings_.game_object_list_ctor, list_obj, nullptr, &exc);
    if (exc != nullptr) {
        return nullptr;
    }
    scratch_root_list_gchandle_ = bindings_.gchandle_new(list_obj, true);
    return scratch_root_list_gchandle_ != 0u ? list_obj : nullptr;
}

bool UnityViewProjectionBackend::IsVisualVisible(void* component, SceneVisualKind kind) const noexcept {
    if (kind == SceneVisualKind::Renderer) return bindings_.renderer_get_enabled(component, nullptr);
    if (!bindings_.behaviour_get_enabled(component, nullptr)) return false;
    if (kind == SceneVisualKind::Canvas) return true;
    void* root = bindings_.document_get_root_element(component, nullptr);
    return root && bindings_.visual_element_get_visible(root, nullptr);
}

void UnityViewProjectionBackend::SetVisualVisible(
    void* component, SceneVisualKind kind, bool visible) const noexcept {
    if (kind == SceneVisualKind::Renderer) {
        bindings_.renderer_set_enabled(component, visible, nullptr);
    } else if (kind == SceneVisualKind::Canvas) {
        // Screen-space overlays bypass camera masks. Keep their GameObjects running.
        bindings_.behaviour_set_enabled(component, visible, nullptr);
    } else if (void* root = bindings_.document_get_root_element(component, nullptr)) {
        // Leave the client's display, picking and enabled states on auxiliary documents intact.
        bindings_.visual_element_set_visible(root, visible, nullptr);
    }
}

void UnityViewProjectionBackend::ReleaseHiddenVisual(const ExplicitUnityView& view, HiddenVisual visual) const noexcept {
    void* component = visual.raw != nullptr ? visual.raw : bindings_.gchandle_get_target(visual.handle);
    // A pooled component can change scenes while still disabled. Only its new owner may restore it.
    if (OwnsSceneComponent(view, component) && !IsVisualVisible(component, visual.kind)) {
        SetVisualVisible(component, visual.kind, true);
    }
    bindings_.gchandle_free(visual.handle);
}

void UnityViewProjectionBackend::RestoreSceneVisuals(ExplicitUnityView& view) const noexcept {
    for (auto visual : view.hidden_visuals) ReleaseHiddenVisual(view, visual);
    for (auto handle : view.hidden_roots) bindings_.gchandle_free(handle);
    view.hidden_visuals.clear();
    view.hidden_roots.clear();
    view.last_hidden_root_count = 0;
    view.last_hidden_renderer_count = 0;
    view.last_hidden_canvas_count = 0;
    view.last_hidden_document_count = 0;
}

void UnityViewProjectionBackend::ReleaseHiddenVisualHandles(ExplicitUnityView& view) const noexcept {
    for (auto visual : view.hidden_visuals) {
        bindings_.gchandle_free(visual.handle);
    }
    for (auto handle : view.hidden_roots) {
        bindings_.gchandle_free(handle);
    }
    view.hidden_visuals.clear();
    view.hidden_roots.clear();
    view.last_hidden_root_count = 0;
    view.last_hidden_renderer_count = 0;
    view.last_hidden_canvas_count = 0;
    view.last_hidden_document_count = 0;
}

void UnityViewProjectionBackend::SuppressDyingSceneOverlays(const ExplicitUnityView& view) const noexcept {
    UnitySceneHandle scene_copy = view.scene;
    if (!resolved_ || !view.owns_unity_objects || !scene_copy ||
        !bindings_.scene_is_valid || !bindings_.scene_is_valid(&scene_copy, nullptr) ||
        !bindings_.scene_get_root_count || !bindings_.scene_get_root_game_objects ||
        !bindings_.game_object_list_get_count || !bindings_.game_object_list_get_item ||
        !bindings_.game_object_list_clear || !bindings_.get_components_in_children ||
        !bindings_.component_get_game_object || !bindings_.game_object_get_scene ||
        !bindings_.class_get_type || !bindings_.type_get_object ||
        !bindings_.array_length || !bindings_.array_header_size) {
        return;
    }
    const auto header = bindings_.array_header_size();
    const auto expected = bindings_.scene_get_root_count(&scene_copy, nullptr);
    if (!header || expected <= 0) {
        return;
    }
    void* list = EnsureScratchRootList();
    if (!list) {
        return;
    }
    bindings_.scene_get_root_game_objects(&scene_copy, list, nullptr);
    const auto count = bindings_.game_object_list_get_count(list, bindings_.game_object_list_get_count_mi);
    auto type_for = [&](void* klass) -> void* {
        return klass ? bindings_.type_get_object(bindings_.class_get_type(klass)) : nullptr;
    };
    void* canvases = bindings_.behaviour_set_enabled ? type_for(bindings_.canvas_class) : nullptr;
    void* renderers = bindings_.renderer_set_enabled ? type_for(bindings_.renderer_class) : nullptr;
    void* documents = (bindings_.behaviour_set_enabled && bindings_.ui_document_class)
        ? type_for(bindings_.ui_document_class)
        : nullptr;
    auto disable_in_root = [&](void* go, void* sys_type, SceneVisualKind kind) {
        if (!sys_type) return;
        void* array = bindings_.get_components_in_children(go, sys_type, true, nullptr);
        if (!array) return;
        const auto n = bindings_.array_length(array);
        const auto* items = static_cast<const std::uint8_t*>(array) + header;
        for (std::uint32_t j = 0; j < n; ++j) {
            void* comp = nullptr;
            std::memcpy(&comp, items + j * sizeof(void*), sizeof(void*));
            if (!comp || !bindings_.object_is_alive(comp, nullptr)) continue;
            void* owner = bindings_.component_get_game_object(comp, nullptr);
            if (!owner || bindings_.game_object_get_scene(owner, nullptr) != view.scene) continue;
            if (kind == SceneVisualKind::Renderer) {
                if (!bindings_.renderer_get_enabled || bindings_.renderer_get_enabled(comp, nullptr)) {
                    bindings_.renderer_set_enabled(comp, false, nullptr);
                }
            } else {
                // Disable Canvases (including ScreenSpaceCamera canvases routed to the dying camera,
                // which Unity otherwise falls back to ScreenSpaceOverlay once the camera is destroyed)
                // and auxiliary UIDocuments before UnloadSceneAsync completes.
                if (!bindings_.behaviour_get_enabled || bindings_.behaviour_get_enabled(comp, nullptr)) {
                    bindings_.behaviour_set_enabled(comp, false, nullptr);
                }
            }
        }
    };
    for (std::int32_t i = 0; i < count; ++i) {
        void* go = bindings_.game_object_list_get_item(list, i, bindings_.game_object_list_get_item_mi);
        if (!go || !bindings_.object_is_alive(go, nullptr) ||
            bindings_.game_object_get_scene(go, nullptr) != view.scene) {
            continue;
        }
        disable_in_root(go, canvases, SceneVisualKind::Canvas);
        disable_in_root(go, documents, SceneVisualKind::Document);
        disable_in_root(go, renderers, SceneVisualKind::Renderer);
    }
    bindings_.game_object_list_clear(list, bindings_.game_object_list_clear_mi);
}

bool UnityViewProjectionBackend::RefreshHiddenVisuals(
    ExplicitUnityView& view, void* roots, std::int32_t count) const {
    const auto header = bindings_.array_header_size();
    if (!header) return false;
    const auto type_for = [&](void* klass) {
        return klass ? bindings_.type_get_object(bindings_.class_get_type(klass)) : nullptr;
    };
    void* renderers = type_for(bindings_.renderer_class);
    void* canvases = type_for(bindings_.canvas_class);
    void* documents = bindings_.CanPreserveUiTreeVisibility() ? type_for(bindings_.ui_document_class) : nullptr;
    if (!renderers || !canvases || (bindings_.CanPreserveUiTreeVisibility() && !documents)) return false;
    void* main_document = bindings_.gchandle_get_target(view.ui_document_gchandle);
    auto& observed = scratch_visuals_;
    observed.clear();
    const auto collect = [&](void* go, void* type, SceneVisualKind kind) {
        void* array = bindings_.get_components_in_children(go, type, true, nullptr);
        if (!array) return false;
        const auto n = bindings_.array_length(array);
        const auto* items = static_cast<const std::uint8_t*>(array) + header;
        for (std::uint32_t j = 0; j < n; ++j) {
            void* component = nullptr;
            std::memcpy(&component, items + j * sizeof(void*), sizeof(void*));
            if (!component || !bindings_.object_is_alive(component, nullptr)) continue;
            if (component == main_document) continue;
            void* owner = bindings_.component_get_game_object(component, nullptr);
            if (!owner || bindings_.game_object_get_scene(owner, nullptr) != view.scene) return false;
            if (kind == SceneVisualKind::Canvas && view.owns_unity_objects && bindings_.CanRouteCanvases()) {
                bool routed = false;
                if (!RouteCanvas(component, view, routed)) return false;
                if (routed) continue;
            }
            observed.push_back({component, kind});
        }
        return true;
    };
    for (std::int32_t i = 0; i < count; ++i) {
        void* go = bindings_.game_object_list_get_item(roots, i, bindings_.game_object_list_get_item_mi);
        if (!go || !bindings_.object_is_alive(go, nullptr) ||
            bindings_.game_object_get_scene(go, nullptr) != view.scene ||
            !collect(go, renderers, SceneVisualKind::Renderer) ||
            !collect(go, canvases, SceneVisualKind::Canvas) ||
            (documents && !collect(go, documents, SceneVisualKind::Document))) return false;
    }

    // Reconcile by identity across the whole scene so reparenting cannot release a live component.
    const auto less = [](ObservedVisual left, ObservedVisual right) {
        return std::less<void*>{}(left.component, right.component);
    };
    std::sort(observed.begin(), observed.end(), less);
    auto& held = view.hidden_visuals;
    const auto before = held.size();
    held.reserve(before + observed.size());
    for (auto [component, kind] : observed) {
        // Previously acquired components have already been suppressed by the caller.
        // Leave objects disabled by the client out of our restoration list.
        if (!IsVisualVisible(component, kind)) continue;
        const auto handle = bindings_.gchandle_new(component, false);
        if (handle) {
            held.push_back({handle, kind, component});
            SetVisualVisible(component, kind, false);
        }
        if (!handle || IsVisualVisible(component, kind)) {
            while (held.size() > before) {
                ReleaseHiddenVisual(view, held.back());
                held.pop_back();
            }
            return false;
        }
    }
    view.last_hidden_renderer_count = 0;
    view.last_hidden_canvas_count = 0;
    view.last_hidden_document_count = 0;
    held.erase(std::remove_if(held.begin(), held.end(), [&](HiddenVisual visual) {
        void* target = visual.raw != nullptr ? visual.raw : bindings_.gchandle_get_target(visual.handle);
        ObservedVisual item{target, visual.kind};
        if (!item.component || !std::binary_search(observed.begin(), observed.end(), item, less)) {
            ReleaseHiddenVisual(view, visual);
            return true;
        }
        switch (visual.kind) {
        case SceneVisualKind::Renderer: ++view.last_hidden_renderer_count; break;
        case SceneVisualKind::Canvas: ++view.last_hidden_canvas_count; break;
        case SceneVisualKind::Document: ++view.last_hidden_document_count; break;
        }
        return false;
    }), held.end());
    return true;
}

bool UnityViewProjectionBackend::AppendHiddenVisuals(
    ExplicitUnityView& view, void* roots, std::int32_t start_index, std::int32_t count) const {
    const auto header = bindings_.array_header_size();
    if (!header) return false;
    const auto type_for = [&](void* klass) {
        return klass ? bindings_.type_get_object(bindings_.class_get_type(klass)) : nullptr;
    };
    void* renderers = type_for(bindings_.renderer_class);
    void* canvases = type_for(bindings_.canvas_class);
    void* documents = bindings_.CanPreserveUiTreeVisibility() ? type_for(bindings_.ui_document_class) : nullptr;
    if (!renderers || !canvases || (bindings_.CanPreserveUiTreeVisibility() && !documents)) return false;
    void* main_document = bindings_.gchandle_get_target(view.ui_document_gchandle);
    auto& observed = scratch_visuals_;
    observed.clear();
    const auto collect = [&](void* go, void* type, SceneVisualKind kind) {
        void* array = bindings_.get_components_in_children(go, type, true, nullptr);
        if (!array) return false;
        const auto n = bindings_.array_length(array);
        const auto* items = static_cast<const std::uint8_t*>(array) + header;
        for (std::uint32_t j = 0; j < n; ++j) {
            void* component = nullptr;
            std::memcpy(&component, items + j * sizeof(void*), sizeof(void*));
            if (!component || !bindings_.object_is_alive(component, nullptr)) continue;
            if (component == main_document) continue;
            void* owner = bindings_.component_get_game_object(component, nullptr);
            if (!owner || bindings_.game_object_get_scene(owner, nullptr) != view.scene) return false;
            if (kind == SceneVisualKind::Canvas && view.owns_unity_objects && bindings_.CanRouteCanvases()) {
                bool routed = false;
                if (!RouteCanvas(component, view, routed)) return false;
                if (routed) continue;
            }
            observed.push_back({component, kind});
        }
        return true;
    };
    for (std::int32_t i = start_index; i < count; ++i) {
        void* go = bindings_.game_object_list_get_item(roots, i, bindings_.game_object_list_get_item_mi);
        if (!go || !bindings_.object_is_alive(go, nullptr) ||
            bindings_.game_object_get_scene(go, nullptr) != view.scene ||
            !collect(go, renderers, SceneVisualKind::Renderer) ||
            !collect(go, canvases, SceneVisualKind::Canvas) ||
            (documents && !collect(go, documents, SceneVisualKind::Document))) return false;
    }

    auto& held = view.hidden_visuals;
    const auto before = held.size();
    const auto prev_renderers = view.last_hidden_renderer_count;
    const auto prev_canvases = view.last_hidden_canvas_count;
    const auto prev_documents = view.last_hidden_document_count;
    held.reserve(before + observed.size());
    for (auto [component, kind] : observed) {
        // Previously acquired components have already been suppressed by the caller.
        if (!IsVisualVisible(component, kind)) continue;
        const auto handle = bindings_.gchandle_new(component, false);
        if (handle) {
            held.push_back({handle, kind, component});
            SetVisualVisible(component, kind, false);
        }
        if (!handle || IsVisualVisible(component, kind)) {
            while (held.size() > before) {
                ReleaseHiddenVisual(view, held.back());
                held.pop_back();
            }
            view.last_hidden_renderer_count = prev_renderers;
            view.last_hidden_canvas_count = prev_canvases;
            view.last_hidden_document_count = prev_documents;
            return false;
        }
        switch (kind) {
        case SceneVisualKind::Renderer: ++view.last_hidden_renderer_count; break;
        case SceneVisualKind::Canvas: ++view.last_hidden_canvas_count; break;
        case SceneVisualKind::Document: ++view.last_hidden_document_count; break;
        }
    }
    return true;
}

bool UnityViewProjectionBackend::OwnsSceneComponent(const ExplicitUnityView& view, void* component) const noexcept {
    if (!component || !bindings_.object_is_alive(component, nullptr)) return false;
    void* owner = bindings_.component_get_game_object(component, nullptr);
    return owner && bindings_.game_object_get_scene(owner, nullptr) == view.scene;
}

bool UnityViewProjectionBackend::PauseSceneInputs(
    ExplicitUnityView& view, void* roots, std::int32_t start_index, std::int32_t count) const {
    if (!CanPauseInput()) return true;
    void* type = bindings_.type_get_object(bindings_.class_get_type(bindings_.player_input_class));
    const auto header = bindings_.array_header_size();
    if (!header || !type) return false;
    auto& held = view.paused_inputs;
    for (std::int32_t i = start_index; i < count; ++i) {
        void* go = bindings_.game_object_list_get_item(roots, i, bindings_.game_object_list_get_item_mi);
        if (!go || !bindings_.object_is_alive(go, nullptr)) return false;
        void* array = bindings_.get_components_in_children(go, type, true, nullptr);
        if (!array) return false;
        const auto n = bindings_.array_length(array);
        const auto* items = static_cast<const std::uint8_t*>(array) + header;
        for (std::uint32_t j = 0; j < n; ++j) {
            void* input = nullptr;
            std::memcpy(&input, items + j * sizeof(void*), sizeof(void*));
            if (!OwnsSceneComponent(view, input) || !bindings_.behaviour_get_enabled(input, nullptr) ||
                !bindings_.input_active(input, nullptr)) continue;
            // Only undo changes made here. A client-disabled reader must stay disabled.
            held.reserve(held.size() + 1);
            const auto handle = bindings_.gchandle_new(input, false);
            if (!handle) return false;
            held.push_back(handle);
            bindings_.deactivate_input(input, nullptr);
            if (bindings_.input_active(input, nullptr)) return false;
        }
    }
    return true;
}

bool UnityViewProjectionBackend::ReleaseSceneInputs(ExplicitUnityView& view, bool resume) const noexcept {
    std::size_t pending = 0;
    for (auto handle : view.paused_inputs) {
        void* input = bindings_.gchandle_get_target(handle);
        if (resume && OwnsSceneComponent(view, input) && bindings_.behaviour_get_enabled(input, nullptr) &&
            !bindings_.input_active(input, nullptr)) {
            bindings_.activate_input(input, nullptr);
            if (!bindings_.input_active(input, nullptr)) {
                view.paused_inputs[pending++] = handle;
                continue;
            }
        }
        bindings_.gchandle_free(handle);
    }
    view.paused_inputs.resize(pending);
    return pending == 0;
}

bool UnityViewProjectionBackend::SyncHiddenSceneWorldRoots(
    ExplicitUnityView& view, bool inspect_children) const noexcept {
    if (!resolved_ || view.currently_visible || !view.scene || !bindings_.scene_get_root_count ||
        !bindings_.scene_is_valid(&view.scene, nullptr)) return false;
    // A background load can rebuild the root while the same document remains bound.
    void* doc = bindings_.gchandle_get_target(view.ui_document_gchandle);
    if (!IsAlive(doc, bindings_.ui_document_class)) return false;
    if (bindings_.behaviour_get_enabled(doc, nullptr)) {
        if (bindings_.CanPreserveUiTreeVisibility()) {
            void* root = bindings_.document_get_root_element(doc, nullptr);
            if (!root) return false;
            if (bindings_.visual_element_get_visible(root, nullptr) && !SetRootVisibility(view, root, false)) return false;
        } else {
            bindings_.behaviour_set_enabled(doc, false, nullptr);
            if (bindings_.behaviour_get_enabled(doc, nullptr)) return false;
        }
    }
    const auto expected = bindings_.scene_get_root_count(&view.scene, nullptr);
    if (expected == 0) {
        ReleaseSceneInputs(view, false);
        RestoreSceneVisuals(view);
        return true;
    }
    if (expected < 0 || !bindings_.scene_get_root_game_objects || !bindings_.game_object_list_get_count ||
        !bindings_.game_object_list_get_item || !bindings_.game_object_list_clear ||
        !bindings_.renderer_class || !bindings_.get_components_in_children ||
        !bindings_.component_get_game_object || !bindings_.game_object_get_scene ||
        !bindings_.renderer_get_enabled || !bindings_.renderer_set_enabled ||
        !bindings_.array_length || !bindings_.array_header_size) return false;

    auto& readers = view.paused_inputs;
    readers.erase(std::remove_if(readers.begin(), readers.end(), [&](auto handle) {
        if (OwnsSceneComponent(view, bindings_.gchandle_get_target(handle))) return false;
        bindings_.gchandle_free(handle);
        return true;
    }), readers.end());
    for (auto handle : readers) {
        void* input = bindings_.gchandle_get_target(handle);
        if (!bindings_.input_active(input, nullptr)) continue;
        bindings_.deactivate_input(input, nullptr);
        if (bindings_.input_active(input, nullptr)) return false;
    }
    // Client animations may turn a known component back on between sweeps.
    for (auto visual : view.hidden_visuals) {
        void* component = visual.raw != nullptr ? visual.raw : bindings_.gchandle_get_target(visual.handle);
        if (!component || !bindings_.object_is_alive(component, nullptr)) {
            inspect_children = true;
        } else if (IsVisualVisible(component, visual.kind)) {
            // A pool may have reassigned a live component without changing the root list.
            void* owner = bindings_.component_get_game_object(component, nullptr);
            if (!owner || bindings_.game_object_get_scene(owner, nullptr) != view.scene) {
                inspect_children = true;
                continue;
            }
            SetVisualVisible(component, visual.kind, false);
            if (IsVisualVisible(component, visual.kind)) return false;
        }
    }
    void* list = EnsureScratchRootList();
    if (!list) return false;
    bindings_.scene_get_root_game_objects(&view.scene, list, nullptr);
    const auto count = bindings_.game_object_list_get_count(list, bindings_.game_object_list_get_count_mi);
    auto& roots = view.hidden_roots;
    const auto old_count = roots.size();
    auto finish = [&](bool ok) {
        while (!ok && roots.size() > old_count) {
            bindings_.gchandle_free(roots.back());
            roots.pop_back();
        }
        scratch_visuals_.clear();
        bindings_.game_object_list_clear(list, bindings_.game_object_list_clear_mi);
        return ok;
    };
    if (count != expected) return finish(false);
    std::size_t keep = 0;
    const auto size = static_cast<std::size_t>(count);
    while (keep < size && keep < old_count) {
        void* go = bindings_.game_object_list_get_item(list, static_cast<std::int32_t>(keep),
                                                       bindings_.game_object_list_get_item_mi);
        if (!go || bindings_.gchandle_get_target(roots[keep]) != go) break;
        ++keep;
    }
    if (!inspect_children && keep == size && size == old_count) return finish(true);

    // Stage replacement roots before releasing the previous snapshot on success.
    try {
        roots.reserve(old_count + size - keep);
        for (auto i = keep; i < size; ++i) {
            void* go = bindings_.game_object_list_get_item(list, static_cast<std::int32_t>(i),
                                                           bindings_.game_object_list_get_item_mi);
            if (!go) return finish(false);
            const auto handle = bindings_.gchandle_new(go, false);
            if (!handle) return finish(false);
            roots.push_back(handle);
        }
        // Append-only root arrivals during background loading only need to scan the new roots;
        // full-scene reconciliation still runs on periodic sweeps, root removals, or dead visuals.
        const bool append_only = !inspect_children && keep == old_count && size > old_count;
        if (append_only) {
            if (!AppendHiddenVisuals(view, list, static_cast<std::int32_t>(keep), count)) return finish(false);
            if (!PauseSceneInputs(view, list, static_cast<std::int32_t>(keep), count)) return finish(false);
        } else {
            if (!RefreshHiddenVisuals(view, list, count)) return finish(false);
            if (!PauseSceneInputs(view, list, 0, count)) return finish(false);
        }
    } catch (...) {
        return finish(false);
    }
    for (auto i = keep; i < old_count; ++i) bindings_.gchandle_free(roots[i]);
    roots.erase(roots.begin() + keep, roots.begin() + old_count);
    view.last_hidden_root_count = static_cast<std::uint32_t>(size);
    return finish(true);
}

bool UnityViewProjectionBackend::RouteCanvas(
    void* canvas, const ExplicitUnityView& view, bool& routed) const noexcept {
    // Let the client finish loading while its camera is off. Restoring Canvas.enabled
    // would resurrect a loading screen dismissed during the hidden interval.
    routed = true;
    if (!bindings_.canvas_get_is_root_canvas(canvas, nullptr)) return true;
    constexpr int overlay = 0;
    constexpr int camera_space = 1;
    const auto mode = bindings_.canvas_get_render_mode(canvas, nullptr);
    if (mode != overlay && mode != camera_space) {
        routed = false;
        return true;
    }
    void* camera = bindings_.gchandle_get_target(view.camera_component_gchandle);
    if (!IsAlive(camera, bindings_.camera_class)) return false;
    void* current = bindings_.canvas_get_world_camera(canvas, nullptr);
    if (mode == camera_space && current && current != camera) {
        routed = false;
        return true;
    }
    const float near_clip = bindings_.camera_get_near_clip_plane(camera, nullptr);
    const float far_clip = bindings_.camera_get_far_clip_plane(camera, nullptr);
    if (!(near_clip < far_clip)) return false;
    if (current != camera) {
        bindings_.canvas_set_world_camera(canvas, camera, nullptr);
    }
    if (mode == overlay) bindings_.canvas_set_render_mode(canvas, camera_space, nullptr);
    float distance = bindings_.canvas_get_plane_distance(canvas, nullptr);
    if (!(distance > near_clip && distance < far_clip)) {
        bindings_.canvas_set_plane_distance(canvas, near_clip + (far_clip - near_clip) * 0.5f, nullptr);
        distance = bindings_.canvas_get_plane_distance(canvas, nullptr);
    }
    return distance > near_clip && distance < far_clip &&
        bindings_.canvas_get_render_mode(canvas, nullptr) == camera_space &&
        bindings_.canvas_get_world_camera(canvas, nullptr) == camera;
}

bool UnityViewProjectionBackend::ApplyLayerToHierarchy(
    void* game_object,
    ExplicitUnityView& view,
    void* renderer_sys_type,
    void* canvas_sys_type) const noexcept {
    const auto scene = view.scene;
    const auto layer = view.isolated_layer;
    if (!resolved_ || game_object == nullptr || !bindings_.object_is_alive ||
        !bindings_.game_object_get_layer || !bindings_.game_object_set_layer ||
        !bindings_.object_is_alive(game_object, nullptr)) {
        return false;
    }
    auto apply = [&](void* go) {
        if (!go || !bindings_.object_is_alive(go, nullptr) ||
            !bindings_.game_object_get_scene || bindings_.game_object_get_scene(go, nullptr) != scene) return false;
        const auto current = bindings_.game_object_get_layer(go, nullptr);
        if (!layer && (current < kFirstSecondaryLayer || current > kMaxSecondaryLayer)) return true;
        if (current == layer) return true;
        bindings_.game_object_set_layer(go, layer, nullptr);
        return bindings_.game_object_get_layer(go, nullptr) == layer;
    };
    if (!apply(game_object)) return false;
    if (!bindings_.get_components_in_children || !bindings_.component_get_game_object ||
        !bindings_.array_length || !bindings_.array_header_size) {
        return false;
    }
    const auto header = bindings_.array_header_size();
    auto apply_for_class = [&](void* comp_class, void* sys_type) {
        if (comp_class == nullptr || sys_type == nullptr) {
            return false;
        }
        void* array = bindings_.get_components_in_children(game_object, sys_type, true, nullptr);
        if (array == nullptr) {
            return false;
        }
        const auto n = bindings_.array_length(array);
        const auto* items = static_cast<const std::uint8_t*>(array) + header;
        for (std::uint32_t i = 0u; i < n; ++i) {
            void* comp = nullptr;
            std::memcpy(&comp, items + i * sizeof(void*), sizeof(void*));
            if (comp == nullptr || !bindings_.object_is_alive(comp, nullptr)) {
                continue;
            }
            void* comp_go = bindings_.component_get_game_object(comp, nullptr);
            if (!apply(comp_go)) return false;
            if (comp_class == bindings_.canvas_class && view.owns_unity_objects && bindings_.CanRouteCanvases()) {
                bool routed = false;
                if (!RouteCanvas(comp, view, routed)) return false;
                if (routed && bindings_.canvas_get_is_root_canvas(comp, nullptr)) ++view.camera_canvas_count;
            }
        }
        return true;
    };
    // Tag only Renderer and Canvas GameObjects so physics colliders retain Dofus's cell layers.
    return apply_for_class(bindings_.renderer_class, renderer_sys_type) &&
        apply_for_class(bindings_.canvas_class, canvas_sys_type);
}

bool UnityViewProjectionBackend::SyncSessionSceneLayers(
    ExplicitUnityView& view, bool inspect_children) const noexcept {
    if (!resolved_ || !view.scene || !bindings_.scene_is_valid || !bindings_.scene_is_valid(&view.scene, nullptr) ||
        !bindings_.scene_get_root_count) {
        view.last_layered_root_count = 0u;
        view.camera_canvas_count = 0u;
        view.layered_roots.clear();
        return false;
    }
    if (view.owns_unity_objects ? (view.isolated_layer < kFirstSecondaryLayer || view.isolated_layer > kMaxSecondaryLayer)
                                : view.isolated_layer != 0) {
        view.last_layered_root_count = 0u;
        view.camera_canvas_count = 0u;
        view.layered_roots.clear();
        return false;
    }
    const auto expected = bindings_.scene_get_root_count(&view.scene, nullptr);
    if (expected == 0) {
        view.last_layered_root_count = 0u;
        view.camera_canvas_count = 0u;
        view.layered_roots.clear();
        return true;
    }
    if (expected < 0 || !bindings_.scene_get_root_game_objects ||
        !bindings_.game_object_list_get_count || !bindings_.game_object_list_get_item ||
        !bindings_.game_object_list_clear || !bindings_.class_get_type || !bindings_.type_get_object ||
        !bindings_.renderer_class || !bindings_.canvas_class) {
        view.last_layered_root_count = 0u;
        view.camera_canvas_count = 0u;
        view.layered_roots.clear();
        return false;
    }
    void* list = EnsureScratchRootList();
    if (!list) {
        view.last_layered_root_count = 0u;
        view.camera_canvas_count = 0u;
        view.layered_roots.clear();
        return false;
    }
    bindings_.scene_get_root_game_objects(&view.scene, list, nullptr);
    const auto count = bindings_.game_object_list_get_count(list, bindings_.game_object_list_get_count_mi);
    if (count != expected) {
        bindings_.game_object_list_clear(list, bindings_.game_object_list_clear_mi);
        view.last_layered_root_count = 0u;
        view.camera_canvas_count = 0u;
        view.layered_roots.clear();
        return false;
    }
    const auto size = static_cast<std::size_t>(count);
    const auto old_count = view.layered_roots.size();
    std::size_t keep = 0u;
    if (!inspect_children && old_count > 0u) {
        while (keep < size && keep < old_count) {
            void* go = bindings_.game_object_list_get_item(
                list, static_cast<std::int32_t>(keep), bindings_.game_object_list_get_item_mi);
            if (!go || view.layered_roots[keep] != go) break;
            ++keep;
        }
        if (keep == size && size == old_count) {
            view.last_layered_root_count = static_cast<std::uint32_t>(count);
            bindings_.game_object_list_clear(list, bindings_.game_object_list_clear_mi);
            return true;
        }
    }
    void* renderer_sys_type = bindings_.type_get_object(bindings_.class_get_type(bindings_.renderer_class));
    void* canvas_sys_type = bindings_.type_get_object(bindings_.class_get_type(bindings_.canvas_class));
    if (!renderer_sys_type || !canvas_sys_type) {
        bindings_.game_object_list_clear(list, bindings_.game_object_list_clear_mi);
        view.last_layered_root_count = 0u;
        view.camera_canvas_count = 0u;
        view.layered_roots.clear();
        return false;
    }
    const bool append_only = !inspect_children && old_count > 0u && keep == old_count && size > old_count;
    if (!append_only) {
        view.camera_canvas_count = 0u;
        view.layered_roots.clear();
    }
    const std::int32_t start_idx = append_only ? static_cast<std::int32_t>(keep) : 0;
    try {
        view.layered_roots.reserve(size);
        for (std::int32_t i = start_idx; i < count; ++i) {
            void* go = bindings_.game_object_list_get_item(list, i, bindings_.game_object_list_get_item_mi);
            if (!ApplyLayerToHierarchy(go, view, renderer_sys_type, canvas_sys_type)) {
                view.last_layered_root_count = 0u;
                view.layered_roots.clear();
                bindings_.game_object_list_clear(list, bindings_.game_object_list_clear_mi);
                return false;
            }
            view.layered_roots.push_back(go);
        }
    } catch (...) {
        view.last_layered_root_count = 0u;
        view.layered_roots.clear();
        bindings_.game_object_list_clear(list, bindings_.game_object_list_clear_mi);
        return false;
    }
    view.last_layered_root_count = static_cast<std::uint32_t>(count);
    bindings_.game_object_list_clear(list, bindings_.game_object_list_clear_mi);
    return true;
}

bool UnityViewProjectionBackend::EnsureCameraMask(void* camera, std::int32_t layer) const noexcept {
    if (!IsAlive(camera, bindings_.camera_class) || !bindings_.camera_get_culling_mask) return false;
    if (layer && (layer < kFirstSecondaryLayer || layer > kMaxSecondaryLayer)) return false;
    const auto mask = bindings_.camera_get_culling_mask(camera, nullptr);
    const auto expected = layer ? static_cast<std::int32_t>(1u << layer) : mask & ~kAllSecondaryLayersMask;
    if (mask == expected) return true;
    if (!bindings_.camera_set_culling_mask) return false;
    bindings_.camera_set_culling_mask(camera, expected, nullptr);
    return bindings_.camera_get_culling_mask(camera, nullptr) == expected;
}

bool UnityViewProjectionBackend::MaintainCameraCullingMasks(
    ExplicitUnityView& primary_view,
    const ExplicitUnityView* const* secondary_views,
    std::size_t secondary_count) const noexcept {
    if (!resolved_ || !bindings_.CanCapturePrimary() || !primary_view.HasExplicitHandles() ||
        primary_view.owns_unity_objects || (secondary_count && !secondary_views)) return false;
    void* primary = bindings_.gchandle_get_target(primary_view.camera_component_gchandle);
    if (!ValidateViewTargets(primary_view, primary) || !EnsureCameraMask(primary, 0)) return false;
    primary_view.culling_mask = bindings_.camera_get_culling_mask(primary, nullptr);
    std::int32_t enabled = 0;
    auto check_visibility = [&](void* camera, bool visible) {
        if (!visible && bindings_.behaviour_get_enabled(camera, nullptr)) {
            bindings_.behaviour_set_enabled(camera, false, nullptr);
        }
        if (bindings_.behaviour_get_enabled(camera, nullptr) != visible) return false;
        if (visible) ++enabled;
        return true;
    };
    if (!check_visibility(primary, primary_view.currently_visible)) return false;
    std::int32_t assigned = 0;
    for (std::size_t i = 0; i < secondary_count; ++i) {
        const auto* view = secondary_views[i];
        if (!view || !view->HasExplicitHandles() || !view->scene || view->scene == primary_view.scene ||
            view->isolated_layer < kFirstSecondaryLayer || view->isolated_layer > kMaxSecondaryLayer) return false;
        const auto bit = static_cast<std::int32_t>(1u << view->isolated_layer);
        if (assigned & bit) return false;
        assigned |= bit;
        void* camera = bindings_.gchandle_get_target(view->camera_component_gchandle);
        if (!view->owns_unity_objects || camera == primary || !ValidateViewTargets(*view, camera)) return false;
        void* panel = bindings_.gchandle_get_target(view->panel_settings_gchandle);
        if (panel == bindings_.gchandle_get_target(primary_view.panel_settings_gchandle)) return false;
        for (std::size_t j = 0; j < i; ++j) {
            if (secondary_views[j]->scene == view->scene ||
                bindings_.gchandle_get_target(secondary_views[j]->panel_settings_gchandle) == panel ||
                bindings_.gchandle_get_target(secondary_views[j]->camera_component_gchandle) == camera) return false;
        }
        if (!EnsureCameraMask(camera, view->isolated_layer) ||
            !check_visibility(camera, view->currently_visible)) return false;
    }
    if (enabled > 1 || !bindings_.camera_get_all_cameras_count) return false;
    // allCameras only includes enabled cameras. A disabled session must not
    // conceal an extra active camera from the inventory.
    const auto count = bindings_.camera_get_all_cameras_count(nullptr);
    if (count < enabled) return false;
    if (count == enabled) return true;
    if (!bindings_.camera_get_all_cameras || !bindings_.array_length || !bindings_.array_header_size) return false;
    void* cameras = bindings_.camera_get_all_cameras(nullptr);
    if (!cameras || bindings_.array_length(cameras) != static_cast<std::uint32_t>(count)) return false;
    const auto header = bindings_.array_header_size();
    if (!header) return false;
    const auto* items = static_cast<const std::uint8_t*>(cameras) + header;
    for (std::int32_t i = 0; i < count; ++i) {
        void* camera = nullptr;
        std::memcpy(&camera, items + i * sizeof(void*), sizeof(void*));
        bool secondary = false;
        for (std::size_t j = 0; j < secondary_count; ++j) {
            if (bindings_.gchandle_get_target(secondary_views[j]->camera_component_gchandle) == camera) {
                secondary = true;
                break;
            }
        }
        if (!secondary && !EnsureCameraMask(camera, 0)) return false;
    }
    return true;
}

}  // namespace single_window::adapters::presentation::unity
