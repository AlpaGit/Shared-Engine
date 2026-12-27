#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

#include "Runtime/Adapters/Presentation/Unity/UnityViewProjection.h"

namespace {

using namespace single_window::adapters::presentation::unity;

#define REQUIRE(cond)                                                                             \
    do {                                                                                          \
        if (!(cond)) {                                                                            \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n";          \
            std::exit(1);                                                                         \
        }                                                                                         \
    } while (0)

struct FakeClass {
    const char* name = "";
};

struct FakeObject {
    FakeClass* klass = nullptr;
    bool alive = true;
    bool active = true;
    bool enabled = true;
    UnitySceneHandle scene = 1;
    void* target_texture = nullptr;
    void* panel_settings = nullptr;
    std::int32_t width = 1920;
    std::int32_t height = 1080;
    std::int32_t culling_mask = -1;
    bool renderer_enabled = true;
    bool root_visible = true;
    bool root_enabled = true;
    std::int32_t picking_mode = 0;
    std::int32_t display = 0;
    UnityStyleFloat opacity{0.75f, 0};
    bool listening = true;
    void* focused_element = nullptr;
    int blur_count = 0;
    std::uint32_t captured_pointer_mask = 0u;
    int capture_release_count = 0;
    int capture_process_count = 0;
};

struct FakeArray {
    std::uint64_t header_pad[4]{};
    FakeObject* slots[4]{};
    std::uint32_t length = 0;
};

struct FakeUnityWorld {
    FakeClass obj_cls{"Object"};
    FakeClass go_cls{"GameObject"};
    FakeClass cam_cls{"Camera"};
    FakeClass doc_cls{"UIDocument"};
    FakeClass panel_cls{"PanelSettings"};

    FakeObject primary_cam{&cam_cls, true, true, true, 1, nullptr, nullptr, 1920, 1080, 0x7FFF};
    FakeObject primary_panel{&panel_cls, true, true, true, 1, nullptr, nullptr, 0, 0, 0};
    FakeObject primary_doc{&doc_cls, true, true, true, 1, nullptr, &primary_panel, 0, 0, 0};
    FakeObject duplicate_doc{&doc_cls, true, true, true, 1, nullptr, &primary_panel, 0, 0, 0};
    FakeArray doc_array{};

    std::vector<FakeObject*> allocated{};
    std::unordered_map<std::uintptr_t, void*> gc_handles{};
    std::uintptr_t next_handle = static_cast<std::uintptr_t>(0x000001E320000001ULL);
    UnitySceneHandle next_scene = 2;
    UnitySceneHandle unload_requested_scene = 0;
    UnitySceneHandle unload_completed_scene = 0;
    bool complete_unload_synchronously = false;
    int destroy_count = 0;
    bool fail_panel_clone = false;
    bool fail_physics_isolation = false;
    int go_ctor_tag = 1;
    int find_docs_tag = 2;

    void Reset() {
        for (FakeObject* obj : allocated) {
            delete obj;
        }
        allocated.clear();
        gc_handles.clear();
        next_handle = static_cast<std::uintptr_t>(0x000001E320000001ULL);
        next_scene = 2;
        unload_requested_scene = 0;
        unload_completed_scene = 0;
        complete_unload_synchronously = false;
        destroy_count = 0;
        fail_panel_clone = false;
        fail_physics_isolation = false;
        primary_cam.enabled = true;
        primary_doc.enabled = true;
        doc_array.slots[0] = &primary_doc;
        doc_array.length = 1u;
    }

    ~FakeUnityWorld() {
        for (FakeObject* obj : allocated) {
            delete obj;
        }
    }
};

FakeUnityWorld* g_world = nullptr;

void* FakeObjectNew(void* klass) {
    auto* obj = new FakeObject{};
    obj->klass = static_cast<FakeClass*>(klass);
    obj->alive = true;
    obj->scene = 1;
    g_world->allocated.push_back(obj);
    return obj;
}

void* FakeObjectGetClass(void* obj) {
    return obj ? static_cast<FakeObject*>(obj)->klass : nullptr;
}

void* FakeRuntimeInvoke(const void* method, void* obj, void**, void** exc) {
    if (exc) *exc = nullptr;
    if (method == &g_world->go_ctor_tag) return obj;
    if (method == &g_world->find_docs_tag) return &g_world->doc_array;
    return nullptr;
}

void* FakeStringNew(const char* s) { return const_cast<char*>(s); }
const void* FakeClassGetType(void* klass) { return klass; }
void* FakeTypeGetObject(const void* type) { return const_cast<void*>(type); }
std::uint32_t FakeArrayLength(void* arr) { return arr ? static_cast<FakeArray*>(arr)->length : 0u; }
std::uint32_t FakeArrayHeaderSize() { return static_cast<std::uint32_t>(offsetof(FakeArray, slots)); }

std::uintptr_t FakeGcHandleNew(void* obj, bool) {
    const std::uintptr_t h = g_world->next_handle++;
    g_world->gc_handles[h] = obj;
    return h;
}

void* FakeGcHandleGetTarget(std::uintptr_t h) {
    const auto it = g_world->gc_handles.find(h);
    return it != g_world->gc_handles.end() ? it->second : nullptr;
}

void FakeGcHandleFree(std::uintptr_t h) { g_world->gc_handles.erase(h); }
bool FakeObjectIsAlive(void* obj, const void*) { return obj && static_cast<FakeObject*>(obj)->alive; }

void* FakeObjectInstantiate(void* original, const void*) {
    if (g_world->fail_panel_clone) return original;
    auto* src = static_cast<FakeObject*>(original);
    auto* clone = new FakeObject{*src};
    g_world->allocated.push_back(clone);
    return clone;
}

void FakeObjectDestroy(void* obj, const void*) {
    if (obj) {
        static_cast<FakeObject*>(obj)->alive = false;
        ++g_world->destroy_count;
    }
}

void* FakeCameraGetMain(const void*) { return &g_world->primary_cam; }
std::int32_t FakeCameraPixelWidth(void* cam, const void*) { return static_cast<FakeObject*>(cam)->width; }
std::int32_t FakeCameraPixelHeight(void* cam, const void*) { return static_cast<FakeObject*>(cam)->height; }
std::int32_t FakeCameraGetCullingMask(void* cam, const void*) { return static_cast<FakeObject*>(cam)->culling_mask; }
void FakeCameraSetCullingMask(void* cam, std::int32_t m, const void*) { static_cast<FakeObject*>(cam)->culling_mask = m; }
void* FakeCameraGetTargetTexture(void* cam, const void*) { return static_cast<FakeObject*>(cam)->target_texture; }
void FakeCameraSetTargetTexture(void* cam, void* tex, const void*) { static_cast<FakeObject*>(cam)->target_texture = tex; }
UnitySceneHandle FakeCameraGetScene(void* cam, const void*) { return static_cast<FakeObject*>(cam)->scene; }
void FakeCameraSetScene(void* cam, UnitySceneHandle scene, const void*) { static_cast<FakeObject*>(cam)->scene = scene; }

void FakeCameraCopyFrom(void* cam, void* other, const void*) {
    auto* dst = static_cast<FakeObject*>(cam);
    const auto* src = static_cast<const FakeObject*>(other);
    dst->width = src->width;
    dst->height = src->height;
    dst->culling_mask = src->culling_mask;
    dst->target_texture = src->target_texture;
}

void* FakeDocGetPanel(void* doc, const void*) { return static_cast<FakeObject*>(doc)->panel_settings; }
void FakeDocSetPanel(void* doc, void* panel, const void*) { static_cast<FakeObject*>(doc)->panel_settings = panel; }
void* FakePanelGetTargetTexture(void* panel, const void*) { return static_cast<FakeObject*>(panel)->target_texture; }
void FakePanelSetTargetTexture(void* panel, void* tex, const void*) { static_cast<FakeObject*>(panel)->target_texture = tex; }
bool FakeBehaviourGetEnabled(void* b, const void*) { return static_cast<FakeObject*>(b)->enabled; }
void FakeBehaviourSetEnabled(void* b, bool en, const void*) { static_cast<FakeObject*>(b)->enabled = en; }
void FakeGoSetActive(void* go, bool active, const void*) { static_cast<FakeObject*>(go)->active = active; }
void* FakeGoAddComponent(void*, void* sys_type, const void*) { return FakeObjectNew(sys_type); }
UnitySceneHandle FakeGoGetScene(void* go, const void*) { return static_cast<FakeObject*>(go)->scene; }

bool FakeSceneIsValid(UnitySceneHandle* s, const void*) {
    return s && *s > 0 && *s != g_world->unload_completed_scene;
}
bool FakeSceneIsLoaded(UnitySceneHandle* s, const void*) {
    return s && *s > 0 && *s != g_world->unload_completed_scene;
}
UnitySceneHandle FakeGetActiveScene(const void*) { return 1; }
void FakeMoveGoToScene(void* go, UnitySceneHandle s, const void*) { static_cast<FakeObject*>(go)->scene = s; }

void* FakeUnloadSceneAsync(UnitySceneHandle s, std::int32_t, const void*) {
    g_world->unload_requested_scene = s;
    if (g_world->complete_unload_synchronously) {
        g_world->unload_completed_scene = s;
    }
    return nullptr;
}

UnityPhysicsSceneHandle FakeDefaultPhysics(const void*) { return UnityPhysicsSceneHandle{1u, 1u}; }
void FakeCreateScene(const UnityManagedSpanW*, const std::int32_t*, UnitySceneHandle* out_scene) {
    *out_scene = g_world->next_scene++;
}
void FakeGetPhysicsScene(const UnitySceneHandle* scene, UnityPhysicsSceneHandle* out_phys) {
    *out_phys = g_world->fail_physics_isolation
        ? UnityPhysicsSceneHandle{1u, 1u}
        : UnityPhysicsSceneHandle{static_cast<std::uint32_t>(*scene + 10), 1u};
}
bool FakeIsPhysicsSceneValid(const UnityPhysicsSceneHandle* phys) { return phys && phys->index > 0u; }

UnityViewProjectionBindings MakeFakeBindings(FakeUnityWorld& world) {
    UnityViewProjectionBindings b{};
    b.object_new = &FakeObjectNew;
    b.object_get_class = &FakeObjectGetClass;
    b.runtime_invoke = &FakeRuntimeInvoke;
    b.string_new = &FakeStringNew;
    b.class_get_type = &FakeClassGetType;
    b.type_get_object = &FakeTypeGetObject;
    b.array_length = &FakeArrayLength;
    b.array_header_size = &FakeArrayHeaderSize;
    b.gchandle_new = &FakeGcHandleNew;
    b.gchandle_get_target = &FakeGcHandleGetTarget;
    b.gchandle_free = &FakeGcHandleFree;
    b.unity_object_class = &world.obj_cls;
    b.game_object_class = &world.go_cls;
    b.camera_class = &world.cam_cls;
    b.ui_document_class = &world.doc_cls;
    b.panel_settings_class = &world.panel_cls;
    b.game_object_ctor = &world.go_ctor_tag;
    b.object_is_alive = &FakeObjectIsAlive;
    b.object_instantiate = &FakeObjectInstantiate;
    b.object_destroy = &FakeObjectDestroy;
    b.object_find_objects_by_type_2 = &world.find_docs_tag;
    b.camera_get_main = &FakeCameraGetMain;
    b.camera_get_pixel_width = &FakeCameraPixelWidth;
    b.camera_get_pixel_height = &FakeCameraPixelHeight;
    b.camera_get_culling_mask = &FakeCameraGetCullingMask;
    b.camera_set_culling_mask = &FakeCameraSetCullingMask;
    b.camera_get_target_texture = &FakeCameraGetTargetTexture;
    b.camera_set_target_texture = &FakeCameraSetTargetTexture;
    b.camera_get_scene = &FakeCameraGetScene;
    b.camera_set_scene = &FakeCameraSetScene;
    b.camera_copy_from = &FakeCameraCopyFrom;
    b.document_get_panel_settings = &FakeDocGetPanel;
    b.document_set_panel_settings = &FakeDocSetPanel;
    b.panel_get_target_texture = &FakePanelGetTargetTexture;
    b.panel_set_target_texture = &FakePanelSetTargetTexture;
    b.behaviour_get_enabled = &FakeBehaviourGetEnabled;
    b.behaviour_set_enabled = &FakeBehaviourSetEnabled;
    b.game_object_set_active = &FakeGoSetActive;
    b.scene_get_root_count = [](UnitySceneHandle*, const void*) -> std::int32_t { return 0; };
    b.game_object_add_component = &FakeGoAddComponent;
    b.game_object_get_scene = &FakeGoGetScene;
    b.scene_is_valid = &FakeSceneIsValid;
    b.scene_is_loaded = &FakeSceneIsLoaded;
    b.scene_manager_get_active_scene = &FakeGetActiveScene;
    b.scene_manager_move_game_object = &FakeMoveGoToScene;
    b.scene_manager_unload_async = &FakeUnloadSceneAsync;
    b.physics_get_default_scene = &FakeDefaultPhysics;
    b.stripped_icalls.icall_create_scene = &FakeCreateScene;
    b.stripped_icalls.icall_get_physics_scene = &FakeGetPhysicsScene;
    b.stripped_icalls.icall_is_physics_scene_valid = &FakeIsPhysicsSceneValid;
    return b;
}

void TestPreservedUiTreeVisibility() {
    FakeUnityWorld world{};
    world.Reset();
    g_world = &world;
    auto bindings = MakeFakeBindings(world);
    bindings.document_get_root_element = [](void* doc, const void*) -> void* {
        return static_cast<FakeObject*>(doc)->enabled ? doc : nullptr;
    };
    bindings.visual_element_get_style = [](void* root, const void*) { return root; };
    bindings.inline_style_set_display = [](void* root, UnityStyleDisplayEnum style, const void*) {
        static_cast<FakeObject*>(root)->display = style.value;
    };
    bindings.visual_element_get_visible = [](void* root, const void*) {
        return static_cast<FakeObject*>(root)->root_visible;
    };
    bindings.visual_element_set_visible = [](void* root, bool visible, const void*) {
        static_cast<FakeObject*>(root)->root_visible = visible;
    };
    bindings.visual_element_set_enabled = [](void* root, bool enabled, const void*) {
        static_cast<FakeObject*>(root)->root_enabled = enabled;
    };
    bindings.visual_element_set_picking_mode = [](void* root, std::int32_t mode, const void*) {
        static_cast<FakeObject*>(root)->picking_mode = mode;
    };
    bindings.visual_element_get_panel = [](void* root, const void*) { return root; };
    bindings.visual_element_get_focus_controller = [](void* root, const void*) { return root; };
    bindings.focus_controller_get_focused_element = [](void* fc, const void*) {
        return static_cast<FakeObject*>(fc)->focused_element;
    };
    bindings.focusable_blur_immediately = [](void* focusable, const void*) {
        auto* obj = static_cast<FakeObject*>(focusable);
        obj->focused_element = nullptr;
        ++obj->blur_count;
    };
    bindings.pointer_capture_get_element = [](void* panel, std::int32_t pid, const void*) -> void* {
        auto* obj = static_cast<FakeObject*>(panel);
        if (pid < 0 || pid >= 32) return nullptr;
        return (obj->captured_pointer_mask & (1u << static_cast<std::uint32_t>(pid))) != 0u ? obj : nullptr;
    };
    bindings.pointer_capture_release_panel = [](void* panel, std::int32_t pid, const void*) {
        auto* obj = static_cast<FakeObject*>(panel);
        if (pid >= 0 && pid < 32) {
            obj->captured_pointer_mask &= ~(1u << static_cast<std::uint32_t>(pid));
            ++obj->capture_release_count;
        }
    };
    bindings.pointer_capture_process = [](void* panel, std::int32_t, const void*) {
        ++static_cast<FakeObject*>(panel)->capture_process_count;
    };
    UnityViewProjectionBackend backend(bindings);
    auto primary = backend.CapturePrimaryViewOnce();
    REQUIRE(primary.has_value());
    SceneTeardownStatus cleanup{};
    auto view = backend.CreateIsolatedSessionView("Background", *primary, cleanup);
    REQUIRE(view.has_value());
    auto* doc = static_cast<FakeObject*>(world.gc_handles.at(view->ui_document_gchandle));
    auto verify = [&](bool visible) {
        REQUIRE(doc->enabled);
        REQUIRE(doc->root_visible == visible);
        // Logical VisualElement.SetEnabled state must never be mutated by tab visibility hiding.
        REQUIRE(doc->root_enabled);
        REQUIRE(doc->picking_mode == (visible ? 0 : 1));
        REQUIRE(doc->display == (visible ? 0 : 1));
        REQUIRE(view->currently_visible == visible);
    };
    verify(false);
    auto layout = bindings;
    layout.get_opacity = [](void* root, const void*) { return static_cast<FakeObject*>(root)->opacity; };
    layout.set_opacity = [](void* root, UnityStyleFloat value, const void*) {
        static_cast<FakeObject*>(root)->opacity = value;
    };
    UnityViewProjectionBackend measured(layout);
    world.primary_doc.focused_element = &world.primary_doc;
    world.primary_doc.captured_pointer_mask = (1u << 0u) | (1u << 2u);
    REQUIRE(measured.ApplyVisibility(*primary, false));
    REQUIRE(world.primary_doc.display == 0 && world.primary_doc.opacity.value == 0.0f);
    REQUIRE(world.primary_doc.root_enabled && world.primary_doc.picking_mode == 1);
    REQUIRE(world.primary_doc.focused_element == nullptr && world.primary_doc.blur_count == 1);
    REQUIRE(world.primary_doc.captured_pointer_mask == 0u);
    REQUIRE(world.primary_doc.capture_release_count == 2 && world.primary_doc.capture_process_count == 2);
    REQUIRE(measured.ApplyVisibility(*primary, true));
    REQUIRE(world.primary_doc.opacity.value == 0.75f);
    REQUIRE(world.primary_doc.root_enabled);
    // Enabling the document may replace its panel during the first presentation.
    auto replaced = layout;
    replaced.visual_element_set_visible = [](void* root, bool visible, const void*) {
        auto* document = static_cast<FakeObject*>(root);
        document->root_visible = visible;
        if (visible) document->panel_settings = nullptr;
    };
    UnityViewProjectionBackend changing(replaced);
    REQUIRE(!changing.ApplyVisibility(*primary, true));
    REQUIRE(!primary->currently_visible && !world.primary_cam.enabled);
    world.primary_doc.panel_settings = &world.primary_panel;
    REQUIRE(measured.ApplyVisibility(*primary, true));
    REQUIRE(measured.HasVisibleTargets(*primary));
    world.primary_doc.root_visible = false;
    REQUIRE(!measured.HasVisibleTargets(*primary));
    world.primary_doc.root_visible = true;
    world.primary_cam.enabled = false;
    REQUIRE(!measured.HasVisibleTargets(*primary));
    world.primary_cam.enabled = true;
    REQUIRE(measured.HasVisibleTargets(*primary));
    // A replacement root can become visible during a background load.
    doc->root_visible = true;
    doc->display = 0;
    REQUIRE(backend.SyncHiddenSceneWorldRoots(*view));
    verify(false);
    doc->enabled = false;
    for (bool visible : {true, false}) {
        REQUIRE(backend.ApplyVisibility(*view, visible));
        verify(visible);
    }
    cleanup = backend.BeginDestroyIsolatedSessionView(*view);
    world.unload_completed_scene = cleanup.pending_unload_scene;
    REQUIRE(backend.PollSceneUnloadCompleted(cleanup));

    // A view whose root refuses to hide must never be published as hidden.
    bindings.visual_element_set_visible = [](void*, bool, const void*) {};
    UnityViewProjectionBackend rejected(bindings);
    REQUIRE(!rejected.CreateIsolatedSessionView("Rejected", *primary, cleanup).has_value());
    REQUIRE(cleanup.IsUnloadPending());
    REQUIRE(world.gc_handles.size() == 3u);
    REQUIRE(backend.ReleaseCapturedPrimaryView(*primary));
    REQUIRE(!backend.RefreshPixelSize(*primary));
    REQUIRE(primary->pixel_width == 0 && primary->pixel_height == 0);
    REQUIRE(world.gc_handles.empty());
}

void TestFailClosedOnNullModule() {
    UnityViewProjectionBackend backend(static_cast<void*>(nullptr));
    const auto res = backend.ResolveSymbols();
    REQUIRE(!res.ok);
    REQUIRE(!backend.IsResolved());
    REQUIRE(res.scene_isolation_backend == SceneIsolationBackendKind::Unavailable);
    REQUIRE(!backend.CapturePrimaryViewOnce().has_value());
}

void TestCaptureCreateToggleAndDeferredAsyncUnload() {
    FakeUnityWorld world{};
    world.Reset();
    g_world = &world;

    UnityViewProjectionBackend backend(MakeFakeBindings(world));
    REQUIRE(backend.IsResolved());
    REQUIRE(backend.CanManageIsolatedViews());
    REQUIRE(backend.IsolationBackendKind() == SceneIsolationBackendKind::StrippedIcallWorkaround);

    auto primary = backend.CapturePrimaryViewOnce();
    REQUIRE(primary.has_value());
    REQUIRE(primary->HasExplicitHandles());
    REQUIRE(!primary->owns_unity_objects);
    REQUIRE(primary->pixel_width == 1920);
    REQUIRE(primary->pixel_height == 1080);
    world.primary_cam.width = 0;
    REQUIRE(!backend.RefreshPixelSize(*primary));
    REQUIRE(primary->pixel_width == 0 && primary->pixel_height == 0);
    world.primary_cam.width = 1600;
    world.primary_cam.height = 900;
    REQUIRE(backend.RefreshPixelSize(*primary));
    REQUIRE(primary->pixel_width == 1600 && primary->pixel_height == 900);
    REQUIRE(primary->zero_render_texture);
    REQUIRE(primary->camera_component_gchandle > 0xFFFFFFFFULL);
    REQUIRE(world.gc_handles.size() == 3u);

    // Explicit visibility toggle works on the captured primary view too (without Camera.main).
    REQUIRE(backend.ApplyVisibility(*primary, false));
    REQUIRE(!primary->currently_visible);
    REQUIRE(!world.primary_cam.enabled && !world.primary_doc.enabled);
    REQUIRE(backend.ApplyVisibility(*primary, true));
    REQUIRE(primary->currently_visible);

    std::string detail;
    SceneTeardownStatus cleanup{};
    auto view = backend.CreateIsolatedSessionView("SessionB", *primary, cleanup, &detail);
    REQUIRE(view.has_value());
    REQUIRE(view->owns_unity_objects);
    REQUIRE(view->distinct_scene);
    REQUIRE(view->distinct_physics_scene);
    REQUIRE(view->camera_moved_to_scene);
    REQUIRE(view->ui_moved_to_scene);
    REQUIRE(view->zero_render_texture);
    REQUIRE(!view->currently_visible);
    REQUIRE(world.gc_handles.size() == 8u);  // 3 primary + 5 secondary

    // Real visibility roundtrip false -> true -> false.
    REQUIRE(backend.ApplyVisibility(*view, true));
    REQUIRE(view->currently_visible);
    REQUIRE(backend.ApplyVisibility(*view, false));
    REQUIRE(!view->currently_visible);

    // BeginDestroy must NOT falsely report unload complete while Unity still reports scene loaded.
    auto teardown = backend.BeginDestroyIsolatedSessionView(*view);
    REQUIRE(teardown.objects_destroy_requested);
    REQUIRE(teardown.gc_handles_released);
    REQUIRE(teardown.scene_unload_requested);
    REQUIRE(!teardown.scene_unload_observed_complete);
    REQUIRE(teardown.IsUnloadPending());
    REQUIRE(teardown.pending_unload_scene == 2);
    REQUIRE(!view->IsAllocated());
    REQUIRE(world.destroy_count == 3);
    REQUIRE(world.gc_handles.size() == 3u);  // Only primary handles remain.

    REQUIRE(!backend.PollSceneUnloadCompleted(teardown));
    REQUIRE(!teardown.scene_unload_observed_complete);

    // Simulate Unity finishing UnloadSceneAsync on a subsequent engine frame.
    world.unload_completed_scene = 2;
    REQUIRE(backend.PollSceneUnloadCompleted(teardown));
    REQUIRE(teardown.scene_unload_observed_complete);
    REQUIRE(!teardown.IsUnloadPending());

    // Release primary captured handles without destroying primary Unity objects.
    REQUIRE(backend.ReleaseCapturedPrimaryView(*primary));
    REQUIRE(world.gc_handles.empty());
    REQUIRE(world.primary_cam.alive && world.primary_doc.alive);
}

void TestRejectsAmbiguousBootstrapUiDocuments() {
    FakeUnityWorld world{};
    world.Reset();
    world.doc_array.slots[0] = &world.primary_doc;
    world.doc_array.slots[1] = &world.duplicate_doc;
    world.doc_array.length = 2u;
    g_world = &world;

    UnityViewProjectionBackend backend(MakeFakeBindings(world));
    REQUIRE(!backend.CapturePrimaryViewOnce().has_value());
    REQUIRE(world.gc_handles.empty());
}

void TestRollbackOnCloneFailureAndPhysicsFailure() {
    FakeUnityWorld world{};
    world.Reset();
    world.fail_panel_clone = true;
    g_world = &world;

    UnityViewProjectionBackend backend(MakeFakeBindings(world));
    auto primary = backend.CapturePrimaryViewOnce();
    REQUIRE(primary.has_value());

    std::string detail;
    SceneTeardownStatus cleanup{};
    REQUIRE(!backend.CreateIsolatedSessionView("RollbackB", *primary, cleanup, &detail).has_value());
    REQUIRE(cleanup.IsUnloadPending());
    REQUIRE(cleanup.pending_unload_scene == 2);
    REQUIRE(detail == "panel_settings_clone_failed");
    REQUIRE(world.gc_handles.size() == 3u);  // All secondary handles freed.
    REQUIRE(world.unload_requested_scene == 2);

    world.fail_panel_clone = false;
    REQUIRE(!backend.CreateIsolatedSessionView("RetryB", *primary, cleanup, &detail).has_value());
    REQUIRE(cleanup.pending_unload_scene == 2);
    REQUIRE(detail == "scene_unload_pending");
    REQUIRE(world.next_scene == 3);
    REQUIRE(world.gc_handles.size() == 3u);
    world.unload_completed_scene = 2;
    world.fail_physics_isolation = true;
    REQUIRE(!backend.CreateIsolatedSessionView("SharedPhys", *primary, cleanup, &detail).has_value());
    REQUIRE(detail == "physics_scene_not_isolated");
    REQUIRE(world.gc_handles.size() == 3u);
    REQUIRE(world.unload_requested_scene == 3);
    REQUIRE(cleanup.pending_unload_scene == 3);
    REQUIRE(!backend.PollSceneUnloadCompleted(cleanup));
    world.unload_completed_scene = 3;
    REQUIRE(backend.PollSceneUnloadCompleted(cleanup));
    world.fail_physics_isolation = false;
    auto reopened = backend.CreateIsolatedSessionView("Reopened", *primary, cleanup);
    REQUIRE(reopened.has_value());
    REQUIRE(!cleanup.IsUnloadPending());
    world.complete_unload_synchronously = true;
    cleanup = backend.BeginDestroyIsolatedSessionView(*reopened);
    REQUIRE(cleanup.scene_unload_observed_complete);

    REQUIRE(backend.ReleaseCapturedPrimaryView(*primary));
    REQUIRE(world.gc_handles.empty());
}

void TestSceneWorldRootVisibilityPreservesHostObjects() {
    FakeUnityWorld world{};
    world.Reset();
    g_world = &world;

    struct FakeGoList {
        std::vector<void*> items{};
    };
    int list_cls_tag = 0;
    int list_ctor_tag = 0;
    static std::vector<FakeObject*> s_scene_roots{};
    static FakeGoList s_fake_list{};

    FakeObject cam_go{};
    cam_go.klass = &world.go_cls;
    cam_go.active = true;
    FakeObject ui_go{};
    ui_go.klass = &world.go_cls;
    ui_go.active = true;
    FakeObject comp_go{};
    comp_go.klass = &world.go_cls;
    comp_go.active = true;
    FakeObject dormant{};
    dormant.active = false;
    FakeObject already_hidden{};
    already_hidden.renderer_enabled = false;
    FakeObject replacement{};
    FakeObject map_root{};
    map_root.klass = &world.go_cls;
    map_root.active = true;
    FakeObject late_bg_root{};
    late_bg_root.klass = &world.go_cls;
    late_bg_root.active = true;

    s_scene_roots = {&cam_go, &ui_go, &comp_go, &map_root, &dormant, &already_hidden};
    s_fake_list.items.clear();

    auto bindings = MakeFakeBindings(world);
    bindings.object_new = [](void* klass) -> void* {
        if (klass == nullptr) return nullptr;
        if (klass == &g_world->go_cls) return FakeObjectNew(klass);
        return &s_fake_list;
    };
    bindings.runtime_invoke = [](const void* method, void* obj, void** params, void** exc) -> void* {
        if (exc) *exc = nullptr;
        if (obj == &s_fake_list) {
            s_fake_list.items.clear();
            return nullptr;
        }
        return FakeRuntimeInvoke(method, obj, params, exc);
    };
    static bool reject_hide = false;
    static FakeObject* transfer_on_hide = nullptr;
    static FakeObject* watched_root = nullptr;
    static FakeObject* late_child = nullptr;
    static FakeArray overlays{};
    static FakeArray documents{};
    static FakeClass canvas_type{"Canvas"};
    static FakeClass player_type{"PlayerInput"};
    static FakeArray readers{};
    FakeObject reader{}, idle_reader{}, other_reader{};
    idle_reader.listening = false;
    other_reader.scene = 2;
    readers.slots[0] = &reader;
    readers.slots[1] = &idle_reader;
    readers.slots[2] = &other_reader;
    readers.length = 3;
    static bool refuse_resume = false;
    bindings.player_input_class = &player_type;
    bindings.input_active = [](void* obj, const void*) { return static_cast<FakeObject*>(obj)->listening; };
    bindings.activate_input = [](void* obj, const void*) {
        if (!refuse_resume) static_cast<FakeObject*>(obj)->listening = true;
    };
    bindings.deactivate_input = [](void* obj, const void*) { static_cast<FakeObject*>(obj)->listening = false; };
    overlays = {};
    documents = {};
    watched_root = &map_root;
    late_child = nullptr;
    static int scans;
    scans = 0;
    bindings.renderer_class = &world.obj_cls;
    bindings.canvas_class = &canvas_type;
    bindings.document_get_root_element = [](void* doc, const void*) { return doc; };
    bindings.visual_element_get_visible = [](void* root, const void*) {
        return static_cast<FakeObject*>(root)->root_visible;
    };
    bindings.visual_element_set_visible = [](void* root, bool visible, const void*) {
        static_cast<FakeObject*>(root)->root_visible = visible;
    };
    bindings.component_get_game_object = [](void* component, const void*) { return component; };
    bindings.get_components_in_children = [](void* go, void* type, bool include_inactive, const void*) -> void* {
        REQUIRE(include_inactive);
        ++scans;
        static FakeArray empty{};
        if (type == &canvas_type) return go == watched_root ? &overlays : &empty;
        if (type == &player_type) return go == watched_root ? &readers : &empty;
        if (type == &g_world->doc_cls) return go == watched_root ? &documents : &empty;
        REQUIRE(type == &g_world->obj_cls);
        static FakeArray result{};
        result.length = 1u;
        result.slots[0] = static_cast<FakeObject*>(go);
        if (go == watched_root && late_child) {
            result.slots[result.length++] = late_child;
        }
        return &result;
    };
    bindings.renderer_get_enabled = [](void* obj, const void*) {
        return static_cast<FakeObject*>(obj)->renderer_enabled;
    };
    bindings.renderer_set_enabled = [](void* obj, bool enabled, const void*) {
        if (!enabled && obj == transfer_on_hide) {
            transfer_on_hide->renderer_enabled = false;
            transfer_on_hide->scene = 2;
            return;
        }
        if (enabled || !reject_hide) static_cast<FakeObject*>(obj)->renderer_enabled = enabled;
    };
    bindings.scene_get_root_count = [](UnitySceneHandle*, const void*) -> std::int32_t {
        return static_cast<std::int32_t>(s_scene_roots.size());
    };
    bindings.scene_get_root_game_objects = [](UnitySceneHandle*, void* list, const void*) {
        auto* out = static_cast<FakeGoList*>(list);
        out->items.clear();
        for (FakeObject* r : s_scene_roots) out->items.push_back(r);
    };
    static int list_count_mi_tag = 1;
    static int list_item_mi_tag = 2;
    static int list_clear_mi_tag = 3;
    bindings.game_object_list_class = &list_cls_tag;
    bindings.game_object_list_ctor = &list_ctor_tag;
    bindings.game_object_list_get_count_mi = &list_count_mi_tag;
    bindings.game_object_list_get_item_mi = &list_item_mi_tag;
    bindings.game_object_list_clear_mi = &list_clear_mi_tag;
    bindings.game_object_list_get_count = [](void* list, const void* mi) -> std::int32_t {
        REQUIRE(mi == &list_count_mi_tag);
        return static_cast<std::int32_t>(static_cast<FakeGoList*>(list)->items.size());
    };
    bindings.game_object_list_get_item = [](void* list, std::int32_t index, const void* mi) -> void* {
        REQUIRE(mi == &list_item_mi_tag);
        return static_cast<FakeGoList*>(list)->items[static_cast<std::size_t>(index)];
    };
    bindings.game_object_list_clear = [](void* list, const void* mi) {
        REQUIRE(mi == &list_clear_mi_tag);
        static_cast<FakeGoList*>(list)->items.clear();
    };

    {
        UnityViewProjectionBackend backend(bindings);
        auto primary = backend.CapturePrimaryViewOnce();
        REQUIRE(primary.has_value());
        reject_hide = true;
        REQUIRE(!backend.ApplyVisibility(*primary, false));
        REQUIRE(primary->hidden_roots.empty());
        reject_hide = false;
        REQUIRE(backend.ApplyVisibility(*primary, true));
        REQUIRE(backend.ApplyVisibility(*primary, false));
        REQUIRE(map_root.active && !map_root.renderer_enabled);
        REQUIRE(cam_go.active && ui_go.active && comp_go.active);
        REQUIRE(!dormant.active);
        const auto initial_scans = scans;
        REQUIRE(backend.SyncHiddenSceneWorldRoots(*primary));
        REQUIRE(scans == initial_scans);
        REQUIRE(!reader.listening && !idle_reader.listening && other_reader.listening);
        refuse_resume = true;
        REQUIRE(!backend.ApplyVisibility(*primary, true));
        REQUIRE(!primary->currently_visible && !reader.listening);
        refuse_resume = false;
        REQUIRE(backend.ApplyVisibility(*primary, true));
        REQUIRE(reader.listening);
        REQUIRE(backend.ApplyVisibility(*primary, false));
        reader.listening = true;
        REQUIRE(backend.SyncHiddenSceneWorldRoots(*primary));
        REQUIRE(!reader.listening);

        // The selection backdrop arrives after the camera and main document were hidden.
        FakeObject background{&canvas_type}, inactive{&canvas_type};
        FakeObject extra{&world.doc_cls}, invisible{&world.doc_cls};
        inactive.enabled = false;
        invisible.root_visible = false;
        overlays.slots[0] = &background;
        overlays.slots[1] = &inactive;
        overlays.length = 2;
        documents.slots[0] = &world.primary_doc;
        documents.slots[1] = &extra;
        documents.slots[2] = &invisible;
        documents.length = 3;
        REQUIRE(backend.SyncHiddenSceneWorldRoots(*primary, true));
        REQUIRE(!background.enabled && background.active);
        REQUIRE(extra.enabled && !extra.root_visible);
        REQUIRE(primary->last_hidden_canvas_count == 1 && primary->last_hidden_document_count == 1);
        const auto overlay_handles = world.gc_handles.size();
        background.enabled = true;
        extra.root_visible = true;
        REQUIRE(backend.SyncHiddenSceneWorldRoots(*primary));
        REQUIRE(!background.enabled && !extra.root_visible);
        REQUIRE(world.gc_handles.size() == overlay_handles);
        REQUIRE(backend.ApplyVisibility(*primary, true));
        REQUIRE(background.enabled && extra.root_visible);
        REQUIRE(primary->last_hidden_canvas_count == 0 && primary->last_hidden_document_count == 0);
        REQUIRE(!inactive.enabled && !invisible.root_visible);
        background.scene = 2;
        REQUIRE(!backend.ApplyVisibility(*primary, false));
        REQUIRE(background.enabled);
        background.scene = 1;
        REQUIRE(backend.ApplyVisibility(*primary, false));

        const auto initial_count = primary->last_hidden_renderer_count;
        FakeObject child{};
        late_child = &child;
        REQUIRE(backend.ApplyVisibility(*primary, false));
        REQUIRE(!child.renderer_enabled);
        REQUIRE(primary->last_hidden_renderer_count == initial_count + 1);
        const auto pinned = world.gc_handles.size();
        child.renderer_enabled = true;
        REQUIRE(backend.SyncHiddenSceneWorldRoots(*primary));
        REQUIRE(!child.renderer_enabled && world.gc_handles.size() == pinned);
        // A pooled renderer can be reused by B before A's next scheduled scan.
        late_child = nullptr;
        child.scene = 2;
        child.renderer_enabled = true;
        REQUIRE(backend.SyncHiddenSceneWorldRoots(*primary));
        REQUIRE(child.renderer_enabled && world.gc_handles.size() + 1 == pinned);
        child.scene = 1;
        late_child = &child;
        REQUIRE(backend.SyncHiddenSceneWorldRoots(*primary, true));
        REQUIRE(!child.renderer_enabled);
        late_child = nullptr;
        REQUIRE(backend.ApplyVisibility(*primary, false));
        REQUIRE(child.renderer_enabled);
        REQUIRE(primary->last_hidden_renderer_count == initial_count);

        // A second acquisition fails after the first renderer has already moved to B.
        const auto before_failure = world.gc_handles.size();
        s_scene_roots.push_back(&late_bg_root);
        s_scene_roots.push_back(&replacement);
        transfer_on_hide = &late_bg_root;
        reject_hide = true;
        REQUIRE(!backend.SyncHiddenSceneWorldRoots(*primary));
        REQUIRE(late_bg_root.scene == 2 && !late_bg_root.renderer_enabled);
        REQUIRE(replacement.renderer_enabled && !map_root.renderer_enabled);
        REQUIRE(world.gc_handles.size() == before_failure);
        transfer_on_hide = nullptr;
        reject_hide = false;
        s_scene_roots.pop_back();
        late_bg_root.scene = 1;
        late_bg_root.renderer_enabled = true;
        REQUIRE(backend.SyncHiddenSceneWorldRoots(*primary));
        REQUIRE(late_bg_root.active && !late_bg_root.renderer_enabled);
        s_scene_roots.back() = &replacement;
        REQUIRE(backend.SyncHiddenSceneWorldRoots(*primary));
        REQUIRE(replacement.active && !replacement.renderer_enabled);
        REQUIRE(late_bg_root.renderer_enabled);
        REQUIRE(backend.ApplyVisibility(*primary, true));
        REQUIRE(map_root.renderer_enabled && replacement.renderer_enabled);
        REQUIRE(primary->last_hidden_renderer_count == 0);
        REQUIRE(primary->last_hidden_root_count == 0);
        REQUIRE(!dormant.active && !already_hidden.renderer_enabled);
        const auto handles = world.gc_handles.size();
        for (int i = 0; i < 20; ++i) {
            REQUIRE(backend.ApplyVisibility(*primary, false));
            REQUIRE(!map_root.renderer_enabled && map_root.active && !dormant.active);
            REQUIRE(!background.enabled && !extra.root_visible);
            REQUIRE(!reader.listening && other_reader.listening);
            REQUIRE(backend.ApplyVisibility(*primary, true));
            REQUIRE(reader.listening && !idle_reader.listening);
            REQUIRE(background.enabled && extra.root_visible && !inactive.enabled && !invisible.root_visible);
            REQUIRE(map_root.renderer_enabled && !already_hidden.renderer_enabled && !dormant.active);
            REQUIRE(world.gc_handles.size() == handles);
        }
        // B keeps the pooled child disabled, whether A scans again or resumes directly.
        for (bool sweep : {false, true}) {
            for (int cycle = 0; cycle < 20; ++cycle) {
                late_child = &child;
                child.scene = 1;
                child.renderer_enabled = true;
                REQUIRE(backend.ApplyVisibility(*primary, false));
                REQUIRE(!child.renderer_enabled);
                late_child = nullptr;
                child.scene = 2;
                if (sweep) {
                    REQUIRE(backend.SyncHiddenSceneWorldRoots(*primary, true));
                    REQUIRE(!child.renderer_enabled);
                }
                REQUIRE(backend.ApplyVisibility(*primary, true));
                REQUIRE(!child.renderer_enabled && map_root.renderer_enabled);
                REQUIRE(world.gc_handles.size() == handles);
            }
        }
        REQUIRE(backend.ApplyVisibility(*primary, false));
        REQUIRE(backend.ReleaseCapturedPrimaryView(*primary));
        REQUIRE(replacement.renderer_enabled && !already_hidden.renderer_enabled);
        REQUIRE(background.enabled && extra.root_visible && !inactive.enabled && !invisible.root_visible);
    }
    REQUIRE(world.gc_handles.empty());
}

void TestRuntimeSceneOwnershipWithoutPreviewCamera() {
    FakeUnityWorld world{};
    world.Reset();
    g_world = &world;
    auto bindings = MakeFakeBindings(world);
    bindings.camera_get_scene = nullptr;
    bindings.camera_set_scene = nullptr;
    UnityViewProjectionBackend backend(bindings);
    REQUIRE(backend.CanManageIsolatedViews());
    auto primary = backend.CapturePrimaryViewOnce();
    REQUIRE(primary && primary->scene == 1);
    SceneTeardownStatus cleanup{};
    auto secondary = backend.CreateIsolatedSessionView("Runtime", *primary, cleanup);
    REQUIRE(secondary && secondary->scene != primary->scene);
    auto* camera = static_cast<FakeObject*>(FakeGcHandleGetTarget(secondary->camera_component_gchandle));
    auto* camera_object = static_cast<FakeObject*>(FakeGcHandleGetTarget(secondary->camera_object_gchandle));
    camera_object->scene = primary->scene;
    REQUIRE(!backend.ApplyVisibility(*secondary, true));
    REQUIRE(!camera->enabled);
    camera_object->scene = secondary->scene;
    camera->culling_mask = -1;
    REQUIRE(backend.ApplyVisibility(*secondary, true));
    REQUIRE(camera->culling_mask == secondary->culling_mask);
    REQUIRE(backend.ApplyVisibility(*secondary, false));
    camera->target_texture = &world;
    REQUIRE(!backend.ApplyVisibility(*secondary, true));
    REQUIRE(!camera->enabled);
    REQUIRE(backend.BeginDestroyIsolatedSessionView(*secondary).gc_handles_released);
    REQUIRE(backend.ReleaseCapturedPrimaryView(*primary));
    REQUIRE(world.gc_handles.empty());
}

void TestDisjointLayersAndCameraCullingMasks() {
    static_assert(SessionIsolationLayer(0u) == 0);
    static_assert(SessionIsolationLayer(1u) == 30);
    static_assert(SessionIsolationLayer(8u) == 23);
    static_assert(SessionIsolationLayerMask(1u) == (1 << 30));
    static_assert((kAllSecondaryLayersMask & (1 << 30)) != 0);
    static_assert((kAllSecondaryLayersMask & 1) == 0);

    FakeUnityWorld world{};
    world.Reset();
    world.primary_cam.culling_mask = -1;
    g_world = &world;

    static int layer_tag = 0;
    struct LayerObj {
        bool alive = true;
        std::int32_t layer = 0;
    };
    static LayerObj root_a{}, child_renderer_go{}, child_canvas_go{}, child_collider_go{};
    static UnitySceneHandle owner_scene = 2;
    static UnitySceneHandle root_scene = 2;
    static bool reject_layer = false;
    static bool backdrop_enabled = false;
    static bool reject_backdrop_hide = false;
    static int reported_roots = 1;
    static FakeArray cameras{};
    FakeObject auxiliary{&world.cam_cls};
    auxiliary.culling_mask = -1;
    cameras.slots[0] = &world.primary_cam;
    cameras.slots[1] = &auxiliary;
    cameras.length = 2;
    root_a = {};
    child_renderer_go = {};
    child_canvas_go = {};
    child_collider_go = {true, 8};  // Cell collider layer must remain untouched.
    static FakeArray rend_arr{};
    static FakeArray canvas_arr{};
    rend_arr = {};
    canvas_arr = {};
    rend_arr.slots[0] = reinterpret_cast<FakeObject*>(&child_renderer_go);
    rend_arr.length = 1u;
    canvas_arr.slots[0] = reinterpret_cast<FakeObject*>(&child_canvas_go);
    canvas_arr.length = 1u;
    static int renderer_cls_tag = 10;
    static int canvas_cls_tag = 11;
    static int list_cls_tag = 12;
    static int list_ctor_tag = 13;
    static int count_mi = 14, item_mi = 15, clear_mi = 16;
    struct SimpleList { std::vector<void*> items; };
    static SimpleList s_list{};

    auto bindings = MakeFakeBindings(world);
    bindings.renderer_class = &renderer_cls_tag;
    bindings.canvas_class = &canvas_cls_tag;
    // The layer fixture uses lightweight objects, not FakeObject instances.
    bindings.behaviour_get_enabled = [](void* obj, const void* method) {
        return obj == &child_canvas_go ? backdrop_enabled : FakeBehaviourGetEnabled(obj, method);
    };
    bindings.behaviour_set_enabled = [](void* obj, bool enabled, const void* method) {
        if (obj == &child_canvas_go) {
            if (enabled || !reject_backdrop_hide) backdrop_enabled = enabled;
        } else {
            FakeBehaviourSetEnabled(obj, enabled, method);
        }
    };
    bindings.game_object_list_class = &list_cls_tag;
    bindings.game_object_list_ctor = &list_ctor_tag;
    bindings.game_object_list_get_count_mi = &count_mi;
    bindings.game_object_list_get_item_mi = &item_mi;
    bindings.game_object_list_clear_mi = &clear_mi;
    auto orig_new = bindings.object_new;
    static decltype(orig_new) s_orig_new = nullptr;
    s_orig_new = orig_new;
    bindings.object_new = [](void* cls) -> void* {
        if (cls == &list_cls_tag) return &s_list;
        return s_orig_new(cls);
    };
    auto orig_invoke = bindings.runtime_invoke;
    static decltype(orig_invoke) s_orig_invoke = nullptr;
    s_orig_invoke = orig_invoke;
    bindings.runtime_invoke = [](const void* m, void* obj, void** p, void** exc) -> void* {
        if (m == &list_ctor_tag) { *exc = nullptr; return nullptr; }
        return s_orig_invoke(m, obj, p, exc);
    };
    bindings.object_is_alive = [](void* obj, const void*) -> bool {
        if (obj == &root_a || obj == &child_renderer_go || obj == &child_canvas_go || obj == &child_collider_go) {
            return static_cast<LayerObj*>(obj)->alive;
        }
        return obj != nullptr && static_cast<FakeObject*>(obj)->alive;
    };
    bindings.game_object_get_layer = [](void* go, const void*) -> std::int32_t {
        if (go == &root_a || go == &child_renderer_go || go == &child_canvas_go || go == &child_collider_go) {
            return static_cast<LayerObj*>(go)->layer;
        }
        return layer_tag;
    };
    bindings.game_object_set_layer = [](void* go, std::int32_t l, const void*) {
        if (reject_layer && go == &child_renderer_go) return;
        if (go == &root_a || go == &child_renderer_go || go == &child_canvas_go || go == &child_collider_go) {
            static_cast<LayerObj*>(go)->layer = l;
        } else {
            layer_tag = l;
        }
    };
    bindings.component_get_game_object = [](void* comp, const void*) -> void* { return comp; };
    bindings.game_object_get_scene = [](void* go, const void* method) -> UnitySceneHandle {
        if (go == &child_renderer_go) return owner_scene;
        if (go == &root_a || go == &child_canvas_go || go == &child_collider_go) return root_scene;
        return FakeGoGetScene(go, method);
    };
    bindings.camera_get_all_cameras_count = [](const void*) { return static_cast<std::int32_t>(cameras.length); };
    bindings.camera_get_all_cameras = [](const void*) -> void* { return &cameras; };
    bindings.renderer_get_enabled = [](void*, const void*) -> bool { return false; };
    bindings.renderer_set_enabled = [](void*, bool, const void*) {};
    bindings.get_components_in_children = [](void*, void* sys_type, bool, const void*) -> void* {
        if (sys_type == &renderer_cls_tag) return &rend_arr;
        if (sys_type == &canvas_cls_tag) return &canvas_arr;
        return nullptr;
    };
    bindings.scene_get_root_count = [](UnitySceneHandle*, const void*) -> std::int32_t { return reported_roots; };
    bindings.scene_get_root_game_objects = [](UnitySceneHandle*, void* list, const void*) {
        auto* l = static_cast<SimpleList*>(list);
        l->items.clear();
        l->items.push_back(&root_a);
    };
    bindings.game_object_list_get_count = [](void* list, const void*) -> std::int32_t {
        return static_cast<std::int32_t>(static_cast<SimpleList*>(list)->items.size());
    };
    bindings.game_object_list_get_item = [](void* list, std::int32_t i, const void*) -> void* {
        return static_cast<SimpleList*>(list)->items[static_cast<std::size_t>(i)];
    };
    bindings.game_object_list_clear = [](void* list, const void*) {
        static_cast<SimpleList*>(list)->items.clear();
    };

    UnityViewProjectionBackend backend(bindings);
    auto primary = backend.CapturePrimaryViewOnce();
    REQUIRE(primary.has_value());
    REQUIRE((primary->culling_mask & kAllSecondaryLayersMask) == 0);
    REQUIRE((world.primary_cam.culling_mask & kAllSecondaryLayersMask) == 0);

    std::string detail;
    SceneTeardownStatus cleanup{};
    auto sec = backend.CreateIsolatedSessionView("Slot2", *primary, cleanup, &detail, 1u);
    REQUIRE(sec.has_value());
    REQUIRE(sec->isolated_layer == 30);
    REQUIRE(sec->culling_mask == (1 << 30));
    REQUIRE((primary->culling_mask & sec->culling_mask) == 0);

    // B's overlay is created while A is playing, before the first selection of B.
    backdrop_enabled = true;
    reject_backdrop_hide = true;
    const auto before_overlay = world.gc_handles.size();
    REQUIRE(!backend.SyncHiddenSceneWorldRoots(*sec, true));
    REQUIRE(backdrop_enabled && world.gc_handles.size() == before_overlay);
    reject_backdrop_hide = false;
    REQUIRE(backend.SyncHiddenSceneWorldRoots(*sec, true));
    REQUIRE(!backdrop_enabled && sec->last_hidden_canvas_count == 1);
    REQUIRE(primary->currently_visible && world.primary_cam.enabled && world.primary_doc.enabled);
    REQUIRE(!sec->currently_visible);

    REQUIRE(backend.SyncSessionSceneLayers(*sec));
    REQUIRE(sec->last_layered_root_count == 1u);
    REQUIRE(root_a.layer == 30);
    REQUIRE(child_renderer_go.layer == 30);
    REQUIRE(child_canvas_go.layer == 30);
    REQUIRE(child_collider_go.layer == 8);

    // Simulate a stray modification to primary camera cullingMask; MaintainCameraCullingMasks must strip it.
    world.primary_cam.culling_mask = -1;
    const ExplicitUnityView* sec_ptrs[1]{&(*sec)};
    REQUIRE(backend.MaintainCameraCullingMasks(*primary, sec_ptrs, 1u));
    REQUIRE((world.primary_cam.culling_mask & kAllSecondaryLayersMask) == 0);
    REQUIRE((auxiliary.culling_mask & kAllSecondaryLayersMask) == 0);
    REQUIRE((auxiliary.culling_mask & 1) != 0);
    auto* secondary_camera = static_cast<FakeObject*>(FakeGcHandleGetTarget(sec->camera_component_gchandle));
    secondary_camera->enabled = true;
    secondary_camera->culling_mask = -1;
    REQUIRE(backend.MaintainCameraCullingMasks(*primary, sec_ptrs, 1u));
    REQUIRE(!secondary_camera->enabled && secondary_camera->culling_mask == (1 << 30));
    world.primary_cam.target_texture = &world;
    REQUIRE(!backend.MaintainCameraCullingMasks(*primary, sec_ptrs, 1u));
    world.primary_cam.target_texture = nullptr;
    auto* doc = static_cast<FakeObject*>(FakeGcHandleGetTarget(sec->ui_document_gchandle));
    void* original_panel = doc->panel_settings;
    doc->panel_settings = &world.primary_panel;
    REQUIRE(!backend.MaintainCameraCullingMasks(*primary, sec_ptrs, 1u));
    doc->panel_settings = original_panel;
    auto* camera_object = static_cast<FakeObject*>(FakeGcHandleGetTarget(sec->camera_object_gchandle));
    camera_object->scene = primary->scene;
    REQUIRE(!backend.MaintainCameraCullingMasks(*primary, sec_ptrs, 1u));
    camera_object->scene = sec->scene;
    REQUIRE(backend.MaintainCameraCullingMasks(*primary, sec_ptrs, 1u));
    const ExplicitUnityView* duplicates[]{&*sec, &*sec};
    REQUIRE(!backend.MaintainCameraCullingMasks(*primary, duplicates, 2u));

    // A pooled visual returned to A must lose its private layer without changing
    // ordinary canvas or collider layers.
    root_scene = owner_scene = 1;
    child_canvas_go.layer = 5;
    REQUIRE(backend.SyncSessionSceneLayers(*primary));
    REQUIRE(root_a.layer == 0 && child_renderer_go.layer == 0);
    REQUIRE(child_canvas_go.layer == 5 && child_collider_go.layer == 8);
    root_scene = owner_scene = 2;
    REQUIRE(backend.SyncSessionSceneLayers(*sec));
    REQUIRE(child_canvas_go.layer == 30 && child_renderer_go.layer == 30);

    reported_roots = 2;
    REQUIRE(!backend.SyncSessionSceneLayers(*sec));
    REQUIRE(sec->last_layered_root_count == 0);
    reported_roots = 1;
    owner_scene = 1;
    child_renderer_go.layer = 7;
    REQUIRE(!backend.SyncSessionSceneLayers(*sec));
    REQUIRE(child_renderer_go.layer == 7);
    owner_scene = 2;
    reject_layer = true;
    REQUIRE(!backend.SyncSessionSceneLayers(*sec));
    REQUIRE(!backend.ApplyVisibility(*sec, true));
    REQUIRE(!sec->currently_visible);
    reject_layer = false;
    REQUIRE(backend.SyncSessionSceneLayers(*sec));
    REQUIRE(child_renderer_go.layer == 30);

    REQUIRE(backend.ApplyVisibility(*sec, true));
    REQUIRE(backdrop_enabled && sec->last_hidden_canvas_count == 0);
    REQUIRE(!backend.MaintainCameraCullingMasks(*primary, sec_ptrs, 1u));
    REQUIRE(backend.ApplyVisibility(*sec, false));
    REQUIRE(!backdrop_enabled && sec->last_hidden_canvas_count == 1);
    REQUIRE(backend.MaintainCameraCullingMasks(*primary, sec_ptrs, 1u));

    // Destroying an isolated scene must NOT re-enable hidden visuals while UnloadSceneAsync
    // is pending (otherwise canvases/renderers flash over the active account for 1-2 frames).
    auto td = backend.BeginDestroyIsolatedSessionView(*sec);
    REQUIRE(!backdrop_enabled);
    REQUIRE(td.gc_handles_released);
    backdrop_enabled = true;

    // Loading can finish while B is hidden. Showing B must not reopen its loading overlay.
    static int mode = 0;
    static float distance = 10.0f;
    static void* target = nullptr;
    static bool refuse_camera = false;
    static bool root_canvas = true;
    bindings.canvas_get_is_root_canvas = [](void*, const void*) { return root_canvas; };
    bindings.canvas_get_render_mode = [](void*, const void*) { return mode; };
    bindings.canvas_set_render_mode = [](void*, int value, const void*) { mode = value; };
    bindings.canvas_get_world_camera = [](void*, const void*) { return target; };
    bindings.canvas_set_world_camera = [](void*, void* value, const void*) {
        if (!refuse_camera) target = value;
    };
    bindings.canvas_get_plane_distance = [](void*, const void*) { return distance; };
    bindings.canvas_set_plane_distance = [](void*, float value, const void*) { distance = value; };
    bindings.camera_get_near_clip_plane = [](void*, const void*) { return 2.0f; };
    bindings.camera_get_far_clip_plane = [](void*, const void*) { return 10.0f; };
    UnityViewProjectionBackend projection(bindings);
    root_scene = owner_scene = world.next_scene;
    SceneTeardownStatus loading_cleanup{};
    auto loading = projection.CreateIsolatedSessionView("Loading", *primary, loading_cleanup);
    REQUIRE(loading && backdrop_enabled);
    auto* camera = static_cast<FakeObject*>(FakeGcHandleGetTarget(loading->camera_component_gchandle));
    REQUIRE(target == camera && !camera->enabled && mode == 1 && distance == 6.0f);
    REQUIRE(loading->last_hidden_canvas_count == 0);
    distance = 4.0f;
    backdrop_enabled = false;
    REQUIRE(projection.ApplyVisibility(*loading, true));
    REQUIRE(!backdrop_enabled && camera->enabled && distance == 4.0f);
    REQUIRE(loading->camera_canvas_count == 1);
    REQUIRE(projection.ApplyVisibility(*loading, false));
    backdrop_enabled = true;
    target = nullptr;
    refuse_camera = true;
    REQUIRE(!projection.ApplyVisibility(*loading, true));
    REQUIRE(!camera->enabled && backdrop_enabled);
    refuse_camera = false;
    root_canvas = false;
    REQUIRE(projection.SyncSessionSceneLayers(*loading));
    REQUIRE(!target && loading->camera_canvas_count == 0);
    root_canvas = true;
    target = &auxiliary;
    REQUIRE(projection.SyncSessionSceneLayers(*loading));
    REQUIRE(target == &auxiliary && loading->camera_canvas_count == 0);
    target = nullptr;
    for (int i = 0; i < 20; ++i) {
        REQUIRE(projection.ApplyVisibility(*loading, true));
        REQUIRE(camera->enabled && target == camera && backdrop_enabled);
        REQUIRE(projection.ApplyVisibility(*loading, false));
        REQUIRE(!camera->enabled && backdrop_enabled);
    }
    // Destroying an isolated view whose root Canvas was routed to its camera must disable
    // that Canvas before destroying the camera, preventing Unity's ScreenSpaceOverlay fallback flash.
    REQUIRE(projection.BeginDestroyIsolatedSessionView(*loading).gc_handles_released);
    REQUIRE(!backdrop_enabled);
    REQUIRE(backend.ReleaseCapturedPrimaryView(*primary));
}

void TestCameraRenderConfirmationAndNeutralOverlay() {
    FakeUnityWorld world{};
    world.Reset();
    g_world = &world;

    auto bindings = MakeFakeBindings(world);
    static FakeClass ve_cls{"VisualElement"};
    static FakeClass label_cls{"Label"};
    static int ve_ctor_tag = 10;
    static int label_ctor_tag = 11;
    static int style_setter_tag = 12;
    static std::string last_label_text{};
    static int add_count = 0;
    static int ddol_count = 0;
    static int string_new_count = 0;
    last_label_text.clear();
    add_count = 0;
    ddol_count = 0;
    string_new_count = 0;

    static auto orig_string_new = bindings.string_new;
    orig_string_new = bindings.string_new;
    bindings.string_new = [](const char* text) -> void* {
        ++string_new_count;
        return orig_string_new(text);
    };

    bindings.object_dont_destroy_on_load = [](void*, const void*) { ++ddol_count; };
    bindings.document_get_root_element = [](void* doc, const void*) -> void* {
        return static_cast<FakeObject*>(doc)->enabled ? doc : nullptr;
    };
    bindings.visual_element_get_visible = [](void* root, const void*) {
        return static_cast<FakeObject*>(root)->root_visible;
    };
    bindings.visual_element_set_visible = [](void* root, bool visible, const void*) {
        static_cast<FakeObject*>(root)->root_visible = visible;
    };
    bindings.visual_element_get_style = [](void* root, const void*) { return root; };
    bindings.inline_style_set_display = [](void* root, UnityStyleDisplayEnum style, const void*) {
        static_cast<FakeObject*>(root)->display = style.value;
    };
    bindings.panel_set_sorting_order = [](void*, float, const void*) {};
    bindings.visual_element_class = &ve_cls;
    bindings.visual_element_ctor = &ve_ctor_tag;
    bindings.visual_element_add = [](void*, void*, const void*) { ++add_count; };
    bindings.label_class = &label_cls;
    bindings.label_ctor_text = &label_ctor_tag;
    bindings.text_element_set_text = [](void*, void* text, const void*) {
        if (text) last_label_text = static_cast<const char*>(text);
    };
    bindings.style_set_width_mi = &style_setter_tag;
    bindings.runtime_invoke = [](const void* method, void* obj, void**, void** exc) -> void* {
        if (exc) *exc = nullptr;
        if (method == &ve_ctor_tag || method == &label_ctor_tag || method == &style_setter_tag) return obj;
        return FakeRuntimeInvoke(method, obj, nullptr, exc);
    };

    UnityViewProjectionBackend backend(bindings);
    auto primary = backend.CapturePrimaryViewOnce();
    REQUIRE(primary.has_value());

    SceneTeardownStatus cleanup{};
    auto secondary = backend.CreateIsolatedSessionView("RenderConfirm", *primary, cleanup);
    REQUIRE(secondary.has_value());

    void* primary_cam = FakeGcHandleGetTarget(primary->camera_component_gchandle);
    void* secondary_cam = FakeGcHandleGetTarget(secondary->camera_component_gchandle);
    REQUIRE(primary_cam != nullptr && secondary_cam != nullptr && primary_cam != secondary_cam);

    // A stale render observed before ApplyVisibility(true) must NOT confirm the view.
    backend.RecordCameraRendered(secondary_cam, 1u);
    REQUIRE(!backend.HasConfirmedCameraRender(*secondary));

    REQUIRE(backend.ApplyVisibility(*primary, false));
    REQUIRE(backend.ApplyVisibility(*secondary, true));
    REQUIRE(!backend.HasConfirmedCameraRender(*secondary));

    // Another camera rendering must NOT confirm secondary's view.
    backend.RecordCameraRendered(primary_cam, 2u);
    REQUIRE(!backend.HasConfirmedCameraRender(*secondary));

    // Only URP rendering secondary's exact camera confirms the frame.
    backend.RecordCameraRendered(secondary_cam, 3u);
    REQUIRE(backend.HasConfirmedCameraRender(*secondary));

    REQUIRE(backend.HasConfirmedCameraRender(*secondary, 3u));
    REQUIRE(!backend.HasConfirmedCameraRender(*secondary, 4u));

    // Hiding and re-showing requires a fresh render confirmation.
    REQUIRE(backend.ApplyVisibility(*secondary, false));
    REQUIRE(!backend.HasConfirmedCameraRender(*secondary));
    REQUIRE(backend.ApplyVisibility(*secondary, true));
    REQUIRE(!backend.HasConfirmedCameraRender(*secondary));
    backend.RecordCameraRendered(secondary_cam, 4u);
    REQUIRE(backend.HasConfirmedCameraRender(*secondary));

    // Neutral loading overlay lifecycle: zero leaked GC handles.
    REQUIRE(backend.CanShowNeutralLoadingOverlay());
    const auto handles_before = world.gc_handles.size();
    auto overlay = backend.CreateNeutralLoadingOverlay(*primary, "Initialisation du moteur...", 0.2f);
    REQUIRE(overlay.has_value() && overlay->IsAllocated() && overlay->visible);
    REQUIRE(ddol_count == 1 && add_count == 5);
    REQUIRE(backend.UpdateNeutralLoadingOverlay(*overlay, "Chargement des comptes...", 0.55f));
    REQUIRE(last_label_text == "Chargement des comptes...");
    // Repeated updates with unchanged label text must allocate zero managed strings.
    const int strings_after_first_update = string_new_count;
    for (int i = 0; i < 10; ++i) {
        REQUIRE(backend.UpdateNeutralLoadingOverlay(
            *overlay, "Chargement des comptes...", 0.55f + 0.01f * static_cast<float>(i)));
    }
    REQUIRE(string_new_count == strings_after_first_update);
    REQUIRE(backend.UpdateNeutralLoadingOverlay(*overlay, "Ouverture de la vue...", 0.80f));
    REQUIRE(string_new_count == strings_after_first_update + 1);
    REQUIRE(last_label_text == "Ouverture de la vue...");
    REQUIRE(backend.SetNeutralLoadingOverlayVisible(*overlay, false));
    REQUIRE(!overlay->visible);
    REQUIRE(backend.SetNeutralLoadingOverlayVisible(*overlay, true));
    REQUIRE(overlay->visible);
    backend.DestroyNeutralLoadingOverlay(*overlay);
    REQUIRE(!overlay->IsAllocated() && !overlay->visible);
    REQUIRE(world.gc_handles.size() == handles_before);

    // Early bootstrap loading overlay can mount BEFORE CapturePrimaryViewOnce and must not
    // cause CapturePrimaryViewOnce(overlay.doc_gchandle) to fail ambiguity checks.
    auto early_overlay = backend.CreateNeutralLoadingOverlayFromBootstrap("Initialisation du moteur...", 0.04f);
    REQUIRE(early_overlay.has_value() && early_overlay->IsAllocated() && early_overlay->visible);
    auto* early_doc = static_cast<FakeObject*>(FakeGcHandleGetTarget(early_overlay->doc_gchandle));
    REQUIRE(early_doc != nullptr);
    world.doc_array.slots[0] = &world.primary_doc;
    world.doc_array.slots[1] = early_doc;
    world.doc_array.length = 2u;
    REQUIRE(!backend.CapturePrimaryViewOnce().has_value());  // Ambiguous without ignore handle
    auto captured_ignoring_overlay = backend.CapturePrimaryViewOnce(early_overlay->doc_gchandle);
    REQUIRE(captured_ignoring_overlay.has_value());
    REQUIRE(backend.ReleaseCapturedPrimaryView(*captured_ignoring_overlay));
    world.doc_array.length = 1u;
    backend.DestroyNeutralLoadingOverlay(*early_overlay);
    REQUIRE(!early_overlay->IsAllocated());
    REQUIRE(world.gc_handles.size() == handles_before);

    REQUIRE(backend.BeginDestroyIsolatedSessionView(*secondary).gc_handles_released);
    REQUIRE(backend.ReleaseCapturedPrimaryView(*primary));
    REQUIRE(world.gc_handles.empty());
}

void TestEndCameraRenderingEventSubscription() {
    FakeUnityWorld world{};
    world.Reset();
    g_world = &world;

    static int add_tag = 1;
    static int remove_tag = 2;
    static int sig_tag = 3;
    static int del_cls_tag = 4;
    static int ctor_tag = 5;
    static int invoke_field_tag = 6;
    static void* stored_invoke_impl = nullptr;
    static void* subscribed_delegate = nullptr;
    static int add_calls = 0;
    static int remove_calls = 0;
    static int ctor_calls = 0;
    stored_invoke_impl = nullptr;
    subscribed_delegate = nullptr;
    add_calls = 0;
    remove_calls = 0;
    ctor_calls = 0;

    auto bindings = MakeFakeBindings(world);
    bindings.rpm_add_end_camera_mi = &add_tag;
    bindings.rpm_remove_end_camera_mi = &remove_tag;
    bindings.rpm_end_camera_signature_mi = &sig_tag;
    bindings.rpm_end_camera_delegate_class = &del_cls_tag;
    bindings.rpm_end_camera_delegate_ctor_mi = &ctor_tag;
    bindings.delegate_invoke_impl_field = &invoke_field_tag;
    bindings.field_set_value = [](void* obj, void* field, void* value) {
        if (obj != nullptr && field == &invoke_field_tag && value != nullptr) {
            std::memcpy(&stored_invoke_impl, value, sizeof(stored_invoke_impl));
        }
    };
    bindings.field_get_value = [](void* obj, void* field, void* out_value) {
        if (obj != nullptr && field == &invoke_field_tag && out_value != nullptr) {
            std::memcpy(out_value, &stored_invoke_impl, sizeof(stored_invoke_impl));
        }
    };
    bindings.runtime_invoke = [](const void* method, void* obj, void** params, void** exc) -> void* {
        if (exc) *exc = nullptr;
        if (method == &ctor_tag && obj != nullptr && params != nullptr && params[0] == nullptr &&
            params[1] != nullptr && *reinterpret_cast<const void**>(params[1]) == &sig_tag) {
            ++ctor_calls;
            return nullptr;
        }
        if (method == &add_tag && params != nullptr && params[0] != nullptr) {
            ++add_calls;
            subscribed_delegate = params[0];
            return nullptr;
        }
        if (method == &remove_tag && params != nullptr && params[0] == subscribed_delegate) {
            ++remove_calls;
            subscribed_delegate = nullptr;
            return nullptr;
        }
        return FakeRuntimeInvoke(method, obj, params, exc);
    };

    UnityViewProjectionBackend backend(bindings);
    REQUIRE(backend.IsResolved());
    auto primary = backend.CapturePrimaryViewOnce();
    REQUIRE(primary.has_value());
    REQUIRE(backend.ApplyVisibility(*primary, true));
    REQUIRE(!backend.HasConfirmedCameraRender(*primary));

    // Subscribe purely via RenderPipelineManager.add_endCameraRendering (no machine-code detour).
    REQUIRE(backend.InstallRenderObserver());
    REQUIRE(backend.IsRenderObserverActive());
    REQUIRE(ctor_calls == 1 && add_calls == 1 && remove_calls == 0);
    REQUIRE(subscribed_delegate != nullptr && stored_invoke_impl != nullptr);

    // Invoke the delegate's invoke_impl with the exact Unity/MulticastDelegate ABI.
    using DelegateInvokeFn = void (*)(void*, void*, void*, const void*);
    DelegateInvokeFn invoke_fn = nullptr;
    std::memcpy(&invoke_fn, &stored_invoke_impl, sizeof(invoke_fn));
    void* primary_cam = FakeGcHandleGetTarget(primary->camera_component_gchandle);
    backend.SetObservedFrameToken(42u);
    invoke_fn(subscribed_delegate, nullptr, primary_cam, &sig_tag);
    REQUIRE(backend.HasConfirmedCameraRender(*primary));

    // Unsubscribe cleanly via RenderPipelineManager.remove_endCameraRendering and free GC handle.
    backend.UninstallRenderObserver();
    REQUIRE(!backend.IsRenderObserverActive());
    REQUIRE(remove_calls == 1 && subscribed_delegate == nullptr);
    REQUIRE(backend.ReleaseCapturedPrimaryView(*primary));
    REQUIRE(world.gc_handles.empty());
}

void TestBeginCameraRenderingEventSubscriptionAndRollback() {
    FakeUnityWorld world{};
    world.Reset();
    g_world = &world;

    static int add_begin_tag = 0;
    static int remove_begin_tag = 0;
    static int begin_sig_tag = 0;
    static int add_end_tag = 0;
    static int remove_end_tag = 0;
    static int end_sig_tag = 0;
    static int del_cls_tag = 0;
    static int ctor_tag = 0;
    static int invoke_field_tag = 0;

    static int ctor_calls = 0;
    static int add_begin_calls = 0;
    static int remove_begin_calls = 0;
    static int add_end_calls = 0;
    static int remove_end_calls = 0;
    static bool fail_begin_add = false;
    static void* begin_delegate = nullptr;
    static void* end_delegate = nullptr;
    static void* begin_invoke_impl = nullptr;
    static void* end_invoke_impl = nullptr;
    static void* last_allocated_delegate = nullptr;
    static bool next_is_begin = false;

    ctor_calls = 0;
    add_begin_calls = 0;
    remove_begin_calls = 0;
    add_end_calls = 0;
    remove_end_calls = 0;
    fail_begin_add = false;
    begin_delegate = nullptr;
    end_delegate = nullptr;
    begin_invoke_impl = nullptr;
    end_invoke_impl = nullptr;
    last_allocated_delegate = nullptr;
    next_is_begin = false;

    auto bindings = MakeFakeBindings(world);
    bindings.rpm_add_begin_camera_mi = &add_begin_tag;
    bindings.rpm_remove_begin_camera_mi = &remove_begin_tag;
    bindings.rpm_begin_camera_signature_mi = &begin_sig_tag;
    bindings.rpm_add_end_camera_mi = &add_end_tag;
    bindings.rpm_remove_end_camera_mi = &remove_end_tag;
    bindings.rpm_end_camera_signature_mi = &end_sig_tag;
    bindings.rpm_end_camera_delegate_class = &del_cls_tag;
    bindings.rpm_end_camera_delegate_ctor_mi = &ctor_tag;
    bindings.delegate_invoke_impl_field = &invoke_field_tag;
    bindings.field_set_value = [](void* obj, void* field, void* value) {
        if (obj != nullptr && field == &invoke_field_tag && value != nullptr) {
            if (next_is_begin) {
                std::memcpy(&begin_invoke_impl, value, sizeof(begin_invoke_impl));
            } else {
                std::memcpy(&end_invoke_impl, value, sizeof(end_invoke_impl));
            }
        }
    };
    bindings.field_get_value = [](void* obj, void* field, void* out_value) {
        if (obj != nullptr && field == &invoke_field_tag && out_value != nullptr) {
            void* src = next_is_begin ? begin_invoke_impl : end_invoke_impl;
            std::memcpy(out_value, &src, sizeof(src));
        }
    };
    bindings.runtime_invoke = [](const void* method, void* obj, void** params, void** exc) -> void* {
        if (exc) *exc = nullptr;
        if (method == &ctor_tag && obj != nullptr && params != nullptr && params[0] == nullptr &&
            params[1] != nullptr) {
            const void* sig = *reinterpret_cast<const void**>(params[1]);
            next_is_begin = (sig == &begin_sig_tag);
            last_allocated_delegate = obj;
            ++ctor_calls;
            return nullptr;
        }
        if (method == &add_end_tag && params != nullptr && params[0] != nullptr) {
            ++add_end_calls;
            end_delegate = params[0];
            return nullptr;
        }
        if (method == &remove_end_tag && params != nullptr && params[0] == end_delegate) {
            ++remove_end_calls;
            end_delegate = nullptr;
            return nullptr;
        }
        if (method == &add_begin_tag && params != nullptr && params[0] != nullptr) {
            ++add_begin_calls;
            if (fail_begin_add) {
                if (exc) *exc = params[0];
                return nullptr;
            }
            begin_delegate = params[0];
            return nullptr;
        }
        if (method == &remove_begin_tag && params != nullptr && params[0] == begin_delegate) {
            ++remove_begin_calls;
            begin_delegate = nullptr;
            return nullptr;
        }
        return FakeRuntimeInvoke(method, obj, params, exc);
    };

    UnityViewProjectionBackend backend(bindings);
    REQUIRE(backend.IsResolved());

    // Partial failure on beginCameraRendering must roll back endCameraRendering with zero leaked handles.
    fail_begin_add = true;
    REQUIRE(!backend.InstallRenderObserver());
    REQUIRE(!backend.IsRenderObserverActive());
    REQUIRE(!backend.HasBeginCameraRenderingObserver());
    REQUIRE(add_end_calls == 1 && remove_end_calls == 1 && end_delegate == nullptr);
    REQUIRE(world.gc_handles.empty());

    // Normal installation subscribes both events and dispatches beginCameraRendering callbacks.
    fail_begin_add = false;
    struct CallbackCapture {
        void* camera = nullptr;
        int calls = 0;
    } capture{};
    backend.SetBeginCameraRenderingCallback(
        [](void* camera, void* user_data) noexcept {
            auto* out = static_cast<CallbackCapture*>(user_data);
            out->camera = camera;
            ++out->calls;
        },
        &capture);

    REQUIRE(backend.InstallRenderObserver());
    REQUIRE(backend.IsRenderObserverActive());
    REQUIRE(backend.HasBeginCameraRenderingObserver());
    REQUIRE(ctor_calls == 4 && add_begin_calls == 2 && add_end_calls == 2);
    REQUIRE(begin_delegate != nullptr && end_delegate != nullptr && begin_invoke_impl != nullptr);

    using DelegateInvokeFn = void (*)(void*, void*, void*, const void*);
    DelegateInvokeFn begin_fn = nullptr;
    std::memcpy(&begin_fn, &begin_invoke_impl, sizeof(begin_fn));
    int fake_camera_tag = 0;
    begin_fn(begin_delegate, nullptr, &fake_camera_tag, &begin_sig_tag);
    REQUIRE(capture.calls == 1 && capture.camera == &fake_camera_tag);

    backend.SetBeginCameraRenderingCallback(nullptr, nullptr);
    begin_fn(begin_delegate, nullptr, &fake_camera_tag, &begin_sig_tag);
    REQUIRE(capture.calls == 1);

    backend.UninstallRenderObserver();
    REQUIRE(!backend.IsRenderObserverActive());
    REQUIRE(!backend.HasBeginCameraRenderingObserver());
    REQUIRE(remove_begin_calls == 1 && remove_end_calls == 2);
    REQUIRE(begin_delegate == nullptr && end_delegate == nullptr);
    REQUIRE(world.gc_handles.empty());
}

void TestSceneVisibilityHoistedTypesAndCachedRawHandles() {
    FakeUnityWorld world{};
    world.Reset();
    g_world = &world;

    struct SimpleRoot { std::int32_t layer = 0; bool enabled = true; };
    struct SimpleList { std::vector<void*> items; };
    struct FakeArray1 { std::uintptr_t hdr[4]{0, 0, 0, 1}; void* items[1]{nullptr}; };

    static std::vector<SimpleRoot> roots;
    static SimpleList root_list{};
    static FakeArray1 rend_arr{};
    static FakeArray1 empty_arr{};
    static int rend_cls_tag = 1;
    static int canvas_cls_tag = 2;
    static int s_type_get_object_calls = 0;
    static int s_get_target_calls = 0;
    static int s_get_components_calls = 0;
    static UnitySceneHandle target_scene = 2;

    roots.clear();
    roots.reserve(16u);  // Keep pointers stable across append-only root tests.
    roots.resize(10u);
    root_list.items.clear();
    for (auto& r : roots) root_list.items.push_back(&r);
    rend_arr.hdr[3] = 1;
    empty_arr.hdr[3] = 0;
    s_type_get_object_calls = 0;
    s_get_target_calls = 0;
    s_get_components_calls = 0;
    target_scene = 2;

    auto bindings = MakeFakeBindings(world);
    static auto orig_get_target = bindings.gchandle_get_target;
    static auto orig_is_alive = bindings.object_is_alive;
    static auto orig_get_scene = bindings.game_object_get_scene;
    orig_get_target = bindings.gchandle_get_target;
    orig_is_alive = bindings.object_is_alive;
    orig_get_scene = bindings.game_object_get_scene;

    bindings.renderer_class = &rend_cls_tag;
    bindings.canvas_class = &canvas_cls_tag;
    bindings.class_get_type = [](void* cls) -> const void* { return cls; };
    bindings.type_get_object = [](const void* t) -> void* {
        ++s_type_get_object_calls;
        return const_cast<void*>(t);
    };
    bindings.gchandle_get_target = [](std::uintptr_t h) -> void* {
        ++s_get_target_calls;
        return orig_get_target(h);
    };
    auto is_simple_root = [](void* p) {
        const auto addr = reinterpret_cast<std::uintptr_t>(p);
        const auto lo = reinterpret_cast<std::uintptr_t>(roots.data());
        const auto hi = reinterpret_cast<std::uintptr_t>(roots.data() + roots.size());
        return addr >= lo && addr < hi;
    };
    static decltype(is_simple_root) s_is_simple = is_simple_root;
    bindings.object_is_alive = [](void* obj, const void* m) -> bool {
        if (s_is_simple(obj)) return true;
        return orig_is_alive(obj, m);
    };
    bindings.game_object_get_scene = [](void* go, const void* m) -> UnitySceneHandle {
        if (s_is_simple(go)) return target_scene;
        return orig_get_scene(go, m);
    };
    bindings.component_get_game_object = [](void* comp, const void*) -> void* { return comp; };
    bindings.game_object_get_layer = [](void* go, const void*) -> std::int32_t {
        return s_is_simple(go) ? static_cast<SimpleRoot*>(go)->layer : 0;
    };
    bindings.game_object_set_layer = [](void* go, std::int32_t l, const void*) {
        if (s_is_simple(go)) static_cast<SimpleRoot*>(go)->layer = l;
    };
    bindings.renderer_get_enabled = [](void* comp, const void*) -> bool {
        return s_is_simple(comp) ? static_cast<SimpleRoot*>(comp)->enabled : false;
    };
    bindings.renderer_set_enabled = [](void* comp, bool v, const void*) {
        if (s_is_simple(comp)) static_cast<SimpleRoot*>(comp)->enabled = v;
    };
    static auto orig_array_length = bindings.array_length;
    orig_array_length = bindings.array_length;
    bindings.array_length = [](void* arr) -> std::uint32_t {
        if (arr == &rend_arr || arr == &empty_arr) {
            return static_cast<std::uint32_t>(static_cast<FakeArray1*>(arr)->hdr[3]);
        }
        return orig_array_length(arr);
    };
    bindings.get_components_in_children = [](void* go, void* sys_type, bool, const void*) -> void* {
        ++s_get_components_calls;
        if (sys_type == &rend_cls_tag) {
            rend_arr.items[0] = go;
            return &rend_arr;
        }
        return &empty_arr;
    };
    bindings.game_object_list_class = &root_list;
    static int list_ctor_tag = 77;
    bindings.game_object_list_ctor = &list_ctor_tag;
    static auto orig_obj_new = bindings.object_new;
    static auto orig_invoke = bindings.runtime_invoke;
    orig_obj_new = bindings.object_new;
    orig_invoke = bindings.runtime_invoke;
    bindings.object_new = [](void* cls) -> void* {
        if (cls == &root_list) return &root_list;
        return orig_obj_new(cls);
    };
    bindings.runtime_invoke = [](const void* m, void* obj, void** p, void** exc) -> void* {
        if (m == &list_ctor_tag) {
            if (exc) *exc = nullptr;
            return nullptr;
        }
        return orig_invoke(m, obj, p, exc);
    };
    bindings.scene_get_root_count = [](UnitySceneHandle*, const void*) -> std::int32_t {
        return static_cast<std::int32_t>(roots.size());
    };
    bindings.scene_get_root_game_objects = [](UnitySceneHandle*, void* list, const void*) {
        auto* l = static_cast<SimpleList*>(list);
        l->items.clear();
        for (auto& r : roots) l->items.push_back(&r);
    };
    bindings.game_object_list_get_count = [](void* list, const void*) -> std::int32_t {
        return static_cast<std::int32_t>(static_cast<SimpleList*>(list)->items.size());
    };
    bindings.game_object_list_get_item = [](void* list, std::int32_t i, const void*) -> void* {
        return static_cast<SimpleList*>(list)->items[static_cast<std::size_t>(i)];
    };
    bindings.game_object_list_clear = [](void* list, const void*) {
        static_cast<SimpleList*>(list)->items.clear();
    };

    UnityViewProjectionBackend backend(bindings);
    REQUIRE(backend.IsResolved());
    auto primary = backend.CapturePrimaryViewOnce();
    REQUIRE(primary.has_value());
    SceneTeardownStatus td{};
    auto sec = backend.CreateIsolatedSessionView("S_OPT", *primary, td, nullptr, 1u);
    REQUIRE(sec.has_value());
    target_scene = sec->scene;

    // 10 roots: hoisted System.Type lookup must invoke type_get_object exactly 2 times (Renderer + Canvas).
    s_type_get_object_calls = 0;
    s_get_components_calls = 0;
    REQUIRE(backend.SyncSessionSceneLayers(*sec, true));
    REQUIRE(s_type_get_object_calls == 2);
    REQUIRE(s_get_components_calls == 20);
    for (const auto& r : roots) {
        REQUIRE(r.layer == sec->isolated_layer);
    }

    // Incremental layer sync with unchanged roots must do zero GetComponentsInChildren calls.
    s_get_components_calls = 0;
    REQUIRE(backend.SyncSessionSceneLayers(*sec, false));
    REQUIRE(s_get_components_calls == 0);
    REQUIRE(sec->last_layered_root_count == 10u);

    // Appending 1 new root: incremental layer sync scans only the new root (2 calls, not 22).
    roots.push_back(SimpleRoot{});
    s_get_components_calls = 0;
    REQUIRE(backend.SyncSessionSceneLayers(*sec, false));
    REQUIRE(s_get_components_calls == 2);
    REQUIRE(roots.back().layer == sec->isolated_layer);
    REQUIRE(sec->last_layered_root_count == 11u);

    // Hide the secondary view, confirm HiddenVisual caches raw component pointers, and verify
    // steady-state SyncHiddenSceneWorldRoots does not resolve hidden_visual handles via gchandle_get_target.
    REQUIRE(backend.ApplyVisibility(*sec, false));
    REQUIRE(backend.SyncHiddenSceneWorldRoots(*sec, true));
    REQUIRE(sec->hidden_visuals.size() == roots.size());
    for (const auto& hv : sec->hidden_visuals) {
        REQUIRE(hv.raw != nullptr);
    }
    s_get_target_calls = 0;
    s_get_components_calls = 0;
    REQUIRE(backend.SyncHiddenSceneWorldRoots(*sec, false));
    // Only scratch list (1) + 11 root handles (11) = 12; the 11 hidden_visuals use cached raw pointers (0).
    REQUIRE(s_get_target_calls <= static_cast<int>(roots.size()) + 2);
    REQUIRE(s_get_components_calls == 0);

    // Append-only root arrival while hidden scans only the newly appended root, not the full scene.
    roots.push_back(SimpleRoot{});
    s_get_components_calls = 0;
    REQUIRE(backend.SyncHiddenSceneWorldRoots(*sec, false));
    REQUIRE(s_get_components_calls == 2);
    REQUIRE(!roots.back().enabled);
    REQUIRE(sec->last_hidden_root_count == 12u);
    REQUIRE(sec->last_hidden_renderer_count == 12u);

    REQUIRE(backend.ApplyVisibility(*sec, true));
    REQUIRE(sec->hidden_visuals.empty());
    for (const auto& r : roots) {
        REQUIRE(r.enabled);
    }

    auto destroy_td = backend.BeginDestroyIsolatedSessionView(*sec);
    REQUIRE(destroy_td.scene_unload_requested);
    REQUIRE(backend.ReleaseCapturedPrimaryView(*primary));
}

}  // namespace

int main() {
    TestPreservedUiTreeVisibility();
    TestFailClosedOnNullModule();
    TestCaptureCreateToggleAndDeferredAsyncUnload();
    TestRejectsAmbiguousBootstrapUiDocuments();
    TestRollbackOnCloneFailureAndPhysicsFailure();
    TestSceneWorldRootVisibilityPreservesHostObjects();
    TestRuntimeSceneOwnershipWithoutPreviewCamera();
    TestDisjointLayersAndCameraCullingMasks();
    TestCameraRenderConfirmationAndNeutralOverlay();
    TestEndCameraRenderingEventSubscription();
    TestBeginCameraRenderingEventSubscriptionAndRollback();
    TestSceneVisibilityHoistedTypesAndCachedRawHandles();
    std::cout << "PASS: adapters_presentation_unity\n";
    return 0;
}
