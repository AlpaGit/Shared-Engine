#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace single_window::adapters::presentation::unity {

// Public Unity Scene and PhysicsScene value layouts (no UnityPlayer.dll binary scanning).
using UnitySceneHandle = std::int32_t;

// Dofus TagManager leaves Unity layers 16..30 unused; reserve layers 23..30 for
// secondary sessions 1..8 so standalone cameras isolate rendering via public cullingMask.
inline constexpr std::int32_t kFirstSecondaryLayer = 23;
inline constexpr std::int32_t kMaxSecondaryLayer = 30;
inline constexpr std::int32_t kAllSecondaryLayersMask =
    static_cast<std::int32_t>(0x7FFFFFFFu & ~((1u << kFirstSecondaryLayer) - 1u));

inline constexpr std::int32_t SessionIsolationLayer(std::size_t slot_index) noexcept {
    if (slot_index == 0u || slot_index > 8u) {
        return 0;
    }
    return 31 - static_cast<std::int32_t>(slot_index);
}

inline constexpr std::int32_t SessionIsolationLayerMask(std::size_t slot_index) noexcept {
    const std::int32_t layer = SessionIsolationLayer(slot_index);
    return layer >= kFirstSecondaryLayer && layer <= kMaxSecondaryLayer
        ? static_cast<std::int32_t>(1u << layer)
        : 0;
}

struct UnityPhysicsSceneHandle {
    std::uint32_t index = 0u;
    std::uint32_t version = 0u;

    bool operator==(const UnityPhysicsSceneHandle& other) const noexcept {
        return index == other.index && version == other.version;
    }
    bool operator!=(const UnityPhysicsSceneHandle& other) const noexcept {
        return !(*this == other);
    }
};

struct UnityManagedSpanW {
    const wchar_t* text = nullptr;
    std::int32_t length = 0;
};
struct UnityStyleFloat {
    float value = 0;
    std::int32_t keyword = 0;
};
struct UnityStyleDisplayEnum {
    std::int32_t value = 0;    // 0 = DisplayStyle.Flex, 1 = DisplayStyle.None
    std::int32_t keyword = 0;  // 0 = StyleKeyword.Undefined
};
struct UnityColor {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
};
struct UnityStyleColor {
    UnityColor value{};
    std::int32_t keyword = 0;  // 0 = StyleKeyword.Undefined
};
struct UnityLength {
    float value = 0.0f;
    std::int32_t unit = 0;     // 0 = Pixel, 1 = Percent
};
struct UnityStyleLength {
    UnityLength value{};
    std::int32_t keyword = 0;  // 0 = StyleKeyword.Undefined
};
static_assert(sizeof(UnityPhysicsSceneHandle) == 8u);
static_assert(sizeof(UnityManagedSpanW) == 16u);
static_assert(sizeof(UnityStyleDisplayEnum) == 8u);
static_assert(sizeof(UnityStyleColor) == 20u);
static_assert(sizeof(UnityStyleLength) == 12u);

// Distinguishes pure public managed Unity C# APIs from the temporary PoC icall
// workaround needed only when a compiled client strips CreateSceneParameters /
// PhysicsSceneExtensions (replaced by public C# APIs in Ankama's Unity project).
enum class SceneIsolationBackendKind : std::uint8_t {
    Unavailable = 0,
    PublicManagedApi = 1,
    StrippedIcallWorkaround = 2,
};

inline constexpr const char* SceneIsolationBackendKindName(SceneIsolationBackendKind kind) noexcept {
    switch (kind) {
        case SceneIsolationBackendKind::Unavailable: return "unavailable";
        case SceneIsolationBackendKind::PublicManagedApi: return "public_managed_api";
        case SceneIsolationBackendKind::StrippedIcallWorkaround: return "stripped_icall_workaround";
    }
    return "unknown";
}

enum class SceneVisualKind : std::uint8_t { Renderer, Canvas, Document };

struct HiddenVisual {
    std::uintptr_t handle = 0u;
    SceneVisualKind kind = SceneVisualKind::Renderer;
    void* raw = nullptr;
};

// Explicitly owned, 64-bit GC-pinned reference to one session's Camera, UIDocument,
// PanelSettings, and Scene. Eliminates global Camera.main / FindObjectsByType lookups
// once captured (primary session) or created (secondary session).
struct ExplicitUnityView {
    UnitySceneHandle scene = 0;
    UnityPhysicsSceneHandle physics_scene{};

    // Unity 6000.3 IL2CPP (x64) uses pointer-sized 64-bit GC handles (std::uintptr_t).
    std::uintptr_t camera_object_gchandle = 0u;
    std::uintptr_t camera_component_gchandle = 0u;
    std::uintptr_t ui_object_gchandle = 0u;
    std::uintptr_t ui_document_gchandle = 0u;
    std::uintptr_t panel_settings_gchandle = 0u;
    // A pooled renderer may change parents without changing its owning scene.
    std::vector<std::uintptr_t> hidden_roots;
    std::vector<HiddenVisual> hidden_visuals;
    std::vector<std::uintptr_t> paused_inputs;
    // Non-owning snapshot of root GameObject pointers already layered by SyncSessionSceneLayers.
    std::vector<void*> layered_roots;
    std::optional<UnityStyleFloat> saved_opacity;

    std::int32_t pixel_width = 0;
    std::int32_t pixel_height = 0;
    std::int32_t culling_mask = 0;
    std::int32_t isolated_layer = 0;
    std::uint32_t last_hidden_root_count = 0u;
    std::uint32_t last_hidden_renderer_count = 0u;
    std::uint32_t last_hidden_canvas_count = 0u;
    std::uint32_t camera_canvas_count = 0u;
    std::uint32_t last_hidden_document_count = 0u;
    std::uint32_t last_layered_root_count = 0u;

    // True for secondary views created by this adapter (must be Object.Destroy'd and
    // unloaded on teardown); false for the captured primary view (handles freed only).
    bool owns_unity_objects = false;
    bool distinct_scene = false;
    bool distinct_physics_scene = false;
    bool camera_moved_to_scene = false;
    bool ui_moved_to_scene = false;
    bool zero_render_texture = false;
    bool currently_visible = false;
    std::uint64_t visible_since_render_seq = 0u;

    bool HasExplicitHandles() const noexcept {
        return camera_component_gchandle != 0u && ui_document_gchandle != 0u &&
            panel_settings_gchandle != 0u;
    }

    bool IsAllocated() const noexcept {
        return camera_object_gchandle != 0u || camera_component_gchandle != 0u ||
            ui_object_gchandle != 0u || ui_document_gchandle != 0u ||
            panel_settings_gchandle != 0u || !hidden_roots.empty() || !hidden_visuals.empty() || !paused_inputs.empty() ||
            (owns_unity_objects && scene != 0);
    }
};

// Optional in-window Unity UI Toolkit neutral loading overlay (zero RenderTexture,
// zero secondary OS window). Hosted under DontDestroyOnLoad so scene visibility sweeps
// on technical or player scenes never hide or disrupt it.
struct NeutralLoadingOverlay {
    std::uintptr_t go_gchandle = 0u;
    std::uintptr_t doc_gchandle = 0u;
    std::uintptr_t panel_gchandle = 0u;
    std::uintptr_t label_gchandle = 0u;
    std::uintptr_t fill_gchandle = 0u;
    std::uintptr_t logo_tex_gchandle = 0u;
    std::uintptr_t bar_tex_gchandle = 0u;
    std::string last_text{};
    float last_progress = -1.0f;
    bool visible = false;

    bool IsAllocated() const noexcept {
        return go_gchandle != 0u || doc_gchandle != 0u || panel_gchandle != 0u ||
            label_gchandle != 0u || fill_gchandle != 0u ||
            logo_tex_gchandle != 0u || bar_tex_gchandle != 0u;
    }
};

// Separates synchronous destroy/unload requests from observed async Scene unload completion.
struct SceneTeardownStatus {
    bool objects_destroy_requested = false;
    bool gc_handles_released = false;
    bool scene_unload_requested = false;
    bool scene_unload_observed_complete = false;
    UnitySceneHandle pending_unload_scene = 0;

    bool IsUnloadPending() const noexcept {
        return scene_unload_requested && !scene_unload_observed_complete;
    }
};

struct UnityPresentationResolveResult {
    bool ok = false;
    bool can_create_isolated_scene = false;
    bool can_discover_ui_document = false;
    SceneIsolationBackendKind scene_isolation_backend = SceneIsolationBackendKind::Unavailable;
    std::string detail{};
};

// Temporary PoC workaround confined exclusively inside Adapters/Presentation/Unity/
// because the compiled client strips UnityEngine.SceneManagement.CreateSceneParameters and
// UnityEngine.PhysicsSceneExtensions. Replaced directly by public C# APIs at Ankama.
struct UnityStrippedSceneIcallWorkaround {
    void (*icall_create_scene)(const UnityManagedSpanW* name, const std::int32_t* local_physics_mode, UnitySceneHandle* out_scene) = nullptr;
    void (*icall_get_physics_scene)(const UnitySceneHandle* scene, UnityPhysicsSceneHandle* out_physics) = nullptr;
    bool (*icall_is_physics_scene_valid)(const UnityPhysicsSceneHandle* physics) = nullptr;

    bool Complete() const noexcept {
        return icall_create_scene != nullptr &&
            icall_get_physics_scene != nullptr &&
            icall_is_physics_scene_valid != nullptr;
    }
};

// Function-pointer binding table for Unity IL2CPP APIs.
// Populated from GameAssembly.dll at runtime or by deterministic test doubles offline.
struct UnityViewProjectionBindings {
    // IL2CPP runtime primitives
    void* (*object_new)(void* klass) = nullptr;
    void* (*object_get_class)(void* obj) = nullptr;
    void* (*object_unbox)(void* obj) = nullptr;
    void* (*runtime_invoke)(const void* method, void* obj, void** params, void** exc) = nullptr;
    void* (*string_new)(const char* utf8) = nullptr;
    const void* (*class_get_type)(void* klass) = nullptr;
    void* (*type_get_object)(const void* type) = nullptr;
    std::uint32_t (*array_length)(void* array) = nullptr;
    std::uint32_t (*array_header_size)() = nullptr;
    std::uintptr_t (*gchandle_new)(void* obj, bool pinned) = nullptr;
    void* (*gchandle_get_target)(std::uintptr_t handle) = nullptr;
    void (*gchandle_free)(std::uintptr_t handle) = nullptr;
    void (*field_get_value)(void* obj, void* field, void* out_value) = nullptr;
    void (*field_set_value)(void* obj, void* field, void* value) = nullptr;

    // Resolved Unity managed classes (public APIs)
    void* unity_object_class = nullptr;
    void* game_object_class = nullptr;
    void* camera_class = nullptr;
    void* ui_document_class = nullptr;
    void* panel_settings_class = nullptr;

    // Resolved managed constructors
    const void* game_object_ctor = nullptr;

    // Resolved public Unity managed methods
    bool (*object_is_alive)(void* obj, const void* method) = nullptr;
    void* (*object_instantiate)(void* original, const void* method) = nullptr;
    void (*object_destroy)(void* obj, const void* method) = nullptr;
    void (*object_dont_destroy_on_load)(void* obj, const void* method) = nullptr;
    const void* object_find_objects_by_type_2 = nullptr;
    const void* object_find_objects_by_type_3 = nullptr;
    const void* object_find_object_of_type_1 = nullptr;

    void* (*camera_get_main)(const void* method) = nullptr;
    std::int32_t (*camera_get_pixel_width)(void* camera, const void* method) = nullptr;
    std::int32_t (*camera_get_pixel_height)(void* camera, const void* method) = nullptr;
    std::int32_t (*camera_get_culling_mask)(void* camera, const void* method) = nullptr;
    void (*camera_set_culling_mask)(void* camera, std::int32_t mask, const void* method) = nullptr;
    std::int32_t (*camera_get_all_cameras_count)(const void* method) = nullptr;
    void* (*camera_get_all_cameras)(const void* method) = nullptr;
    void* (*camera_get_target_texture)(void* camera, const void* method) = nullptr;
    void (*camera_set_target_texture)(void* camera, void* texture, const void* method) = nullptr;
    UnitySceneHandle (*camera_get_scene)(void* camera, const void* method) = nullptr;
    void (*camera_set_scene)(void* camera, UnitySceneHandle scene, const void* method) = nullptr;
    void (*camera_copy_from)(void* camera, void* other, const void* method) = nullptr;

    void* (*document_get_panel_settings)(void* doc, const void* method) = nullptr;
    void (*document_set_panel_settings)(void* doc, void* panel, const void* method) = nullptr;
    void* (*document_get_visual_tree_asset)(void* doc, const void* method) = nullptr;
    void (*document_set_visual_tree_asset)(void* doc, void* asset, const void* method) = nullptr;
    void* (*document_get_root_element)(void* doc, const void* method) = nullptr;

    void* (*panel_get_target_texture)(void* panel, const void* method) = nullptr;
    void (*panel_set_target_texture)(void* panel, void* texture, const void* method) = nullptr;
    void (*panel_set_sorting_order)(void* panel, float order, const void* method) = nullptr;

    bool (*visual_element_get_visible)(void* ve, const void* method) = nullptr;
    void (*visual_element_set_visible)(void* ve, bool visible, const void* method) = nullptr;
    void (*visual_element_set_picking_mode)(void* ve, std::int32_t mode, const void* method) = nullptr;
    void (*visual_element_set_enabled)(void* ve, bool enabled, const void* method) = nullptr;
    void* (*visual_element_get_style)(void* ve, const void* method) = nullptr;
    void* (*visual_element_get_panel)(void* ve, const void* method) = nullptr;
    void* (*visual_element_get_focus_controller)(void* ve, const void* method) = nullptr;
    void* (*focus_controller_get_focused_element)(void* fc, const void* method) = nullptr;
    void (*focusable_blur_immediately)(void* focusable, const void* method) = nullptr;
    void* (*pointer_capture_get_element)(void* panel, std::int32_t pointer_id, const void* method) = nullptr;
    void (*pointer_capture_release_panel)(void* panel, std::int32_t pointer_id, const void* method) = nullptr;
    void (*pointer_capture_process)(void* panel, std::int32_t pointer_id, const void* method) = nullptr;
    UnityStyleFloat (*get_opacity)(void*, const void*) = nullptr;
    void (*set_opacity)(void*, UnityStyleFloat, const void*) = nullptr;
    void* player_input_class = nullptr;
    bool (*input_active)(void*, const void*) = nullptr;
    void (*activate_input)(void*, const void*) = nullptr;
    void (*deactivate_input)(void*, const void*) = nullptr;
    void (*inline_style_set_display)(void* style, UnityStyleDisplayEnum display, const void* method) = nullptr;

    // Optional public Unity UI Toolkit bindings for the in-window neutral loading overlay.
    void* visual_element_class = nullptr;
    const void* visual_element_ctor = nullptr;
    void (*visual_element_add)(void* parent, void* child, const void* method) = nullptr;
    void* label_class = nullptr;
    const void* label_ctor_text = nullptr;
    void (*text_element_set_text)(void* label, void* text, const void* method) = nullptr;
    const void* style_set_background_color_mi = nullptr;
    const void* style_set_color_mi = nullptr;
    const void* style_set_width_mi = nullptr;
    const void* style_set_height_mi = nullptr;
    const void* style_set_position_mi = nullptr;
    const void* style_set_align_items_mi = nullptr;
    const void* style_set_justify_content_mi = nullptr;
    const void* style_set_font_size_mi = nullptr;
    const void* style_set_margin_top_mi = nullptr;
    const void* style_set_border_tl_radius_mi = nullptr;
    const void* style_set_border_tr_radius_mi = nullptr;
    const void* style_set_border_bl_radius_mi = nullptr;
    const void* style_set_border_br_radius_mi = nullptr;
    const void* style_set_overflow_mi = nullptr;
    const void* style_set_background_image_mi = nullptr;
    const void* style_set_unity_font_style_mi = nullptr;
    const void* style_set_unity_text_align_mi = nullptr;

    // Optional public UnityEngine.Texture2D / StyleBackground bindings for Multi-style logo & bar gradient.
    void* texture2d_class = nullptr;
    const void* texture2d_ctor_4_mi = nullptr;
    const void* texture2d_ctor_2_mi = nullptr;
    const void* texture2d_load_raw_2_mi = nullptr;
    const void* texture2d_apply_2_mi = nullptr;
    const void* texture_set_filter_mode_mi = nullptr;
    void* style_background_class = nullptr;
    const void* style_background_ctor_tex_mi = nullptr;

    // Public URP RenderPipelineManager camera rendering C# event bindings
    // (replaces directly with RenderPipelineManager.begin/endCameraRendering += / -= in C#).
    const void* rpm_add_begin_camera_mi = nullptr;
    const void* rpm_remove_begin_camera_mi = nullptr;
    const void* rpm_begin_camera_signature_mi = nullptr;
    const void* rpm_add_end_camera_mi = nullptr;
    const void* rpm_remove_end_camera_mi = nullptr;
    const void* rpm_end_camera_signature_mi = nullptr;
    void* rpm_end_camera_delegate_class = nullptr;
    const void* rpm_end_camera_delegate_ctor_mi = nullptr;
    void* delegate_invoke_impl_field = nullptr;
    void (*app_set_run_in_background)(bool) = nullptr;

    bool (*behaviour_get_enabled)(void* behaviour, const void* method) = nullptr;
    void (*behaviour_set_enabled)(void* behaviour, bool enabled, const void* method) = nullptr;
    void* renderer_class = nullptr;
    void* canvas_class = nullptr;
    bool (*canvas_get_is_root_canvas)(void*, const void*) = nullptr;
    std::int32_t (*canvas_get_render_mode)(void*, const void*) = nullptr;
    void (*canvas_set_render_mode)(void*, std::int32_t, const void*) = nullptr;
    void* (*canvas_get_world_camera)(void*, const void*) = nullptr;
    void (*canvas_set_world_camera)(void*, void*, const void*) = nullptr;
    float (*canvas_get_plane_distance)(void*, const void*) = nullptr;
    void (*canvas_set_plane_distance)(void*, float, const void*) = nullptr;
    float (*camera_get_near_clip_plane)(void*, const void*) = nullptr;
    float (*camera_get_far_clip_plane)(void*, const void*) = nullptr;
    bool CanRouteCanvases() const noexcept {
        return canvas_get_is_root_canvas && canvas_get_render_mode && canvas_set_render_mode &&
            canvas_get_world_camera && canvas_set_world_camera && canvas_get_plane_distance &&
            canvas_set_plane_distance && camera_get_near_clip_plane && camera_get_far_clip_plane;
    }
    void* (*get_components_in_children)(void* go, void* type, bool include_inactive, const void* method) = nullptr;
    bool (*renderer_get_enabled)(void* renderer, const void* method) = nullptr;
    void (*renderer_set_enabled)(void* renderer, bool enabled, const void* method) = nullptr;
    void* (*component_get_game_object)(void* component, const void* method) = nullptr;

    void (*game_object_set_active)(void* go, bool active, const void* method) = nullptr;
    void* (*game_object_add_component)(void* go, void* system_type, const void* method) = nullptr;
    UnitySceneHandle (*game_object_get_scene)(void* go, const void* method) = nullptr;
    std::int32_t (*game_object_get_layer)(void* go, const void* method) = nullptr;
    void (*game_object_set_layer)(void* go, std::int32_t layer, const void* method) = nullptr;

    bool (*scene_is_valid)(UnitySceneHandle* scene, const void* method) = nullptr;
    bool (*scene_is_loaded)(UnitySceneHandle* scene, const void* method) = nullptr;
    std::int32_t (*scene_get_root_count)(UnitySceneHandle* scene, const void* method) = nullptr;
    void (*scene_get_root_game_objects)(UnitySceneHandle* scene, void* list, const void* method) = nullptr;
    void* game_object_list_class = nullptr;
    const void* game_object_list_ctor = nullptr;
    const void* game_object_list_get_count_mi = nullptr;
    const void* game_object_list_get_item_mi = nullptr;
    const void* game_object_list_clear_mi = nullptr;
    std::int32_t (*game_object_list_get_count)(void* list, const void* method) = nullptr;
    void* (*game_object_list_get_item)(void* list, std::int32_t index, const void* method) = nullptr;
    void (*game_object_list_clear)(void* list, const void* method) = nullptr;
    UnitySceneHandle (*scene_manager_get_active_scene)(const void* method) = nullptr;
    void (*scene_manager_move_game_object)(void* go, UnitySceneHandle scene, const void* method) = nullptr;
    void* (*scene_manager_unload_async)(UnitySceneHandle scene, std::int32_t options, const void* method) = nullptr;
    UnityPhysicsSceneHandle (*physics_get_default_scene)(const void* method) = nullptr;

    // Optional replaceable public scene-creation callback (Ankama C# host) OR temporary
    // stripped-icall workaround (compiled client PoC).
    UnityStrippedSceneIcallWorkaround stripped_icalls{};

    bool CanCapturePrimary() const noexcept;
    bool CanManageIsolatedViews() const noexcept;
    bool CanPreserveUiTreeVisibility() const noexcept {
        return document_get_root_element != nullptr &&
            visual_element_get_visible != nullptr &&
            visual_element_set_visible != nullptr;
    }
};

// Single-window Unity presentation projection adapter.
// Controls explicit GC-pinned Camera and UIDocument instances directly on the single main
// Unity window with zero RenderTexture and zero secondary OS windows.
class UnityViewProjectionBackend {
public:
    explicit UnityViewProjectionBackend(void* game_assembly_module = nullptr) noexcept;
    explicit UnityViewProjectionBackend(UnityViewProjectionBindings bindings) noexcept;
    ~UnityViewProjectionBackend();

    UnityViewProjectionBackend(const UnityViewProjectionBackend&) = delete;
    UnityViewProjectionBackend& operator=(const UnityViewProjectionBackend&) = delete;

    UnityPresentationResolveResult ResolveSymbols();

    bool IsResolved() const noexcept { return resolved_; }
    bool CanManageIsolatedViews() const noexcept { return resolved_ && bindings_.CanManageIsolatedViews(); }
    bool CanRouteCanvases() const noexcept { return resolved_ && bindings_.CanRouteCanvases(); }
    bool CanPauseInput() const noexcept {
        return bindings_.player_input_class && bindings_.input_active &&
            bindings_.activate_input && bindings_.deactivate_input;
    }
    bool CanKeepLayout() const noexcept {
        return bindings_.CanPreserveUiTreeVisibility() && bindings_.visual_element_get_style &&
            bindings_.get_opacity && bindings_.set_opacity;
    }
    SceneIsolationBackendKind IsolationBackendKind() const noexcept { return isolation_kind_; }

    // One-shot bootstrap capture of the single primary session's Camera, UIDocument,
    // PanelSettings, and Scene into an explicitly GC-pinned ExplicitUnityView.
    // Must only be used before secondary sessions exist; never used for per-frame lookup.
    // Pass ignore_ui_document_gchandle when an early neutral loading overlay is already mounted.
    std::optional<ExplicitUnityView> CapturePrimaryViewOnce(
        std::uintptr_t ignore_ui_document_gchandle = 0u) const noexcept;

    // Sample the bound camera without looking up Camera.main again.
    bool RefreshPixelSize(ExplicitUnityView& view) const noexcept;

    // Creates an isolated Unity Scene (LocalPhysicsMode.Physics2D | Physics3D) with a
    // hidden secondary Camera and UIDocument + cloned PanelSettings (targetTexture = null),
    // deriving camera/panel defaults from the explicitly captured primary_view.
    // Each slot retains its teardown across attempts, including partial creation failures.
    std::optional<ExplicitUnityView> CreateIsolatedSessionView(
        std::string_view session_tag,
        const ExplicitUnityView& primary_view,
        SceneTeardownStatus& slot_teardown,
        std::string* failure_detail = nullptr,
        std::size_t slot_index = 1u) const;

    // Readback only. Enabled components cannot establish that URP rendered a frame.
    bool HasVisibleTargets(const ExplicitUnityView& view) const noexcept;
    bool ApplyVisibility(ExplicitUnityView& view, bool visible) const noexcept;
    using BeginCameraRenderingCallback = void (*)(void* camera, void* user_data) noexcept;

    bool EnableRunInBackground() const noexcept;
    bool InstallRenderObserver() noexcept;
    void UninstallRenderObserver() noexcept;
    void SetRenderObserverActive(bool active) noexcept { render_observer_active_ = active; }
    bool IsRenderObserverActive() const noexcept { return render_observer_active_; }
    bool HasBeginCameraRenderingObserver() const noexcept { return begin_camera_delegate_gchandle_ != 0u; }
    void SetBeginCameraRenderingCallback(BeginCameraRenderingCallback callback, void* user_data) noexcept;
    void SetObservedFrameToken(std::uint64_t frame_token) noexcept { observed_frame_token_ = frame_token; }
    void RecordCameraRendered(void* camera, std::uint64_t engine_frame_token) noexcept;
    bool HasConfirmedCameraRender(const ExplicitUnityView& view,
                                  std::optional<std::uint64_t> frame = std::nullopt) const noexcept;
    void ResetCameraRenderObservations() noexcept;
    void HandleBeginCameraRenderingEvent(void* camera) noexcept;
    void HandleEndCameraRenderingEvent(void* camera) noexcept;

    bool CanShowNeutralLoadingOverlay() const noexcept;
    // Mounts the neutral loading overlay directly from the bootstrap UIDocument's PanelSettings
    // on the first compositor pass (before GameCompositor finishes booting its login backdrop).
    std::optional<NeutralLoadingOverlay> CreateNeutralLoadingOverlayFromBootstrap(
        std::string_view initial_text,
        float initial_progress) const noexcept;
    std::optional<NeutralLoadingOverlay> CreateNeutralLoadingOverlay(
        const ExplicitUnityView& primary_view,
        std::string_view initial_text,
        float initial_progress) const noexcept;
    bool UpdateNeutralLoadingOverlay(
        NeutralLoadingOverlay& overlay,
        std::string_view text,
        float progress) const noexcept;
    bool SetNeutralLoadingOverlayVisible(
        NeutralLoadingOverlay& overlay,
        bool visible) const noexcept;
    void DestroyNeutralLoadingOverlay(NeutralLoadingOverlay& overlay) const noexcept;
    bool SyncHiddenSceneWorldRoots(ExplicitUnityView& view, bool inspect_children = false) const noexcept;
    bool SyncSessionSceneLayers(ExplicitUnityView& view, bool inspect_children = true) const noexcept;
    bool MaintainCameraCullingMasks(
        ExplicitUnityView& primary_view,
        const ExplicitUnityView* const* secondary_views,
        std::size_t secondary_count) const noexcept;

    // Releases GC handles for a non-owned captured primary view without destroying
    // Unity objects. Idempotent.
    bool ReleaseCapturedPrimaryView(ExplicitUnityView& view) const noexcept;

    // Requests destruction of owned secondary GameObjects/PanelSettings, frees all GC
    // handles, and initiates SceneManager.UnloadSceneAsync. Does NOT claim unload completion
    // synchronously; callers must poll PollSceneUnloadCompleted on subsequent engine frames.
    SceneTeardownStatus BeginDestroyIsolatedSessionView(ExplicitUnityView& view) const noexcept;

    // Polls whether the previously requested async scene unload has actually completed
    // (!Scene.IsValid() || !Scene.get_isLoaded()).
    bool PollSceneUnloadCompleted(SceneTeardownStatus& status) const noexcept;

private:
    bool IsAlive(void* unity_obj, void* expected_class) const noexcept;
    void* FindBootstrapUiDocument(void* ignore_ui_document = nullptr) const noexcept;
    std::optional<NeutralLoadingOverlay> CreateNeutralLoadingOverlayWithPanel(
        void* primary_panel,
        std::string_view initial_text,
        float initial_progress) const noexcept;
    void* CreateRgbaTexture2D(
        std::int32_t width,
        std::int32_t height,
        const std::uint8_t* rgba_pixels) const noexcept;
    void* ConstructGameObject(const char* name) const noexcept;
    void* EnsureScratchRootList() const noexcept;
    bool ApplyLayerToHierarchy(
        void* root,
        ExplicitUnityView& view,
        void* renderer_sys_type,
        void* canvas_sys_type) const noexcept;
    bool RouteCanvas(void* canvas, const ExplicitUnityView& view, bool& routed) const noexcept;
    bool EnsureCameraMask(void* camera, std::int32_t layer) const noexcept;
    bool ValidateViewTargets(const ExplicitUnityView& view, void* camera) const noexcept;
    bool SetRootVisibility(ExplicitUnityView& view, void* root, bool visible) const noexcept;
    bool IsVisualVisible(void* component, SceneVisualKind kind) const noexcept;
    void SetVisualVisible(void* component, SceneVisualKind kind, bool visible) const noexcept;
    void ReleaseHiddenVisual(const ExplicitUnityView& view, HiddenVisual visual) const noexcept;
    void RestoreSceneVisuals(ExplicitUnityView& view) const noexcept;
    void ReleaseHiddenVisualHandles(ExplicitUnityView& view) const noexcept;
    void SuppressDyingSceneOverlays(const ExplicitUnityView& view) const noexcept;
    bool OwnsSceneComponent(const ExplicitUnityView& view, void* component) const noexcept;
    bool PauseSceneInputs(ExplicitUnityView& view, void* roots, std::int32_t start_index, std::int32_t count) const;
    bool ReleaseSceneInputs(ExplicitUnityView& view, bool resume) const noexcept;
    bool RefreshHiddenVisuals(ExplicitUnityView& view, void* roots, std::int32_t count) const;
    bool AppendHiddenVisuals(ExplicitUnityView& view, void* roots, std::int32_t start_index, std::int32_t count) const;

    void* game_assembly_module_ = nullptr;
    UnityViewProjectionBindings bindings_{};
    SceneIsolationBackendKind isolation_kind_ = SceneIsolationBackendKind::Unavailable;
    bool resolved_ = false;
    bool render_observer_active_ = false;
    std::uint64_t observed_frame_token_ = 0u;
    std::uintptr_t begin_camera_delegate_gchandle_ = 0u;
    std::uintptr_t render_observer_delegate_gchandle_ = 0u;
    BeginCameraRenderingCallback begin_camera_callback_ = nullptr;
    void* begin_camera_user_data_ = nullptr;
    struct RenderedCameraSample {
        void* camera = nullptr;
        std::uint64_t frame_token = 0u;
        std::uint64_t sequence = 0u;
    };
    static constexpr std::size_t kRenderedCameraHistory = 4u;
    std::array<RenderedCameraSample, kRenderedCameraHistory> rendered_cameras_{};
    std::size_t rendered_camera_cursor_ = 0u;
    std::uint64_t render_observation_sequence_ = 0u;
    mutable std::uintptr_t scratch_root_list_gchandle_ = 0u;
    struct ObservedVisual {
        void* component;
        SceneVisualKind kind;
    };
    mutable std::vector<ObservedVisual> scratch_visuals_;
};

}  // namespace single_window::adapters::presentation::unity
