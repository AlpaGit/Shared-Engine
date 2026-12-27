#include "Runtime/Adapters/Presentation/Unity/UnityViewProjection.h"

#include <cstring>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace single_window::adapters::presentation::unity {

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

template <typename Fn>
bool BindIcall(void* (*resolve_icall)(const char*), const char* name, Fn& out) noexcept {
    if (resolve_icall == nullptr || name == nullptr) {
        out = nullptr;
        return false;
    }
    void* ptr = resolve_icall(name);
    if (ptr == nullptr) {
        out = nullptr;
        return false;
    }
    std::memcpy(&out, &ptr, sizeof(out));
    return true;
}
#endif

}  // namespace

bool UnityViewProjectionBindings::CanCapturePrimary() const noexcept {
    const bool has_doc_finder = object_find_objects_by_type_2 != nullptr ||
        object_find_objects_by_type_3 != nullptr ||
        object_find_object_of_type_1 != nullptr;
    return object_get_class && runtime_invoke && class_get_type && type_get_object &&
        gchandle_new && gchandle_get_target && gchandle_free &&
        camera_class && ui_document_class && panel_settings_class &&
        object_is_alive && has_doc_finder &&
        camera_get_main && camera_get_pixel_width && camera_get_pixel_height &&
        camera_get_culling_mask && camera_get_target_texture &&
        document_get_panel_settings && panel_get_target_texture &&
        behaviour_get_enabled && behaviour_set_enabled &&
        scene_is_valid && scene_manager_get_active_scene;
}

bool UnityViewProjectionBindings::CanManageIsolatedViews() const noexcept {
    return CanCapturePrimary() &&
        object_new && string_new &&
        unity_object_class && game_object_class && game_object_ctor &&
        object_instantiate && object_destroy &&
        camera_set_target_texture && camera_set_culling_mask && camera_copy_from &&
        document_set_panel_settings && panel_set_target_texture &&
        game_object_set_active && game_object_add_component &&
        game_object_get_scene && scene_is_loaded && scene_manager_move_game_object &&
        scene_manager_unload_async && physics_get_default_scene &&
        stripped_icalls.Complete();
}

UnityViewProjectionBackend::UnityViewProjectionBackend(void* game_assembly_module) noexcept
    : game_assembly_module_(game_assembly_module) {}

UnityViewProjectionBackend::UnityViewProjectionBackend(UnityViewProjectionBindings bindings) noexcept
    : bindings_(bindings),
      isolation_kind_(bindings.stripped_icalls.Complete()
                          ? SceneIsolationBackendKind::StrippedIcallWorkaround
                          : SceneIsolationBackendKind::Unavailable),
      resolved_(bindings.CanCapturePrimary()) {}

UnityViewProjectionBackend::~UnityViewProjectionBackend() {
    UninstallRenderObserver();
    if (scratch_root_list_gchandle_ != 0u && bindings_.gchandle_free != nullptr) {
        bindings_.gchandle_free(scratch_root_list_gchandle_);
        scratch_root_list_gchandle_ = 0u;
    }
}

UnityPresentationResolveResult UnityViewProjectionBackend::ResolveSymbols() {
    UnityPresentationResolveResult out{};
    if (game_assembly_module_ == nullptr && bindings_.CanCapturePrimary()) {
        resolved_ = true;
        out.ok = true;
        out.can_discover_ui_document = true;
        out.can_create_isolated_scene = bindings_.CanManageIsolatedViews();
        out.scene_isolation_backend = isolation_kind_;
        out.detail = "Using pre-bound Unity presentation bindings.";
        return out;
    }

    resolved_ = false;
    isolation_kind_ = SceneIsolationBackendKind::Unavailable;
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
    const void* (*class_get_method)(void*, const char*, int) = nullptr;
    void* (*class_get_field)(void*, const char*) = nullptr;
    const void* (*class_get_methods)(void*, void**) = nullptr;
    const char* (*method_get_name)(const void*) = nullptr;
    std::uint32_t (*method_get_param_count)(const void*) = nullptr;
    const void* (*method_get_param)(const void*, std::uint32_t) = nullptr;
    void* (*class_from_type)(const void*) = nullptr;
    void* (*resolve_icall)(const char*) = nullptr;

    if (!LoadExport(mod, "il2cpp_domain_get", domain_get) ||
        !LoadExport(mod, "il2cpp_domain_get_assemblies", domain_get_assemblies) ||
        !LoadExport(mod, "il2cpp_assembly_get_image", assembly_get_image) ||
        !LoadExport(mod, "il2cpp_class_from_name", class_from_name) ||
        !LoadExport(mod, "il2cpp_class_get_method_from_name", class_get_method) ||
        !LoadExport(mod, "il2cpp_class_get_methods", class_get_methods) ||
        !LoadExport(mod, "il2cpp_method_get_name", method_get_name) ||
        !LoadExport(mod, "il2cpp_method_get_param_count", method_get_param_count) ||
        !LoadExport(mod, "il2cpp_method_get_param", method_get_param) ||
        !LoadExport(mod, "il2cpp_class_from_type", class_from_type) ||
        !LoadExport(mod, "il2cpp_resolve_icall", resolve_icall) ||
        !LoadExport(mod, "il2cpp_object_new", bindings_.object_new) ||
        !LoadExport(mod, "il2cpp_object_get_class", bindings_.object_get_class) ||
        !LoadExport(mod, "il2cpp_runtime_invoke", bindings_.runtime_invoke) ||
        !LoadExport(mod, "il2cpp_string_new", bindings_.string_new) ||
        !LoadExport(mod, "il2cpp_class_get_type", bindings_.class_get_type) ||
        !LoadExport(mod, "il2cpp_type_get_object", bindings_.type_get_object) ||
        !LoadExport(mod, "il2cpp_array_length", bindings_.array_length) ||
        !LoadExport(mod, "il2cpp_array_object_header_size", bindings_.array_header_size) ||
        !LoadExport(mod, "il2cpp_gchandle_new", bindings_.gchandle_new) ||
        !LoadExport(mod, "il2cpp_gchandle_get_target", bindings_.gchandle_get_target) ||
        !LoadExport(mod, "il2cpp_gchandle_free", bindings_.gchandle_free)) {
        out.detail = "Required IL2CPP exports are missing for Unity presentation bindings.";
        return out;
    }
    LoadExport(mod, "il2cpp_object_unbox", bindings_.object_unbox);
    LoadExport(mod, "il2cpp_class_get_field_from_name", class_get_field);
    LoadExport(mod, "il2cpp_field_get_value", bindings_.field_get_value);
    LoadExport(mod, "il2cpp_field_set_value", bindings_.field_set_value);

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

    auto find_method_with_first_param = [&](void* klass, const char* name, std::uint32_t argc, void* p0_class) -> const void* {
        if (klass == nullptr || p0_class == nullptr) {
            return nullptr;
        }
        void* iter = nullptr;
        while (const void* m = class_get_methods(klass, &iter)) {
            if (std::strcmp(method_get_name(m), name) == 0 &&
                method_get_param_count(m) == argc &&
                class_from_type(method_get_param(m, 0u)) == p0_class) {
                return m;
            }
        }
        return nullptr;
    };

    bindings_.unity_object_class = find_class("UnityEngine", "Object");
    bindings_.game_object_class = find_class("UnityEngine", "GameObject");
    bindings_.camera_class = find_class("UnityEngine", "Camera");
    bindings_.ui_document_class = find_class("UnityEngine.UIElements", "UIDocument");
    bindings_.panel_settings_class = find_class("UnityEngine.UIElements", "PanelSettings");
    void* behaviour_class = find_class("UnityEngine", "Behaviour");
    void* scene_class = find_class("UnityEngine.SceneManagement", "Scene");
    void* scene_manager_class = find_class("UnityEngine.SceneManagement", "SceneManager");
    void* physics_class = find_class("UnityEngine", "Physics");
    void* system_type_class = find_class("System", "Type");
    void* system_string_class = find_class("System", "String");

    if (!bindings_.unity_object_class || !bindings_.game_object_class || !bindings_.camera_class ||
        !bindings_.ui_document_class || !bindings_.panel_settings_class || !behaviour_class ||
        !scene_class || !scene_manager_class || !physics_class || !system_type_class || !system_string_class) {
        out.detail = "One or more public Unity presentation classes could not be resolved.";
        return out;
    }

    bindings_.game_object_ctor = find_method_with_first_param(
        bindings_.game_object_class, ".ctor", 1u, system_string_class);

    BindMethodPointer(class_get_method(bindings_.unity_object_class, "op_Implicit", 1), bindings_.object_is_alive);
    BindMethodPointer(
        find_method_with_first_param(bindings_.unity_object_class, "Instantiate", 1u, bindings_.unity_object_class),
        bindings_.object_instantiate);
    BindMethodPointer(class_get_method(bindings_.unity_object_class, "Destroy", 1), bindings_.object_destroy);
    BindMethodPointer(class_get_method(bindings_.unity_object_class, "DontDestroyOnLoad", 1),
                      bindings_.object_dont_destroy_on_load);

    bindings_.object_find_objects_by_type_2 = find_method_with_first_param(
        bindings_.unity_object_class, "FindObjectsByType", 2u, system_type_class);
    bindings_.object_find_objects_by_type_3 = find_method_with_first_param(
        bindings_.unity_object_class, "FindObjectsByType", 3u, system_type_class);
    bindings_.object_find_object_of_type_1 = find_method_with_first_param(
        bindings_.unity_object_class, "FindObjectOfType", 1u, system_type_class);

    BindMethodPointer(class_get_method(bindings_.camera_class, "get_main", 0), bindings_.camera_get_main);
    BindMethodPointer(class_get_method(bindings_.camera_class, "get_pixelWidth", 0), bindings_.camera_get_pixel_width);
    BindMethodPointer(class_get_method(bindings_.camera_class, "get_pixelHeight", 0), bindings_.camera_get_pixel_height);
    BindMethodPointer(class_get_method(bindings_.camera_class, "get_cullingMask", 0), bindings_.camera_get_culling_mask);
    BindMethodPointer(class_get_method(bindings_.camera_class, "set_cullingMask", 1), bindings_.camera_set_culling_mask);
    BindMethodPointer(class_get_method(bindings_.camera_class, "get_allCamerasCount", 0), bindings_.camera_get_all_cameras_count);
    BindMethodPointer(class_get_method(bindings_.camera_class, "get_allCameras", 0), bindings_.camera_get_all_cameras);
    BindMethodPointer(class_get_method(bindings_.camera_class, "get_targetTexture", 0), bindings_.camera_get_target_texture);
    BindMethodPointer(class_get_method(bindings_.camera_class, "set_targetTexture", 1), bindings_.camera_set_target_texture);
    BindMethodPointer(class_get_method(bindings_.camera_class, "get_scene", 0), bindings_.camera_get_scene);
    BindMethodPointer(class_get_method(bindings_.camera_class, "set_scene", 1), bindings_.camera_set_scene);
    BindMethodPointer(class_get_method(bindings_.camera_class, "CopyFrom", 1), bindings_.camera_copy_from);

    BindMethodPointer(class_get_method(bindings_.ui_document_class, "get_panelSettings", 0), bindings_.document_get_panel_settings);
    BindMethodPointer(class_get_method(bindings_.ui_document_class, "set_panelSettings", 1), bindings_.document_set_panel_settings);
    BindMethodPointer(class_get_method(bindings_.ui_document_class, "get_visualTreeAsset", 0), bindings_.document_get_visual_tree_asset);
    BindMethodPointer(class_get_method(bindings_.ui_document_class, "set_visualTreeAsset", 1), bindings_.document_set_visual_tree_asset);
    BindMethodPointer(class_get_method(bindings_.ui_document_class, "get_rootVisualElement", 0), bindings_.document_get_root_element);

    BindMethodPointer(class_get_method(bindings_.panel_settings_class, "get_targetTexture", 0), bindings_.panel_get_target_texture);
    BindMethodPointer(class_get_method(bindings_.panel_settings_class, "set_targetTexture", 1), bindings_.panel_set_target_texture);
    BindMethodPointer(class_get_method(bindings_.panel_settings_class, "set_sortingOrder", 1), bindings_.panel_set_sorting_order);

    if (void* ve_class = find_class("UnityEngine.UIElements", "VisualElement")) {
        bindings_.visual_element_class = ve_class;
        bindings_.visual_element_ctor = class_get_method(ve_class, ".ctor", 0);
        BindMethodPointer(find_method_with_first_param(ve_class, "Add", 1u, ve_class), bindings_.visual_element_add);
        BindMethodPointer(class_get_method(ve_class, "get_visible", 0), bindings_.visual_element_get_visible);
        BindMethodPointer(class_get_method(ve_class, "set_visible", 1), bindings_.visual_element_set_visible);
        BindMethodPointer(class_get_method(ve_class, "set_pickingMode", 1), bindings_.visual_element_set_picking_mode);
        BindMethodPointer(class_get_method(ve_class, "SetEnabled", 1), bindings_.visual_element_set_enabled);
        BindMethodPointer(class_get_method(ve_class, "get_style", 0), bindings_.visual_element_get_style);
        BindMethodPointer(class_get_method(ve_class, "get_panel", 0), bindings_.visual_element_get_panel);
        BindMethodPointer(class_get_method(ve_class, "get_focusController", 0),
                          bindings_.visual_element_get_focus_controller);
    }
    if (void* fc_class = find_class("UnityEngine.UIElements", "FocusController")) {
        BindMethodPointer(class_get_method(fc_class, "get_focusedElement", 0),
                          bindings_.focus_controller_get_focused_element);
    }
    if (void* focusable_class = find_class("UnityEngine.UIElements", "Focusable")) {
        if (!BindMethodPointer(class_get_method(focusable_class, "BlurImmediately", 0),
                               bindings_.focusable_blur_immediately)) {
            BindMethodPointer(class_get_method(focusable_class, "Blur", 0),
                              bindings_.focusable_blur_immediately);
        }
    }
    if (void* ipanel_class = find_class("UnityEngine.UIElements", "IPanel")) {
        if (void* capture_helper = find_class("UnityEngine.UIElements", "PointerCaptureHelper")) {
            BindMethodPointer(
                find_method_with_first_param(capture_helper, "GetCapturingElement", 2u, ipanel_class),
                bindings_.pointer_capture_get_element);
            BindMethodPointer(
                find_method_with_first_param(capture_helper, "ReleasePointer", 2u, ipanel_class),
                bindings_.pointer_capture_release_panel);
            BindMethodPointer(
                find_method_with_first_param(capture_helper, "ProcessPointerCapture", 2u, ipanel_class),
                bindings_.pointer_capture_process);
        }
    }
    if (void* label_class = find_class("UnityEngine.UIElements", "Label")) {
        bindings_.label_class = label_class;
        bindings_.label_ctor_text = find_method_with_first_param(label_class, ".ctor", 1u, system_string_class);
    }
    if (void* text_class = find_class("UnityEngine.UIElements", "TextElement")) {
        BindMethodPointer(class_get_method(text_class, "set_text", 1), bindings_.text_element_set_text);
    }
    if (void* style_class = find_class("UnityEngine.UIElements", "InlineStyleAccess")) {
        BindMethodPointer(class_get_method(style_class, "UnityEngine.UIElements.IStyle.get_opacity", 0), bindings_.get_opacity);
        BindMethodPointer(class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_opacity", 1), bindings_.set_opacity);
        BindMethodPointer(
            class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_display", 1),
            bindings_.inline_style_set_display);
        bindings_.style_set_background_color_mi =
            class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_backgroundColor", 1);
        bindings_.style_set_color_mi =
            class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_color", 1);
        bindings_.style_set_width_mi =
            class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_width", 1);
        bindings_.style_set_height_mi =
            class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_height", 1);
        bindings_.style_set_position_mi =
            class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_position", 1);
        bindings_.style_set_align_items_mi =
            class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_alignItems", 1);
        bindings_.style_set_justify_content_mi =
            class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_justifyContent", 1);
        bindings_.style_set_font_size_mi =
            class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_fontSize", 1);
        bindings_.style_set_margin_top_mi =
            class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_marginTop", 1);
        bindings_.style_set_border_tl_radius_mi =
            class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_borderTopLeftRadius", 1);
        bindings_.style_set_border_tr_radius_mi =
            class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_borderTopRightRadius", 1);
        bindings_.style_set_border_bl_radius_mi =
            class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_borderBottomLeftRadius", 1);
        bindings_.style_set_border_br_radius_mi =
            class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_borderBottomRightRadius", 1);
        bindings_.style_set_overflow_mi =
            class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_overflow", 1);
        bindings_.style_set_background_image_mi =
            class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_backgroundImage", 1);
        bindings_.style_set_unity_font_style_mi =
            class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_unityFontStyleAndWeight", 1);
        bindings_.style_set_unity_text_align_mi =
            class_get_method(style_class, "UnityEngine.UIElements.IStyle.set_unityTextAlign", 1);
    }
    if (void* tex2d_class = find_class("UnityEngine", "Texture2D")) {
        bindings_.texture2d_class = tex2d_class;
        bindings_.texture2d_ctor_2_mi = class_get_method(tex2d_class, ".ctor", 2);
        void* tex_format_class = find_class("UnityEngine", "TextureFormat");
        if (tex_format_class != nullptr) {
            void* iter = nullptr;
            while (const void* m = class_get_methods(tex2d_class, &iter)) {
                if (std::strcmp(method_get_name(m), ".ctor") == 0 &&
                    method_get_param_count(m) == 4u &&
                    class_from_type(method_get_param(m, 2u)) == tex_format_class) {
                    bindings_.texture2d_ctor_4_mi = m;
                    break;
                }
            }
        }
        bindings_.texture2d_load_raw_2_mi = class_get_method(tex2d_class, "LoadRawTextureData", 2);
        bindings_.texture2d_apply_2_mi = class_get_method(tex2d_class, "Apply", 2);
        if (void* tex_base_class = find_class("UnityEngine", "Texture")) {
            bindings_.texture_set_filter_mode_mi = class_get_method(tex_base_class, "set_filterMode", 1);
        }
    }
    if (void* style_bg_class = find_class("UnityEngine.UIElements", "StyleBackground");
        style_bg_class != nullptr && bindings_.texture2d_class != nullptr) {
        bindings_.style_background_class = style_bg_class;
        bindings_.style_background_ctor_tex_mi =
            find_method_with_first_param(style_bg_class, ".ctor", 1u, bindings_.texture2d_class);
    }
    if (void* rpm_class = find_class("UnityEngine.Rendering", "RenderPipelineManager")) {
        bindings_.rpm_add_begin_camera_mi = class_get_method(rpm_class, "add_beginCameraRendering", 1);
        bindings_.rpm_remove_begin_camera_mi = class_get_method(rpm_class, "remove_beginCameraRendering", 1);
        bindings_.rpm_begin_camera_signature_mi = class_get_method(rpm_class, "BeginCameraRendering", 2);
        bindings_.rpm_add_end_camera_mi = class_get_method(rpm_class, "add_endCameraRendering", 1);
        bindings_.rpm_remove_end_camera_mi = class_get_method(rpm_class, "remove_endCameraRendering", 1);
        bindings_.rpm_end_camera_signature_mi = class_get_method(rpm_class, "EndCameraRendering", 2);
        if (bindings_.rpm_add_end_camera_mi != nullptr) {
            if (const void* param_type = method_get_param(bindings_.rpm_add_end_camera_mi, 0u)) {
                bindings_.rpm_end_camera_delegate_class = class_from_type(param_type);
                if (bindings_.rpm_end_camera_delegate_class != nullptr) {
                    bindings_.rpm_end_camera_delegate_ctor_mi =
                        class_get_method(bindings_.rpm_end_camera_delegate_class, ".ctor", 2);
                }
            }
        }
    }
    if (class_get_field != nullptr) {
        if (void* delegate_class = find_class("System", "Delegate")) {
            bindings_.delegate_invoke_impl_field = class_get_field(delegate_class, "invoke_impl");
        }
    }

    BindMethodPointer(class_get_method(behaviour_class, "get_enabled", 0), bindings_.behaviour_get_enabled);
    BindMethodPointer(class_get_method(behaviour_class, "set_enabled", 1), bindings_.behaviour_set_enabled);
    BindMethodPointer(class_get_method(bindings_.game_object_class, "SetActive", 1), bindings_.game_object_set_active);
    bindings_.renderer_class = find_class("UnityEngine", "Renderer");
    bindings_.canvas_class = find_class("UnityEngine", "Canvas");
    if (void* input = find_class("UnityEngine.InputSystem", "PlayerInput")) {
        if (BindMethodPointer(class_get_method(input, "get_inputIsActive", 0), bindings_.input_active) &&
            BindMethodPointer(class_get_method(input, "ActivateInput", 0), bindings_.activate_input) &&
            BindMethodPointer(class_get_method(input, "DeactivateInput", 0), bindings_.deactivate_input)) {
            bindings_.player_input_class = input;
        }
    }
    if (bindings_.canvas_class) {
        BindMethodPointer(class_get_method(bindings_.canvas_class, "get_isRootCanvas", 0), bindings_.canvas_get_is_root_canvas);
        BindMethodPointer(class_get_method(bindings_.canvas_class, "get_renderMode", 0), bindings_.canvas_get_render_mode);
        BindMethodPointer(class_get_method(bindings_.canvas_class, "set_renderMode", 1), bindings_.canvas_set_render_mode);
        BindMethodPointer(class_get_method(bindings_.canvas_class, "get_worldCamera", 0), bindings_.canvas_get_world_camera);
        BindMethodPointer(class_get_method(bindings_.canvas_class, "set_worldCamera", 1), bindings_.canvas_set_world_camera);
        BindMethodPointer(class_get_method(bindings_.canvas_class, "get_planeDistance", 0), bindings_.canvas_get_plane_distance);
        BindMethodPointer(class_get_method(bindings_.canvas_class, "set_planeDistance", 1), bindings_.canvas_set_plane_distance);
        BindMethodPointer(class_get_method(bindings_.camera_class, "get_nearClipPlane", 0), bindings_.camera_get_near_clip_plane);
        BindMethodPointer(class_get_method(bindings_.camera_class, "get_farClipPlane", 0), bindings_.camera_get_far_clip_plane);
    }
    if (void* component_class = find_class("UnityEngine", "Component")) {
        BindMethodPointer(class_get_method(component_class, "get_gameObject", 0),
                          bindings_.component_get_game_object);
    }
    if (bindings_.renderer_class) {
        BindMethodPointer(class_get_method(bindings_.renderer_class, "get_enabled", 0),
                          bindings_.renderer_get_enabled);
        BindMethodPointer(class_get_method(bindings_.renderer_class, "set_enabled", 1),
                          bindings_.renderer_set_enabled);
        BindMethodPointer(find_method_with_first_param(
            bindings_.game_object_class, "GetComponentsInChildren", 2u, system_type_class),
            bindings_.get_components_in_children);
    }
    BindMethodPointer(
        find_method_with_first_param(bindings_.game_object_class, "AddComponent", 1u, system_type_class),
        bindings_.game_object_add_component);
    BindMethodPointer(class_get_method(bindings_.game_object_class, "get_scene", 0), bindings_.game_object_get_scene);
    BindMethodPointer(class_get_method(bindings_.game_object_class, "get_layer", 0), bindings_.game_object_get_layer);
    BindMethodPointer(class_get_method(bindings_.game_object_class, "set_layer", 1), bindings_.game_object_set_layer);

    BindMethodPointer(class_get_method(scene_class, "IsValid", 0), bindings_.scene_is_valid);
    BindMethodPointer(class_get_method(scene_class, "get_isLoaded", 0), bindings_.scene_is_loaded);
    BindMethodPointer(class_get_method(scene_class, "get_rootCount", 0), bindings_.scene_get_root_count);
    if (const void* get_roots_mi = class_get_method(scene_class, "GetRootGameObjects", 1)) {
        BindMethodPointer(get_roots_mi, bindings_.scene_get_root_game_objects);
        if (const void* list_param_type = method_get_param(get_roots_mi, 0u)) {
            if (void* list_cls = class_from_type(list_param_type)) {
                bindings_.game_object_list_class = list_cls;
                bindings_.game_object_list_ctor = class_get_method(list_cls, ".ctor", 0);
                // List<GameObject> methods use IL2CPP generic sharing and require their MethodInfo*.
                bindings_.game_object_list_get_count_mi = class_get_method(list_cls, "get_Count", 0);
                bindings_.game_object_list_get_item_mi = class_get_method(list_cls, "get_Item", 1);
                bindings_.game_object_list_clear_mi = class_get_method(list_cls, "Clear", 0);
                BindMethodPointer(bindings_.game_object_list_get_count_mi, bindings_.game_object_list_get_count);
                BindMethodPointer(bindings_.game_object_list_get_item_mi, bindings_.game_object_list_get_item);
                BindMethodPointer(bindings_.game_object_list_clear_mi, bindings_.game_object_list_clear);
            }
        }
    }
    BindMethodPointer(class_get_method(scene_manager_class, "GetActiveScene", 0), bindings_.scene_manager_get_active_scene);
    BindMethodPointer(class_get_method(scene_manager_class, "MoveGameObjectToScene", 2), bindings_.scene_manager_move_game_object);
    BindMethodPointer(
        find_method_with_first_param(scene_manager_class, "UnloadSceneAsync", 2u, scene_class),
        bindings_.scene_manager_unload_async);
    BindMethodPointer(class_get_method(physics_class, "get_defaultPhysicsScene", 0), bindings_.physics_get_default_scene);

    // Temporary PoC workaround: Dofus IL2CPP strips CreateSceneParameters and PhysicsSceneExtensions.
    // Confined strictly to UnityStrippedSceneIcallWorkaround so Ankama's C# host replaces it with
    // public SceneManager.CreateScene(string, CreateSceneParameters) and Scene.GetPhysicsScene().
    BindIcall(resolve_icall, "UnityEngine.SceneManagement.SceneManager::CreateScene_Injected",
              bindings_.stripped_icalls.icall_create_scene);
    BindIcall(resolve_icall, "UnityEngine.PhysicsSceneExtensions::GetPhysicsScene_Internal_Injected",
              bindings_.stripped_icalls.icall_get_physics_scene);
    BindIcall(resolve_icall, "UnityEngine.PhysicsScene::IsValid_Internal_Injected",
              bindings_.stripped_icalls.icall_is_physics_scene_valid);
    BindIcall(resolve_icall, "UnityEngine.Application::set_runInBackground",
              bindings_.app_set_run_in_background);

    if (bindings_.stripped_icalls.Complete()) {
        isolation_kind_ = SceneIsolationBackendKind::StrippedIcallWorkaround;
    }

    out.can_discover_ui_document =
        bindings_.object_find_objects_by_type_2 != nullptr ||
        bindings_.object_find_objects_by_type_3 != nullptr ||
        bindings_.object_find_object_of_type_1 != nullptr;
    out.can_create_isolated_scene = bindings_.CanManageIsolatedViews();
    out.scene_isolation_backend = isolation_kind_;
    out.ok = bindings_.CanCapturePrimary();
    resolved_ = out.ok;
    if (!out.ok) {
        out.detail = "One or more public Unity primary-view methods could not be resolved.";
    } else if (!out.can_create_isolated_scene) {
        out.detail = "Primary capture resolved, but isolated scene bindings are incomplete.";
    } else {
        out.detail = "Unity presentation bindings resolved (scene isolation via temporary stripped-icall workaround).";
    }
    return out;
#else
    out.detail = "UnityViewProjectionBackend IL2CPP resolution is supported only on Windows x64.";
    return out;
#endif
}

}  // namespace single_window::adapters::presentation::unity
