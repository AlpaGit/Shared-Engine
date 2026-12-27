#include "Runtime/Adapters/Presentation/Unity/UnityViewProjection.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace single_window::adapters::presentation::unity {

namespace {

// LocalPhysicsMode.Physics2D | LocalPhysicsMode.Physics3D in UnityEngine.SceneManagement.
constexpr std::int32_t kLocalPhysicsMode2DAnd3D = 3;

#ifdef _WIN32
// Extracts the running executable's 128x128 app icon as bottom-up RGBA32 pixels
// (matching Unity Texture2D.LoadRawTextureData row order and Multi's SharedDofusSplash icon).
bool ExtractProcessAppIconRgba(std::int32_t target_size, std::vector<std::uint8_t>& out_rgba) noexcept {
    out_rgba.clear();
    if (target_size <= 0 || target_size > 256) {
        return false;
    }
    wchar_t exe_path[MAX_PATH]{};
    const DWORD path_len = GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
    if (path_len == 0u || path_len >= MAX_PATH) {
        return false;
    }
    HMODULE shell32 = GetModuleHandleW(L"shell32.dll");
    bool loaded_shell32 = false;
    if (shell32 == nullptr) {
        shell32 = LoadLibraryExW(L"shell32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        loaded_shell32 = (shell32 != nullptr);
    }
    if (shell32 == nullptr) {
        return false;
    }
    using FnSHDefExtractIconW = HRESULT(WINAPI*)(LPCWSTR, int, UINT, HICON*, HICON*, UINT);
    FnSHDefExtractIconW fn_extract = nullptr;
    if (FARPROC proc = GetProcAddress(shell32, "SHDefExtractIconW")) {
        std::memcpy(&fn_extract, &proc, sizeof(fn_extract));
    }
    HICON hicon = nullptr;
    if (fn_extract != nullptr) {
        if (fn_extract(exe_path, 0, 0u, &hicon, nullptr, static_cast<UINT>(target_size)) != S_OK) {
            hicon = nullptr;
        }
    }
    if (loaded_shell32) {
        FreeLibrary(shell32);
    }
    if (hicon == nullptr) {
        return false;
    }

    bool ok = false;
    ICONINFO ii{};
    if (GetIconInfo(hicon, &ii) != 0) {
        BITMAP bm{};
        if (ii.hbmColor != nullptr && GetObjectW(ii.hbmColor, sizeof(bm), &bm) != 0 &&
            bm.bmWidth == target_size && bm.bmHeight == target_size) {
            HDC hdc = GetDC(nullptr);
            if (hdc != nullptr) {
                BITMAPINFO bi{};
                bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bi.bmiHeader.biWidth = target_size;
                // Positive height yields bottom-up rows, matching Unity's Texture2D origin.
                bi.bmiHeader.biHeight = target_size;
                bi.bmiHeader.biPlanes = 1;
                bi.bmiHeader.biBitCount = 32;
                bi.bmiHeader.biCompression = BI_RGB;
                const std::size_t pixel_count =
                    static_cast<std::size_t>(target_size) * static_cast<std::size_t>(target_size);
                out_rgba.resize(pixel_count * 4u);
                if (GetDIBits(hdc, ii.hbmColor, 0, static_cast<UINT>(target_size),
                              out_rgba.data(), &bi, DIB_RGB_COLORS) == target_size) {
                    bool has_alpha = false;
                    for (std::size_t i = 0u; i < pixel_count; ++i) {
                        const std::size_t off = i * 4u;
                        std::swap(out_rgba[off + 0u], out_rgba[off + 2u]);  // BGRA -> RGBA
                        if (out_rgba[off + 3u] != 0u) {
                            has_alpha = true;
                        }
                    }
                    if (!has_alpha && ii.hbmMask != nullptr) {
                        std::vector<std::uint8_t> mask_buf(pixel_count * 4u, 0u);
                        if (GetDIBits(hdc, ii.hbmMask, 0, static_cast<UINT>(target_size),
                                      mask_buf.data(), &bi, DIB_RGB_COLORS) == target_size) {
                            for (std::size_t i = 0u; i < pixel_count; ++i) {
                                out_rgba[i * 4u + 3u] = (mask_buf[i * 4u] == 0u) ? 255u : 0u;
                            }
                        }
                    }
                    ok = true;
                }
                ReleaseDC(nullptr, hdc);
            }
        }
        if (ii.hbmColor != nullptr) DeleteObject(ii.hbmColor);
        if (ii.hbmMask != nullptr) DeleteObject(ii.hbmMask);
    }
    DestroyIcon(hicon);
    if (!ok) {
        out_rgba.clear();
    }
    return ok;
}
#endif

}  // namespace

bool UnityViewProjectionBackend::IsAlive(void* unity_obj, void* expected_class) const noexcept {
    if (unity_obj == nullptr || expected_class == nullptr || !bindings_.object_get_class || !bindings_.object_is_alive) {
        return false;
    }
    return bindings_.object_get_class(unity_obj) == expected_class &&
        bindings_.object_is_alive(unity_obj, nullptr);
}

void* UnityViewProjectionBackend::FindBootstrapUiDocument(void* ignore_ui_document) const noexcept {
    void* doc_type = bindings_.type_get_object(bindings_.class_get_type(bindings_.ui_document_class));
    if (doc_type == nullptr) {
        return nullptr;
    }

    auto pick_from_array = [&](void* arr) -> void* {
        if (arr == nullptr || !bindings_.array_length || !bindings_.array_header_size) {
            return nullptr;
        }
        const std::uint32_t len = bindings_.array_length(arr);
        const std::uint32_t header = bindings_.array_header_size();
        if (len == 0u || header == 0u) {
            return nullptr;
        }
        const auto* slots = reinterpret_cast<const std::uint8_t*>(arr) + header;
        void* single_active = nullptr;
        for (std::uint32_t i = 0; i < len; ++i) {
            void* candidate = nullptr;
            std::memcpy(&candidate, slots + static_cast<std::size_t>(i) * sizeof(void*), sizeof(void*));
            if (candidate == ignore_ui_document || !IsAlive(candidate, bindings_.ui_document_class)) {
                continue;
            }
            void* panel = bindings_.document_get_panel_settings(candidate, nullptr);
            if (!IsAlive(panel, bindings_.panel_settings_class)) {
                continue;
            }
            if (bindings_.behaviour_get_enabled(candidate, nullptr)) {
                if (single_active != nullptr && single_active != candidate) {
                    // Ambiguous active UIDocuments: refuse silent guess.
                    return nullptr;
                }
                single_active = candidate;
            }
        }
        return single_active;
    };

    if (bindings_.object_find_objects_by_type_2 != nullptr) {
        std::int32_t sort_none = 0;
        void* params[2] = {doc_type, &sort_none};
        void* exc = nullptr;
        void* arr = bindings_.runtime_invoke(bindings_.object_find_objects_by_type_2, nullptr, params, &exc);
        if (exc == nullptr) {
            if (void* found = pick_from_array(arr)) {
                return found;
            }
        }
    }
    if (bindings_.object_find_objects_by_type_3 != nullptr) {
        std::int32_t find_exclude = 0;
        std::int32_t sort_none = 0;
        void* params[3] = {doc_type, &find_exclude, &sort_none};
        void* exc = nullptr;
        void* arr = bindings_.runtime_invoke(bindings_.object_find_objects_by_type_3, nullptr, params, &exc);
        if (exc == nullptr) {
            if (void* found = pick_from_array(arr)) {
                return found;
            }
        }
    }
    if (bindings_.object_find_object_of_type_1 != nullptr) {
        void* params[1] = {doc_type};
        void* exc = nullptr;
        void* doc = bindings_.runtime_invoke(bindings_.object_find_object_of_type_1, nullptr, params, &exc);
        if (exc == nullptr && doc != ignore_ui_document && IsAlive(doc, bindings_.ui_document_class)) {
            return doc;
        }
    }
    return nullptr;
}

std::optional<ExplicitUnityView> UnityViewProjectionBackend::CapturePrimaryViewOnce(
    std::uintptr_t ignore_ui_document_gchandle) const noexcept {
    if (!resolved_ || !bindings_.CanCapturePrimary()) {
        return std::nullopt;
    }

    void* camera = bindings_.camera_get_main(nullptr);
    if (!IsAlive(camera, bindings_.camera_class)) {
        return std::nullopt;
    }

    // Capture once, before secondary scenes exist. Camera.scene cannot establish
    // ownership of a runtime scene and a persistent camera can live outside it.
    UnitySceneHandle scene = bindings_.scene_manager_get_active_scene(nullptr);
    if (!bindings_.scene_is_valid(&scene, nullptr)) {
        return std::nullopt;
    }

    void* ignore_doc = ignore_ui_document_gchandle != 0u
        ? bindings_.gchandle_get_target(ignore_ui_document_gchandle)
        : nullptr;
    void* doc = FindBootstrapUiDocument(ignore_doc);
    if (!IsAlive(doc, bindings_.ui_document_class)) {
        return std::nullopt;
    }
    void* panel = bindings_.document_get_panel_settings(doc, nullptr);
    if (!IsAlive(panel, bindings_.panel_settings_class)) {
        return std::nullopt;
    }

    const std::int32_t width = bindings_.camera_get_pixel_width(camera, nullptr);
    const std::int32_t height = bindings_.camera_get_pixel_height(camera, nullptr);
    if (width <= 0 || height <= 0) {
        return std::nullopt;
    }

    ExplicitUnityView out{};
    out.camera_component_gchandle = bindings_.gchandle_new(camera, false);
    out.ui_document_gchandle = bindings_.gchandle_new(doc, false);
    out.panel_settings_gchandle = bindings_.gchandle_new(panel, false);
    if (!out.HasExplicitHandles()) {
        ReleaseCapturedPrimaryView(out);
        return std::nullopt;
    }

    out.scene = scene;
    out.pixel_width = width;
    out.pixel_height = height;
    std::int32_t primary_mask = bindings_.camera_get_culling_mask(camera, nullptr);
    if (bindings_.camera_set_culling_mask != nullptr && (primary_mask & kAllSecondaryLayersMask) != 0) {
        primary_mask &= ~kAllSecondaryLayersMask;
        bindings_.camera_set_culling_mask(camera, primary_mask, nullptr);
    }
    out.culling_mask = primary_mask;
    out.isolated_layer = 0;
    out.owns_unity_objects = false;
    out.zero_render_texture =
        bindings_.camera_get_target_texture(camera, nullptr) == nullptr &&
        bindings_.panel_get_target_texture(panel, nullptr) == nullptr;
    out.currently_visible =
        bindings_.behaviour_get_enabled(camera, nullptr) &&
        bindings_.behaviour_get_enabled(doc, nullptr);
    return out;
}

bool UnityViewProjectionBackend::RefreshPixelSize(ExplicitUnityView& view) const noexcept {
    view.pixel_width = 0;
    view.pixel_height = 0;
    if (!resolved_ || !view.HasExplicitHandles()) {
        return false;
    }
    void* camera = bindings_.gchandle_get_target(view.camera_component_gchandle);
    if (!IsAlive(camera, bindings_.camera_class)) {
        return false;
    }
    const auto width = bindings_.camera_get_pixel_width(camera, nullptr);
    const auto height = bindings_.camera_get_pixel_height(camera, nullptr);
    if (width <= 0 || height <= 0) {
        return false;
    }
    view.pixel_width = width;
    view.pixel_height = height;
    return true;
}

void* UnityViewProjectionBackend::ConstructGameObject(const char* name) const noexcept {
    void* go = bindings_.object_new(bindings_.game_object_class);
    if (go == nullptr) {
        return nullptr;
    }
    void* managed_name = bindings_.string_new(name);
    if (managed_name == nullptr) {
        return nullptr;
    }
    void* params[1] = {managed_name};
    void* exc = nullptr;
    bindings_.runtime_invoke(bindings_.game_object_ctor, go, params, &exc);
    if (exc != nullptr || !IsAlive(go, bindings_.game_object_class)) {
        return nullptr;
    }
    return go;
}

std::optional<ExplicitUnityView> UnityViewProjectionBackend::CreateIsolatedSessionView(
    std::string_view session_tag,
    const ExplicitUnityView& primary_view,
    SceneTeardownStatus& slot_teardown,
    std::string* failure_detail,
    std::size_t slot_index) const {
    if (slot_teardown.IsUnloadPending() && !PollSceneUnloadCompleted(slot_teardown)) {
        if (failure_detail) {
            *failure_detail = "scene_unload_pending";
        }
        return std::nullopt;
    }
    slot_teardown = {};
    auto fail = [&](const char* reason, ExplicitUnityView& partial) -> std::optional<ExplicitUnityView> {
        slot_teardown = BeginDestroyIsolatedSessionView(partial);
        if (failure_detail != nullptr) {
            *failure_detail = reason;
        }
        return std::nullopt;
    };

    ExplicitUnityView view{};
    view.owns_unity_objects = true;
    if (!resolved_ || !bindings_.CanManageIsolatedViews()) {
        return fail("isolated_view_bindings_incomplete", view);
    }
    if (!primary_view.HasExplicitHandles()) {
        return fail("primary_view_handles_invalid", view);
    }
    if (!SessionIsolationLayerMask(slot_index)) {
        return fail("camera_isolation_unavailable", view);
    }

    void* primary_camera = bindings_.gchandle_get_target(primary_view.camera_component_gchandle);
    void* primary_panel = bindings_.gchandle_get_target(primary_view.panel_settings_gchandle);
    if (!IsAlive(primary_camera, bindings_.camera_class) ||
        !IsAlive(primary_panel, bindings_.panel_settings_class)) {
        return fail("primary_view_objects_not_alive", view);
    }

    const std::string tag = session_tag.empty() ? "Secondary" : std::string(session_tag);
    std::wstring scene_wname(L"SingleWindowSession_");
    for (char c : tag) {
        scene_wname.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
    }
    const UnityManagedSpanW span{scene_wname.c_str(), static_cast<std::int32_t>(scene_wname.size())};
    const std::int32_t physics_mode = kLocalPhysicsMode2DAnd3D;

    UnitySceneHandle created_scene = 0;
    bindings_.stripped_icalls.icall_create_scene(&span, &physics_mode, &created_scene);
    if (!bindings_.scene_is_valid(&created_scene, nullptr) || created_scene == primary_view.scene) {
        return fail("scene_create_rejected", view);
    }
    view.scene = created_scene;
    view.distinct_scene = true;

    UnityPhysicsSceneHandle created_physics{};
    bindings_.stripped_icalls.icall_get_physics_scene(&view.scene, &created_physics);
    const UnityPhysicsSceneHandle default_physics = bindings_.physics_get_default_scene(nullptr);
    if (!bindings_.stripped_icalls.icall_is_physics_scene_valid(&created_physics) ||
        created_physics == default_physics) {
        return fail("physics_scene_not_isolated", view);
    }
    view.physics_scene = created_physics;
    view.distinct_physics_scene = true;

    const std::string cam_name = "SingleWindowCamera_" + tag;
    void* cam_go = ConstructGameObject(cam_name.c_str());
    if (cam_go == nullptr) {
        return fail("camera_game_object_create_failed", view);
    }
    view.camera_object_gchandle = bindings_.gchandle_new(cam_go, false);
    if (view.camera_object_gchandle == 0u) {
        bindings_.object_destroy(cam_go, nullptr);
        return fail("camera_game_object_root_failed", view);
    }
    bindings_.game_object_set_active(cam_go, false, nullptr);

    void* cam_type = bindings_.type_get_object(bindings_.class_get_type(bindings_.camera_class));
    void* cam_comp = cam_type ? bindings_.game_object_add_component(cam_go, cam_type, nullptr) : nullptr;
    if (!IsAlive(cam_comp, bindings_.camera_class)) {
        return fail("camera_component_add_failed", view);
    }
    view.camera_component_gchandle = bindings_.gchandle_new(cam_comp, false);
    if (view.camera_component_gchandle == 0u) {
        return fail("camera_component_root_failed", view);
    }

    bindings_.camera_copy_from(cam_comp, primary_camera, nullptr);
    bindings_.camera_set_target_texture(cam_comp, nullptr, nullptr);
    const std::int32_t isolated_layer = SessionIsolationLayer(slot_index);
    const std::int32_t isolated_mask = SessionIsolationLayerMask(slot_index);
    if (!EnsureCameraMask(cam_comp, isolated_layer) || !EnsureCameraMask(primary_camera, 0)) {
        return fail("camera_mask_unconfirmed", view);
    }
    bindings_.behaviour_set_enabled(cam_comp, false, nullptr);
    bindings_.scene_manager_move_game_object(cam_go, view.scene, nullptr);
    // Camera.scene is only supported for editor preview scenes. The GameObject
    // owns the runtime scene, while the verified mask determines what is drawn.
    if (bindings_.game_object_get_scene(cam_go, nullptr) != view.scene) {
        return fail("camera_scene_assignment_failed", view);
    }
    view.camera_moved_to_scene = true;
    view.pixel_width = bindings_.camera_get_pixel_width(cam_comp, nullptr);
    view.pixel_height = bindings_.camera_get_pixel_height(cam_comp, nullptr);
    view.culling_mask = isolated_mask;
    view.isolated_layer = isolated_layer;

    const std::string ui_name = "SingleWindowUi_" + tag;
    void* ui_go = ConstructGameObject(ui_name.c_str());
    if (ui_go == nullptr) {
        return fail("ui_game_object_create_failed", view);
    }
    view.ui_object_gchandle = bindings_.gchandle_new(ui_go, false);
    if (view.ui_object_gchandle == 0u) {
        bindings_.object_destroy(ui_go, nullptr);
        return fail("ui_game_object_root_failed", view);
    }
    bindings_.game_object_set_active(ui_go, false, nullptr);

    void* doc_type = bindings_.type_get_object(bindings_.class_get_type(bindings_.ui_document_class));
    void* ui_doc = doc_type ? bindings_.game_object_add_component(ui_go, doc_type, nullptr) : nullptr;
    if (!IsAlive(ui_doc, bindings_.ui_document_class)) {
        return fail("ui_document_add_failed", view);
    }
    view.ui_document_gchandle = bindings_.gchandle_new(ui_doc, false);
    if (view.ui_document_gchandle == 0u) {
        return fail("ui_document_root_failed", view);
    }

    void* cloned_panel = bindings_.object_instantiate(primary_panel, nullptr);
    if (!IsAlive(cloned_panel, bindings_.panel_settings_class) || cloned_panel == primary_panel) {
        return fail("panel_settings_clone_failed", view);
    }
    view.panel_settings_gchandle = bindings_.gchandle_new(cloned_panel, false);
    if (view.panel_settings_gchandle == 0u) {
        bindings_.object_destroy(cloned_panel, nullptr);
        return fail("panel_settings_root_failed", view);
    }

    bindings_.panel_set_target_texture(cloned_panel, nullptr, nullptr);
    bindings_.document_set_panel_settings(ui_doc, cloned_panel, nullptr);
    // Copy the primary UIDocument's VisualTreeAsset before activating ui_go so Unity
    // materializes Dofus's root UXML hierarchy (including LoadingScreenUI) on rootVisualElement.
    if (bindings_.document_get_visual_tree_asset != nullptr &&
        bindings_.document_set_visual_tree_asset != nullptr) {
        if (void* primary_doc = bindings_.gchandle_get_target(primary_view.ui_document_gchandle)) {
            if (void* vta = bindings_.document_get_visual_tree_asset(primary_doc, nullptr)) {
                bindings_.document_set_visual_tree_asset(ui_doc, vta, nullptr);
            }
        }
    }
    const bool preserve_ui_tree = bindings_.CanPreserveUiTreeVisibility();
    // Keep UIDocument enabled when VisualElement visibility APIs are available so Unity
    // creates and preserves rootVisualElement while the secondary session boots hidden.
    bindings_.behaviour_set_enabled(ui_doc, preserve_ui_tree, nullptr);
    bindings_.scene_manager_move_game_object(ui_go, view.scene, nullptr);
    if (bindings_.game_object_get_scene(ui_go, nullptr) != view.scene) {
        return fail("ui_scene_assignment_failed", view);
    }
    if (view.isolated_layer >= kFirstSecondaryLayer && bindings_.game_object_set_layer != nullptr) {
        bindings_.game_object_set_layer(ui_go, view.isolated_layer, nullptr);
    }
    view.ui_moved_to_scene = true;

    view.zero_render_texture =
        bindings_.camera_get_target_texture(cam_comp, nullptr) == nullptr &&
        bindings_.panel_get_target_texture(cloned_panel, nullptr) == nullptr;
    if (!view.zero_render_texture) {
        return fail("unexpected_render_texture_bound", view);
    }

    bindings_.game_object_set_active(cam_go, true, nullptr);
    bindings_.game_object_set_active(ui_go, true, nullptr);
    if (!ApplyVisibility(view, false)) {
        return fail("initial_visibility_unconfirmed", view);
    }
    return view;
}

bool UnityViewProjectionBackend::ValidateViewTargets(const ExplicitUnityView& view, void* camera) const noexcept {
    void* doc = bindings_.gchandle_get_target(view.ui_document_gchandle);
    void* panel = bindings_.gchandle_get_target(view.panel_settings_gchandle);
    if (!IsAlive(camera, bindings_.camera_class) || !IsAlive(doc, bindings_.ui_document_class) ||
        !IsAlive(panel, bindings_.panel_settings_class) ||
        bindings_.document_get_panel_settings(doc, nullptr) != panel ||
        bindings_.camera_get_target_texture(camera, nullptr) ||
        bindings_.panel_get_target_texture(panel, nullptr)) return false;
    if (!view.owns_unity_objects) return true;
    void* camera_go = bindings_.gchandle_get_target(view.camera_object_gchandle);
    void* ui_go = bindings_.gchandle_get_target(view.ui_object_gchandle);
    return IsAlive(camera_go, bindings_.game_object_class) && IsAlive(ui_go, bindings_.game_object_class) &&
        bindings_.game_object_get_scene && bindings_.game_object_get_scene(camera_go, nullptr) == view.scene &&
        bindings_.game_object_get_scene(ui_go, nullptr) == view.scene;
}

bool UnityViewProjectionBackend::SetRootVisibility(ExplicitUnityView& view, void* root, bool visible) const noexcept {
    // Release active focus and pointer capture before hiding so in-flight gestures and
    // text-input focus cancel cleanly on tab switch without mutating logical SetEnabled state.
    if (!visible) {
        if (bindings_.visual_element_get_focus_controller &&
            bindings_.focus_controller_get_focused_element &&
            bindings_.focusable_blur_immediately) {
            if (void* fc = bindings_.visual_element_get_focus_controller(root, nullptr)) {
                if (void* focused = bindings_.focus_controller_get_focused_element(fc, nullptr)) {
                    bindings_.focusable_blur_immediately(focused, nullptr);
                }
            }
        }
        if (bindings_.visual_element_get_panel &&
            bindings_.pointer_capture_get_element &&
            bindings_.pointer_capture_release_panel) {
            if (void* panel = bindings_.visual_element_get_panel(root, nullptr)) {
                // Unity PointerId.maxPointers is 32 (mouse + touch/pen slots).
                constexpr std::int32_t kMaxUnityPointers = 32;
                for (std::int32_t pid = 0; pid < kMaxUnityPointers; ++pid) {
                    if (bindings_.pointer_capture_get_element(panel, pid, nullptr) != nullptr) {
                        bindings_.pointer_capture_release_panel(panel, pid, nullptr);
                        if (bindings_.pointer_capture_process != nullptr) {
                            bindings_.pointer_capture_process(panel, pid, nullptr);
                        }
                    }
                }
            }
        }
    }
    // Keep layout measurable for popups created before the first focus transfer, and
    // never toggle VisualElement.SetEnabled so hidden session UIs keep their logical state.
    if (bindings_.visual_element_get_style) {
        if (void* style = bindings_.visual_element_get_style(root, nullptr)) {
            if (bindings_.get_opacity && bindings_.set_opacity) {
                if (!visible) {
                    if (!view.saved_opacity) view.saved_opacity = bindings_.get_opacity(style, nullptr);
                    bindings_.set_opacity(style, UnityStyleFloat{}, nullptr);
                } else if (view.saved_opacity) {
                    bindings_.set_opacity(style, *view.saved_opacity, nullptr);
                    view.saved_opacity.reset();
                }
            } else if (bindings_.inline_style_set_display) {
                bindings_.inline_style_set_display(style, UnityStyleDisplayEnum{visible ? 0 : 1, 0}, nullptr);
            }
        }
    }
    bindings_.visual_element_set_visible(root, visible, nullptr);
    if (bindings_.visual_element_set_picking_mode != nullptr) {
        bindings_.visual_element_set_picking_mode(root, visible ? 0 : 1, nullptr);
    }
    return bindings_.visual_element_get_visible(root, nullptr) == visible;
}

bool UnityViewProjectionBackend::HasVisibleTargets(const ExplicitUnityView& view) const noexcept {
    if (!resolved_ || !bindings_.CanCapturePrimary() || !view.HasExplicitHandles()) return false;
    void* camera = bindings_.gchandle_get_target(view.camera_component_gchandle);
    if (!ValidateViewTargets(view, camera) || !bindings_.behaviour_get_enabled(camera, nullptr)) return false;
    void* doc = bindings_.gchandle_get_target(view.ui_document_gchandle);
    if (!bindings_.behaviour_get_enabled(doc, nullptr)) return false;
    if (!bindings_.CanPreserveUiTreeVisibility()) return true;
    void* root = bindings_.document_get_root_element(doc, nullptr);
    return root && bindings_.visual_element_get_visible(root, nullptr);
}

bool UnityViewProjectionBackend::ApplyVisibility(ExplicitUnityView& view, bool visible) const noexcept {
    if (!resolved_ || !bindings_.CanCapturePrimary() || !view.HasExplicitHandles()) {
        return false;
    }
    void* cam = bindings_.gchandle_get_target(view.camera_component_gchandle);
    void* doc = bindings_.gchandle_get_target(view.ui_document_gchandle);
    void* panel = bindings_.gchandle_get_target(view.panel_settings_gchandle);
    if (!IsAlive(cam, bindings_.camera_class) || !IsAlive(doc, bindings_.ui_document_class)) {
        return false;
    }
    void* root = nullptr;
    if (visible) {
        if (!ValidateViewTargets(view, cam) ||
            !EnsureCameraMask(cam, view.isolated_layer)) return false;
        if (view.owns_unity_objects && !SyncSessionSceneLayers(view)) return false;
        view.culling_mask = bindings_.camera_get_culling_mask(cam, nullptr);
    }
    const bool preserve_tree = bindings_.CanPreserveUiTreeVisibility();
    if (preserve_tree) {
        // A disabled document can rebuild its root when it is enabled.
        if (!bindings_.behaviour_get_enabled(doc, nullptr)) {
            bindings_.behaviour_set_enabled(doc, true, nullptr);
        }
        root = bindings_.document_get_root_element(doc, nullptr);
        if (!root) {
            bindings_.behaviour_set_enabled(cam, false, nullptr);
            return false;
        }
    }
    bindings_.behaviour_set_enabled(cam, visible, nullptr);
    const bool cam_state = bindings_.behaviour_get_enabled(cam, nullptr);

    bool ui_confirmed = false;
    if (preserve_tree) {
        // Keep UIDocument enabled and VisualElements logically active so Unity UI Toolkit
        // never destroys or disables Dofus UI layers; hide via VisualElement.visible +
        // opacity + PickingMode.Ignore + PanelSettings.sortingOrder, and release focus/capture.
        if (panel != nullptr && bindings_.panel_set_sorting_order != nullptr) {
            bindings_.panel_set_sorting_order(panel, visible ? 0.0f : -1000.0f, nullptr);
        }
        ui_confirmed = SetRootVisibility(view, root, visible);
    } else {
        bindings_.behaviour_set_enabled(doc, visible, nullptr);
        ui_confirmed = bindings_.behaviour_get_enabled(doc, nullptr) == visible;
    }
    if (cam_state != visible || !ui_confirmed ||
        (visible && !EnsureCameraMask(cam, view.isolated_layer))) {
        if (visible) {
            bindings_.behaviour_set_enabled(cam, false, nullptr);
            if (root) bindings_.visual_element_set_visible(root, false, nullptr);
            else bindings_.behaviour_set_enabled(doc, false, nullptr);
        }
        view.currently_visible = false;
        return false;
    }
    view.currently_visible = visible;
    if (!visible) {
        view.visible_since_render_seq = 0u;
        return SyncHiddenSceneWorldRoots(view, true);
    }
    // Enabling a document can rebuild its root or change the panel during callbacks.
    if (!HasVisibleTargets(view) || !ReleaseSceneInputs(view, true)) {
        ApplyVisibility(view, false);
        return false;
    }
    view.visible_since_render_seq = render_observation_sequence_;
    RestoreSceneVisuals(view);
    return true;
}

void UnityViewProjectionBackend::RecordCameraRendered(
    void* camera, std::uint64_t engine_frame_token) noexcept {
    if (camera == nullptr) {
        return;
    }
    const std::uint64_t seq = ++render_observation_sequence_;
    for (auto& sample : rendered_cameras_) {
        if (sample.camera == camera) {
            sample.frame_token = engine_frame_token;
            sample.sequence = seq;
            return;
        }
    }
    rendered_cameras_[rendered_camera_cursor_] = {camera, engine_frame_token, seq};
    rendered_camera_cursor_ = (rendered_camera_cursor_ + 1u) % kRenderedCameraHistory;
}

bool UnityViewProjectionBackend::HasConfirmedCameraRender(
    const ExplicitUnityView& view, std::optional<std::uint64_t> frame) const noexcept {
    if (!view.currently_visible || !HasVisibleTargets(view)) {
        return false;
    }
    void* camera = bindings_.gchandle_get_target(view.camera_component_gchandle);
    if (camera == nullptr) {
        return false;
    }
    for (const auto& sample : rendered_cameras_) {
        if (sample.camera == camera && sample.sequence > view.visible_since_render_seq &&
            (!frame || sample.frame_token == *frame)) {
            return true;
        }
    }
    return false;
}

void UnityViewProjectionBackend::ResetCameraRenderObservations() noexcept {
    rendered_cameras_ = {};
    rendered_camera_cursor_ = 0u;
    render_observation_sequence_ = 0u;
}

bool UnityViewProjectionBackend::CanShowNeutralLoadingOverlay() const noexcept {
    return resolved_ && bindings_.CanCapturePrimary() && bindings_.CanPreserveUiTreeVisibility() &&
        bindings_.object_new && bindings_.string_new && bindings_.game_object_class &&
        bindings_.game_object_ctor && bindings_.game_object_set_active &&
        bindings_.game_object_add_component && bindings_.object_instantiate &&
        bindings_.object_destroy && bindings_.object_dont_destroy_on_load &&
        bindings_.document_set_panel_settings && bindings_.panel_set_target_texture &&
        bindings_.panel_set_sorting_order && bindings_.visual_element_class &&
        bindings_.visual_element_ctor && bindings_.visual_element_add &&
        bindings_.visual_element_get_style && bindings_.label_class &&
        bindings_.label_ctor_text && bindings_.text_element_set_text;
}

void* UnityViewProjectionBackend::CreateRgbaTexture2D(
    std::int32_t width,
    std::int32_t height,
    const std::uint8_t* rgba_pixels) const noexcept {
    if (!resolved_ || width <= 0 || height <= 0 || rgba_pixels == nullptr ||
        !bindings_.texture2d_class || !bindings_.object_new || !bindings_.runtime_invoke ||
        (!bindings_.texture2d_ctor_4_mi && !bindings_.texture2d_ctor_2_mi) ||
        !bindings_.texture2d_load_raw_2_mi || !bindings_.texture2d_apply_2_mi) {
        return nullptr;
    }
    void* tex = bindings_.object_new(bindings_.texture2d_class);
    if (tex == nullptr) return nullptr;
    void* exc = nullptr;
    if (bindings_.texture2d_ctor_4_mi != nullptr) {
        std::int32_t fmt_rgba32 = 4;  // UnityEngine.TextureFormat.RGBA32
        std::uint8_t mip_chain = 0u;
        void* args[4] = {&width, &height, &fmt_rgba32, &mip_chain};
        bindings_.runtime_invoke(bindings_.texture2d_ctor_4_mi, tex, args, &exc);
    } else {
        void* args[2] = {&width, &height};
        bindings_.runtime_invoke(bindings_.texture2d_ctor_2_mi, tex, args, &exc);
    }
    if (exc != nullptr || !IsAlive(tex, bindings_.texture2d_class)) {
        return nullptr;
    }
    std::intptr_t data_ptr = reinterpret_cast<std::intptr_t>(rgba_pixels);
    std::int32_t byte_len = width * height * 4;
    void* load_args[2] = {&data_ptr, &byte_len};
    exc = nullptr;
    bindings_.runtime_invoke(bindings_.texture2d_load_raw_2_mi, tex, load_args, &exc);
    if (exc != nullptr) {
        bindings_.object_destroy(tex, nullptr);
        return nullptr;
    }
    if (bindings_.texture_set_filter_mode_mi != nullptr) {
        std::int32_t filter_bilinear = 1;  // UnityEngine.FilterMode.Bilinear
        void* fargs[1] = {&filter_bilinear};
        void* fexc = nullptr;
        bindings_.runtime_invoke(bindings_.texture_set_filter_mode_mi, tex, fargs, &fexc);
    }
    std::uint8_t update_mips = 0u;
    std::uint8_t make_unreadable = 1u;
    void* apply_args[2] = {&update_mips, &make_unreadable};
    exc = nullptr;
    bindings_.runtime_invoke(bindings_.texture2d_apply_2_mi, tex, apply_args, &exc);
    if (exc != nullptr) {
        bindings_.object_destroy(tex, nullptr);
        return nullptr;
    }
    return tex;
}

std::optional<NeutralLoadingOverlay> UnityViewProjectionBackend::CreateNeutralLoadingOverlayFromBootstrap(
    std::string_view initial_text,
    float initial_progress) const noexcept {
    if (!CanShowNeutralLoadingOverlay()) {
        return std::nullopt;
    }
    void* doc = FindBootstrapUiDocument(nullptr);
    if (!IsAlive(doc, bindings_.ui_document_class)) {
        return std::nullopt;
    }
    void* primary_panel = bindings_.document_get_panel_settings(doc, nullptr);
    return CreateNeutralLoadingOverlayWithPanel(primary_panel, initial_text, initial_progress);
}

std::optional<NeutralLoadingOverlay> UnityViewProjectionBackend::CreateNeutralLoadingOverlay(
    const ExplicitUnityView& primary_view,
    std::string_view initial_text,
    float initial_progress) const noexcept {
    if (!CanShowNeutralLoadingOverlay() || !primary_view.HasExplicitHandles()) {
        return std::nullopt;
    }
    void* primary_panel = bindings_.gchandle_get_target(primary_view.panel_settings_gchandle);
    return CreateNeutralLoadingOverlayWithPanel(primary_panel, initial_text, initial_progress);
}

std::optional<NeutralLoadingOverlay> UnityViewProjectionBackend::CreateNeutralLoadingOverlayWithPanel(
    void* primary_panel,
    std::string_view initial_text,
    float initial_progress) const noexcept {
    if (!CanShowNeutralLoadingOverlay() || !IsAlive(primary_panel, bindings_.panel_settings_class)) {
        return std::nullopt;
    }

    NeutralLoadingOverlay overlay{};
    auto cleanup = [&]() -> std::optional<NeutralLoadingOverlay> {
        DestroyNeutralLoadingOverlay(overlay);
        return std::nullopt;
    };

    void* go = ConstructGameObject("SingleWindowNeutralLoading");
    if (go == nullptr) return cleanup();
    overlay.go_gchandle = bindings_.gchandle_new(go, false);
    if (overlay.go_gchandle == 0u) {
        bindings_.object_destroy(go, nullptr);
        return cleanup();
    }
    bindings_.game_object_set_active(go, false, nullptr);
    bindings_.object_dont_destroy_on_load(go, nullptr);

    void* doc_type = bindings_.type_get_object(bindings_.class_get_type(bindings_.ui_document_class));
    void* doc = doc_type ? bindings_.game_object_add_component(go, doc_type, nullptr) : nullptr;
    if (!IsAlive(doc, bindings_.ui_document_class)) return cleanup();
    overlay.doc_gchandle = bindings_.gchandle_new(doc, false);
    if (overlay.doc_gchandle == 0u) return cleanup();

    void* panel = bindings_.object_instantiate(primary_panel, nullptr);
    if (!IsAlive(panel, bindings_.panel_settings_class) || panel == primary_panel) return cleanup();
    overlay.panel_gchandle = bindings_.gchandle_new(panel, false);
    if (overlay.panel_gchandle == 0u) {
        bindings_.object_destroy(panel, nullptr);
        return cleanup();
    }

    bindings_.panel_set_target_texture(panel, nullptr, nullptr);
    bindings_.panel_set_sorting_order(panel, 1000.0f, nullptr);
    bindings_.document_set_panel_settings(doc, panel, nullptr);
    bindings_.behaviour_set_enabled(doc, true, nullptr);
    bindings_.game_object_set_active(go, true, nullptr);

    void* root = bindings_.document_get_root_element(doc, nullptr);
    if (root == nullptr) return cleanup();

    auto invoke_style = [&](void* element, const void* setter_mi, void* value_ptr) noexcept {
        if (element == nullptr || setter_mi == nullptr || value_ptr == nullptr) return;
        void* style = bindings_.visual_element_get_style(element, nullptr);
        if (style == nullptr) return;
        void* params[1] = {value_ptr};
        void* exc = nullptr;
        bindings_.runtime_invoke(setter_mi, style, params, &exc);
    };

    auto apply_bg_texture = [&](void* element, void* tex) noexcept -> bool {
        if (element == nullptr || tex == nullptr || !bindings_.style_background_class ||
            !bindings_.style_background_ctor_tex_mi || !bindings_.style_set_background_image_mi ||
            !bindings_.object_unbox) {
            return false;
        }
        void* style = bindings_.visual_element_get_style(element, nullptr);
        if (style == nullptr) return false;
        void* boxed_bg = bindings_.object_new(bindings_.style_background_class);
        if (boxed_bg == nullptr) return false;
        void* raw_bg = bindings_.object_unbox(boxed_bg);
        if (raw_bg == nullptr) return false;
        void* ctor_args[1] = {tex};
        void* exc = nullptr;
        bindings_.runtime_invoke(bindings_.style_background_ctor_tex_mi, raw_bg, ctor_args, &exc);
        if (exc != nullptr) return false;
        void* set_args[1] = {raw_bg};
        bindings_.runtime_invoke(bindings_.style_set_background_image_mi, style, set_args, &exc);
        return exc == nullptr;
    };

    auto set_radius = [&](void* element, float radius_px) noexcept {
        UnityStyleLength r{{radius_px, 0}, 0};
        invoke_style(element, bindings_.style_set_border_tl_radius_mi, &r);
        invoke_style(element, bindings_.style_set_border_tr_radius_mi, &r);
        invoke_style(element, bindings_.style_set_border_bl_radius_mi, &r);
        invoke_style(element, bindings_.style_set_border_br_radius_mi, &r);
    };

    auto make_ve = [&]() -> void* {
        void* ve = bindings_.object_new(bindings_.visual_element_class);
        if (ve == nullptr) return nullptr;
        void* exc = nullptr;
        bindings_.runtime_invoke(bindings_.visual_element_ctor, ve, nullptr, &exc);
        return exc == nullptr ? ve : nullptr;
    };

    void* backdrop = make_ve();
    void* logo = make_ve();
    void* track = make_ve();
    void* fill = make_ve();
    void* label = bindings_.object_new(bindings_.label_class);
    if (!backdrop || !logo || !track || !fill || !label) return cleanup();
    {
        std::string text_copy(initial_text);
        void* managed_text = bindings_.string_new(text_copy.c_str());
        if (managed_text == nullptr) return cleanup();
        void* params[1] = {managed_text};
        void* exc = nullptr;
        bindings_.runtime_invoke(bindings_.label_ctor_text, label, params, &exc);
        if (exc != nullptr) return cleanup();
    }

    overlay.label_gchandle = bindings_.gchandle_new(label, false);
    overlay.fill_gchandle = bindings_.gchandle_new(fill, false);
    if (overlay.label_gchandle == 0u || overlay.fill_gchandle == 0u) return cleanup();

    if (bindings_.visual_element_set_picking_mode != nullptr) {
        bindings_.visual_element_set_picking_mode(root, 1, nullptr);
        bindings_.visual_element_set_picking_mode(backdrop, 1, nullptr);
    }
    if (bindings_.visual_element_set_enabled != nullptr) {
        bindings_.visual_element_set_enabled(root, false, nullptr);
    }

    // Match Multi's SharedDofusSplash visual style inside Unity's own window:
    // Dofus forest-dark canvas (#0C120F), 113x113 Dofus egg icon, 184x4 rounded bar
    // (#627A68 track, #8CB76A -> #C4E78C gradient), and 15px #EDF4EE stage label below.
    UnityStyleDisplayEnum pos_abs{1, 0};             // Position.Absolute
    UnityStyleDisplayEnum align_center{2, 0};        // Align.Center
    UnityStyleDisplayEnum just_center{1, 0};         // Justify.Center
    UnityStyleDisplayEnum overflow_hidden{1, 0};     // Overflow.Hidden
    UnityStyleDisplayEnum text_middle_center{4, 0};  // TextAnchor.MiddleCenter
    UnityStyleLength full_pct{{100.0f, 1}, 0};
    UnityStyleColor bg_dark{{0.047f, 0.071f, 0.059f, 1.0f}, 0};        // #0C120F
    UnityStyleColor text_light{{0.929f, 0.957f, 0.933f, 1.0f}, 0};     // #EDF4EE
    UnityStyleColor track_col{{0.384f, 0.478f, 0.408f, 1.0f}, 0};      // #627A68
    UnityStyleColor fill_fallback{{0.659f, 0.812f, 0.482f, 1.0f}, 0};  // mid #8CB76A..#C4E78C
    UnityStyleLength font_px{{15.0f, 0}, 0};
    UnityStyleLength track_w{{184.0f, 0}, 0};
    UnityStyleLength track_h{{4.0f, 0}, 0};
    UnityStyleLength track_mt{{21.0f, 0}, 0};
    UnityStyleLength label_mt{{12.0f, 0}, 0};

    invoke_style(backdrop, bindings_.style_set_position_mi, &pos_abs);
    invoke_style(backdrop, bindings_.style_set_width_mi, &full_pct);
    invoke_style(backdrop, bindings_.style_set_height_mi, &full_pct);
    invoke_style(backdrop, bindings_.style_set_align_items_mi, &align_center);
    invoke_style(backdrop, bindings_.style_set_justify_content_mi, &just_center);
    invoke_style(backdrop, bindings_.style_set_background_color_mi, &bg_dark);

    bool has_logo = false;
#ifdef _WIN32
    if (bindings_.texture2d_class != nullptr) {
        std::vector<std::uint8_t> icon_rgba;
        if (ExtractProcessAppIconRgba(128, icon_rgba)) {
            if (void* logo_tex = CreateRgbaTexture2D(128, 128, icon_rgba.data())) {
                overlay.logo_tex_gchandle = bindings_.gchandle_new(logo_tex, false);
                if (overlay.logo_tex_gchandle != 0u && apply_bg_texture(logo, logo_tex)) {
                    has_logo = true;
                }
            }
        }
    }
#endif
    UnityStyleLength logo_sz{{has_logo ? 113.0f : 0.0f, 0}, 0};
    invoke_style(logo, bindings_.style_set_width_mi, &logo_sz);
    invoke_style(logo, bindings_.style_set_height_mi, &logo_sz);

    invoke_style(track, bindings_.style_set_width_mi, &track_w);
    invoke_style(track, bindings_.style_set_height_mi, &track_h);
    invoke_style(track, bindings_.style_set_margin_top_mi, &track_mt);
    invoke_style(track, bindings_.style_set_background_color_mi, &track_col);
    invoke_style(track, bindings_.style_set_overflow_mi, &overflow_hidden);
    set_radius(track, 2.0f);

    const float clamped = std::clamp(initial_progress, 0.0f, 1.0f);
    UnityStyleLength fill_w{{clamped * 100.0f, 1}, 0};
    invoke_style(fill, bindings_.style_set_width_mi, &fill_w);
    invoke_style(fill, bindings_.style_set_height_mi, &full_pct);
    set_radius(fill, 2.0f);

    bool has_gradient = false;
    if (bindings_.texture2d_class != nullptr) {
        constexpr std::int32_t kGradW = 64;
        std::uint8_t grad[kGradW * 4]{};
        for (std::int32_t x = 0; x < kGradW; ++x) {
            const float t = static_cast<float>(x) / static_cast<float>(kGradW - 1);
            grad[x * 4 + 0] = static_cast<std::uint8_t>(140.0f + (196.0f - 140.0f) * t + 0.5f);
            grad[x * 4 + 1] = static_cast<std::uint8_t>(183.0f + (231.0f - 183.0f) * t + 0.5f);
            grad[x * 4 + 2] = static_cast<std::uint8_t>(106.0f + (140.0f - 106.0f) * t + 0.5f);
            grad[x * 4 + 3] = 255u;
        }
        if (void* bar_tex = CreateRgbaTexture2D(kGradW, 1, grad)) {
            overlay.bar_tex_gchandle = bindings_.gchandle_new(bar_tex, false);
            if (overlay.bar_tex_gchandle != 0u && apply_bg_texture(fill, bar_tex)) {
                has_gradient = true;
            }
        }
    }
    if (!has_gradient) {
        invoke_style(fill, bindings_.style_set_background_color_mi, &fill_fallback);
    }

    invoke_style(label, bindings_.style_set_color_mi, &text_light);
    invoke_style(label, bindings_.style_set_font_size_mi, &font_px);
    invoke_style(label, bindings_.style_set_margin_top_mi, &label_mt);
    invoke_style(label, bindings_.style_set_unity_text_align_mi, &text_middle_center);

    bindings_.visual_element_add(track, fill, nullptr);
    bindings_.visual_element_add(backdrop, logo, nullptr);
    bindings_.visual_element_add(backdrop, track, nullptr);
    bindings_.visual_element_add(backdrop, label, nullptr);
    bindings_.visual_element_add(root, backdrop, nullptr);

    overlay.last_text = std::string(initial_text);
    overlay.last_progress = clamped;
    overlay.visible = true;
    return overlay;
}

bool UnityViewProjectionBackend::UpdateNeutralLoadingOverlay(
    NeutralLoadingOverlay& overlay,
    std::string_view text,
    float progress) const noexcept {
    if (!resolved_ || !overlay.IsAllocated()) {
        return false;
    }
    if (text != overlay.last_text) {
        if (void* label = bindings_.gchandle_get_target(overlay.label_gchandle);
            label != nullptr && bindings_.string_new && bindings_.text_element_set_text) {
            std::string copy(text);
            if (void* managed = bindings_.string_new(copy.c_str())) {
                bindings_.text_element_set_text(label, managed, nullptr);
                overlay.last_text = std::move(copy);
            }
        }
    }
    const float clamped = std::clamp(progress, 0.0f, 1.0f);
    if (overlay.last_progress < 0.0f || std::fabs(clamped - overlay.last_progress) >= 0.0005f) {
        if (void* fill = bindings_.gchandle_get_target(overlay.fill_gchandle);
            fill != nullptr && bindings_.visual_element_get_style && bindings_.style_set_width_mi) {
            if (void* style = bindings_.visual_element_get_style(fill, nullptr)) {
                UnityStyleLength fill_w{{clamped * 100.0f, 1}, 0};
                void* params[1] = {&fill_w};
                void* exc = nullptr;
                bindings_.runtime_invoke(bindings_.style_set_width_mi, style, params, &exc);
                overlay.last_progress = clamped;
            }
        }
    }
    return true;
}

bool UnityViewProjectionBackend::SetNeutralLoadingOverlayVisible(
    NeutralLoadingOverlay& overlay,
    bool visible) const noexcept {
    if (!resolved_ || !overlay.IsAllocated()) {
        return false;
    }
    void* doc = bindings_.gchandle_get_target(overlay.doc_gchandle);
    if (!IsAlive(doc, bindings_.ui_document_class)) {
        return false;
    }
    if (void* root = bindings_.document_get_root_element(doc, nullptr)) {
        if (bindings_.visual_element_get_style && bindings_.inline_style_set_display) {
            if (void* style = bindings_.visual_element_get_style(root, nullptr)) {
                bindings_.inline_style_set_display(style, UnityStyleDisplayEnum{visible ? 0 : 1, 0}, nullptr);
            }
        }
        if (bindings_.visual_element_set_visible) {
            bindings_.visual_element_set_visible(root, visible, nullptr);
        }
    }
    if (void* panel = bindings_.gchandle_get_target(overlay.panel_gchandle);
        IsAlive(panel, bindings_.panel_settings_class) && bindings_.panel_set_sorting_order) {
        bindings_.panel_set_sorting_order(panel, visible ? 1000.0f : -2000.0f, nullptr);
    }
    overlay.visible = visible;
    return true;
}

void UnityViewProjectionBackend::DestroyNeutralLoadingOverlay(
    NeutralLoadingOverlay& overlay) const noexcept {
    if (!overlay.IsAllocated()) {
        return;
    }
    if (!bindings_.gchandle_free) {
        overlay = {};
        return;
    }
    auto destroy_obj = [&](std::uintptr_t& handle, void* expected_class, bool disable_only) noexcept {
        if (handle == 0u) return;
        if (bindings_.gchandle_get_target) {
            void* obj = bindings_.gchandle_get_target(handle);
            if (obj != nullptr && IsAlive(obj, expected_class)) {
                if (disable_only && bindings_.behaviour_set_enabled) {
                    bindings_.behaviour_set_enabled(obj, false, nullptr);
                } else if (bindings_.object_destroy) {
                    bindings_.object_destroy(obj, nullptr);
                }
            }
        }
        bindings_.gchandle_free(handle);
        handle = 0u;
    };
    if (overlay.label_gchandle != 0u) {
        bindings_.gchandle_free(overlay.label_gchandle);
        overlay.label_gchandle = 0u;
    }
    if (overlay.fill_gchandle != 0u) {
        bindings_.gchandle_free(overlay.fill_gchandle);
        overlay.fill_gchandle = 0u;
    }
    destroy_obj(overlay.doc_gchandle, bindings_.ui_document_class, true);
    destroy_obj(overlay.go_gchandle, bindings_.game_object_class, false);
    destroy_obj(overlay.panel_gchandle, bindings_.panel_settings_class, false);
    destroy_obj(overlay.logo_tex_gchandle, bindings_.texture2d_class, false);
    destroy_obj(overlay.bar_tex_gchandle, bindings_.texture2d_class, false);
    overlay.last_text.clear();
    overlay.last_progress = -1.0f;
    overlay.visible = false;
}

bool UnityViewProjectionBackend::ReleaseCapturedPrimaryView(ExplicitUnityView& view) const noexcept {
    if (view.owns_unity_objects) {
        return false;
    }
    if (!bindings_.gchandle_free) {
        return !view.IsAllocated();
    }
    auto free_handle = [&](std::uintptr_t& h) noexcept {
        if (h != 0u) {
            bindings_.gchandle_free(h);
            h = 0u;
        }
    };
    free_handle(view.camera_object_gchandle);
    free_handle(view.camera_component_gchandle);
    free_handle(view.ui_object_gchandle);
    free_handle(view.ui_document_gchandle);
    free_handle(view.panel_settings_gchandle);
    if (!ReleaseSceneInputs(view, true)) ReleaseSceneInputs(view, false);
    RestoreSceneVisuals(view);
    view.layered_roots.clear();
    view.scene = 0;
    view.currently_visible = false;
    return true;
}

SceneTeardownStatus UnityViewProjectionBackend::BeginDestroyIsolatedSessionView(
    ExplicitUnityView& view) const noexcept {
    SceneTeardownStatus status{};
    if (!view.owns_unity_objects) {
        return status;
    }
    if (!view.IsAllocated()) {
        status.gc_handles_released = true;
        status.scene_unload_observed_complete = true;
        return status;
    }
    if (!resolved_ || !bindings_.gchandle_get_target || !bindings_.gchandle_free) {
        return status;
    }

    auto destroy_and_free = [&](std::uintptr_t& handle, void* expected_class, bool disable_behaviour) noexcept {
        if (handle == 0u) {
            return;
        }
        void* obj = bindings_.gchandle_get_target(handle);
        if (obj != nullptr && IsAlive(obj, expected_class)) {
            if (disable_behaviour && bindings_.behaviour_set_enabled) {
                bindings_.behaviour_set_enabled(obj, false, nullptr);
            } else if (bindings_.object_destroy) {
                bindings_.object_destroy(obj, nullptr);
                status.objects_destroy_requested = true;
            }
        }
        bindings_.gchandle_free(handle);
        handle = 0u;
    };

    ReleaseSceneInputs(view, false);
    // Keep dying-scene visuals suppressed and disable any ScreenSpaceCamera canvases before
    // destroying the camera so nothing flashes fullscreen while UnloadSceneAsync finishes.
    SuppressDyingSceneOverlays(view);
    ReleaseHiddenVisualHandles(view);
    view.layered_roots.clear();
    destroy_and_free(view.camera_component_gchandle, bindings_.camera_class, true);
    destroy_and_free(view.ui_document_gchandle, bindings_.ui_document_class, true);
    destroy_and_free(view.camera_object_gchandle, bindings_.game_object_class, false);
    destroy_and_free(view.ui_object_gchandle, bindings_.game_object_class, false);
    destroy_and_free(view.panel_settings_gchandle, bindings_.panel_settings_class, false);
    status.gc_handles_released = true;

    if (view.scene != 0 && bindings_.scene_is_valid && bindings_.scene_is_loaded &&
        bindings_.scene_manager_unload_async) {
        UnitySceneHandle scene_copy = view.scene;
        if (bindings_.scene_is_valid(&scene_copy, nullptr) &&
            bindings_.scene_is_loaded(&scene_copy, nullptr)) {
            bindings_.scene_manager_unload_async(scene_copy, 0, nullptr);
            status.scene_unload_requested = true;
            status.pending_unload_scene = scene_copy;
            // Poll once without falsely claiming completion if Unity still reports it loaded.
            PollSceneUnloadCompleted(status);
        } else {
            status.scene_unload_observed_complete = true;
        }
    }

    view.scene = 0;
    view.physics_scene = {};
    view.currently_visible = false;
    return status;
}

bool UnityViewProjectionBackend::PollSceneUnloadCompleted(SceneTeardownStatus& status) const noexcept {
    if (status.scene_unload_observed_complete) {
        return true;
    }
    if (status.pending_unload_scene == 0) {
        status.scene_unload_observed_complete = true;
        return true;
    }
    if (!resolved_ || !bindings_.scene_is_valid || !bindings_.scene_is_loaded) {
        return false;
    }
    UnitySceneHandle scene_copy = status.pending_unload_scene;
    const bool still_loaded = bindings_.scene_is_valid(&scene_copy, nullptr) &&
        bindings_.scene_is_loaded(&scene_copy, nullptr);
    if (!still_loaded) {
        status.scene_unload_observed_complete = true;
        status.pending_unload_scene = 0;
        return true;
    }
    return false;
}

}  // namespace single_window::adapters::presentation::unity
