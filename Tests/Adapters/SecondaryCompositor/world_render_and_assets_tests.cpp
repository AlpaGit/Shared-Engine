#include "Tests/Adapters/SecondaryCompositor/TestHarness.h"

namespace {

using namespace single_window::tests::secondary_compositor;

void TestMapFeatureKeyBinding() {
    FakeEnv env{};
    FakeEnv::active = &env;
    auto b = env.MakeBindings();
    static int registry, state_machine, feature_key, duplicate;
    static void* children[] = {&state_machine, &feature_key, nullptr, nullptr};
    b.class_get_nested_types = [](void* owner, void** iter) -> void* {
        if (owner != &registry) return nullptr;
        auto** pos = *iter ? static_cast<void**>(*iter) : children;
        *iter = pos + 1;
        return *pos;
    };
    b.class_get_name = [](void* type) { return type == &state_machine ? "Loader" : "FeatureKey"; };
    SecondaryCompositorBootstrap boot(b);
    // The feature enum exists only inside the registry alongside a state machine.
    REQUIRE(boot.FindUniqueNestedType(&registry, "FeatureKey") == &feature_key);
    REQUIRE(!boot.FindUniqueNestedType(&state_machine, "FeatureKey"));
    REQUIRE(!boot.FindUniqueNestedType(&registry, "Missing"));
    children[2] = &duplicate;
    REQUIRE(!boot.FindUniqueNestedType(&registry, "FeatureKey"));
    children[2] = nullptr;
}

void TestMinimapWorldBinding() {
    FakeEnv env{};
    FakeEnv::active = &env;
    auto b = env.MakeBindings();
    static int cartography, world, settings, other, duplicate;
    static void* fields[] = {&settings, &world, nullptr};
    b.class_get_fields = [](void* type, void** iter) -> void* {
        if (type != &cartography) return nullptr;
        auto** pos = *iter ? static_cast<void**>(*iter) : fields;
        *iter = pos + 1;
        return *pos;
    };
    b.field_get_flags = [](void*) { return 0; };
    b.field_get_type = [](void* field) -> const void* {
        return field == &settings ? &other : &world;
    };
    SecondaryCompositorBootstrap boot(b);
    // A non-null settings object does not tell us whether a world has been selected.
    REQUIRE(boot.FindUniqueInstanceField(&cartography, &world) == &world);
    fields[1] = nullptr;
    REQUIRE(!boot.FindUniqueInstanceField(&cartography, &world));
    fields[1] = &duplicate;
    fields[0] = &world;
    REQUIRE(!boot.FindUniqueInstanceField(&cartography, &world));
}

void TestWorldCameraEntityPanelAndTitleIsolation() {
    FakeEnv env{};
    env.static_opt_flags = {{0u, 0u, 0u}};
    FakeEnv::active = &env;

    FakeObject* primary_link = env.MakeObj(&env.cls_other, "link_A");
    FakeObject* secondary_link = env.MakeObj(&env.cls_other, "link_B");
    FakeObject* primary_bus = env.MakeObj(&env.cls_event_bus, "bus_A");
    FakeObject* secondary_bus = env.MakeObj(&env.cls_event_bus, "bus_B");
    FakeObject* primary_reg = env.MakeObj(&env.cls_other, "reg_A");
    FakeObject* secondary_reg = env.MakeObj(&env.cls_other, "reg_B");
    FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "comp_A");
    primary_comp->bus = primary_bus;
    primary_comp->registry = primary_reg;
    FakeObject* secondary_cam = env.MakeObj(&env.cls_other, "cam_B");
    FakeObject* secondary_ui_go = env.MakeObj(&env.cls_game_object, "ui_B");
    FakeObject* secondary_root = env.MakeObj(&env.cls_other, "root_B");
    FakeObject* secondary_doc = env.MakeObj(&env.cls_other, "doc_B");
    secondary_doc->root_element = secondary_root;

    env.static_zaap_link = primary_link;
    FakeObject* primary_layers = env.MakeObj(&env.cls_layer_list, "layers_A");
    env.static_layers_list = primary_layers;
    for (std::size_t i = 0u; i < 10u; ++i) {
        FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "layer_A");
        layer->layer_order = static_cast<std::int32_t>(i);
        layer->layer_name = env.MakeStr(L"L" + std::to_wstring(i));
        env.static_layers[i] = layer;
        primary_layers->list_items.push_back(layer);
    }

    static int cls_comp_tag = 101;
    static int fld_opt_bus = 102;
    static int fld_win_bus = 103;
    static int panel_b_tag = 104;
    static int panel_a_tag = 105;
    static FakeObject* s_sec_root = nullptr;
    s_sec_root = secondary_root;
    FakeObject* comp_holder = env.MakeObj(&cls_comp_tag, "comp_in_ddol");
    FakeObject* comp_go = env.MakeObj(&env.cls_game_object, "go_from_comp");
    static FakeObject* s_comp_holder = nullptr;
    static FakeObject* s_comp_go = nullptr;
    static int s_comp_go_layer = 0;
    s_comp_holder = comp_holder;
    s_comp_go = comp_go;
    s_comp_go_layer = 0;

    auto b = env.MakeBindings();
    b.component_class = &cls_comp_tag;
    b.new_weak_handle = b.gchandle_new;
    b.option_fields.push_back({&env.f_comp_registry, &env.f_comp_registry, &env.f_layer_order});
    b.element_bounds = [](void* obj, const void*) {
        const auto* element = static_cast<FakeObject*>(obj);
        return SecondaryCompositorBindings::Bounds{0, 0, element->active ? 640.0f : 0.0f, 480};
    };
    b.layer_element_field = &env.f_comp_registry;
    b.widget_hub_class = &env.cls_view_hub;
    b.widget_manager_field = &env.f_comp_registry;
    b.widget_manager_class = &env.cls_game_object;
    b.widget_element_field = &env.f_comp_registry;
    b.element_visible = [](void* obj, const void*) { return static_cast<FakeObject*>(obj)->active; };
    b.element_child_count = [](void* obj, const void*) { return static_cast<FakeObject*>(obj)->layer_order; };
    b.options_bus_field = &fld_opt_bus;
    b.input_bus_field = b.cursor_bus_field = &fld_opt_bus;
    b.action_manager_field = &env.f_comp_registry;
    b.selection_renderer_field = &env.f_comp_registry;
    b.cell_renderers.push_back({&env.cls_other, &env.f_comp_registry});
    b.cells_class = &env.cls_other;
    b.cells_bus_field = &env.f_comp_bus;
    b.block_actions = [](void* manager, void* token, const void*) {
        REQUIRE(token != nullptr);
        static_cast<FakeObject*>(manager)->active = false;
        static_cast<FakeObject*>(manager)->is_running = 0;
    };
    b.unblock_actions = [](void* manager, void*, const void*) {
        auto* maps = static_cast<FakeObject*>(manager);
        maps->active = !maps->destroyed && !maps->other_blocker;
        maps->is_running = maps->active ? 1 : 0;
    };
    b.game_object_get_scene = [](void* go, const void*) { return static_cast<FakeObject*>(go)->moved_to_scene; };
    static int feature_registry_a, feature_registry_b, feature_lookup;
    static void* active_feature_registry = &feature_registry_a;
    active_feature_registry = &feature_registry_a;
    static int closure_suspended_field_tag;
    static auto get_static = b.field_static_get_value;
    static auto invoke_feature = b.runtime_invoke;
    static FakeObject* shared_feature;
    shared_feature = env.MakeObj(&env.cls_other, "shared_feature");
    b.map_render_feature.registry = &feature_registry_a;
    b.map_render_feature.key = 37;
    b.map_render_feature.get_item = &feature_lookup;
    b.map_render_feature.is_active = [](void* feature, const void*) {
        return static_cast<FakeObject*>(feature)->active;
    };
    b.map_render_feature.set_active = [](void* feature, bool value, const void*) {
        static_cast<FakeObject*>(feature)->active = value;
    };
    struct FakePreLoadMapSm {
        std::int32_t state;
        void* closure;
    };
    b.preload_map_tracker.is_valuetype = true;
    b.preload_map_tracker.unboxed_state_offset = offsetof(FakePreLoadMapSm, state);
    b.preload_map_tracker.unboxed_closure_offset = offsetof(FakePreLoadMapSm, closure);
    b.preload_map_tracker.closure_suspended_field = &closure_suspended_field_tag;
    b.field_static_get_value = [](void* field, void* out) {
        if (field == &feature_registry_a) *static_cast<void**>(out) = active_feature_registry;
        else get_static(field, out);
    };
    b.runtime_invoke = [](const void* method, void* obj, void** args, void** exc) -> void* {
        if (method != &feature_lookup) return invoke_feature(method, obj, args, exc);
        REQUIRE(obj == active_feature_registry && *static_cast<int*>(args[0]) == 37);
        if (shared_feature->display_throws) *exc = shared_feature;
        return shared_feature;
    };
    static float s_live_shader_float = 0.0f;
    static float s_live_shader_named_float = 0.0f;
    static float s_live_sync_time = 0.0f;
    static float s_live_shader_vec_x = 0.0f;
    static float s_live_shader_color_r = 0.0f;
    static float s_live_shader_mat0 = 0.0f;
    static void* s_live_shader_tex = nullptr;
    static bool s_live_shader_kw = false;
    static bool s_throw_on_shader_float = false;
    s_live_shader_float = 0.0f;
    s_live_shader_named_float = 0.0f;
    s_live_sync_time = 0.0f;
    s_live_shader_vec_x = 0.0f;
    s_live_shader_color_r = 0.0f;
    s_live_shader_mat0 = 0.0f;
    s_live_shader_tex = nullptr;
    s_live_shader_kw = false;
    s_throw_on_shader_float = false;
    b.object_is_alive = [](void* obj, const void*) -> bool {
        return obj != nullptr && !static_cast<FakeObject*>(obj)->destroyed;
    };
    b.shader_property_to_id = [](void* name_str, const void*) -> std::int32_t {
        return name_str != nullptr ? 202 : 0;
    };
    b.shader_set_global_float_id = [](std::int32_t id, float v, const void*) {
        if (s_throw_on_shader_float) throw int{1};
        if (id == 101) s_live_shader_float = v;
        else if (id == 202) s_live_shader_named_float = v;
        else if (id == 303) s_live_sync_time = v;
    };
    b.shader_set_global_vector_id = [](std::int32_t id, const void* vec, const void*) {
        if (id == 102 && vec != nullptr) {
            s_live_shader_vec_x = static_cast<const SecondaryCompositorBootstrap::ShaderVec4*>(vec)->x;
        }
    };
    b.shader_set_global_color_id = [](std::int32_t id, const void* col, const void*) {
        if (id == 103 && col != nullptr) {
            s_live_shader_color_r = static_cast<const SecondaryCompositorBootstrap::ShaderVec4*>(col)->x;
        }
    };
    b.shader_set_global_matrix_id = [](std::int32_t id, const void* mat, const void*) {
        if (id == 104 && mat != nullptr) {
            s_live_shader_mat0 = static_cast<const SecondaryCompositorBootstrap::ShaderMat4*>(mat)->m[0];
        }
    };
    b.shader_set_global_texture_id = [](std::int32_t id, void* tex, const void*) {
        if (id == 105) s_live_shader_tex = tex;
    };
    b.shader_set_keyword = [](const std::uint32_t* kw, bool val, const void*) {
        if (kw != nullptr && *kw == 77u) s_live_shader_kw = val;
    };
    b.transition_camera_field = &fld_win_bus;
    b.transition_view_field = &env.f_comp_registry;
    b.window_title_bus_field = &fld_win_bus;
    b.entity_render_bus_field = &fld_win_bus;
    b.animated_entity_object_field = &env.f_comp_registry;
    b.class_is_assignable_from = [](void* dst, void* src) -> bool { return dst == src; };
    b.component_get_game_object = [](void* comp, const void*) -> void* {
        return comp == s_comp_holder ? s_comp_go : nullptr;
    };
    b.game_object_get_layer = [](void* go, const void*) -> std::int32_t {
        return go == s_comp_go ? s_comp_go_layer : 0;
    };
    b.game_object_set_layer = [](void* go, std::int32_t l, const void*) {
        if (go == s_comp_go) s_comp_go_layer = l;
    };
    b.visual_element_get_panel = [](void* ve, const void*) -> void* {
        return ve == s_sec_root ? static_cast<void*>(&panel_b_tag) : static_cast<void*>(&panel_a_tag);
    };
    static auto s_orig_field_get = b.field_get_value;
    s_orig_field_get = b.field_get_value;
    b.field_get_value = [](void* obj, void* field, void* out) {
        if (field == &fld_opt_bus || field == &fld_win_bus) {
            void* bus = static_cast<FakeObject*>(obj)->bus;
            std::memcpy(out, &bus, sizeof(bus));
            return;
        }
        if (field == &closure_suspended_field_tag) {
            const std::uint8_t flag = static_cast<FakeObject*>(obj)->is_running ? 1u : 0u;
            std::memcpy(out, &flag, sizeof(flag));
            return;
        }
        s_orig_field_get(obj, field, out);
    };

    const auto link_b_h = env.Pin(secondary_link);
    const auto cam_b_h = env.Pin(secondary_cam);
    const auto ui_go_b_h = env.Pin(secondary_ui_go);
    const auto ui_doc_b_h = env.Pin(secondary_doc);

    {
        SecondaryCompositorBootstrap boot(b);
        env.observe_bootstrap = &boot;
        env.next_secondary_bus = secondary_bus;
        env.next_secondary_registry = secondary_reg;
        boot.RegisterPrimaryCompositor(primary_comp);

        SecondarySlotViewBinding bind{};
        bind.scene_handle = 77;
        bind.zaap_link_gchandle = link_b_h;
        bind.camera_gchandle = cam_b_h;
        bind.ui_object_gchandle = ui_go_b_h;
        bind.ui_document_gchandle = ui_doc_b_h;
        bind.isolated_layer = 30;
        bind.culling_mask = (1 << 30);
        std::string err;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, bind, &err));

        auto* completion = env.MakeObj(&env.cls_other, "map_completion");
        const auto finish = [](void* closure, const void* info) {
            REQUIRE(info == closure);
            ++static_cast<FakeObject*>(closure)->display_requests;
            shared_feature->active = false;
        };
        shared_feature->active = true;
        finish(completion, completion);
        REQUIRE(!shared_feature->active && completion->display_requests == 1);


        // DontDestroyOnLoad(Component) unwraps to GameObject, moves to slot 2 scene, and applies layer 30.
        const auto tok = boot.EnterBusContext(secondary_bus);
        bool ddol_fell_through = false;
        static bool* s_ddol_flag = nullptr;
        s_ddol_flag = &ddol_fell_through;
        boot.HandleDontDestroyOnLoad(comp_holder, [](void*, const void*) { *s_ddol_flag = true; }, nullptr);
        REQUIRE(!ddol_fell_through);
        REQUIRE(comp_go->moved_to_scene == 77);
        REQUIRE(s_comp_go_layer == 30);
        boot.LeaveContext(tok);

        // EventDispatcher.ProcessEvent scopes secondary panel clicks to slot 1.
        static SecondaryCompositorBootstrap* s_boot = nullptr;
        static std::size_t s_seen_slot = 99u;
        s_boot = &boot;
        s_seen_slot = 99u;
        boot.HandleEventDispatcherProcessEvent(
            nullptr, nullptr, &panel_b_tag,
            [](void*, void*, void*, const void*) { s_seen_slot = s_boot->ActiveContextSlot(); }, nullptr);
        REQUIRE(s_seen_slot == 1u);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        REQUIRE(boot.PanelEventsScopedCount() == 1u);

        // CachedDataService.LoadAllOptionsManager enters slot 1 via m_bus.
        FakeObject* opt_b = env.MakeObj(&env.cls_other, "opts_B");
        opt_b->bus = secondary_bus;
        s_seen_slot = 99u;
        boot.HandleOptionsLoadAll(
            opt_b, 2,
            [](void*, std::int32_t, const void*) -> void* {
                s_seen_slot = s_boot->ActiveContextSlot();
                return nullptr;
            },
            nullptr);
        REQUIRE(s_seen_slot == 1u);

        // A delayed game start runs outside dispatch. Only the first player has loaded account options.
        auto* other = env.MakeObj(&env.cls_other, "other_start");
        other->bus = env.MakeObj(&env.cls_event_bus, "other_bus");
        env.next_secondary_bus = other->bus;
        env.next_secondary_registry = env.MakeObj(&env.cls_other, "other_registry");
        auto* second_cam = env.MakeObj(&env.cls_other, "other_camera");
        const auto cam_other_h = env.Pin(second_cam);
        auto* second_doc = env.MakeObj(&env.cls_other, "other_document");
        second_doc->root_element = env.MakeObj(&env.cls_other, "other_root");
        auto other_bind = bind;
        other_bind.camera_gchandle = cam_other_h;
        other_bind.ui_document_gchandle = env.Pin(second_doc);
        other_bind.scene_handle = 78;
        other_bind.isolated_layer = 29;
        other_bind.culling_mask = (1 << 29);
        REQUIRE(boot.SpawnSecondaryCompositor(2u, other_bind, &err));
        env.next_secondary_bus = secondary_bus;
        env.next_secondary_registry = secondary_reg;

        auto* render_service = env.MakeObj(&env.cls_other, "render_service");
        auto* entity = env.MakeObj(&env.cls_other, "built_entity");
        auto* built_go = env.MakeObj(&env.cls_game_object, "built_go");
        entity->registry = built_go;
        render_service->bus = secondary_bus;
        auto build = [](void*, void* info, void*, std::uint8_t, std::uint8_t, const void*) -> void* {
            REQUIRE(s_boot->ActiveContextSlot() == 1u);
            return info;
        };
        auto build_look = [](void*, std::int64_t id, void* look, void*, const void*) -> void* {
            REQUIRE(s_boot->ActiveContextSlot() == 2u);
            REQUIRE(id == 42);
            return look;
        };
        REQUIRE(boot.HandleEntityBuild(render_service, entity, nullptr, 0, 0, build, nullptr) == entity);
        REQUIRE(built_go->moved_to_scene == 77);
        render_service->bus = other->bus;
        REQUIRE(!boot.HandleEntityBuildLook(render_service, 42, nullptr, nullptr, build_look, nullptr));
        REQUIRE(boot.ActiveContextSlot() == 0u);
        REQUIRE(boot.HandleEntityBuildLook(render_service, 42, entity, nullptr, build_look, nullptr) == entity);
        REQUIRE(built_go->moved_to_scene == 78);
        {
            ScopedContextGuard scope(&boot, boot.EnterSlotContext(1u));
            render_service->bus = nullptr;
            REQUIRE(boot.HandleEntityBuild(render_service, entity, nullptr, 0, 0, build, nullptr) == entity);
            REQUIRE(built_go->moved_to_scene == 78);
        }

        // Regression: context switches and visibility changes never touch the live map pass
        // or perform dictionary lookups; reconciliation happens strictly at beginCameraRendering.
        boot.SetVisibleSlot(1u);
        shared_feature->active = true;
        for (int sw = 0; sw < 25; ++sw) {
            const auto t2 = boot.EnterBusContext(other->bus);
            const auto t1 = boot.EnterBusContext(secondary_bus);
            boot.LeaveContext(t1);
            boot.LeaveContext(t2);
        }
        boot.SetVisibleSlot(2u);
        boot.SetVisibleSlot(1u);
        REQUIRE(boot.InspectRenderArbiter().map_pass_changes == 0u);
        REQUIRE(boot.InspectRenderArbiter().map_pass_lookups == 0u);

        // Background slot 2 starts PreLoadMap: fade-in is not finished yet (closure flag = 0),
        // so both cameras keep the map pass enabled with a single cached feature lookup.
        auto* op2_closure = env.MakeObj(&env.cls_other, "preload_op2");
        op2_closure->is_running = 0;
        FakePreLoadMapSm sm2{-1, nullptr};
        static FakeObject* s_next_closure = nullptr;
        s_next_closure = op2_closure;
        boot.ObservePreLoadMapStep(
            2u, &sm2,
            [](void* raw, const void*) {
                auto* sm = static_cast<FakePreLoadMapSm*>(raw);
                sm->closure = s_next_closure;
                sm->state = 1;
            },
            nullptr);
        REQUIRE(!boot.IsSlotMapPassSuspended(2u));
        boot.ReconcileMapPassForCamera(secondary_cam);
        REQUIRE(shared_feature->active);
        REQUIRE(boot.InspectRenderArbiter().map_pass_lookups == 1u);
        REQUIRE(boot.InspectRenderArbiter().map_pass_changes == 0u);

        // Fade completion (DOTween, Coroutine, or sync path) marks closure suspended=1 and
        // disables the global pass directly; context switches still cause zero writes, and
        // beginCameraRendering for slot 1 repairs the pass once with zero extra lookups.
        op2_closure->is_running = 1;
        shared_feature->active = false;
        for (int sw = 0; sw < 20; ++sw) {
            const auto t2 = boot.EnterBusContext(other->bus);
            boot.LeaveContext(t2);
        }
        REQUIRE(boot.InspectRenderArbiter().map_pass_changes == 0u);
        REQUIRE(boot.InspectRenderArbiter().map_pass_lookups == 1u);
        boot.ReconcileMapPassForCamera(secondary_cam);
        REQUIRE(shared_feature->active);
        REQUIRE(boot.InspectRenderArbiter().map_pass_changes == 1u);
        REQUIRE(boot.InspectRenderArbiter().map_pass_lookups == 1u);
        // Repeated frames on slot 1 do zero writes and zero dictionary lookups.
        for (int frame = 0; frame < 10; ++frame) {
            boot.ReconcileMapPassForCamera(secondary_cam);
        }
        REQUIRE(boot.InspectRenderArbiter().map_pass_changes == 1u);
        REQUIRE(boot.InspectRenderArbiter().map_pass_lookups == 1u);

        // Switching to slot 2's camera mid-transition applies slot 2's suspended state once.
        boot.ReconcileMapPassForCamera(second_cam);
        REQUIRE(!shared_feature->active);
        REQUIRE(boot.InspectRenderArbiter().map_pass_changes == 2u);
        boot.ReconcileMapPassForCamera(secondary_cam);
        REQUIRE(shared_feature->active);
        REQUIRE(boot.InspectRenderArbiter().map_pass_changes == 3u);

        // Overlapping PreLoadMap on slot 2: finishing op 1 leaves op 2 suspended until op 2 exits.
        auto* op2b_closure = env.MakeObj(&env.cls_other, "preload_op2b");
        op2b_closure->is_running = 1;
        FakePreLoadMapSm sm2b{-1, nullptr};
        s_next_closure = op2b_closure;
        boot.ObservePreLoadMapStep(
            2u, &sm2b,
            [](void* raw, const void*) {
                auto* sm = static_cast<FakePreLoadMapSm*>(raw);
                sm->closure = s_next_closure;
                sm->state = 1;
            },
            nullptr);
        boot.ObservePreLoadMapStep(
            2u, &sm2,
            [](void* raw, const void*) {
                auto* sm = static_cast<FakePreLoadMapSm*>(raw);
                sm->closure = nullptr;
                sm->state = -2;
                shared_feature->active = true;
            },
            nullptr);
        REQUIRE(boot.IsSlotMapPassSuspended(2u));
        boot.ReconcileMapPassForCamera(second_cam);
        REQUIRE(!shared_feature->active);
        // Op 2b exits via exception after its finally block (state = -2): slot 2 unsuspends cleanly.
        bool caught_preload_exc = false;
        try {
            boot.ObservePreLoadMapStep(
                2u, &sm2b,
                [](void* raw, const void*) {
                    auto* sm = static_cast<FakePreLoadMapSm*>(raw);
                    sm->closure = nullptr;
                    sm->state = -2;
                    shared_feature->active = true;
                    throw 42;
                },
                nullptr);
        } catch (int v) {
            caught_preload_exc = (v == 42);
        }
        REQUIRE(caught_preload_exc);
        REQUIRE(!boot.IsSlotMapPassSuspended(2u));
        boot.ReconcileMapPassForCamera(second_cam);
        REQUIRE(shared_feature->active);

        // Auxiliary/unknown camera never mutates the map pass.
        auto* preview_cam = env.MakeObj(&env.cls_other, "preview_camera");
        shared_feature->active = false;
        const auto changes_before_preview = boot.InspectRenderArbiter().map_pass_changes;
        boot.ReconcileMapPassForCamera(preview_cam);
        REQUIRE(!shared_feature->active);
        REQUIRE(boot.InspectRenderArbiter().map_pass_changes == changes_before_preview);

        // Pipeline reload (dictionary replacement) invalidates the weak cache and re-resolves cleanly.
        const auto lookups_before_reload = boot.InspectRenderArbiter().map_pass_lookups;
        active_feature_registry = &feature_registry_b;
        shared_feature->display_throws = true;
        boot.ReconcileMapPassForCamera(secondary_cam);
        REQUIRE(boot.InspectRenderArbiter().map_pass_unavailable == 1u);
        REQUIRE(boot.InspectRenderArbiter().map_pass_lookups == lookups_before_reload + 1u);
        shared_feature->display_throws = false;
        boot.ReconcileMapPassForCamera(secondary_cam);
        REQUIRE(shared_feature->active);
        REQUIRE(boot.InspectRenderArbiter().map_pass_lookups == lookups_before_reload + 2u);
        active_feature_registry = &feature_registry_a;

        // 20 open/close cycles during active suspension leave no stale state or leaked handles.
        for (int cycle = 0; cycle < 20; ++cycle) {
            auto* cyc_closure = env.MakeObj(&env.cls_other, "cycle_closure");
            cyc_closure->is_running = 1;
            FakePreLoadMapSm cyc_sm{-1, nullptr};
            s_next_closure = cyc_closure;
            boot.ObservePreLoadMapStep(
                2u, &cyc_sm,
                [](void* raw, const void*) {
                    auto* sm = static_cast<FakePreLoadMapSm*>(raw);
                    sm->closure = s_next_closure;
                    sm->state = 1;
                },
                nullptr);
            REQUIRE(boot.IsSlotMapPassSuspended(2u));
            REQUIRE(boot.DestroySecondaryCompositor(2u));
            REQUIRE(!boot.IsSlotMapPassSuspended(2u));
            env.next_secondary_bus = other->bus;
            env.next_secondary_registry = env.MakeObj(&env.cls_other, "reopened_registry");
            REQUIRE(boot.SpawnSecondaryCompositor(2u, other_bind, &err));
            REQUIRE(!boot.IsSlotMapPassSuspended(2u));
            shared_feature->active = false;
            boot.ReconcileMapPassForCamera(second_cam);
            REQUIRE(shared_feature->active);
        }

        // Regression (Bug 1): hidden slot map transitions must capture global wind/water/noise
        // shaders into a per-slot snapshot while suppressing live GPU writes so visible trees and
        // effects never reset, then replay the snapshot cleanly on tab switch without re-invoking ApplyEnvironment.
        auto* mr1 = env.MakeObj(&env.cls_other, "map_renderer_slot1");
        auto* mr2 = env.MakeObj(&env.cls_other, "map_renderer_slot2");
        auto* tex1 = env.MakeObj(&env.cls_other, "wind_tex_slot1");
        auto* tex2 = env.MakeObj(&env.cls_other, "wind_tex_slot2");
        auto* wind_name = env.MakeObj(&env.cls_other, "_WindSpeed");
        static void* s_mr1_ptr = nullptr;
        static void* s_mr2_ptr = nullptr;
        static void* s_tex1_ptr = nullptr;
        static void* s_tex2_ptr = nullptr;
        static void* s_wind_name_ptr = nullptr;
        static int s_mr1_calls = 0;
        static int s_mr2_calls = 0;
        s_mr1_ptr = mr1;
        s_mr2_ptr = mr2;
        s_tex1_ptr = tex1;
        s_tex2_ptr = tex2;
        s_wind_name_ptr = wind_name;
        s_mr1_calls = 0;
        s_mr2_calls = 0;
        const auto apply_map_env = [](void* mr, const void*) {
            if (mr == s_mr1_ptr) {
                REQUIRE(s_boot->ActiveContextSlot() == 1u);
                ++s_mr1_calls;
                SecondaryCompositorBootstrap::ShaderVec4 v{1.5f, 0.0f, 0.0f, 0.0f};
                SecondaryCompositorBootstrap::ShaderVec4 c{0.8f, 0.0f, 0.0f, 1.0f};
                SecondaryCompositorBootstrap::ShaderMat4 m{};
                m.m[0] = 11.0f;
                const std::uint32_t kw = 77u;
                s_boot->HandleShaderSetGlobalFloatId(101, 1.25f, [](std::int32_t id, float val, const void*) {
                    if (id == 101) s_live_shader_float = val;
                }, nullptr);
                s_boot->HandleShaderSetGlobalFloatName(s_wind_name_ptr, 2.5f, [](void*, float val, const void*) {
                    s_live_shader_named_float = val;
                }, nullptr);
                s_boot->HandleShaderSetGlobalVectorId(102, &v, [](std::int32_t id, const SecondaryCompositorBootstrap::ShaderVec4* val, const void*) {
                    if (id == 102 && val != nullptr) s_live_shader_vec_x = val->x;
                }, nullptr);
                s_boot->HandleShaderSetGlobalColorId(103, &c, [](std::int32_t id, const SecondaryCompositorBootstrap::ShaderVec4* val, const void*) {
                    if (id == 103 && val != nullptr) s_live_shader_color_r = val->x;
                }, nullptr);
                s_boot->HandleShaderSetGlobalMatrixId(104, &m, [](std::int32_t id, const SecondaryCompositorBootstrap::ShaderMat4* val, const void*) {
                    if (id == 104 && val != nullptr) s_live_shader_mat0 = val->m[0];
                }, nullptr);
                s_boot->HandleShaderSetGlobalTextureId(105, s_tex1_ptr, [](std::int32_t id, void* t, const void*) {
                    if (id == 105) s_live_shader_tex = t;
                }, nullptr);
                s_boot->HandleShaderSetKeyword(&kw, true, [](const std::uint32_t* k, bool val, const void*) {
                    if (k != nullptr && *k == 77u) s_live_shader_kw = val;
                }, nullptr);
            } else if (mr == s_mr2_ptr) {
                REQUIRE(s_boot->ActiveContextSlot() == 2u);
                ++s_mr2_calls;
                SecondaryCompositorBootstrap::ShaderVec4 v{9.5f, 0.0f, 0.0f, 0.0f};
                SecondaryCompositorBootstrap::ShaderVec4 c{0.2f, 0.0f, 0.0f, 1.0f};
                SecondaryCompositorBootstrap::ShaderMat4 m{};
                m.m[0] = 22.0f;
                const std::uint32_t kw = 77u;
                s_boot->HandleShaderSetGlobalFloatId(101, 9.75f, [](std::int32_t id, float val, const void*) {
                    if (id == 101) s_live_shader_float = val;
                }, nullptr);
                s_boot->HandleShaderSetGlobalFloatName(s_wind_name_ptr, 8.5f, [](void*, float val, const void*) {
                    s_live_shader_named_float = val;
                }, nullptr);
                s_boot->HandleShaderSetGlobalVectorId(102, &v, [](std::int32_t id, const SecondaryCompositorBootstrap::ShaderVec4* val, const void*) {
                    if (id == 102 && val != nullptr) s_live_shader_vec_x = val->x;
                }, nullptr);
                s_boot->HandleShaderSetGlobalColorId(103, &c, [](std::int32_t id, const SecondaryCompositorBootstrap::ShaderVec4* val, const void*) {
                    if (id == 103 && val != nullptr) s_live_shader_color_r = val->x;
                }, nullptr);
                s_boot->HandleShaderSetGlobalMatrixId(104, &m, [](std::int32_t id, const SecondaryCompositorBootstrap::ShaderMat4* val, const void*) {
                    if (id == 104 && val != nullptr) s_live_shader_mat0 = val->m[0];
                }, nullptr);
                s_boot->HandleShaderSetGlobalTextureId(105, s_tex2_ptr, [](std::int32_t id, void* t, const void*) {
                    if (id == 105) s_live_shader_tex = t;
                }, nullptr);
                s_boot->HandleShaderSetKeyword(&kw, false, [](const std::uint32_t* k, bool val, const void*) {
                    if (k != nullptr && *k == 77u) s_live_shader_kw = val;
                }, nullptr);
            }
        };
        // ShaderFrequencyManager.Synchronize() writes ShaderConstants.SynchronisationTime outside
        // ApplyEnvironment; hidden slot transitions must suppress that global float so visible tree/effect
        // shader animations never reset, and tab switches must replay the target slot's offset.
        auto* freq1 = env.MakeObj(&env.cls_other, "shader_freq_slot1");
        auto* freq2 = env.MakeObj(&env.cls_other, "shader_freq_slot2");
        static void* s_freq1_ptr = nullptr;
        static void* s_freq2_ptr = nullptr;
        s_freq1_ptr = freq1;
        s_freq2_ptr = freq2;
        const auto run_sync = [](void* fm, const void*) {
            const float offset = (fm == s_freq1_ptr) ? 12.5f : 48.0f;
            s_boot->HandleShaderSetGlobalFloatId(303, offset, [](std::int32_t id, float val, const void*) {
                if (id == 303) s_live_sync_time = val;
            }, nullptr);
        };
        boot.SetVisibleSlot(1u);
        {
            const auto t1 = boot.EnterBusContext(secondary_bus);
            boot.HandleShaderFrequencySynchronize(freq1, run_sync, nullptr);
            boot.HandleMapRendererApplyEnvironment(mr1, apply_map_env, nullptr);
            boot.LeaveContext(t1);
        }
        REQUIRE(s_mr1_calls == 1);
        REQUIRE(s_live_sync_time == 12.5f);
        REQUIRE(s_live_shader_float == 1.25f && s_live_shader_named_float == 2.5f);
        REQUIRE(s_live_shader_vec_x == 1.5f && s_live_shader_color_r == 0.8f);
        REQUIRE(s_live_shader_mat0 == 11.0f && s_live_shader_tex == tex1 && s_live_shader_kw);
        REQUIRE(boot.InspectRenderArbiter().map_environment_suppressed == 0u);
        REQUIRE(boot.InspectRenderArbiter().map_sync_time_suppressed == 0u);
        // Hidden slot 2 transitions maps: both SynchronisationTime and all 7 ApplyEnvironment shader
        // mutations are suppressed from GPU so visible slot 1's trees/effects remain untouched.
        {
            const auto t2 = boot.EnterBusContext(other->bus);
            boot.HandleShaderFrequencySynchronize(freq2, run_sync, nullptr);
            boot.HandleMapRendererApplyEnvironment(mr2, apply_map_env, nullptr);
            boot.LeaveContext(t2);
        }
        REQUIRE(s_mr2_calls == 1 && s_mr1_calls == 1);
        REQUIRE(s_live_sync_time == 12.5f);
        REQUIRE(s_live_shader_float == 1.25f && s_live_shader_named_float == 2.5f);
        REQUIRE(s_live_shader_vec_x == 1.5f && s_live_shader_color_r == 0.8f);
        REQUIRE(s_live_shader_mat0 == 11.0f && s_live_shader_tex == tex1 && s_live_shader_kw);
        REQUIRE(boot.InspectRenderArbiter().map_environment_suppressed == 7u);
        REQUIRE(boot.InspectRenderArbiter().map_sync_time_suppressed == 1u);
        // Outside ApplyEnvironment / Synchronize() (e.g. URP frame rendering), Shader.SetGlobal* passes through.
        boot.HandleShaderSetGlobalFloatId(101, 42.0f, [](std::int32_t id, float val, const void*) {
            if (id == 101) s_live_shader_float = val;
        }, nullptr);
        REQUIRE(s_live_shader_float == 42.0f);
        REQUIRE(boot.InspectRenderArbiter().map_environment_suppressed == 7u);
        // Tab switch to slot 2 replays slot 2's shader snapshot + SynchronisationTime without ApplyEnvironment.
        boot.SetVisibleSlot(2u);
        REQUIRE(s_mr2_calls == 1);
        REQUIRE(s_live_sync_time == 48.0f);
        REQUIRE(s_live_shader_float == 9.75f && s_live_shader_named_float == 8.5f);
        REQUIRE(s_live_shader_vec_x == 9.5f && s_live_shader_color_r == 0.2f);
        REQUIRE(s_live_shader_mat0 == 22.0f && s_live_shader_tex == tex2 && !s_live_shader_kw);
        REQUIRE(boot.InspectRenderArbiter().map_environment_replayed == 1u);
        REQUIRE(boot.InspectRenderArbiter().map_environment_properties_replayed == 8u);
        REQUIRE(boot.InspectRenderArbiter().map_sync_time_replayed == 1u);
        // Tab switch back to slot 1 replays slot 1's snapshot + SynchronisationTime (destroyed tex -> null).
        tex1->destroyed = true;
        boot.SetVisibleSlot(1u);
        REQUIRE(s_mr1_calls == 1);
        REQUIRE(s_live_sync_time == 12.5f);
        REQUIRE(s_live_shader_float == 1.25f && s_live_shader_named_float == 2.5f);
        REQUIRE(s_live_shader_tex == nullptr && s_live_shader_kw);
        REQUIRE(boot.InspectRenderArbiter().map_environment_replayed == 2u);
        REQUIRE(boot.InspectRenderArbiter().map_sync_time_replayed == 2u);
        // A managed exception thrown during shader replay must be caught so tab switching never fails.
        s_throw_on_shader_float = true;
        bool escaped = false;
        try {
            boot.SetVisibleSlot(2u);
        } catch (...) {
            escaped = true;
        }
        s_throw_on_shader_float = false;
        REQUIRE(!escaped);
        REQUIRE(boot.InspectRenderArbiter().map_environment_observed == 2u);
        REQUIRE(boot.InspectRenderArbiter().map_environment_failed == 1u);
        REQUIRE(boot.InspectRenderArbiter().last_visible_slot_error_mask == 0x04u);
        // Native active scene alignment on beginCameraRendering restores slot 1's scene once.
        {
            const auto t2 = boot.EnterBusContext(other->bus);
            boot.SyncNativeActiveSceneForCurrentContext();
            boot.LeaveContext(t2);
        }
        REQUIRE(env.active_scene == 78);
        const auto syncs_before_render = boot.InspectContextSwitchProfile().active_scene_syncs;
        boot.ReconcileMapPassForCamera(secondary_cam);
        REQUIRE(env.active_scene == 77);
        REQUIRE(boot.InspectContextSwitchProfile().active_scene_syncs == syncs_before_render + 1u);
        boot.ReconcileMapPassForCamera(secondary_cam);
        REQUIRE(boot.InspectContextSwitchProfile().active_scene_syncs == syncs_before_render + 1u);
        env.next_secondary_bus = secondary_bus;
        env.next_secondary_registry = secondary_reg;
        boot.SetVisibleSlot(0u);

        auto* fade = env.MakeObj(&env.cls_other, "map_fade");
        auto* camera_a = env.MakeObj(&env.cls_other, "camera_service_a");
        auto* camera_b = env.MakeObj(&env.cls_other, "camera_service_b");
        const auto previous_host = boot.EnterBusContext(secondary_bus);
        boot.HandleCameraServiceCtor(camera_a, nullptr, nullptr);
        auto previous_a = boot.EnterBusContext(other->bus);
        boot.HandleCameraServiceCtor(camera_b, nullptr, nullptr);
        const auto run_fade = [](void* owner, void* argument, const void* info) {
            REQUIRE(argument == s_comp_holder);
            REQUIRE(info == owner);
            auto* service = static_cast<FakeObject*>(owner);
            service->registry = argument;
            // Prefab instantiation triggers lazy native active-scene sync for the active context.
            s_boot->HandleCloneSingleObject(argument, [](void* data, const void*) { return data; }, nullptr);
            service->moved_to_scene = FakeEnv::active->active_scene;
        };
        for (int cycle = 0; cycle < 20; ++cycle) {
            fade->bus = camera_a;
            boot.HandleMapTransition(fade, s_comp_holder, run_fade, fade);
            REQUIRE(fade->moved_to_scene == 77 && boot.ResolveActiveScene(nullptr, nullptr) == 78);
            REQUIRE(s_comp_go->moved_to_scene == 77);
            REQUIRE(s_comp_go_layer == bind.isolated_layer);
            boot.LeaveContext(previous_a);
            fade->bus = camera_b;
            boot.HandleMapTransition(fade, s_comp_holder, run_fade, fade);
            REQUIRE(fade->moved_to_scene == 78 && boot.ResolveActiveScene(nullptr, nullptr) == 77);
            REQUIRE(s_comp_go->moved_to_scene == 78);
            REQUIRE(s_comp_go_layer == 29);
            previous_a = boot.EnterBusContext(other->bus);
        }
        fade->bus = nullptr;
        s_comp_go->moved_to_scene = 0;
        s_comp_go_layer = 0;
        boot.HandleMapTransition(fade, s_comp_holder, run_fade, fade);
        REQUIRE(boot.InspectPopulation(0).transition_calls == 1);
        for (auto index : {1u, 2u}) {
            const auto stats = boot.InspectPopulation(index);
            REQUIRE(stats.transition_calls == 20);
            REQUIRE(stats.transition_redirects == 20);
            REQUIRE(stats.transition_roots_verified == 20);
        }
        REQUIRE(fade->moved_to_scene == 78);
        REQUIRE(s_comp_go->moved_to_scene == 0 && s_comp_go_layer == 0);
        boot.LeaveContext(previous_a);
        boot.LeaveContext(previous_host);

        auto* start = env.MakeObj(&env.cls_other, "game_start");
        start->bus = secondary_bus;
        // The account flag is committed and subscribers are notified after the inner load returns.
        auto identify = [](void* service, const void*) {
            s_boot->HandleOptionsLoadAll(service, 1, nullptr, nullptr);
            REQUIRE(s_boot->ActiveContextSlot() == 1u);
            FakeEnv::active->static_opt_flags[1] = 1u;
            REQUIRE(s_boot->ResolveActiveScene(nullptr, nullptr) == 77);
        };
        boot.HandleAccountOptions(opt_b, identify, nullptr);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        const auto neutral = boot.EnterBusContext(other->bus);
        boot.HandleAccountOptions(opt_b, identify, nullptr);
        REQUIRE(boot.ActiveContextSlot() == 2u);
        REQUIRE(env.static_opt_flags[1] == 0u);
        boot.LeaveContext(neutral);
        REQUIRE(env.static_opt_flags[1] == 0u);
        for (int cycle = 0; cycle < 20; ++cycle) {
            struct Resume { void* owner; } resume{start};
            auto* owner = boot.ReadStateMachineThis(&resume, nullptr, true, offsetof(Resume, owner));
            const auto prior = boot.EnterBusOwnerContext(owner, &fld_opt_bus);
            REQUIRE(boot.ActiveContextSlot() == 1u);
            REQUIRE(env.static_opt_flags[1] == 1u);
            const auto nested = boot.EnterBusOwnerContext(other, &fld_opt_bus);
            REQUIRE(boot.ActiveContextSlot() == 2u);
            REQUIRE(env.static_opt_flags[1] == 0u);
            boot.LeaveContext(nested);
            REQUIRE(boot.ActiveContextSlot() == 1u);
            REQUIRE(env.static_opt_flags[1] == 1u);
            boot.LeaveContext(prior);
            REQUIRE(boot.ActiveContextSlot() == 0u);
            REQUIRE(env.static_opt_flags[1] == 0u);
        }

        auto* unknown = env.MakeObj(&env.cls_event_bus, "not_registered");
        const auto host_token = boot.EnterBusContext(secondary_bus);
        const auto nested_token = boot.EnterBusContext(unknown);
        REQUIRE(boot.ActiveContextSlot() == 1u);
        boot.LeaveContext(nested_token);
        const auto engine_token = boot.EnterBusContext(primary_bus);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        boot.LeaveContext(engine_token);
        boot.LeaveContext(host_token);

        // A delayed view may retain a cloned layer from another playable session.
        auto* layers1 = env.MakeObj(&env.cls_other, "layers_1");
        auto* layers2 = env.MakeObj(&env.cls_other, "layers_2");
        layers1->launcher_bus = secondary_bus;
        layers2->launcher_bus = other->bus;
        const auto host1 = boot.EnterBusContext(secondary_bus);
        auto* layer1 = env.static_layers[3];
        boot.LeaveContext(host1);
        const auto host2 = boot.EnterBusContext(other->bus);
        auto* layer2 = env.static_layers[3];
        boot.LeaveContext(host2);
        REQUIRE(layer1 && layer2 && layer1 != layer2);
        // The character screen hides five layers. Its close event may run after
        // the original scope has returned to the neutral host or another player.
        const auto host_layers = env.static_layers;
        const auto read_layers = [&](void* bus) {
            const auto prior = boot.EnterBusContext(bus);
            const auto layers = env.static_layers;
            boot.LeaveContext(prior);
            return layers;
        };
        const auto first_layers = read_layers(secondary_bus);
        const auto second_layers = read_layers(other->bus);
        const auto display = [](void*, void* event, const void*) {
            for (std::size_t i = 0; i < 5; ++i)
                static_cast<FakeObject*>(FakeEnv::active->static_layers[i])->active = *static_cast<bool*>(event);
        };
        bool hide = false, show = true;
        for (int cycle = 0; cycle < 20; ++cycle) {
            const auto prior = boot.EnterBusContext(secondary_bus);
            boot.HandleHudVisibility(layers1, &hide, display, nullptr);
            boot.LeaveContext(prior);
            for (std::size_t i = 0; i < 5; ++i)
                REQUIRE(!static_cast<FakeObject*>(first_layers[i])->active);
            const auto outer = boot.EnterBusContext(cycle % 2 ? other->bus : primary_bus);
            boot.HandleHudVisibility(layers1, &show, display, nullptr);
            REQUIRE(env.static_layers == (cycle % 2 ? second_layers : host_layers));
            boot.LeaveContext(outer);
            for (std::size_t i = 0; i < 5; ++i)
                REQUIRE(static_cast<FakeObject*>(first_layers[i])->active);
            REQUIRE(boot.ActiveContextSlot() == 0u);
        }

        auto check_layer = [](void*, void* layer, void* expected, const void*) {
            REQUIRE(layer == expected);
            REQUIRE(layer == FakeEnv::active->static_layers[3]);
        };
        boot.HandleUiLayersAddView(layers1, layer2, layer1, check_layer, nullptr);
        boot.HandleUiLayersAddView(layers2, layer1, layer2, check_layer, nullptr);
        boot.HandleUiLayersAddView(layers1, layer1, layer1, check_layer, nullptr);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        auto* custom = env.MakeObj(&env.cls_ui_layer, "custom");
        boot.HandleUiLayersAddView(layers2, custom, custom, [](void*, void* target, void* expected, const void*) {
            REQUIRE(target == expected);
        }, nullptr);

        // A rendered camera and cloned layers do not prove that the HUD is on the view's panel.
        auto* widgets = env.MakeObj(&env.cls_game_object, "widgets");
        widgets->registry = secondary_root;
        static_cast<FakeObject*>(layer1)->registry = secondary_root;
        secondary_root->active = true;
        secondary_root->layer_order = 2;
        auto* widgetHub = env.MakeObj(&env.cls_view_hub, "widget_hub");
        widgetHub->launcher_bus = secondary_bus;
        widgetHub->registry = widgets;
        boot.HandleViewHubDefaultLayer(widgetHub, [](void*, const void*) -> void* {
            return FakeEnv::active->static_layers[3];
        }, nullptr);
        REQUIRE(std::strcmp(boot.InspectUiAttachment(1).widgets, "visible") == 0);
        REQUIRE(std::strcmp(boot.InspectUiAttachment(2).widgets, "unobserved") == 0);
        boot.HandleUiLayersAddView(layers1, layer1, widgets, nullptr, nullptr);
        auto ui = boot.InspectUiAttachment(1);
        REQUIRE(ui.present == 8u && ui.attached == 8u && ui.foreign == 0u);
        REQUIRE(ui.in_bounds == 8u);
        REQUIRE(ui.visible == 8u && ui.populated == 8u);
        REQUIRE(std::strcmp(ui.widgets, "visible") == 0);
        secondary_root->active = false;
        REQUIRE(boot.InspectUiAttachment(1).in_bounds == 0u);
        REQUIRE(std::strcmp(boot.InspectUiAttachment(1).widgets, "hidden") == 0);
        widgets->registry = custom;
        static_cast<FakeObject*>(layer1)->registry = custom;
        ui = boot.InspectUiAttachment(1);
        REQUIRE(ui.foreign == 8u && ui.attached == 0u);
        REQUIRE(std::strcmp(ui.widgets, "foreign") == 0);
        widgets->registry = nullptr;
        static_cast<FakeObject*>(layer1)->registry = nullptr;
        REQUIRE(std::strcmp(boot.InspectUiAttachment(1).widgets, "missing_root") == 0);
        REQUIRE(boot.InspectUiAttachment(0).present == 0u);

        // UI callbacks can read either account's options without entering a session.
        auto* options2 = env.MakeObj(&env.cls_other, "options_2");
        options2->bus = other->bus;
        auto* container1 = env.MakeObj(&env.cls_other, "container_1");
        auto* container2 = env.MakeObj(&env.cls_other, "container_2");
        opt_b->registry = container1;
        options2->registry = container2;
        auto* account1 = env.MakeObj(&env.cls_other, "account_1");
        auto* account2 = env.MakeObj(&env.cls_other, "account_2");
        account1->layer_order = account2->layer_order = 1;
        container1->registry = account1;
        container2->registry = account2;
        auto check = [](void*, const void*) { return FakeEnv::active->static_opt_flags[1] != 0; };
        for (int cycle = 0; cycle < 20; ++cycle) {
            boot.HandleOptionsLoadAll(opt_b, 1, nullptr, nullptr);
            boot.HandleOptionsLoadAll(options2, 1, nullptr, nullptr);
            REQUIRE(boot.HandleOptionLoaded(account1, check, nullptr));
            REQUIRE(!boot.HandleOptionLoaded(account2, check, nullptr));
            const auto prior = boot.EnterBusContext(secondary_bus);
            REQUIRE(!boot.HandleOptionLoaded(account2, check, nullptr));
            REQUIRE(boot.HandleOptionLoaded(account1, check, nullptr));
            REQUIRE(boot.HandleOptionLoaded(nullptr, check, nullptr));
            boot.LeaveContext(prior);
            REQUIRE(boot.ActiveContextSlot() == 0u);
        }
        container1->registry = nullptr;
        REQUIRE(!boot.HandleOptionLoaded(account1, check, nullptr));

        // Keyboard callbacks run outside panel dispatch. The visible account owns its
        // document; a late release still belongs to the account that started the gesture.
        auto* keys1 = env.MakeObj(&env.cls_other, "keys1");
        auto* keys2 = env.MakeObj(&env.cls_other, "keys2");
        keys1->bus = secondary_bus;
        keys2->bus = other->bus;
        keys1->registry = env.MakeObj(&env.cls_other, "manager1");
        keys2->registry = env.MakeObj(&env.cls_other, "manager2");
        boot.HandleActionsAssigned(keys1, nullptr, nullptr, nullptr);
        boot.HandleActionsAssigned(keys2, nullptr, nullptr, nullptr);
        boot.SetVisibleSlot(1);
        boot.SetVisibleSlot(2);
        boot.SetVisibleSlot(0);
        REQUIRE(boot.InspectUiAttachment(1).blocked);
        REQUIRE(boot.InspectUiAttachment(1).hud_events == 40u);
        REQUIRE(boot.InspectUiAttachment(1).hud_redirects == 20u);
        REQUIRE(boot.InspectUiAttachment(2).hud_events == 0u);
        // Retiring a suspended player clears its logical suspension without mutating the pass
        // synchronously; the next camera render for the host (slot 0) restores the pass.
        REQUIRE(boot.ActiveContextSlot() == 0u);
        auto* host_cam = env.MakeObj(&env.cls_other, "host_camera");
        const auto host_cam_h = env.Pin(host_cam);
        boot.RegisterPrimaryCompositor(primary_comp, host_cam_h);
        boot.SetVisibleSlot(2u);
        shared_feature->active = false;
        REQUIRE(boot.DestroySecondaryCompositor(2u));
        REQUIRE(!boot.IsSlotMapPassSuspended(2u));
        REQUIRE(!shared_feature->active);
        boot.ReconcileMapPassForCamera(host_cam);
        REQUIRE(shared_feature->active);
        const auto ambient = boot.EnterBusContext(secondary_bus);
        boot.HandleHudVisibility(layers2, &hide, display, nullptr);
        REQUIRE(static_cast<FakeObject*>(layer1)->active);
        boot.LeaveContext(ambient);
        const auto live = boot.EnterBusContext(secondary_bus);
        REQUIRE(boot.HandleOptionLoaded(account2, check, nullptr));
        boot.LeaveContext(live);

        // MapRenderer.LoadCamera substitutes secondary slot's isolated camera.
        FakeObject* map_r = env.MakeObj(&env.cls_other, "ue_B");
        static void* s_passed_cam = nullptr;
        s_passed_cam = nullptr;
        const auto tok2 = boot.EnterBusContext(secondary_bus);
        SecondaryUniTaskReturn ut{};
        boot.HandleMapRendererLoadCamera(
            &ut, map_r, primary_comp,
            [](SecondaryUniTaskReturn* r, void*, void* cam, const void*) -> SecondaryUniTaskReturn* {
                s_passed_cam = cam;
                return r;
            },
            nullptr);
        boot.LeaveContext(tok2);
        REQUIRE(s_passed_cam == secondary_cam);

        // WindowTitle suppresses background slot 1 update while slot 0 is visible.
        FakeObject* title_svc_b = env.MakeObj(&env.cls_other, "title_svc_B");
        title_svc_b->bus = secondary_bus;
        FakeObject* title_str_b = env.MakeObj(&env.cls_other, "PlayerB");
        static bool s_title_called = false;
        s_title_called = false;
        boot.HandleWindowTitleApply(
            title_svc_b, title_str_b,
            [](void*, void*, const void*) { s_title_called = true; }, nullptr);
        REQUIRE(!s_title_called);
        REQUIRE(boot.WindowTitleSuppressedCount() == 1u);

        env.static_opt_flags[2] = 0;
        boot.HandleCharacterEntry(opt_b, [](void* service, const void*) {
            s_boot->HandleOptionsLoadAll(service, 2, nullptr, nullptr);
            // The client commits the flag and invokes subscribers after LoadAll returns.
            REQUIRE(s_boot->ActiveContextSlot() == 1u);
            FakeEnv::active->static_opt_flags[2] = 1;
        }, nullptr);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        REQUIRE(env.static_opt_flags[2] == 0);
        const auto previous = boot.EnterBusContext(secondary_bus);
        REQUIRE(env.static_opt_flags[2] == 1);
        boot.LeaveContext(previous);

        auto* input_a = env.MakeObj(&env.cls_other, "input_A");
        auto* input_b = env.MakeObj(&env.cls_other, "input_B");
        auto* maps_a = env.MakeObj(&env.cls_other, "maps_A");
        auto* maps_b = env.MakeObj(&env.cls_other, "maps_B");
        input_a->bus = primary_bus;
        input_b->bus = secondary_bus;
        input_a->registry = maps_a;
        input_b->registry = maps_b;
        auto assign = [](void*, void* asset, const void*) {
            auto* maps = static_cast<FakeObject*>(asset);
            maps->active = true;
            maps->is_running = 1;
        };
        boot.HandleActionsAssigned(input_a, maps_a, assign, nullptr);
        boot.HandleActionsAssigned(input_b, maps_b, assign, nullptr);
        REQUIRE(!maps_b->active && !maps_b->is_running);
        auto* selection = env.MakeObj(&env.cls_other, "selection");
        auto* renderer = env.MakeObj(&env.cls_other, "renderer");
        selection->registry = renderer;
        renderer->registry = input_b;
        for (int cycle = 0; cycle < 20; ++cycle) {
            boot.HandleCellSelection(selection, nullptr, [](void*, const void*) {
                REQUIRE(s_boot->ActiveContextSlot() == 1u);
            }, nullptr, nullptr);
            REQUIRE(boot.ActiveContextSlot() == 0u);
            const auto prior = boot.EnterBusContext(secondary_bus);
            renderer->registry = input_a;
            boot.HandleCellSelection(selection, input_a, nullptr, [](void*, void* cells, const void*) {
                REQUIRE(s_boot->ActiveContextSlot() == 0u);
                REQUIRE(cells != nullptr);
            }, nullptr);
            REQUIRE(boot.ActiveContextSlot() == 1u);
            renderer->registry = nullptr;
            boot.HandleCellSelection(selection, nullptr, [](void*, const void*) {
                REQUIRE(s_boot->ActiveContextSlot() == 1u);
            }, nullptr, nullptr);
            boot.LeaveContext(prior);
            renderer->registry = input_b;
        }
        REQUIRE(boot.InspectPopulation(1).cell_updates == 20);
        REQUIRE(boot.InspectPopulation(0).cell_removals == 20);
        REQUIRE(boot.InspectPopulation(1).cell_unresolved == 20);
        REQUIRE(boot.InspectPopulation(0).cell_updates == 0);
        static unsigned hover_count = 0;
        auto hover = [](void*, const void*) {
            REQUIRE(s_boot->ActiveContextSlot() == s_boot->VisibleSlot());
            ++hover_count;
        };
        for (unsigned cycle = 0; cycle < 20; ++cycle) {
            boot.SetVisibleSlot(1);
            REQUIRE(!maps_a->active && !maps_a->is_running && maps_b->active && maps_b->is_running);
            boot.HandleCursorUpdate(input_a, hover, nullptr);
            boot.HandleCursorUpdate(input_b, hover, nullptr);
            boot.SetVisibleSlot(0);
            REQUIRE(maps_a->active && maps_a->is_running && !maps_b->active && !maps_b->is_running);
            boot.HandleCursorUpdate(input_a, hover, nullptr);
            boot.HandleCursorUpdate(input_b, hover, nullptr);
        }
        REQUIRE(hover_count == 40);
        REQUIRE(boot.InspectInteraction(1).cursor_updates_skipped == 20);
        REQUIRE(boot.InspectInteraction(0).cursor_updates_skipped == 20);
        REQUIRE(boot.InspectInteraction(1).character_entries == 1);
        REQUIRE(boot.InspectInteraction(1).blocker_registered);
        REQUIRE(!boot.InspectInteraction(0).blocker_registered);
        maps_b->other_blocker = true;
        boot.SetVisibleSlot(1);
        REQUIRE(!maps_b->active && !maps_b->is_running);
        REQUIRE(!boot.InspectInteraction(1).blocker_registered);
        boot.SetVisibleSlot(0);
        maps_b->other_blocker = false;
        boot.HandleActionsAssigned(input_b, maps_b, assign, nullptr);
        REQUIRE(!maps_b->active && !maps_b->is_running);
        auto* replacement = env.MakeObj(&env.cls_other, "replacement_B");
        input_b->registry = replacement;
        boot.HandleActionsAssigned(input_b, replacement, assign, nullptr);
        REQUIRE(maps_b->active && !replacement->active);
        REQUIRE(boot.InspectInteraction(1).character_entries == 1);

        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(replacement->active && !boot.InspectInteraction(1).manager_bound);
        REQUIRE(boot.InspectInteraction(1).cursor_updates_skipped == 0);
    }
}

void TestSequencerRegenTooltipAndCartographyIsolation() {
    FakeEnv env{};
    FakeEnv::active = &env;

    FakeObject* primary_link = env.MakeObj(&env.cls_other, "link_A");
    FakeObject* sec1_link = env.MakeObj(&env.cls_other, "link_1");
    FakeObject* sec2_link = env.MakeObj(&env.cls_other, "link_2");
    FakeObject* primary_bus = env.MakeObj(&env.cls_event_bus, "bus_A");
    FakeObject* sec1_bus = env.MakeObj(&env.cls_event_bus, "bus_1");
    FakeObject* sec2_bus = env.MakeObj(&env.cls_event_bus, "bus_2");
    FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "comp_A");
    primary_comp->bus = primary_bus;
    primary_comp->is_running = 1u;

    FakeObject* doc1 = env.MakeObj(&env.cls_other, "doc_1");
    doc1->root_element = env.MakeObj(&env.cls_other, "root_1");
    FakeObject* doc2 = env.MakeObj(&env.cls_other, "doc_2");
    doc2->root_element = env.MakeObj(&env.cls_other, "root_2");
    FakeObject* primary_list = env.MakeObj(&env.cls_layer_list, "layers_A");
    env.static_zaap_link = primary_link;
    env.static_layers_list = primary_list;
    for (std::size_t i = 0u; i < 10u; ++i) {
        FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "layer_A");
        layer->layer_order = static_cast<std::int32_t>(i);
        layer->layer_name = env.MakeStr(L"L" + std::to_wstring(i));
        env.static_layers[i] = layer;
        primary_list->list_items.push_back(layer);
    }

    FakeObject* primary_tex_cache = env.MakeObj(&env.cls_pool_queue, "carto_tex_host");
    env.static_iso_pool_queue = primary_tex_cache;
    FakeObject* stat_host = env.MakeObj(&env.cls_game_object, "hh_cb_host");
    FakeObject* stat_s1 = env.MakeObj(&env.cls_game_object, "hh_cb_s1");
    FakeObject* stat_s2 = env.MakeObj(&env.cls_game_object, "hh_cb_s2");
    env.static_iso_map_root = stat_host;

    static int cls_tooltip_svc = 910;
    static int f_tooltip_bus = 911;
    static int f_fwm_tooltip = 912;

    auto b = env.MakeBindings();
    b.new_weak_handle = b.gchandle_new;
    b.visual_element_get_panel = [](void* ve, const void*) -> void* {
        return ve ? static_cast<FakeObject*>(ve)->registry : nullptr;
    };
    static int f_map_bus = 913;
    static int banner, window, fight, viewport, loaded, fight_service, fighting, tiles;
    b.minimap = {&banner, &window, &viewport, &loaded, &fight_service, &fight, &fighting, &tiles};
    static int banner_view, map_world, display_world, pick;
    static FakeObject* nested_banner = nullptr;
    static SecondaryCompositorBootstrap::MinimapUpdateCallback nested_update = nullptr;
    b.minimap.pick = &pick;
    static int active_map;
    b.minimap.active = &active_map;
    b.minimap.banner_view = &banner_view;
    b.minimap.world = &map_world;
    b.minimap.display_world = &display_world;
    static auto invoke = b.runtime_invoke;
    invoke = b.runtime_invoke;
    b.runtime_invoke = [](const void* method, void* obj, void** args, void** exc) -> void* {
        if (method == &pick) return static_cast<FakeObject*>(obj)->delegate_target;
        if (method != &display_world) return invoke(method, obj, args, exc);
        auto* view = static_cast<FakeObject*>(obj);
        REQUIRE(args && !args[0]);
        REQUIRE(FakeEnv::active->observe_bootstrap->ActiveContextSlot() == view->layer_order);
        REQUIRE(!view->map_world);
        ++view->display_requests;
        if (nested_banner) {
            auto* pending_banner = nested_banner;
            nested_banner = nullptr;
            FakeEnv::active->observe_bootstrap->HandleMinimapUpdate(pending_banner, 42, nested_update, pending_banner);
        }
        if (view->display_throws) *exc = view;
        else view->map_world = view;
        return nullptr;
    };
    b.element_visible = [](void* obj, const void*) { return !static_cast<FakeObject*>(obj)->invisible; };
    b.minimap.parent = [](void* obj, const void*) { return static_cast<FakeObject*>(obj)->root_element; };
    b.minimap.display = [](void* obj, const void*) {
        auto* node = static_cast<FakeObject*>(obj);
        return node->hidden_by_style || (node->layer_order == 1 && !node->moved_to_scene) ? 1 : 0;
    };
    b.minimap.opacity = [](void* obj, const void*) { return static_cast<FakeObject*>(obj)->transparent ? 0.f : 1.f; };
    b.element_child_count = [](void* obj, const void*) { return static_cast<FakeObject*>(obj)->layer_order; };
    b.visual_element_get_panel = [](void* obj, const void*) { return static_cast<FakeObject*>(obj)->registry; };
    b.element_bounds = [](void* obj, const void*) {
        return SecondaryCompositorBindings::Bounds{0, 0, static_cast<FakeObject*>(obj)->active ? 300.f : 0.f, 180};
    };
    b.cartography_bus_field = &f_map_bus;
    static auto s_base_get = b.field_get_value;
    s_base_get = b.field_get_value;
    b.field_get_value = [](void* obj, void* field, void* out) {
        auto* f = static_cast<FakeObject*>(obj);
        if (!f || !out) return;
        if (field == &banner_view) { *static_cast<void**>(out) = f->banner_view; return; }
        if (field == &map_world) { *static_cast<void**>(out) = f->map_world; return; }
        if (field == &tiles) { *static_cast<void**>(out) = f->delegate_target; return; }
        if (field == &viewport) { *static_cast<void**>(out) = f->root_element; return; }
        if (field == &fight_service) { *static_cast<void**>(out) = f->registry; return; }
        if (field == &active_map) { *static_cast<bool*>(out) = f->active; return; }
        if (field == &loaded || field == &fighting) { *static_cast<bool*>(out) = f->is_running != 0; return; }
        if (field == &f_tooltip_bus || field == &f_map_bus) {
            std::memcpy(out, &f->bus, sizeof(void*));
            return;
        }
        if (field == &f_fwm_tooltip) {
            std::memcpy(out, &f->registry, sizeof(void*));
            return;
        }
        s_base_get(obj, field, out);
    };

    const std::uintptr_t h_link1 = env.Pin(sec1_link);
    const std::uintptr_t h_cam1 = env.Pin(env.MakeObj(&env.cls_other, "cam1"));
    const std::uintptr_t h_ui1 = env.Pin(env.MakeObj(&env.cls_game_object, "ui1"));
    const std::uintptr_t h_doc1 = env.Pin(doc1);
    const std::uintptr_t h_link2 = env.Pin(sec2_link);
    const std::uintptr_t h_cam2 = env.Pin(env.MakeObj(&env.cls_other, "cam2"));
    const std::uintptr_t h_ui2 = env.Pin(env.MakeObj(&env.cls_game_object, "ui2"));
    const std::uintptr_t h_doc2 = env.Pin(doc2);

    {
        SecondaryCompositorBootstrap boot(b);
        REQUIRE(boot.RegisterStaticIsolationRefField(
            &env.cls_isolated_world, &env.f_iso_map_root, &env.cls_game_object, false, false, false));
        // Cartography texture cache allocates a fresh collection per secondary slot.
        REQUIRE(boot.RegisterStaticIsolationRefField(
            &env.cls_isolated_world, &env.f_iso_pool_queue, &env.cls_pool_queue, true, false, false));
        env.observe_bootstrap = &boot;
        boot.RegisterPrimaryCompositor(primary_comp);

        SecondarySlotViewBinding b1{};
        b1.scene_handle = 201;
        b1.zaap_link_gchandle = h_link1;
        b1.camera_gchandle = h_cam1;
        b1.ui_object_gchandle = h_ui1;
        b1.ui_document_gchandle = h_doc1;

        SecondarySlotViewBinding b2{};
        b2.scene_handle = 202;
        b2.zaap_link_gchandle = h_link2;
        b2.camera_gchandle = h_cam2;
        b2.ui_object_gchandle = h_ui2;
        b2.ui_document_gchandle = h_doc2;

        std::string err;
        env.next_secondary_bus = sec1_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, b1, &err));
        const std::size_t handles_with_slot1_only = env.live_handle_count;

        env.next_secondary_bus = sec2_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, b2, &err));

        // Cartography static texture cache must be distinct across Host, Slot 1, and Slot 2.
        void* tex1 = nullptr;
        void* tex2 = nullptr;
        FakeObject* tile_a = env.MakeObj(&env.cls_other, "world_tile_1");
        {
            const auto t1 = boot.EnterBusContext(sec1_bus);
            env.static_iso_map_root = stat_s1;
            tex1 = env.static_iso_pool_queue;
            static_cast<FakeObject*>(tex1)->list_items.push_back(tile_a);
            boot.LeaveContext(t1);

            const auto t2 = boot.EnterBusContext(sec2_bus);
            env.static_iso_map_root = stat_s2;
            tex2 = env.static_iso_pool_queue;
            static_cast<FakeObject*>(tex2)->list_items.clear();  // Simulates Slot 2 releasing LOD textures.
            boot.LeaveContext(t2);
        }
        REQUIRE(tex1 != nullptr && tex2 != nullptr && tex1 != primary_tex_cache &&
                tex2 != primary_tex_cache && tex1 != tex2);
        REQUIRE(static_cast<FakeObject*>(tex1)->list_items.size() == 1u);

        auto* map1 = env.MakeObj(&banner, "map_1");
        auto* map2 = env.MakeObj(&banner, "map_2");
        map1->bus = sec1_bus;
        map2->bus = sec2_bus;
        static unsigned draws = 0;
        draws = 0;
        const auto attach = [&](FakeObject* map, FakeObject* doc, int index) {
            map->layer_order = index;
            map->registry = env.MakeObj(&fight, "fight");
            auto* pane = env.MakeObj(&env.cls_other, "viewport");
            auto* frame = env.MakeObj(&window, "banner");
            doc->delegate_target = pane;
            frame->root_element = doc->root_element;
            frame->moved_to_scene = 1;
            pane->root_element = frame;
            map->root_element = pane;
            frame->registry = pane->registry = static_cast<FakeObject*>(doc->root_element)->registry = doc;
            return frame;
        };
        auto* frame1 = attach(map1, doc1, 1);
        auto* frame2 = attach(map2, doc2, 2);
        const auto draw = +[](void* view, bool refresh, const void* expected_cache) {
            REQUIRE(view != nullptr);
            ++draws;
            REQUIRE(FakeEnv::active->static_iso_pool_queue == expected_cache);
            REQUIRE(refresh == (FakeEnv::active->observe_bootstrap->ActiveContextSlot() == 2u));
        };
        for (int cycle = 0; cycle < 20; ++cycle) {
            boot.HandleCartographyDraw(map1, false, draw, tex1);
            REQUIRE(env.static_iso_pool_queue == primary_tex_cache);
            const auto prior = boot.EnterBusContext(sec1_bus);
            boot.HandleCartographyDraw(map2, true, draw, tex2);
            REQUIRE(env.static_iso_pool_queue == tex1);
            boot.LeaveContext(prior);
        }

        for (auto index : {1u, 2u}) {
            REQUIRE(boot.InspectPopulation(index).cartography_draws == 20u);
            REQUIRE(boot.InspectPopulation(index).cartography_redirects == 20u);
        }
        const auto previous_map = boot.EnterBusContext(sec1_bus);
        boot.HandleCartographyDraw(map1, false, draw, tex1);
        boot.LeaveContext(previous_map);
        REQUIRE(boot.InspectPopulation(1u).cartography_draws == 21u);
        REQUIRE(boot.InspectPopulation(1u).cartography_redirects == 20u);

        auto* pane = static_cast<FakeObject*>(map1->root_element);
        REQUIRE(std::strcmp(boot.InspectMinimap(1), "loading") == 0);
        map1->is_running = map2->is_running = 1;
        REQUIRE(std::strcmp(boot.InspectMinimap(1), "world_missing") == 0);
        map1->map_world = map1;
        pane->active = false;
        REQUIRE(std::strcmp(boot.InspectMinimap(1), "layout_pending") == 0);
        pane->active = true;
        pane->registry = doc2;
        REQUIRE(std::strcmp(boot.InspectMinimap(1), "panel_mismatch") == 0);
        REQUIRE(map1->moved_to_scene == 0);
        pane->registry = doc1;
        // The constructor sets loaded even when no world has ever been selected.
        auto* ui1 = env.MakeObj(&env.cls_other, "banner_1");
        auto* ui2 = env.MakeObj(&env.cls_other, "banner_2");
        ui1->banner_view = map1;
        ui2->banner_view = map2;
        map2->map_world = map2;
        boot.SetVisibleSlot(1u);
        const auto update = +[](void* ui, std::int32_t area, const void* info) {
            REQUIRE(ui == info && area == 42);
            auto* controller = static_cast<FakeObject*>(ui);
            ++controller->map_updates;
            // Native area changes can replace an existing world, but skip a null one.
            auto* view = static_cast<FakeObject*>(controller->banner_view);
            REQUIRE(FakeEnv::active->observe_bootstrap->ActiveContextSlot() == view->layer_order);
            if (view->map_world) view->map_world = ui;
        };
        for (int cycle = 0; cycle < 20; ++cycle) {
            map1->map_world = nullptr;
            const auto prior = boot.EnterBusContext(sec2_bus);
            boot.HandleMinimapUpdate(ui1, 42, update, ui1);
            // The very first native update must already see a bound world.
            REQUIRE(map1->map_world == ui1);
            boot.HandleMinimapUpdate(ui1, 42, update, ui1);
            boot.HandleMinimapUpdate(ui2, 42, update, ui2);
            REQUIRE(env.static_iso_pool_queue == tex2);
            boot.LeaveContext(prior);
        }
        REQUIRE(ui1->map_updates == 40 && ui2->map_updates == 20);
        const auto first_a = boot.InspectPopulation(1).first_map;
        const auto first_b = boot.InspectPopulation(2).first_map;
        REQUIRE(first_a.observed && first_a.visible && !first_a.owner_context);
        REQUIRE(!first_a.world_before && first_a.world_after && first_a.prior_draws == 21u);
        REQUIRE(first_b.observed && !first_b.visible && first_b.owner_context);
        REQUIRE(first_b.world_before && first_b.world_after && first_b.prior_draws == 20u);
        REQUIRE(map1->display_requests == 20 && map2->display_requests == 0);
        REQUIRE(boot.InspectPopulation(1).minimap_world_starts == 20);
        REQUIRE(boot.InspectPopulation(2).minimap_world_starts == 0);
        REQUIRE(map1->map_world == ui1 && map2->map_world == ui2);
        map1->map_world = nullptr;
        map1->is_running = 0;
        boot.HandleMinimapUpdate(ui1, 42, update, ui1);
        map1->is_running = 1;
        pane->registry = doc2;
        boot.HandleMinimapUpdate(ui1, 42, update, ui1);
        pane->registry = doc1;
        static_cast<FakeObject*>(map1->registry)->is_running = 1;
        boot.HandleMinimapUpdate(ui1, 42, update, ui1);
        static_cast<FakeObject*>(map1->registry)->is_running = 0;
        REQUIRE(!map1->map_world && map1->display_requests == 20);
        map1->display_throws = true;
        boot.HandleMinimapUpdate(ui1, 42, update, ui1);
        REQUIRE(!map1->map_world && boot.InspectPopulation(1).minimap_world_errors == 1);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        map1->display_throws = false;
        boot.HandleMinimapUpdate(ui1, 42, update, ui1);
        REQUIRE(boot.InspectPopulation(1).minimap_world_starts == 21);
        REQUIRE(std::strcmp(boot.InspectMinimap(1), "empty_tiles") == 0);
        boot.HandleMinimapUpdate(ui1, 42, update, ui1);
        REQUIRE(map1->display_requests == 22);
        // Initial binding follows the data, including when the second player starts cold.
        map2->map_world = nullptr;
        boot.HandleMinimapUpdate(ui2, 42, update, ui2);
        REQUIRE(map2->map_world == ui2 && map2->display_requests == 1);
        const auto caller_before_update = boot.EnterBusContext(sec2_bus);
        boot.HandleMinimapUpdate(ui1, 42, update, ui1);
        REQUIRE(boot.ActiveContextSlot() == 2u);
        REQUIRE(map1->map_world == ui1 && map1->display_requests == 22);
        boot.LeaveContext(caller_before_update);
        // Control: the unadapted client cannot initialize a missing world.
        map1->map_world = nullptr;
        const auto updates_before = ui1->map_updates;
        const auto caller = boot.EnterBusContext(sec1_bus);
        update(ui1, 42, ui1);
        REQUIRE(boot.ActiveContextSlot() == 1u);
        boot.LeaveContext(caller);
        REQUIRE(ui1->map_updates == updates_before + 1);
        REQUIRE(!map1->map_world && map1->display_requests == 22);
        REQUIRE(boot.InspectPopulation(1).minimap_world_starts == 21);
        nested_banner = ui1;
        nested_update = update;
        boot.HandleMinimapUpdate(ui1, 42, update, ui1);
        REQUIRE(!nested_banner && ui1->map_updates == updates_before + 3);
        REQUIRE(map1->map_world == ui1 && map1->display_requests == 23);
        REQUIRE(boot.InspectPopulation(1).minimap_world_starts == 22);
        auto* tile_layer = env.MakeObj(&env.cls_other, "tiles");
        tile_layer->layer_order = 1;
        map1->delegate_target = tile_layer;
        REQUIRE(std::strcmp(boot.InspectMinimap(1), "tiles_present") == 0);
        auto* fight1 = static_cast<FakeObject*>(map1->registry);
        auto* fight2 = static_cast<FakeObject*>(map2->registry);
        for (int cycle = 0; cycle < 20; ++cycle) {
            // A delayed filter continuation must never inherit the other player's session.
            const auto prior = boot.EnterBusContext(sec2_bus);
            const auto first = boot.EnterCartographyContext(map1);
            REQUIRE(boot.ActiveContextSlot() == 1 && env.static_iso_pool_queue == tex1);
            const auto second = boot.EnterCartographyContext(map2);
            REQUIRE(boot.ActiveContextSlot() == 2 && env.static_iso_pool_queue == tex2);
            boot.LeaveContext(second);
            REQUIRE(boot.ActiveContextSlot() == 1);
            boot.LeaveContext(first);
            REQUIRE(boot.ActiveContextSlot() == 2);
            boot.LeaveContext(prior);

            // Observe the client's own visibility, including a window already hidden on entry.
            fight1->is_running = 1;
            frame2->layer_order = 1;
            frame2->moved_to_scene = 0;
            const char* state = nullptr;
            map1->active = true;
            boot.InspectMinimap(1, &state);
            REQUIRE(std::strcmp(state, "active") == 0);
            map1->active = false;
            boot.InspectMinimap(1, &state);
            REQUIRE(std::strcmp(state, "inactive") == 0);
            map1->active = true;
            REQUIRE(std::strcmp(boot.InspectMinimap(1), "combat_visible") == 0);
            REQUIRE(std::strcmp(boot.InspectMinimap(2), "client_hidden") == 0);
            REQUIRE(frame1->layer_order == 0 && frame1->moved_to_scene == 1);
            fight2->is_running = 1;
            auto* parent = static_cast<FakeObject*>(doc1->root_element);
            doc1->delegate_target = parent;
            REQUIRE(std::strcmp(boot.InspectMinimap(1), "combat_other_hit") == 0);
            doc1->delegate_target = pane;
            pane->invisible = true;
            REQUIRE(std::strcmp(boot.InspectMinimap(1), "combat_invisible") == 0);
            pane->invisible = false;
            parent->hidden_by_style = true;
            REQUIRE(std::strcmp(boot.InspectMinimap(1), "combat_ancestor_hidden") == 0);
            parent->hidden_by_style = false;
            frame1->transparent = true;
            REQUIRE(std::strcmp(boot.InspectMinimap(1), "combat_transparent") == 0);
            frame1->transparent = false;
            pane->active = false;
            REQUIRE(std::strcmp(boot.InspectMinimap(1), "combat_unmeasured") == 0);
            pane->active = true;
            REQUIRE(std::strcmp(boot.InspectMinimap(2), "combat_hidden") == 0);
            fight1->is_running = fight2->is_running = 0;
            boot.InspectMinimap(1);
            boot.InspectMinimap(2);
            REQUIRE(frame1->layer_order == 0 && frame1->moved_to_scene == 1);
            REQUIRE(frame2->layer_order == 1 && frame2->moved_to_scene == 0);
        }
        // The world map shares the draw method, but must not replace the banner
        // or contribute to its initial layout measurements.
        auto* world = env.MakeObj(&env.cls_other, "world_map");
        world->bus = sec1_bus;
        boot.HandleCartographyDraw(world, false, draw, tex1);
        REQUIRE(boot.InspectPopulation(1).minimap_draws == 21);
        REQUIRE(std::strcmp(boot.InspectMinimap(1), "tiles_present") == 0);
        pane->active = false;
        boot.HandleCartographyDraw(map1, false, draw, tex1);
        pane->active = true;
        REQUIRE(boot.InspectPopulation(1).minimap_draws_before_layout == 1);
        REQUIRE(boot.InspectPopulation(1).minimap_filter_resumes == 20);
        REQUIRE(boot.InspectPopulation(2).minimap_filter_redirects == 20);
        REQUIRE(boot.InspectPopulation(1).minimap_empty_draws == 21);
        REQUIRE(map1->moved_to_scene == 0 && map2->moved_to_scene == 0);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        // The fighter view owns a tooltip service independent of the camera controller.
        // Sequencer and regen continuations are now propagated generically through UniTask runners.
        FakeObject* seq_runner_1 = env.MakeObj(&env.cls_other, "seq_runner_1");
        FakeObject* seq_runner_2 = env.MakeObj(&env.cls_other, "seq_runner_2");
        FakeObject* regen_runner_1 = env.MakeObj(&env.cls_other, "regen_runner_1");
        FakeObject* regen_runner_2 = env.MakeObj(&env.cls_other, "regen_runner_2");
        FakeObject* tip1 = env.MakeObj(&cls_tooltip_svc, "tooltip_service_1");
        tip1->bus = sec1_bus;
        FakeObject* tip2 = env.MakeObj(&cls_tooltip_svc, "tooltip_service_2");
        tip2->bus = sec2_bus;
        FakeObject* fwm1 = env.MakeObj(&env.cls_other, "fwm1");
        fwm1->registry = tip1;
        FakeObject* fwm2 = env.MakeObj(&env.cls_other, "fwm2");
        fwm2->registry = tip2;
        FakeObject* fwm_bad = env.MakeObj(&env.cls_other, "fwm_bad");
        fwm_bad->registry = env.MakeObj(&env.cls_other, "not_tooltip_svc");

        auto bind_runner = [](void* sm_ref, void** out_runner, const void*) {
            *out_runner = sm_ref;
        };
        {
            const auto t1 = boot.EnterBusContext(sec1_bus);
            void* field = nullptr;
            boot.HandleUniTaskSetStateMachine(seq_runner_1, &field, bind_runner, nullptr);
            boot.HandleUniTaskSetStateMachine(regen_runner_1, &field, bind_runner, nullptr);
            boot.LeaveContext(t1);

            const auto t2 = boot.EnterBusContext(sec2_bus);
            boot.HandleUniTaskSetStateMachine(seq_runner_2, &field, bind_runner, nullptr);
            boot.HandleUniTaskSetStateMachine(regen_runner_2, &field, bind_runner, nullptr);
            boot.LeaveContext(t2);
        }

        static SecondaryCompositorBootstrap* s_ut_boot = nullptr;
        static FakeEnv* s_ut_env = nullptr;
        static std::size_t s_ut_slot = 99u;
        static void* s_ut_map_root = nullptr;
        static FakeObject* s_ut_nested_runner = nullptr;
        s_ut_boot = &boot;
        s_ut_env = &env;
        auto observe_ut_run = [](void*, const void*) {
            s_ut_slot = s_ut_boot->ActiveContextSlot();
            s_ut_map_root = s_ut_env->static_iso_map_root;
        };
        auto observe_ut_nested_run = [](void*, const void*) {
            REQUIRE(s_ut_boot->ActiveContextSlot() == 1u);
            s_ut_boot->HandleUniTaskRun(
                s_ut_nested_runner,
                [](void*, const void*) {
                    s_ut_slot = s_ut_boot->ActiveContextSlot();
                    s_ut_map_root = s_ut_env->static_iso_map_root;
                },
                nullptr);
            REQUIRE(s_ut_boot->ActiveContextSlot() == 1u);
        };

        for (int cycle = 0; cycle < 20; ++cycle) {
            s_ut_nested_runner = seq_runner_2;
            boot.HandleUniTaskRun(seq_runner_1, observe_ut_nested_run, nullptr);
            REQUIRE(s_ut_slot == 2u && s_ut_map_root == stat_s2);
            REQUIRE(boot.ActiveContextSlot() == 0u && env.static_iso_map_root == stat_host);

            boot.HandleUniTaskRun(regen_runner_1, observe_ut_run, nullptr);
            REQUIRE(s_ut_slot == 1u && s_ut_map_root == stat_s1);
            boot.HandleUniTaskRun(regen_runner_2, observe_ut_run, nullptr);
            REQUIRE(s_ut_slot == 2u && s_ut_map_root == stat_s2);
        }
        REQUIRE(boot.InspectAsyncCallbacks().unitask_runs_routed == 80u);

        // Teardown & 20-cycle reopen: zero GC handle leaks and retired UniTask runners
        // are skipped rather than executed in Slot 0.
        REQUIRE(boot.DestroySecondaryCompositor(2u));
        const auto foreign = boot.EnterBusContext(sec1_bus);
        map2->map_world = nullptr;
        boot.HandleMinimapUpdate(ui2, 42, update, ui2);
        REQUIRE(ui2->map_updates == 21 && !map2->map_world);
        REQUIRE(!boot.InspectPopulation(2).first_map.observed);
        boot.HandleCartographyDraw(map2, true, draw, nullptr);
        REQUIRE(env.static_iso_pool_queue == tex1);
        REQUIRE(draws == 43u);
        const auto stale_map = boot.EnterCartographyContext(map2);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        boot.LeaveContext(stale_map);
        REQUIRE(boot.ActiveContextSlot() == 1u);
        s_ut_slot = 99u;
        boot.HandleUniTaskRun(regen_runner_2, observe_ut_run, nullptr, 0u);
        REQUIRE(s_ut_slot == 99u && boot.ActiveContextSlot() == 1u);
        boot.HandleUniTaskRun(seq_runner_2, observe_ut_run, nullptr, 0u);
        REQUIRE(s_ut_slot == 99u && boot.ActiveContextSlot() == 1u);
        boot.LeaveContext(foreign);
        boot.HandleUniTaskRun(seq_runner_2, observe_ut_run, nullptr);
        REQUIRE(s_ut_slot == 0u);
        boot.HandleUniTaskRun(regen_runner_2, observe_ut_run, nullptr);
        REQUIRE(s_ut_slot == 0u);
        boot.HandleUniTaskReturn(seq_runner_1, [](void*, const void*) {}, nullptr);
        boot.HandleUniTaskReturn(seq_runner_2, [](void*, const void*) {}, nullptr);
        boot.HandleUniTaskReturn(regen_runner_1, [](void*, const void*) {}, nullptr);
        boot.HandleUniTaskReturn(regen_runner_2, [](void*, const void*) {}, nullptr);

        for (int cycle = 0; cycle < 20; ++cycle) {
            env.next_secondary_bus = sec2_bus;
            REQUIRE(boot.SpawnSecondaryCompositor(2u, b2, &err));
            const auto t2 = boot.EnterBusContext(sec2_bus);
            REQUIRE(std::strcmp(boot.InspectMinimap(2), "waiting_view") == 0);
            FakeObject* seq_cyc = env.MakeObj(&env.cls_other, "seq_cyc");
            FakeObject* regen_cyc = env.MakeObj(&env.cls_other, "regen_cyc");
            void* field = nullptr;
            boot.HandleUniTaskSetStateMachine(seq_cyc, &field, bind_runner, nullptr);
            boot.HandleUniTaskSetStateMachine(regen_cyc, &field, bind_runner, nullptr);
            boot.LeaveContext(t2);
            boot.HandleUniTaskReturn(seq_cyc, [](void*, const void*) {}, nullptr);
            boot.HandleUniTaskReturn(regen_cyc, [](void*, const void*) {}, nullptr);
            REQUIRE(boot.DestroySecondaryCompositor(2u));
        }
        REQUIRE(boot.DestroySecondaryCompositor(1u));
        (void)handles_with_slot1_only;
    }
    REQUIRE(env.live_handle_count == 8u);
}

void TestGlobalRenderArbitrationAndPostProcessVolumeSync() {
    FakeEnv env{};
    FakeEnv::active = &env;

    FakeObject* primary_link = env.MakeObj(&env.cls_other, "link_0");
    FakeObject* link_1 = env.MakeObj(&env.cls_other, "link_1");
    FakeObject* link_2 = env.MakeObj(&env.cls_other, "link_2");
    FakeObject* bus_0 = env.MakeObj(&env.cls_event_bus, "bus_0");
    FakeObject* bus_1 = env.MakeObj(&env.cls_event_bus, "bus_1");
    FakeObject* bus_2 = env.MakeObj(&env.cls_event_bus, "bus_2");
    FakeObject* comp_0 = env.MakeObj(&env.cls_game_compositor, "comp_0");
    comp_0->bus = bus_0;
    comp_0->is_running = 1u;

    FakeObject* cam_1 = env.MakeObj(&env.cls_other, "cam_1");
    FakeObject* cam_2 = env.MakeObj(&env.cls_other, "cam_2");
    FakeObject* ui_1 = env.MakeObj(&env.cls_game_object, "ui_1");
    FakeObject* ui_2 = env.MakeObj(&env.cls_game_object, "ui_2");
    FakeObject* doc_1 = env.MakeObj(&env.cls_other, "doc_1");
    FakeObject* doc_2 = env.MakeObj(&env.cls_other, "doc_2");
    doc_1->root_element = env.MakeObj(&env.cls_other, "root_1");
    doc_2->root_element = env.MakeObj(&env.cls_other, "root_2");

    env.static_zaap_link = primary_link;
    FakeObject* primary_list = env.MakeObj(&env.cls_layer_list, "layers_0");
    env.static_layers_list = primary_list;
    for (std::size_t i = 0u; i < 10u; ++i) {
        FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "layer_0");
        layer->layer_order = static_cast<std::int32_t>(i);
        layer->layer_name = env.MakeStr(L"L" + std::to_wstring(i));
        env.static_layers[i] = layer;
        primary_list->list_items.push_back(layer);
    }

    FakeObject* vol_0 = env.MakeObj(&env.cls_other, "pp_vol_0");
    FakeObject* vol_1 = env.MakeObj(&env.cls_other, "pp_vol_1");
    FakeObject* vol_2 = env.MakeObj(&env.cls_other, "pp_vol_2");
    vol_0->active = true;
    vol_1->active = true;
    vol_2->active = true;
    env.static_iso_map_root = vol_0;

    struct Observation {
        void* volumes[3];
        void* documents[3];
        unsigned scene_changes = 0;
        unsigned mixed_scenes = 0;
        unsigned volume_changes = 0;
        unsigned mixed_volumes = 0;
    } observations{{vol_0, vol_1, vol_2}, {nullptr, doc_1, doc_2}};
    static Observation* probe = nullptr;
    probe = nullptr;

    auto b = env.MakeBindings();
    b.scene_manager_set_active_scene = [](std::int32_t scene, const void*) {
        auto& current = *FakeEnv::active;
        current.active_scene = scene;
        if (probe) {
            const auto target = scene == 401 ? 1u : (scene == 402 ? 2u : 0u);
            ++probe->scene_changes;
            if (current.observe_bootstrap->ActiveContextSlot() != target ||
                current.static_tracker_doc != probe->documents[target] ||
                current.static_iso_map_root != probe->volumes[target]) {
                ++probe->mixed_scenes;
            }
        }
        return true;
    };
    b.post_process_volume_field = &env.f_iso_map_root;
    b.object_is_alive = [](void* obj, const void*) -> bool {
        return obj != nullptr && !static_cast<FakeObject*>(obj)->destroyed;
    };
    b.behaviour_get_enabled = [](void* beh, const void*) {
        return beh ? static_cast<FakeObject*>(beh)->active : false;
    };
    b.behaviour_set_enabled = [](void* beh, bool enabled, const void*) {
        if (!beh) return;
        auto& object = *static_cast<FakeObject*>(beh);
        if (probe && object.active != enabled) {
            auto& current = *FakeEnv::active;
            ++probe->volume_changes;
            if (current.static_iso_map_root != beh ||
                probe->volumes[current.observe_bootstrap->ActiveContextSlot()] != beh) {
                ++probe->mixed_volumes;
            }
        }
        object.active = enabled;
    };

    SecondarySlotViewBinding b1{};
    b1.scene_handle = 401;
    b1.zaap_link_gchandle = env.Pin(link_1);
    b1.camera_gchandle = env.Pin(cam_1);
    b1.ui_object_gchandle = env.Pin(ui_1);
    b1.ui_document_gchandle = env.Pin(doc_1);

    SecondarySlotViewBinding b2{};
    b2.scene_handle = 402;
    b2.zaap_link_gchandle = env.Pin(link_2);
    b2.camera_gchandle = env.Pin(cam_2);
    b2.ui_object_gchandle = env.Pin(ui_2);
    b2.ui_document_gchandle = env.Pin(doc_2);

    const std::size_t caller_handles = env.live_handle_count;
    {
        SecondaryCompositorBootstrap boot(b);
        REQUIRE(boot.RegisterStaticIsolationRefField(
            &env.cls_isolated_world, &env.f_iso_map_root, &env.cls_other, false, false, false));
        env.observe_bootstrap = &boot;
        boot.RegisterPrimaryCompositor(comp_0);

        std::string err;
        env.next_secondary_bus = bus_1;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, b1, &err));
        env.next_secondary_bus = bus_2;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, b2, &err));

        // Slot 1 is visible, Slot 2 is hidden.
        boot.SetVisibleSlot(1u);
        REQUIRE(!vol_0->active);

        // Slot 1 updates its post-process volume -> stays enabled.
        {
            const auto t1 = boot.EnterBusContext(bus_1);
            env.static_iso_map_root = vol_1;
            boot.HandlePostProcessUpdate(nullptr, [](void*, const void*) {}, nullptr);
            boot.LeaveContext(t1);
        }
        REQUIRE(vol_1->active);

        // Hidden Slot 2 updates its post-process volume -> immediately disabled so it cannot bleed.
        {
            const auto t2 = boot.EnterBusContext(bus_2);
            env.static_iso_map_root = vol_2;
            boot.HandlePostProcessUpdate(nullptr, [](void*, const void*) {}, nullptr);
            boot.LeaveContext(t2);
        }
        REQUIRE(!vol_2->active);
        REQUIRE(vol_1->active);

        // A scene or volume change can call back before the setter returns.
        // Pure context switches perform 0 eager SetActiveScene calls; when root creation
        // triggers lazy SetActiveScene, the session, UI document and world must already agree.
        probe = &observations;
        for (int cycle = 0; cycle < 20; ++cycle) {
            const auto outer = boot.EnterBusContext(bus_1);
            boot.HandleCreateGameObject(nullptr, nullptr, nullptr, nullptr);
            {
                ScopedContextGuard view(&boot, boot.EnterSlotContext(2u));
                REQUIRE(env.static_tracker_doc == doc_2 && env.static_iso_map_root == vol_2);
                boot.HandleCloneSingleObject(nullptr, nullptr, nullptr);
                boot.SetVisibleSlot(2u);
                REQUIRE(boot.ActiveContextSlot() == 2u);
            }
            REQUIRE(boot.ActiveContextSlot() == 1u);
            boot.HandleInstantiateSingleObject(nullptr, nullptr, nullptr, nullptr, nullptr);
            boot.LeaveContext(outer);
            boot.HandleCreateGameObject(nullptr, nullptr, nullptr, nullptr);
            boot.SetVisibleSlot(1u);
            REQUIRE(boot.ActiveContextSlot() == 0u);
            REQUIRE(env.static_iso_map_root == vol_0 && env.active_scene == 1);
        }
        probe = nullptr;
        REQUIRE(observations.scene_changes == 80u);
        REQUIRE(observations.mixed_scenes == 0u);
        REQUIRE(observations.volume_changes == 80u);
        REQUIRE(observations.mixed_volumes == 0u);

        // Hidden Slot 2 requests world passes off and pipeline reinit -> both suppressed!
        static int s_world_pass_calls = 0;
        static int s_reinit_calls = 0;
        s_world_pass_calls = 0;
        s_reinit_calls = 0;
        {
            const auto t2 = boot.EnterBusContext(bus_2);
            boot.HandleRenderSetWorldPasses(false, [](bool, const void*) { ++s_world_pass_calls; }, nullptr);
            boot.HandleRenderPipelineReinit(true, [](bool, const void*) { ++s_reinit_calls; }, nullptr);
            boot.LeaveContext(t2);
        }
        REQUIRE(s_world_pass_calls == 0);
        REQUIRE(s_reinit_calls == 0);
        REQUIRE(boot.InspectRenderArbiter().world_passes_suppressed == 1u);
        REQUIRE(boot.InspectRenderArbiter().pipeline_reinit_suppressed == 1u);

        // Visible Slot 1 is permitted to apply world passes and pipeline reinit.
        {
            const auto t1 = boot.EnterBusContext(bus_1);
            boot.HandleRenderSetWorldPasses(true, [](bool, const void*) { ++s_world_pass_calls; }, nullptr);
            boot.HandleRenderPipelineReinit(true, [](bool, const void*) { ++s_reinit_calls; }, nullptr);
            boot.LeaveContext(t1);
        }
        REQUIRE(s_world_pass_calls == 1);
        REQUIRE(s_reinit_calls == 1);

        // Switching visibility to Slot 2 enables vol_2 and disables vol_1 & vol_0!
        boot.SetVisibleSlot(2u);
        REQUIRE(!vol_0->active);
        REQUIRE(!vol_1->active);
        REQUIRE(vol_2->active);

        // Switching back to Slot 1 flips them cleanly.
        boot.SetVisibleSlot(1u);
        REQUIRE(!vol_0->active);
        REQUIRE(vol_1->active);
        REQUIRE(!vol_2->active);

        // Regression 1: hidden Slot 2 runs UpdatePostProcess without touching vol_2->active (which
        // stays false because arbiter hid it). Switching to Slot 2 MUST still re-enable vol_2.
        {
            const auto t2 = boot.EnterBusContext(bus_2);
            boot.HandlePostProcessUpdate(nullptr, [](void*, const void*) {}, nullptr);
            boot.LeaveContext(t2);
        }
        REQUIRE(!vol_2->active);
        boot.SetVisibleSlot(2u);
        REQUIRE(vol_2->active);
        REQUIRE(!vol_1->active);

        // Regression 2: visible Slot 2 voluntarily disables its Volume (e.g. player turns off
        // post-processing). Switching to Slot 1 and back to Slot 2 MUST NOT forcibly re-enable vol_2.
        vol_2->active = false;
        boot.SetVisibleSlot(1u);
        REQUIRE(vol_1->active);
        REQUIRE(!vol_2->active);
        boot.SetVisibleSlot(2u);
        REQUIRE(!vol_1->active);
        REQUIRE(!vol_2->active);

        // Regression 3: hidden Slot 1 has its Volume suspended by the arbiter, then while still
        // hidden the game explicitly disables vol_1 inside UpdatePostProcess. When Slot 1 becomes
        // visible again, the arbiter MUST NOT re-enable vol_1.
        static FakeObject* s_vol_to_disable = nullptr;
        s_vol_to_disable = vol_1;
        {
            const auto t1 = boot.EnterBusContext(bus_1);
            boot.HandlePostProcessUpdate(nullptr, [](void*, const void*) {
                s_vol_to_disable->active = false;
            }, nullptr);
            boot.LeaveContext(t1);
        }
        REQUIRE(!vol_1->active);
        boot.SetVisibleSlot(1u);
        REQUIRE(!vol_1->active);  // Stays disabled after explicit game disable while hidden!
        REQUIRE(!vol_2->active);

        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(boot.DestroySecondaryCompositor(2u));
    }
    REQUIRE(env.live_handle_count == caller_handles);
}

void TestMapEnvironmentReplayFailureAndRecovery() {
    // Audit P3 Render: a failure while replaying a slot's captured map environment MUST be
    // reported and counted without losing the snapshot, and a subsequent replay MUST recover cleanly.
    FakeEnv env{};
    FakeEnv::active = &env;

    FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "comp_0_env");
    primary_comp->bus = env.MakeObj(&env.cls_event_bus, "bus_0_env");
    primary_comp->is_running = 1u;
    env.static_zaap_link = env.MakeObj(&env.cls_other, "primary_link_env");
    FakeObject* primary_list = env.MakeObj(&env.cls_layer_list, "layers_0_env");
    env.static_layers_list = primary_list;
    for (std::size_t i = 0u; i < 10u; ++i) {
        FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "layer_0_env");
        layer->layer_order = static_cast<std::int32_t>(i);
        layer->layer_name = env.MakeStr(L"L" + std::to_wstring(i));
        env.static_layers[i] = layer;
        primary_list->list_items.push_back(layer);
    }
    FakeObject* bus_1 = env.MakeObj(&env.cls_event_bus, "bus_1_env");
    FakeObject* bus_2 = env.MakeObj(&env.cls_event_bus, "bus_2_env");
    FakeObject* map_rend_2 = env.MakeObj(&env.cls_other, "map_rend_2");

    static SecondaryCompositorBootstrap* s_close_on_write = nullptr;
    static bool s_fail_shader_write = false;
    static int s_shader_float_writes = 0;
    static float s_last_shader_float = 0.0f;
    s_fail_shader_write = false;
    s_shader_float_writes = 0;
    s_last_shader_float = 0.0f;

    auto b = env.MakeBindings();
    b.shader_set_global_float_id = [](std::int32_t, float value, const void*) {
        if (s_fail_shader_write) {
            throw std::runtime_error("simulated_shader_replay_failure");
        }
        ++s_shader_float_writes;
        s_last_shader_float = value;
        if (s_close_on_write) {
            REQUIRE(s_close_on_write->DestroySecondaryCompositor(2u));
            s_close_on_write = nullptr;
        }
    };

    auto make_bind = [&](int scene) {
        SecondarySlotViewBinding bind{};
        bind.scene_handle = scene;
        bind.zaap_link_gchandle = env.Pin(env.MakeObj(&env.cls_other, "link"));
        bind.camera_gchandle = env.Pin(env.MakeObj(&env.cls_other, "cam"));
        bind.ui_object_gchandle = env.Pin(env.MakeObj(&env.cls_game_object, "ui"));
        FakeObject* doc = env.MakeObj(&env.cls_other, "doc");
        doc->root_element = env.MakeObj(&env.cls_other, "root");
        bind.ui_document_gchandle = env.Pin(doc);
        return bind;
    };

    {
        SecondaryCompositorBootstrap boot(b);
        boot.RegisterPrimaryCompositor(primary_comp);

        std::string err;
        env.next_secondary_bus = bus_1;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, make_bind(601), &err));
        env.next_secondary_bus = bus_2;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, make_bind(602), &err));
        boot.SetVisibleSlot(1u);

        // Hidden Slot 2 applies its map environment -> captured in MapEnvironmentStore, suppressed live.
        static SecondaryCompositorBootstrap* s_env_boot = nullptr;
        s_env_boot = &boot;
        {
            ScopedContextGuard g2(&boot, boot.EnterSlotContext(2u));
            boot.HandleMapRendererApplyEnvironment(
                map_rend_2,
                [](void*, const void*) {
                    s_env_boot->HandleShaderSetGlobalFloatId(
                        77, 3.25f,
                        [](std::int32_t, float, const void*) { ++s_shader_float_writes; },
                        nullptr);
                },
                nullptr);
        }
        REQUIRE(s_shader_float_writes == 0);
        REQUIRE(boot.InspectRenderArbiter().map_environment_suppressed == 1u);

        // Attempt 1: shader write throws -> failure recorded, snapshot remains intact.
        s_fail_shader_write = true;
        REQUIRE(!boot.ReplayMapEnvironmentForSlot(2u));
        REQUIRE(boot.InspectRenderArbiter().map_environment_failed == 1u);
        REQUIRE(s_shader_float_writes == 0);

        // Attempt 2: failure clears -> replay recovers cleanly and applies captured float property.
        s_fail_shader_write = false;
        REQUIRE(boot.ReplayMapEnvironmentForSlot(2u));
        REQUIRE(s_shader_float_writes == 1);
        REQUIRE(s_last_shader_float == 3.25f);
        REQUIRE(boot.InspectRenderArbiter().map_environment_failed == 1u);
        REQUIRE(boot.InspectRenderArbiter().map_environment_properties_replayed == 1u);

        // A retired capture cannot write to the live view or seed a replacement's snapshot.
        {
            ScopedContextGuard g2(&boot, boot.EnterSlotContext(2u));
            boot.HandleMapRendererApplyEnvironment(map_rend_2, [](void*, const void*) {
                REQUIRE(s_env_boot->DestroySecondaryCompositor(2u));
                s_env_boot->HandleShaderSetGlobalFloatId(77, 9.0f,
                    [](std::int32_t, float, const void*) { ++s_shader_float_writes; }, nullptr);
                s_env_boot->HandleShaderSetGlobalVectorId(78, nullptr,
                    [](std::int32_t, const SecondaryCompositorBootstrap::ShaderVec4*, const void*) {
                        ++s_shader_float_writes;
                    }, nullptr);
            }, nullptr);
        }
        env.next_secondary_bus = bus_2;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, make_bind(603), &err));
        REQUIRE(!boot.ReplayMapEnvironmentForSlot(2u));
        REQUIRE(s_shader_float_writes == 1);
        {
            ScopedContextGuard scope(&boot, boot.EnterSlotContext(2u));
            boot.HandleShaderFrequencySynchronize(map_rend_2, [](void*, const void*) {
                s_env_boot->HandleShaderSetGlobalFloatId(303, 1.5f, nullptr, nullptr);
            }, nullptr);
        }
        s_close_on_write = &boot;
        REQUIRE(!boot.ReplayMapEnvironmentForSlot(2u));
        REQUIRE(!s_close_on_write && s_shader_float_writes == 2);
        REQUIRE(boot.InspectRenderArbiter().map_sync_time_replayed == 0u);
        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(boot.DestroySecondaryCompositor(2u));
    }
    FakeEnv::active = nullptr;
}

void TestTargetFrameRateArbitrationAcrossOverlappingMapLoads() {
    // Reproduces the exact in-game 30 FPS stuck bug:
    // MapService.PreLoadMap saves Application.targetFrameRate, sets 30 via an inlined icall,
    // and restores the saved value in its finally block. When two accounts load maps concurrently,
    // account 2 saves 30 while account 1 is loading and later "restores" 30 permanently.
    FakeEnv env{};
    FakeEnv::active = &env;

    FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "comp_0_fps");
    primary_comp->bus = env.MakeObj(&env.cls_event_bus, "bus_0_fps");
    primary_comp->is_running = 1u;
    env.static_zaap_link = env.MakeObj(&env.cls_other, "link_0_fps");
    FakeObject* primary_list = env.MakeObj(&env.cls_layer_list, "layers_0_fps");
    env.static_layers_list = primary_list;
    for (std::size_t i = 0u; i < 10u; ++i) {
        FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "layer_0_fps");
        layer->layer_order = static_cast<std::int32_t>(i);
        layer->layer_name = env.MakeStr(L"L" + std::to_wstring(i));
        env.static_layers[i] = layer;
        primary_list->list_items.push_back(layer);
    }
    FakeObject* bus_1 = env.MakeObj(&env.cls_event_bus, "bus_1_fps");
    FakeObject* bus_2 = env.MakeObj(&env.cls_event_bus, "bus_2_fps");
    FakeObject* cam_1 = env.MakeObj(&env.cls_other, "cam_1_fps");

    static std::int32_t s_engine_fps = 144;
    s_engine_fps = 144;

    struct FakePreLoadSm {
        std::int32_t state = 0;
        void* closure = nullptr;
    };
    struct FakeClosure {
        std::uint8_t suspended = 0u;
    };
    int f_suspended = 9101;
    static int* s_f_suspended = nullptr;
    s_f_suspended = &f_suspended;

    auto b = env.MakeBindings();
    b.application_get_target_frame_rate = [](const void*) -> std::int32_t { return s_engine_fps; };
    b.application_set_target_frame_rate = [](std::int32_t v, const void*) { s_engine_fps = v; };
    b.preload_map_tracker.is_valuetype = true;
    b.preload_map_tracker.unboxed_state_offset = offsetof(FakePreLoadSm, state);
    b.preload_map_tracker.unboxed_closure_offset = offsetof(FakePreLoadSm, closure);
    b.preload_map_tracker.closure_suspended_field = &f_suspended;
    auto prev_get_field = b.field_get_value;
    static decltype(prev_get_field) s_prev_get_field = nullptr;
    s_prev_get_field = prev_get_field;
    b.field_get_value = [](void* obj, void* field, void* out) {
        if (field == s_f_suspended) {
            *static_cast<std::uint8_t*>(out) = static_cast<FakeClosure*>(obj)->suspended;
            return;
        }
        s_prev_get_field(obj, field, out);
    };

    auto make_bind = [&](int scene, FakeObject* cam) {
        SecondarySlotViewBinding bind{};
        bind.scene_handle = scene;
        bind.zaap_link_gchandle = env.Pin(env.MakeObj(&env.cls_other, "link"));
        bind.camera_gchandle = env.Pin(cam);
        bind.ui_object_gchandle = env.Pin(env.MakeObj(&env.cls_game_object, "ui"));
        FakeObject* doc = env.MakeObj(&env.cls_other, "doc");
        doc->root_element = env.MakeObj(&env.cls_other, "root");
        bind.ui_document_gchandle = env.Pin(doc);
        return bind;
    };

    {
        SecondaryCompositorBootstrap boot(b);
        env.observe_bootstrap = &boot;
        boot.SetNeutralHostMode(true);
        boot.RegisterPrimaryCompositor(primary_comp);

        std::string err;
        env.next_secondary_bus = bus_1;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, make_bind(701, cam_1), &err));
        env.next_secondary_bus = bus_2;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, make_bind(702, env.MakeObj(&env.cls_other, "cam_2")), &err));
        boot.SetVisibleSlot(1u);

        // User options on visible slot 1 apply 144 FPS.
        {
            ScopedContextGuard g1(&boot, boot.EnterSlotContext(1u));
            boot.HandleApplicationSetTargetFrameRate(144, b.application_set_target_frame_rate, nullptr);
        }
        REQUIRE(s_engine_fps == 144);

        // Hidden slot 2 enters PreLoadMap and lowers global FPS to 30 via inlined icall:
        // visible slot 1 is NOT loading -> FPS MUST be immediately restored to 144!
        FakeClosure cl_2{};
        FakePreLoadSm sm_2{0, &cl_2};
        {
            ScopedContextGuard g2(&boot, boot.EnterSlotContext(2u));
            boot.ObservePreLoadMapStep(
                2u, &sm_2,
                [](void* sm, const void*) {
                    static_cast<FakePreLoadSm*>(sm)->state = 1;
                    s_engine_fps = 30;  // Simulates inlined icall in epf_pn_oza
                },
                nullptr);
        }
        REQUIRE(s_engine_fps == 144);

        // Now simulate overlapping PreLoadMap: slot 1 starts (sets 30), slot 2 finishes AFTER slot 1
        // and its finally block calls Application.set_targetFrameRate(30) with stale saved 30.
        FakeClosure cl_1{};
        FakePreLoadSm sm_1{0, &cl_1};
        {
            ScopedContextGuard g1(&boot, boot.EnterSlotContext(1u));
            boot.ObservePreLoadMapStep(
                1u, &sm_1,
                [](void* sm, const void*) {
                    static_cast<FakePreLoadSm*>(sm)->state = 1;
                    s_engine_fps = 30;
                },
                nullptr);
        }
        static SecondaryCompositorBootstrap* s_fps_boot = nullptr;
        static decltype(b.application_set_target_frame_rate) s_fps_apply = nullptr;
        s_fps_boot = &boot;
        s_fps_apply = b.application_set_target_frame_rate;
        {
            ScopedContextGuard g1(&boot, boot.EnterSlotContext(1u));
            boot.ObservePreLoadMapStep(
                1u, &sm_1,
                [](void* sm, const void*) {
                    static_cast<FakePreLoadSm*>(sm)->state = -2;
                    s_fps_boot->HandleApplicationSetTargetFrameRate(144, s_fps_apply, nullptr);
                },
                nullptr);
        }
        REQUIRE(s_engine_fps == 144);

        // Slot 2 finishes AFTER slot 1 and its finally attempts to restore stale 30 -> clamped to 144!
        {
            ScopedContextGuard g2(&boot, boot.EnterSlotContext(2u));
            boot.ObservePreLoadMapStep(
                2u, &sm_2,
                [](void* sm, const void*) {
                    static_cast<FakePreLoadSm*>(sm)->state = -2;
                    s_fps_boot->HandleApplicationSetTargetFrameRate(30, s_fps_apply, nullptr);
                },
                nullptr);
        }
        REQUIRE(s_engine_fps == 144);
        REQUIRE(boot.InspectRenderArbiter().target_frame_rate_restored >= 2u);

        // User explicitly changes FPS in options from 144 -> 60 on visible slot 1 -> applied!
        {
            ScopedContextGuard g1(&boot, boot.EnterSlotContext(1u));
            boot.HandleApplicationSetTargetFrameRate(60, b.application_set_target_frame_rate, nullptr);
        }
        REQUIRE(s_engine_fps == 60);

        // Async inlined icall drops FPS to 30 while idle -> beginCameraRendering reconciles back to 60!
        s_engine_fps = 30;
        boot.ReconcileMapPassForCamera(cam_1);
        REQUIRE(s_engine_fps == 60);

        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(boot.DestroySecondaryCompositor(2u));
    }
    FakeEnv::active = nullptr;
}

void TestAuthoritativeFpsOptionBlocksTransient30Fps() {
    // Regression: neutral shell startup at 30 FPS followed by async DofusOptionsContainer.fps load
    // (120 FPS) and transient 30 FPS transition closures outside PreLoadMap must stay at 120 FPS,
    // while an explicit HandleOptionWrite on the fps option updates Unity immediately.
    {
        FakeEnv env{};
        FakeEnv::active = &env;

        static std::int32_t s_fps_live = 30;
        static int s_f_opt_bus = 870;
        static int s_f_opt_container = 871;
        static int s_f_fps_field = 872;
        static int s_f_fps_value = 873;
        static int s_f_fps_scope = 874;
        static int s_m_fps_set = 875;
        static std::int32_t s_slot1_fps_val = 120;
        static std::int32_t s_slot1_fps_scope = 0;

        FakeObject* primary_link = env.MakeObj(&env.cls_other, "link0");
        FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "comp0");
        primary_comp->bus = env.MakeObj(&env.cls_event_bus, "bus0");
        FakeObject* sec1_bus = env.MakeObj(&env.cls_event_bus, "bus1");
        FakeObject* cam1 = env.MakeObj(&env.cls_other, "cam1");
        FakeObject* doc1 = env.MakeObj(&env.cls_other, "doc1");
        doc1->root_element = env.MakeObj(&env.cls_other, "root1");
        FakeObject* opt_svc1 = env.MakeObj(&env.cls_other, "opt_svc1");
        opt_svc1->bus = sec1_bus;
        FakeObject* opt_cont1 = env.MakeObj(&env.cls_other, "opt_cont1");
        FakeObject* opt_fps1 = env.MakeObj(&env.cls_other, "opt_fps1");

        env.static_zaap_link = primary_link;
        env.static_opt_flags = {{0u, 0u, 0u}};
        FakeObject* primary_list = env.MakeObj(&env.cls_layer_list, "layers0");
        env.static_layers_list = primary_list;
        for (std::size_t i = 0u; i < 10u; ++i) {
            FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "layer0");
            layer->layer_order = static_cast<std::int32_t>(i);
            layer->layer_name = env.MakeStr(L"L" + std::to_wstring(i));
            env.static_layers[i] = layer;
            primary_list->list_items.push_back(layer);
        }

        s_fps_live = 30;
        s_slot1_fps_val = 120;
        s_slot1_fps_scope = 0;

        static FakeObject* s_opt_cont1 = nullptr;
        static FakeObject* s_opt_fps1 = nullptr;
        s_opt_cont1 = opt_cont1;
        s_opt_fps1 = opt_fps1;

        auto b = env.MakeBindings();
        b.new_weak_handle = b.gchandle_new;
        b.options_bus_field = &s_f_opt_bus;
        b.option_container_fields[0] = &s_f_opt_container;
        b.option_fields.push_back({&s_f_opt_container, &s_f_fps_field, &s_f_fps_scope});
        b.shared_options.push_back({
            &s_f_fps_field, &s_f_fps_value, &s_f_fps_scope, &s_m_fps_set,
            single_window::core::sessions::SharedOptionKind::Integer, true});
        b.application_get_target_frame_rate = [](const void*) -> std::int32_t { return s_fps_live; };
        b.application_set_target_frame_rate = [](std::int32_t v, const void*) { s_fps_live = v; };
        static auto s_base_get_fps = b.field_get_value;
        s_base_get_fps = b.field_get_value;
        b.field_get_value = [](void* obj, void* field, void* out) {
            if (field == &s_f_opt_bus) {
                void* p = static_cast<FakeObject*>(obj)->bus;
                std::memcpy(out, &p, sizeof(p));
                return;
            }
            if (field == &s_f_opt_container) {
                void* p = s_opt_cont1;
                std::memcpy(out, &p, sizeof(p));
                return;
            }
            if (field == &s_f_fps_field) {
                void* p = s_opt_fps1;
                std::memcpy(out, &p, sizeof(p));
                return;
            }
            if (field == &s_f_fps_value) {
                std::memcpy(out, &s_slot1_fps_val, sizeof(s_slot1_fps_val));
                return;
            }
            if (field == &s_f_fps_scope) {
                std::memcpy(out, &s_slot1_fps_scope, sizeof(s_slot1_fps_scope));
                return;
            }
            s_base_get_fps(obj, field, out);
        };

        SecondaryCompositorBootstrap boot(b);
        env.observe_bootstrap = &boot;
        boot.SetNeutralHostMode(true);
        boot.RegisterPrimaryCompositor(primary_comp);

        // Neutral shell starts at 30 FPS before any player slot exists -> must NOT latch 30!
        boot.HandleApplicationSetTargetFrameRate(30, b.application_set_target_frame_rate, nullptr);
        boot.ReconcileTargetFrameRate();
        REQUIRE(boot.DesiredTargetFrameRateOrZero() == 0);
        REQUIRE(!boot.IsTargetFrameRateAuthoritative());

        SecondarySlotViewBinding vb{};
        vb.scene_handle = 801;
        vb.zaap_link_gchandle = env.Pin(env.MakeObj(&env.cls_other, "link1"));
        vb.camera_gchandle = env.Pin(cam1);
        vb.ui_object_gchandle = env.Pin(env.MakeObj(&env.cls_game_object, "ui1"));
        vb.ui_document_gchandle = env.Pin(doc1);
        std::string err;
        env.next_secondary_bus = sec1_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, vb, &err));
        boot.SetVisibleSlot(1u);

        // Async LoadAll starts with option_loaded_flags[0] == 0 (not loaded yet).
        (void)boot.HandleOptionsLoadAll(opt_svc1, 0, [](void*, std::int32_t, const void*) -> void* { return nullptr; }, nullptr);
        REQUIRE(!boot.IsTargetFrameRateAuthoritative());

        // Async load finishes -> scope 0 flag becomes 1 -> next reconcile picks up 120 FPS!
        {
            ScopedContextGuard g1(&boot, boot.EnterSlotContext(1u));
            env.static_opt_flags[0] = 1u;
        }
        boot.ReconcileTargetFrameRate();
        REQUIRE(boot.IsTargetFrameRateAuthoritative());
        REQUIRE(boot.DesiredTargetFrameRateOrZero() == 120);
        REQUIRE(s_fps_live == 120);

        // Transient map-transition lambda outside PreLoadMap calls set_targetFrameRate(30) on visible slot:
        // must stay clamped to authoritative 120 FPS!
        {
            ScopedContextGuard g1(&boot, boot.EnterSlotContext(1u));
            boot.HandleApplicationSetTargetFrameRate(30, b.application_set_target_frame_rate, nullptr);
        }
        REQUIRE(s_fps_live == 120);
        REQUIRE(boot.DesiredTargetFrameRateOrZero() == 120);

        // Explicit user change in Options (120 -> 60) via HandleOptionWrite updates authoritative FPS!
        boot.HandleOptionWrite(
            opt_fps1, 60u,
            [](void*, std::uintptr_t v, const void*) { s_slot1_fps_val = static_cast<std::int32_t>(v); },
            nullptr);
        REQUIRE(boot.DesiredTargetFrameRateOrZero() == 60);
        REQUIRE(s_fps_live == 60);

        REQUIRE(boot.DestroySecondaryCompositor(1u));
    }
    FakeEnv::active = nullptr;
}

void TestBackgroundMinimapDeferralSkinCoalesceDeferralAndLruO1() {
    using namespace single_window::core::sessions;

    // Pure Core BackgroundWorkPolicy invariants (zero Unity/Dofus/slot dependencies).
    static_assert(!ShouldDeferBackgroundSurfaceRedraw(SessionVisibilityRole::Unassigned, true));
    static_assert(!ShouldDeferBackgroundSurfaceRedraw(SessionVisibilityRole::Foreground, true));
    static_assert(!ShouldDeferBackgroundSurfaceRedraw(SessionVisibilityRole::Background, false));
    static_assert(ShouldDeferBackgroundSurfaceRedraw(SessionVisibilityRole::Background, true));
    static_assert(!ShouldDeferBackgroundAppearanceBuild(SessionVisibilityRole::Unassigned));
    static_assert(!ShouldDeferBackgroundAppearanceBuild(SessionVisibilityRole::Foreground));
    static_assert(ShouldDeferBackgroundAppearanceBuild(SessionVisibilityRole::Background));
    static_assert(AppearanceDrainBudgetUs(true) == kForegroundAppearanceDrainBudgetUs);
    static_assert(AppearanceDrainBudgetUs(false) == kBackgroundAppearanceDrainBudgetUs);
    static_assert(CanContinueAppearanceDrain(true, 0u, 9999u, 9999u));
    static_assert(!CanContinueAppearanceDrain(true, 1u, kForegroundAppearanceDrainBudgetUs, 0u));
    static_assert(CanContinueAppearanceDrain(false, 0u, 0u, 0u));
    static_assert(!CanContinueAppearanceDrain(false, 1u, 0u, 0u));
    static_assert(CanStartBackgroundAppearanceDrain(0u, 0u, 0u));
    static_assert(!CanStartBackgroundAppearanceDrain(kBackgroundAppearanceDrainBudgetUs, 0u, 0u));
    static_assert(CanStartBackgroundAppearanceDrain(
        kBackgroundAppearanceDrainBudgetUs, kBackgroundAppearanceMaxWaitUs, 0u));
    static_assert(!CanStartBackgroundAppearanceDrain(
        kBackgroundAppearanceDrainBudgetUs, kBackgroundAppearanceMaxWaitUs, 1u));

    {
        RebuildCoalesceScope<std::uintptr_t> cs{};
        const std::uintptr_t a1 = 0x1001u;
        const std::uintptr_t a2 = 0x2002u;
        REQUIRE(cs.RecordSuppressed(a1) == 0u);
        cs.Enter();
        REQUIRE(cs.RecordSuppressed(a1) == 0u);
        REQUIRE(cs.RecordSuppressed(a1) == 0u);
        REQUIRE(cs.RecordSuppressed(a2) == a1);
        cs.Enter();
        REQUIRE(cs.Exit() == 0u);
        REQUIRE(cs.Exit() == a2);
        REQUIRE(cs.Exit() == 0u);
    }

    FakeEnv env{};
    FakeEnv::active = &env;
    {
        struct FakeAnimator {
            void* klass = nullptr;
            std::int32_t rendering_method = 1;
            std::int32_t pad = 0;
            void* renderer = nullptr;
            void* customisation_slots = nullptr;
            void* intended_empty = nullptr;
            void* rule_empty = nullptr;
            std::uint8_t has_modified_ids = 0u;
            std::uint8_t pad2[7]{};
            void* modified_ids = nullptr;
        };
        struct FakeLruCache {
            void* klass = nullptr;
            void* dict = nullptr;
        };
        struct FakeLinkedNode {
            void* klass = nullptr;
            void* next = nullptr;
            std::int32_t item_key = 0;
            std::int32_t pad = 0;
            void* item_value = nullptr;
        };

        struct Lot2State {
            SecondaryCompositorBootstrap* boot = nullptr;
            int cls_minimap_view = 8101;
            int cls_anim2d = 8102;
            int cls_cust_rend = 8103;
            int cls_other_rend = 8104;
            int cls_lru_int = 8105;
            int cls_lru_str = 8106;
            int cls_lru_other = 8107;
            int f_carto_bus = 8201;
            int f_anim_go = 8202;
            int f_anim_animator = 8203;
            int f_anim_look = 8204;
            int f_lru_dict = 8205;
            int set_custom_calls = 0;
            void* last_custom_renderer = nullptr;
            void* last_custom_mod_ids = nullptr;
            int add_skin_calls = 0;
            int add_skin_saw_null_renderer = 0;
            int apply_skins_direct_calls = 0;
            int apply_skins_drained_calls = 0;
            std::size_t last_drain_slot = 99u;
            int carto_draw_calls = 0;
            int lru_fallback_calls = 0;
            FakeLinkedNode node_int{};
            FakeLinkedNode node_str{};
            std::unordered_map<void*, std::int32_t> scenes{};
            std::unordered_map<void*, void*> field_go{};
            std::unordered_map<void*, void*> field_anim{};
            std::unordered_map<void*, void*> field_look{};
            std::unordered_map<void*, void*> field_bus{};
        } ls{};
        static Lot2State* s_ls = nullptr;
        s_ls = &ls;

        auto b = env.MakeBindings();
        b.cartography_bus_field = &ls.f_carto_bus;
        b.minimap.view_class = &ls.cls_minimap_view;
        b.animated_entity_object_field = &ls.f_anim_go;
        b.skin.animator2d_class = &ls.cls_anim2d;
        b.skin.customisable_renderer_class = &ls.cls_cust_rend;
        b.skin.animated_animator_field = &ls.f_anim_animator;
        b.skin.animated_look_field = &ls.f_anim_look;
        b.skin.off_rendering_method = offsetof(FakeAnimator, rendering_method);
        b.skin.off_renderer = offsetof(FakeAnimator, renderer);
        b.skin.off_customisation_slots = offsetof(FakeAnimator, customisation_slots);
        b.skin.off_intended_empty = offsetof(FakeAnimator, intended_empty);
        b.skin.off_rule_empty = offsetof(FakeAnimator, rule_empty);
        b.skin.off_has_modified_skin_ids = offsetof(FakeAnimator, has_modified_ids);
        b.skin.off_modified_skin_ids = offsetof(FakeAnimator, modified_ids);
        b.skin.set_customisation = [](void* rend, void*, void*, void*, void* mod_ids, const void*) {
            ++s_ls->set_custom_calls;
            s_ls->last_custom_renderer = rend;
            s_ls->last_custom_mod_ids = mod_ids;
        };
        b.skin.coalesce_ready = true;
        b.skin.deferral_ready = true;

        auto dict_int_try_get = +[](void*, std::int32_t key, void** out_node, const void*) -> bool {
            if (key == 42) {
                *out_node = &s_ls->node_int;
                return true;
            }
            *out_node = nullptr;
            return false;
        };
        auto dict_str_try_get = +[](void*, void* key, void** out_node, const void*) -> bool {
            if (key == reinterpret_cast<void*>(0x1234)) {
                *out_node = &s_ls->node_str;
                return true;
            }
            *out_node = nullptr;
            return false;
        };
        b.lru_int.cache_class = &ls.cls_lru_int;
        b.lru_int.m_cache_field = &ls.f_lru_dict;
        b.lru_int.dict_try_get_fn = reinterpret_cast<void*>(dict_int_try_get);
        b.lru_int.item_is_valuetype = true;
        b.lru_int.node_item_offset = offsetof(FakeLinkedNode, item_key);
        b.lru_int.item_value_offset = offsetof(FakeLinkedNode, item_value) - offsetof(FakeLinkedNode, item_key);
        b.lru_int.ready = true;

        b.lru_str.cache_class = &ls.cls_lru_str;
        b.lru_str.m_cache_field = &ls.f_lru_dict;
        b.lru_str.dict_try_get_fn = reinterpret_cast<void*>(dict_str_try_get);
        b.lru_str.item_is_valuetype = true;
        b.lru_str.node_item_offset = offsetof(FakeLinkedNode, item_key);
        b.lru_str.item_value_offset = offsetof(FakeLinkedNode, item_value) - offsetof(FakeLinkedNode, item_key);
        b.lru_str.ready = true;

        static decltype(b.field_get_value) s_base_get = nullptr;
        s_base_get = b.field_get_value;
        b.field_get_value = [](void* obj, void* field, void* out) {
            if (field == &s_ls->f_carto_bus) {
                void* p = s_ls->field_bus[obj];
                std::memcpy(out, &p, sizeof(p));
                return;
            }
            if (field == &s_ls->f_anim_go) {
                void* p = s_ls->field_go[obj];
                std::memcpy(out, &p, sizeof(p));
                return;
            }
            if (field == &s_ls->f_anim_animator) {
                void* p = s_ls->field_anim[obj];
                std::memcpy(out, &p, sizeof(p));
                return;
            }
            if (field == &s_ls->f_anim_look) {
                void* p = s_ls->field_look[obj];
                std::memcpy(out, &p, sizeof(p));
                return;
            }
            if (field == &s_ls->f_lru_dict) {
                void* p = static_cast<FakeLruCache*>(obj)->dict;
                std::memcpy(out, &p, sizeof(p));
                return;
            }
            s_base_get(obj, field, out);
        };
        b.game_object_get_scene = [](void* go, const void*) -> std::int32_t {
            const auto it = s_ls->scenes.find(go);
            return it != s_ls->scenes.end() ? it->second : 1;
        };
        b.new_weak_handle = b.gchandle_new;

        SecondaryCompositorBootstrap boot(b);
        ls.boot = &boot;
        env.observe_bootstrap = &boot;

        FakeObject* primary_link = env.MakeObj(&env.cls_other, "link_0");
        FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "comp_0");
        FakeObject* primary_bus = env.MakeObj(&env.cls_event_bus, "bus_0");
        primary_comp->bus = primary_bus;
        primary_comp->is_running = 1u;
        FakeObject* primary_list = env.MakeObj(&env.cls_layer_list, "layers_0");
        env.static_zaap_link = primary_link;
        env.static_layers_list = primary_list;
        for (std::size_t i = 0u; i < 10u; ++i) {
            FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "layer_0");
            layer->layer_order = static_cast<std::int32_t>(i);
            layer->layer_name = env.MakeStr(L"L" + std::to_wstring(i));
            env.static_layers[i] = layer;
            primary_list->list_items.push_back(layer);
        }
        boot.RegisterPrimaryCompositor(primary_comp);

        auto make_bind = [&](std::int32_t sc, std::int32_t layer) {
            SecondarySlotViewBinding vb{};
            vb.scene_handle = sc;
            vb.isolated_layer = layer;
            vb.zaap_link_gchandle = env.Pin(env.MakeObj(&env.cls_other, "link"));
            vb.camera_gchandle = env.Pin(env.MakeObj(&env.cls_other, "cam"));
            vb.ui_object_gchandle = env.Pin(env.MakeObj(&env.cls_game_object, "ui"));
            vb.ui_document_gchandle = env.Pin(env.MakeObj(&env.cls_other, "doc"));
            return vb;
        };
        FakeObject* bus1 = env.MakeObj(&env.cls_event_bus, "bus_1");
        FakeObject* bus2 = env.MakeObj(&env.cls_event_bus, "bus_2");
        std::string err;
        env.next_secondary_bus = bus1;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, make_bind(501, 30), &err));
        env.next_secondary_bus = bus2;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, make_bind(502, 29), &err));
        boot.SetVisibleSlot(1u);

        // Hidden minimap draw deferral: slot 2 is hidden so 5 draws defer; slot 1 visible draws immediately.
        FakeObject* minimap1 = env.MakeObj(&ls.cls_minimap_view, "mm1");
        FakeObject* minimap2 = env.MakeObj(&ls.cls_minimap_view, "mm2");
        ls.field_bus[minimap1] = bus1;
        ls.field_bus[minimap2] = bus2;
        auto draw_cb = [](void*, bool, const void*) { ++s_ls->carto_draw_calls; };
        for (int i = 0; i < 5; ++i) {
            boot.HandleCartographyDraw(minimap2, i == 4, draw_cb, nullptr);
        }
        REQUIRE(ls.carto_draw_calls == 0);
        REQUIRE(boot.InspectPopulation(2u).minimap_draws_deferred == 5u);
        boot.HandleCartographyDraw(minimap1, false, draw_cb, nullptr);
        REQUIRE(ls.carto_draw_calls == 1);
        REQUIRE(boot.InspectPopulation(1u).minimap_draws == 1u);

        // Skin coalescing: 4 AddSkin calls inside ApplySkinList invoke SetCustomisation exactly ONCE.
        FakeObject* rend_obj = env.MakeObj(&ls.cls_cust_rend, "cust_rend");
        FakeObject* mod_ids_obj = env.MakeObj(&env.cls_other, "mod_ids");
        FakeAnimator anim_a{};
        anim_a.klass = &ls.cls_anim2d;
        anim_a.rendering_method = 1;
        anim_a.renderer = rend_obj;
        anim_a.has_modified_ids = 1u;
        anim_a.modified_ids = mod_ids_obj;

        auto add_skin_fb = [](void* a, void*, const void*) {
            ++s_ls->add_skin_calls;
            if (static_cast<FakeAnimator*>(a)->renderer == nullptr) {
                ++s_ls->add_skin_saw_null_renderer;
            }
        };
        static FakeAnimator* s_anim_a = nullptr;
        s_anim_a = &anim_a;
        static decltype(add_skin_fb) s_add_fb = add_skin_fb;
        boot.HandleApplySkinListMoveNext(nullptr, [](void*, const void*) {
            for (int i = 0; i < 4; ++i) {
                s_ls->boot->HandleAnimator2DAddSkin(s_anim_a, nullptr, s_add_fb, nullptr);
            }
            REQUIRE(s_ls->set_custom_calls == 0);  // Deferred until ApplySkinList exits.
        }, nullptr);
        REQUIRE(ls.add_skin_calls == 4);
        REQUIRE(ls.add_skin_saw_null_renderer == 4);
        REQUIRE(anim_a.renderer == rend_obj);  // Restored after every call.
        REQUIRE(ls.set_custom_calls == 1);
        REQUIRE(ls.last_custom_renderer == rend_obj);
        REQUIRE(ls.last_custom_mod_ids == mod_ids_obj);
        REQUIRE(boot.InspectContextSwitchProfile().skins_coalesced == 4u);
        REQUIRE(boot.InspectContextSwitchProfile().skins_flushed == 1u);

        // Hidden skin deferral + deduplication + budgeted trickle drain + safe close cleanup.
        FakeObject* go1 = env.MakeObj(&env.cls_game_object, "ent1_go");
        FakeObject* go2a = env.MakeObj(&env.cls_game_object, "ent2a_go");
        FakeObject* go2b = env.MakeObj(&env.cls_game_object, "ent2b_go");
        ls.scenes[go1] = 501;
        ls.scenes[go2a] = 502;
        ls.scenes[go2b] = 502;
        FakeObject* ent1 = env.MakeObj(&env.cls_other, "ent1");
        FakeObject* ent2a = env.MakeObj(&env.cls_other, "ent2a");
        FakeObject* ent2b = env.MakeObj(&env.cls_other, "ent2b");
        FakeObject* look_obj = env.MakeObj(&env.cls_other, "look");
        FakeObject* anim_live = env.MakeObj(&ls.cls_anim2d, "anim_live");
        ls.field_go[ent1] = go1; ls.field_anim[ent1] = anim_live; ls.field_look[ent1] = look_obj;
        ls.field_go[ent2a] = go2a; ls.field_anim[ent2a] = anim_live; ls.field_look[ent2a] = look_obj;
        ls.field_go[ent2b] = go2b; ls.field_anim[ent2b] = anim_live; ls.field_look[ent2b] = look_obj;

        auto direct_apply = [](void*, const void*) { ++s_ls->apply_skins_direct_calls; };
        // Visible slot 1 runs immediately; hidden slot 2 defers (with dedup on ent2a).
        boot.HandleApplyAnimatedSkins(ent1, direct_apply, nullptr);
        boot.HandleApplyAnimatedSkins(ent2a, direct_apply, nullptr);
        boot.HandleApplyAnimatedSkins(ent2a, direct_apply, nullptr);
        boot.HandleApplyAnimatedSkins(ent2b, direct_apply, nullptr);
        REQUIRE(ls.apply_skins_direct_calls == 1);
        REQUIRE(boot.InspectContextSwitchProfile().skins_deferred == 3u);

        auto drain_apply = [](void*, const void*) {
            ++s_ls->apply_skins_drained_calls;
            s_ls->last_drain_slot = s_ls->boot->ActiveContextSlot();
        };
        // Hidden slot trickles at most 1 skin per frame in slot 2's context.
        boot.DrainDeferredSkins(drain_apply);
        REQUIRE(ls.apply_skins_drained_calls == 1);
        REQUIRE(ls.last_drain_slot == 2u);
        // Closing slot 2 discards remaining pending skins cleanly with zero leaked handles.
        REQUIRE(boot.DestroySecondaryCompositor(2u));
        boot.DrainDeferredSkins(drain_apply);
        REQUIRE(ls.apply_skins_drained_calls == 1);

        // Regression (P2.3): Sustained foreground load (> 1 ms per frame) with 7 hidden
        // accounts MUST NOT starve background deferred skins; all 7 hidden slots advance round-robin.
        {
            std::array<FakeObject*, 9> fg_and_hidden_ents{};
            std::array<FakeObject*, 9> slot_buses{};
            std::array<int, 9> drained_per_slot{};
            for (std::size_t s = 2u; s <= 8u; ++s) {
                slot_buses[s] = env.MakeObj(&env.cls_event_bus, "fair_bus");
                env.next_secondary_bus = slot_buses[s];
                std::string serr;
                REQUIRE(boot.SpawnSecondaryCompositor(
                    s, make_bind(static_cast<std::int32_t>(500 + s), static_cast<std::int32_t>(30 - s)), &serr));
            }
            static std::array<int, 9>* s_drained_per_slot = nullptr;
            static std::uint64_t s_fake_skin_clock_ns = 1'000'000'000ull;
            s_drained_per_slot = &drained_per_slot;
            s_fake_skin_clock_ns = 1'000'000'000ull;
            boot.SetDeferredSkinClockForTesting([]() noexcept -> std::uint64_t {
                return s_fake_skin_clock_ns;
            });

            // Queue 7 deferred skins on slot 1 (while temporarily hidden via visible_slot=2)
            // and 1 deferred skin on each of the 7 hidden accounts (slots 2..8).
            boot.SetVisibleSlot(2u);
            for (int i = 0; i < 7; ++i) {
                FakeObject* g = env.MakeObj(&env.cls_game_object, "fg_go");
                FakeObject* e = env.MakeObj(&env.cls_other, "fg_ent");
                ls.scenes[g] = 501;
                ls.field_go[e] = g;
                ls.field_anim[e] = anim_live;
                ls.field_look[e] = look_obj;
                boot.HandleApplyAnimatedSkins(e, direct_apply, nullptr);
            }
            // Now slot 1 becomes foreground and slots 2..8 (7 accounts) are all hidden!
            boot.SetVisibleSlot(1u);
            for (std::size_t s = 2u; s <= 8u; ++s) {
                FakeObject* g = env.MakeObj(&env.cls_game_object, "bg_go");
                FakeObject* e = env.MakeObj(&env.cls_other, "bg_ent");
                ls.scenes[g] = static_cast<std::int32_t>(500 + s);
                ls.field_go[e] = g;
                ls.field_anim[e] = anim_live;
                ls.field_look[e] = look_obj;
                fg_and_hidden_ents[s] = e;
                boot.HandleApplyAnimatedSkins(e, direct_apply, nullptr);
            }
            auto heavy_fg_drain = [](void*, const void*) {
                const std::size_t slot = s_ls->boot->ActiveContextSlot();
                ++(*s_drained_per_slot)[slot];
                if (slot == 1u) {
                    // Foreground saturates its 4 ms budget (4.2 ms).
                    s_fake_skin_clock_ns += 4'200'000ull;
                } else {
                    // Each hidden skin takes 1.2 ms (> 1 ms bg budget -> 1 hidden slot/frame).
                    s_fake_skin_clock_ns += 1'200'000ull;
                }
            };
            // On frame 1, foreground saturates its 4 ms budget; background MUST still advance!
            s_fake_skin_clock_ns += 16'000'000ull;  // 16 ms wait before frame 1
            boot.DrainDeferredSkins(heavy_fg_drain);
            int bg_after_frame1 = 0;
            for (std::size_t s = 2u; s <= 8u; ++s) {
                bg_after_frame1 += drained_per_slot[s];
            }
            REQUIRE(bg_after_frame1 == 1);
            // Across 7 sustained frames with foreground saturating every frame, all 7 hidden accounts finish.
            for (int frame = 1; frame < 7; ++frame) {
                s_fake_skin_clock_ns += 16'000'000ull;
                boot.DrainDeferredSkins(heavy_fg_drain);
            }
            for (std::size_t s = 2u; s <= 8u; ++s) {
                REQUIRE(drained_per_slot[s] == 1);
            }
            REQUIRE(boot.InspectContextSwitchProfile().max_deferred_skin_wait_ns >= 16'000'000ull);
            boot.SetDeferredSkinClockForTesting(nullptr);
            for (std::size_t s = 2u; s <= 8u; ++s) {
                REQUIRE(boot.DestroySecondaryCompositor(s));
            }
        }

        // LRUCache O(1) lookup for int and string caches, plus _gshared fallback for other classes.
        int dummy_dict = 1;
        int val_int_str = 1001;
        int val_str_str = 1002;
        ls.node_int.item_key = 42;
        ls.node_int.item_value = &val_int_str;
        ls.node_str.item_value = &val_str_str;
        FakeLruCache int_cache{&ls.cls_lru_int, &dummy_dict};
        FakeLruCache str_cache{&ls.cls_lru_str, &dummy_dict};
        FakeLruCache other_cache{&ls.cls_lru_other, &dummy_dict};

        auto lru_int_fb = [](void*, std::int32_t, void** out, const void*) -> bool {
            ++s_ls->lru_fallback_calls;
            *out = nullptr;
            return false;
        };
        auto lru_str_fb = [](void*, void*, void** out, const void*) -> bool {
            ++s_ls->lru_fallback_calls;
            *out = nullptr;
            return false;
        };

        void* out_v = nullptr;
        REQUIRE(boot.HandleLruIntTryGetValue(&int_cache, 42, &out_v, lru_int_fb, nullptr));
        REQUIRE(out_v == &val_int_str);
        REQUIRE(!boot.HandleLruIntTryGetValue(&int_cache, 99, &out_v, lru_int_fb, nullptr));
        REQUIRE(out_v == nullptr);
        REQUIRE(boot.HandleLruStrTryGetValue(&str_cache, reinterpret_cast<void*>(0x1234), &out_v, lru_str_fb, nullptr));
        REQUIRE(out_v == &val_str_str);
        REQUIRE(!boot.HandleLruStrTryGetValue(&str_cache, reinterpret_cast<void*>(0x5678), &out_v, lru_str_fb, nullptr));
        REQUIRE(ls.lru_fallback_calls == 0);
        REQUIRE(boot.InspectContextSwitchProfile().lru_o1_hits == 2u);
        REQUIRE(boot.InspectContextSwitchProfile().lru_o1_misses == 2u);

        // Unrelated LRUCache<Foo, Bar> sharing a _gshared method pointer falls back cleanly.
        REQUIRE(!boot.HandleLruStrTryGetValue(&other_cache, reinterpret_cast<void*>(0x1234), &out_v, lru_str_fb, nullptr));
        REQUIRE(ls.lru_fallback_calls == 1);
        REQUIRE(!boot.HandleLruIntTryGetValue(&other_cache, 42, &out_v, lru_int_fb, nullptr));
        REQUIRE(ls.lru_fallback_calls == 2);

        // An incomplete binding must delegate without disabling the other key type.
        b.lru_int.m_cache_field = nullptr;
        SecondaryCompositorBootstrap partial(b);
        REQUIRE(!partial.HandleLruIntTryGetValue(&int_cache, 42, &out_v, lru_int_fb, nullptr));
        REQUIRE(ls.lru_fallback_calls == 3);
        REQUIRE(partial.HandleLruStrTryGetValue(&str_cache, reinterpret_cast<void*>(0x1234), &out_v, lru_str_fb, nullptr));
        REQUIRE(out_v == &val_str_str);
        REQUIRE(partial.InspectContextSwitchProfile().lru_o1_misses == 0u);

        REQUIRE(boot.DestroySecondaryCompositor(1u));
    }
    FakeEnv::active = nullptr;
}

void TestLiveAnimatedAssetRetentionAcrossMapCleanups() {
    FakeEnv env{};
    FakeEnv::active = &env;

    FakeObject* primary_link = env.MakeObj(&env.cls_other, "link_A");
    FakeObject* sec1_link = env.MakeObj(&env.cls_other, "link_1");
    FakeObject* sec2_link = env.MakeObj(&env.cls_other, "link_2");
    FakeObject* primary_bus = env.MakeObj(&env.cls_event_bus, "bus_A");
    FakeObject* sec1_bus = env.MakeObj(&env.cls_event_bus, "bus_1");
    FakeObject* sec2_bus = env.MakeObj(&env.cls_event_bus, "bus_2");
    FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "comp_A");
    primary_comp->bus = primary_bus;
    primary_comp->is_running = 1u;

    FakeObject* doc1 = env.MakeObj(&env.cls_other, "doc_1");
    doc1->root_element = env.MakeObj(&env.cls_other, "root_1");
    FakeObject* doc2 = env.MakeObj(&env.cls_other, "doc_2");
    doc2->root_element = env.MakeObj(&env.cls_other, "root_2");
    FakeObject* primary_list = env.MakeObj(&env.cls_layer_list, "layers_A");
    env.static_zaap_link = primary_link;
    env.static_layers_list = primary_list;
    for (std::size_t i = 0u; i < 10u; ++i) {
        FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "layer_A");
        layer->layer_order = static_cast<std::int32_t>(i);
        layer->layer_name = env.MakeStr(L"L" + std::to_wstring(i));
        env.static_layers[i] = layer;
        primary_list->list_items.push_back(layer);
    }

    static int cls_anim2d = 950;
    static int cls_go_list = 951;
    static int m_go_list_ctor = 952;
    static int f_anim_def = 953;
    static int f_anim_skins = 954;
    static int f_list_items = 955;
    static int f_list_size = 956;

    FakeObject* def_panda = env.MakeObj(&env.cls_other, "def_panda");
    FakeObject* skin_hat = env.MakeObj(&env.cls_other, "skin_hat");
    FakeObject* skin_unused = env.MakeObj(&env.cls_other, "skin_unused");
    FakeObject* anim2d_slot2 = env.MakeObj(&cls_anim2d, "anim2d_slot2");
    FakeObject* root_go_slot2 = env.MakeObj(&env.cls_game_object, "root_slot2");
    FakeObject* skins_list_obj = env.MakeObj(&env.cls_other, "skins_list");

    static std::vector<void*> s_skins_array_storage;
    static std::vector<void*> s_anim_array_storage;
    static std::vector<void*> s_scene2_roots;
    static std::int32_t s_frame = 10;
    static FakeObject* s_anim_def_val = nullptr;
    static FakeObject* s_anim_skins_list_val = nullptr;
    static std::vector<void*> s_released_assets;
    static SecondaryCompositorBootstrap* s_boot = nullptr;

    s_skins_array_storage.clear();
    s_skins_array_storage.push_back(skin_hat);
    s_anim_array_storage.clear();
    s_anim_array_storage.push_back(anim2d_slot2);
    s_scene2_roots = {root_go_slot2};
    s_frame = 10;
    s_anim_def_val = def_panda;
    s_anim_skins_list_val = skins_list_obj;
    s_released_assets.clear();

    auto b = env.MakeBindings();
    b.new_weak_handle = b.gchandle_new;
    b.array_header_bytes = 0u;
    b.array_length = [](void* arr) -> std::uint32_t {
        if (arr == s_anim_array_storage.data()) return static_cast<std::uint32_t>(s_anim_array_storage.size());
        if (arr == s_skins_array_storage.data()) return static_cast<std::uint32_t>(s_skins_array_storage.size());
        return 0u;
    };
    b.get_components_in_children = [](void* go, void*, bool, const void*) -> void* {
        if (go == s_scene2_roots[0] && !s_anim_array_storage.empty()) {
            return s_anim_array_storage.data();
        }
        return nullptr;
    };
    static auto s_base_get = b.field_get_value;
    s_base_get = b.field_get_value;
    b.field_get_value = [](void* obj, void* field, void* out) {
        if (field == &f_anim_def) {
            void* v = s_anim_def_val;
            std::memcpy(out, &v, sizeof(void*));
            return;
        }
        if (field == &f_anim_skins) {
            void* v = s_anim_skins_list_val;
            std::memcpy(out, &v, sizeof(void*));
            return;
        }
        if (field == &f_list_size) {
            std::int32_t sz = static_cast<std::int32_t>(s_skins_array_storage.size());
            std::memcpy(out, &sz, sizeof(sz));
            return;
        }
        if (field == &f_list_items) {
            void* v = s_skins_array_storage.empty() ? nullptr : s_skins_array_storage.data();
            std::memcpy(out, &v, sizeof(void*));
            return;
        }
        s_base_get(obj, field, out);
    };
    static auto s_base_invoke = b.runtime_invoke;
    s_base_invoke = b.runtime_invoke;
    b.runtime_invoke = [](const void* method, void* obj, void** params, void** exc) -> void* {
        if (method == &m_go_list_ctor) {
            if (exc) *exc = nullptr;
            return nullptr;
        }
        return s_base_invoke(method, obj, params, exc);
    };

    b.asset_retention.animator2d_class = &cls_anim2d;
    b.asset_retention.animator_asset_ref_fields = {&f_anim_def};
    b.asset_retention.animator_skin_list_fields = {&f_anim_skins};
    b.asset_retention.skins_list_items_field = &f_list_items;
    b.asset_retention.skins_list_size_field = &f_list_size;
    b.asset_retention.scene_is_valid = [](std::int32_t* s, const void*) { return s != nullptr && *s != 0; };
    b.asset_retention.scene_is_loaded = [](std::int32_t* s, const void*) { return s != nullptr && *s != 0; };
    b.asset_retention.scene_get_root_count = [](std::int32_t* s, const void*) -> std::int32_t {
        return (s && *s == 402) ? static_cast<std::int32_t>(s_scene2_roots.size()) : 0;
    };
    b.asset_retention.scene_get_root_game_objects = [](std::int32_t* s, void* list_obj, const void*) {
        auto* lst = static_cast<FakeObject*>(list_obj);
        lst->list_items.clear();
        if (s && *s == 402) {
            lst->list_items = s_scene2_roots;
        }
    };
    b.asset_retention.game_object_list_class = &cls_go_list;
    b.asset_retention.game_object_list_ctor = &m_go_list_ctor;
    b.asset_retention.game_object_list_get_count = [](void* list_obj, const void*) -> std::int32_t {
        return static_cast<std::int32_t>(static_cast<FakeObject*>(list_obj)->list_items.size());
    };
    b.asset_retention.game_object_list_get_item = [](void* list_obj, std::int32_t idx, const void*) -> void* {
        return static_cast<FakeObject*>(list_obj)->list_items[static_cast<std::size_t>(idx)];
    };
    b.asset_retention.game_object_list_clear = [](void* list_obj, const void*) {
        static_cast<FakeObject*>(list_obj)->list_items.clear();
    };
    b.asset_retention.time_get_frame_count = [](const void*) -> std::int32_t { return s_frame; };
    b.asset_retention.ready = true;

    const std::uintptr_t h_link1 = env.Pin(sec1_link);
    const std::uintptr_t h_cam1 = env.Pin(env.MakeObj(&env.cls_other, "cam1"));
    const std::uintptr_t h_ui1 = env.Pin(env.MakeObj(&env.cls_game_object, "ui1"));
    const std::uintptr_t h_doc1 = env.Pin(doc1);
    const std::uintptr_t h_link2 = env.Pin(sec2_link);
    const std::uintptr_t h_cam2 = env.Pin(env.MakeObj(&env.cls_other, "cam2"));
    const std::uintptr_t h_ui2 = env.Pin(env.MakeObj(&env.cls_game_object, "ui2"));
    const std::uintptr_t h_doc2 = env.Pin(doc2);

    static FakeObject* s_def_panda = nullptr;
    static FakeObject* s_skin_hat = nullptr;
    static FakeObject* s_skin_unused = nullptr;
    static FakeObject* s_clean_ret = nullptr;
    s_def_panda = def_panda;
    s_skin_hat = skin_hat;
    s_skin_unused = skin_unused;
    s_clean_ret = env.MakeObj(&env.cls_other, "clean_defs_ret");

    auto release_cb = [](void* asset, const void*) {
        s_released_assets.push_back(asset);
    };
    static decltype(release_cb) s_release_cb = release_cb;

    {
        SecondaryCompositorBootstrap boot(b);
        s_boot = &boot;
        env.observe_bootstrap = &boot;
        boot.RegisterPrimaryCompositor(primary_comp);

        std::string err;
        env.next_secondary_bus = sec1_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, {401, h_link1, h_cam1, h_ui1, h_doc1, 0, 0}, &err));
        env.next_secondary_bus = sec2_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, {402, h_link2, h_cam2, h_ui2, h_doc2, 0, 0}, &err));

        // CleanDefinitions preserves List<int> return value and protects live definition.
        static int s_tag_def = 1;
        static int s_tag_skin = 2;
        void* ret = boot.HandleCleanAnimatedDefinitions(
            nullptr,
            [](void*, const void*) -> void* {
                s_boot->HandleReleaseLiveAnimatedAsset(s_def_panda, s_release_cb, &s_tag_def);
                return s_clean_ret;
            },
            nullptr);
        REQUIRE(ret == s_clean_ret);
        REQUIRE(s_released_assets.empty());
        REQUIRE(boot.DeferredAnimatedAssetCount() == 1u);

        // CleanSkins defers first eviction of live skin_hat, passes through duplicate, releases unused.
        boot.HandleCleanAnimatedSkins(
            nullptr,
            [](void*, const void*) {
                s_boot->HandleReleaseLiveAnimatedAsset(s_skin_hat, s_release_cb, &s_tag_skin);
                s_boot->HandleReleaseLiveAnimatedAsset(s_skin_hat, s_release_cb, &s_tag_skin);
                s_boot->HandleReleaseLiveAnimatedAsset(s_skin_unused, s_release_cb, &s_tag_skin);
            },
            nullptr);
        REQUIRE(s_released_assets.size() == 2u);
        REQUIRE(s_released_assets[0] == skin_hat);
        REQUIRE(s_released_assets[1] == skin_unused);
        REQUIRE(boot.DeferredAnimatedAssetCount() == 2u);
        const auto stats1 = boot.InspectAssetRetention();
        REQUIRE(stats1.cleanups_guarded == 2u);
        REQUIRE(stats1.live_assets_protected == 2u);
        REQUIRE(stats1.excess_duplicates_released == 1u);

        // Slot 2 unloads skin_hat; next frame cleanup purges skin_hat while keeping def_panda.
        s_skins_array_storage.clear();
        ++s_frame;
        s_released_assets.clear();
        boot.HandleCleanAnimatedSkins(nullptr, [](void*, const void*) {}, nullptr);
        boot.PurgeDeferredAnimatedAssets(false, s_release_cb);
        REQUIRE(s_released_assets.size() == 1u);
        REQUIRE(s_released_assets[0] == skin_hat);
        REQUIRE(boot.DeferredAnimatedAssetCount() == 1u);

        // Destroy slots and bootstrap -> all remaining handles freed cleanly.
        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(boot.DestroySecondaryCompositor(2u));
    }
    env.gc_handles.erase(h_link1); --env.live_handle_count;
    env.gc_handles.erase(h_cam1); --env.live_handle_count;
    env.gc_handles.erase(h_ui1); --env.live_handle_count;
    env.gc_handles.erase(h_doc1); --env.live_handle_count;
    env.gc_handles.erase(h_link2); --env.live_handle_count;
    env.gc_handles.erase(h_cam2); --env.live_handle_count;
    env.gc_handles.erase(h_ui2); --env.live_handle_count;
    env.gc_handles.erase(h_doc2); --env.live_handle_count;
    REQUIRE(env.live_handle_count == 0u);
}

void TestEntityLookCacheFallbackAndDeferredPopulationReplay() {
    FakeEnv env{};
    FakeEnv::active = &env;

    FakeObject* primary_link = env.MakeObj(&env.cls_other, "link_A");
    FakeObject* sec1_link = env.MakeObj(&env.cls_other, "link_1");
    FakeObject* sec2_link = env.MakeObj(&env.cls_other, "link_2");
    FakeObject* primary_bus = env.MakeObj(&env.cls_event_bus, "bus_A");
    FakeObject* sec1_bus = env.MakeObj(&env.cls_event_bus, "bus_1");
    FakeObject* sec2_bus = env.MakeObj(&env.cls_event_bus, "bus_2");
    FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "comp_A");
    primary_comp->bus = primary_bus;
    primary_comp->is_running = 1u;

    FakeObject* doc1 = env.MakeObj(&env.cls_other, "doc_1");
    doc1->root_element = env.MakeObj(&env.cls_other, "root_1");
    FakeObject* doc2 = env.MakeObj(&env.cls_other, "doc_2");
    doc2->root_element = env.MakeObj(&env.cls_other, "root_2");
    FakeObject* primary_list = env.MakeObj(&env.cls_layer_list, "layers_A");
    env.static_zaap_link = primary_link;
    env.static_layers_list = primary_list;
    for (std::size_t i = 0u; i < 10u; ++i) {
        FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "layer_A");
        layer->layer_order = static_cast<std::int32_t>(i);
        layer->layer_name = env.MakeStr(L"L" + std::to_wstring(i));
        env.static_layers[i] = layer;
        primary_list->list_items.push_back(layer);
    }

    static int cls_world_provider = 960;
    static int f_world_bus = 961;
    static int f_pop_reg = 962;
    static int m_populate = 963;
    static int cls_nre = 964;
    static int cls_other_exc = 965;

    FakeObject* world2 = env.MakeObj(&cls_world_provider, "world2");
    world2->bus = sec2_bus;
    FakeObject* pop2 = env.MakeObj(&env.cls_other, "pop2");
    pop2->registry = world2;
    FakeObject* look_svc = env.MakeObj(&env.cls_other, "exn_svc");
    FakeObject* ent_cached = env.MakeObj(&env.cls_other, "ent_10");
    ent_cached->layer_order = 10;
    FakeObject* ent_missing = env.MakeObj(&env.cls_other, "ent_42");
    ent_missing->layer_order = 42;
    FakeObject* ent_stale = env.MakeObj(&env.cls_other, "ent_99");
    ent_stale->layer_order = 99;
    FakeObject* look_obj_10 = env.MakeObj(&env.cls_other, "look_10");
    FakeObject* look_copy_10 = env.MakeObj(&env.cls_other, "look_10_copy");
    FakeObject* look_obj_42 = env.MakeObj(&env.cls_other, "look_42");
    FakeObject* exc_nre = env.MakeObj(&cls_nre, "NullReferenceException");
    FakeObject* exc_other = env.MakeObj(&cls_other_exc, "InvalidOperationException");

    static std::uint64_t s_now_ms = 1000u;
    static bool s_look42_available = false;
    static bool s_close_during_populate = false;
    static bool s_throw_other_exc = false;
    static int s_raised_exceptions = 0;
    static int s_populate_success_calls = 0;
    static std::size_t s_replay_slot = 0u;
    static SecondaryCompositorBootstrap* s_boot = nullptr;
    static FakeObject* s_look_svc = nullptr;
    static FakeObject* s_look_obj_10 = nullptr;
    static FakeObject* s_look_copy_10 = nullptr;
    static FakeObject* s_look_obj_42 = nullptr;
    static FakeObject* s_exc_nre = nullptr;
    static FakeObject* s_exc_other = nullptr;

    s_now_ms = 1000u;
    s_look42_available = false;
    s_throw_other_exc = false;
    s_raised_exceptions = 0;
    s_populate_success_calls = 0;
    s_replay_slot = 0u;
    s_look_svc = look_svc;
    s_look_obj_10 = look_obj_10;
    s_look_copy_10 = look_copy_10;
    s_look_obj_42 = look_obj_42;
    s_exc_nre = exc_nre;
    s_exc_other = exc_other;

    auto resolve_look_orig = [](void*, void* ent, const void*) -> void* {
        if (ent && static_cast<FakeObject*>(ent)->layer_order == 42 && s_look42_available) {
            return s_look_obj_42;
        }
        return nullptr;
    };
    static decltype(resolve_look_orig) s_resolve_look_orig = resolve_look_orig;

    auto b = env.MakeBindings();
    b.new_weak_handle = b.gchandle_new;
    b.class_is_assignable_from = [](void* base_cls, void* derived_cls) { return base_cls == derived_cls; };
    b.monotonic_ms_clock = []() noexcept -> std::uint64_t { return s_now_ms; };
    b.world_provider_class = &cls_world_provider;
    b.world_provider_bus_field = &f_world_bus;
    b.entity_population_registry_field = &f_pop_reg;
    b.raise_exception = [](void*) { ++s_raised_exceptions; };
    b.entity_look.populate_mi = &m_populate;
    b.entity_look.null_ref_exception_class = &cls_nre;
    b.entity_look.entity_id = [](void* info, const void*) -> std::int64_t {
        return info ? static_cast<FakeObject*>(info)->layer_order : 0;
    };
    b.entity_look.cached_look = [](void*, std::int64_t id, const void*) -> void* {
        return id == 10 ? s_look_obj_10 : nullptr;
    };
    b.entity_look.copy_look = [](void* look, const void*) -> void* {
        return look == s_look_obj_10 ? s_look_copy_10 : look;
    };
    b.entity_look.ready = true;

    static auto s_base_get = b.field_get_value;
    s_base_get = b.field_get_value;
    b.field_get_value = [](void* obj, void* field, void* out) {
        auto* f = static_cast<FakeObject*>(obj);
        if (field == &f_world_bus) {
            std::memcpy(out, &f->bus, sizeof(void*));
            return;
        }
        if (field == &f_pop_reg) {
            std::memcpy(out, &f->registry, sizeof(void*));
            return;
        }
        s_base_get(obj, field, out);
    };
    static auto s_base_invoke = b.runtime_invoke;
    s_base_invoke = b.runtime_invoke;
    b.runtime_invoke = [](const void* method, void* obj, void** params, void** exc) -> void* {
        if (method == &m_populate) {
            void* ent = params ? params[0] : nullptr;
            if (s_throw_other_exc) {
                if (exc) *exc = s_exc_other;
                return nullptr;
            }
            void* look = s_boot->HandleResolveEntityLook(s_look_svc, ent, s_resolve_look_orig, nullptr);
            if (look == nullptr) {
                if (exc) *exc = s_exc_nre;
                return nullptr;
            }
            if (s_close_during_populate) {
                s_close_during_populate = false;
                REQUIRE(s_boot->DestroySecondaryCompositor(2u));
                s_look42_available = false;
            }
            ++s_populate_success_calls;
            s_replay_slot = s_boot->ActiveContextSlot();
            if (exc) *exc = nullptr;
            return nullptr;
        }
        return s_base_invoke(method, obj, params, exc);
    };

    const std::uintptr_t h_link1 = env.Pin(sec1_link);
    const std::uintptr_t h_cam1 = env.Pin(env.MakeObj(&env.cls_other, "cam1"));
    const std::uintptr_t h_ui1 = env.Pin(env.MakeObj(&env.cls_game_object, "ui1"));
    const std::uintptr_t h_doc1 = env.Pin(doc1);
    const std::uintptr_t h_link2 = env.Pin(sec2_link);
    const std::uintptr_t h_cam2 = env.Pin(env.MakeObj(&env.cls_other, "cam2"));
    const std::uintptr_t h_ui2 = env.Pin(env.MakeObj(&env.cls_game_object, "ui2"));
    const std::uintptr_t h_doc2 = env.Pin(doc2);

    auto dummy_pop_fallback = [](void*, void*, const void*) {};

    {
        SecondaryCompositorBootstrap boot(b);
        s_boot = &boot;
        env.observe_bootstrap = &boot;
        boot.RegisterPrimaryCompositor(primary_comp);

        std::string err;
        env.next_secondary_bus = sec1_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, {501, h_link1, h_cam1, h_ui1, h_doc1, 0, 0}, &err));
        env.next_secondary_bus = sec2_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, {502, h_link2, h_cam2, h_ui2, h_doc2, 0, 0}, &err));

        // Local cache fallback recovers look for entity 10 without throwing.
        {
            ScopedContextGuard ctx2(&boot, boot.EnterSlotContext(2u));
            void* recovered = boot.HandleResolveEntityLook(look_svc, ent_cached, resolve_look_orig, nullptr);
            REQUIRE(recovered == look_copy_10);
            REQUIRE(boot.InspectPopulation(2u).looks_recovered == 1u);
        }

        // Missing look for entity 42 absorbs NullReferenceException and defers once (O(1) dedup).
        boot.HandleEntityPopulate(pop2, ent_missing, dummy_pop_fallback, nullptr);
        boot.HandleEntityPopulate(pop2, ent_missing, dummy_pop_fallback, nullptr);
        REQUIRE(s_raised_exceptions == 0);
        REQUIRE(boot.PendingEntityPopulationCount() == 1u);
        REQUIRE(boot.InspectPopulation(2u).entities_deferred == 1u);

        // Unrelated non-look exception is rethrown via raise_exception.
        s_throw_other_exc = true;
        boot.HandleEntityPopulate(pop2, ent_missing, dummy_pop_fallback, nullptr);
        s_throw_other_exc = false;
        REQUIRE(s_raised_exceptions == 1);

        // Flush before look is available keeps entity 42 queued; once available, replays in slot 2.
        boot.FlushPendingEntityPopulations(s_now_ms, dummy_pop_fallback, resolve_look_orig);
        REQUIRE(boot.PendingEntityPopulationCount() == 1u);
        REQUIRE(s_populate_success_calls == 0);

        s_look42_available = true;
        s_now_ms += 250u;
        boot.FlushPendingEntityPopulations(s_now_ms, dummy_pop_fallback, resolve_look_orig);
        REQUIRE(boot.PendingEntityPopulationCount() == 0u);
        REQUIRE(s_populate_success_calls == 1);
        REQUIRE(s_replay_slot == 2u);
        REQUIRE(boot.InspectPopulation(2u).entities_replayed == 1u);

        // Enqueue entity 99 and destroy slot 2 -> pending queue purged with zero GC handle leaks.
        boot.HandleEntityPopulate(pop2, ent_stale, dummy_pop_fallback, nullptr);
        REQUIRE(boot.PendingEntityPopulationCount() == 1u);
        REQUIRE(boot.DestroySecondaryCompositor(2u));
        REQUIRE(boot.PendingEntityPopulationCount() == 0u);

        // A close inside either callback compacts the queue. The surviving entry has
        // the same entity id and must remain owned by the other session.
        FakeObject* world1 = env.MakeObj(&cls_world_provider, "world1");
        world1->bus = sec1_bus;
        FakeObject* pop1 = env.MakeObj(&env.cls_other, "pop1");
        pop1->registry = world1;
        const auto baseline_handles = env.live_handle_count;
        for (int cycle = 0; cycle < 20; ++cycle) {
            for (const bool close_in_populate : {false, true}) {
                env.next_secondary_bus = sec2_bus;
                REQUIRE(boot.SpawnSecondaryCompositor(2u, {502, h_link2, h_cam2, h_ui2, h_doc2, 0, 0}, &err));
                s_look42_available = false;
                boot.HandleEntityPopulate(pop2, ent_missing, dummy_pop_fallback, nullptr);
                boot.HandleEntityPopulate(pop1, ent_missing, dummy_pop_fallback, nullptr);
                REQUIRE(boot.PendingEntityPopulationCount() == 2u);
                const auto before = s_populate_success_calls;
                s_close_during_populate = close_in_populate;
                s_look42_available = true;
                s_now_ms += 250u;
                boot.FlushPendingEntityPopulations(s_now_ms, dummy_pop_fallback,
                    [](void*, void*, const void*) -> void* {
                        if (s_boot->ActiveContextSlot() != 2u) return nullptr;
                        if (!s_close_during_populate) {
                            REQUIRE(s_boot->DestroySecondaryCompositor(2u));
                        }
                        return s_look_obj_42;
                    });
                REQUIRE(s_populate_success_calls == before + (close_in_populate ? 1 : 0));
                REQUIRE(boot.PendingEntityPopulationCount() == 1u);
                REQUIRE(boot.InspectPopulation(2u).entities_replayed == 0u);
                REQUIRE(boot.ActiveContextSlot() == 0u);
                s_look42_available = true;
                s_now_ms += 250u;
                boot.FlushPendingEntityPopulations(s_now_ms, dummy_pop_fallback, resolve_look_orig);
                REQUIRE(boot.PendingEntityPopulationCount() == 0u);
                REQUIRE(s_replay_slot == 1u);
                REQUIRE(env.live_handle_count == baseline_handles);
            }
        }
        REQUIRE(boot.InspectPopulation(1u).entities_replayed == 40u);
        // No cache lookup is allowed after the original resolver retires its owner.
        {
            ScopedContextGuard scope(&boot, boot.EnterSlotContext(1u));
            REQUIRE(!boot.HandleResolveEntityLook(look_svc, ent_cached,
                [](void*, void*, const void*) -> void* {
                    REQUIRE(s_boot->DestroySecondaryCompositor(1u));
                    return nullptr;
                }, nullptr));
        }
        REQUIRE(boot.DestroySecondaryCompositor(1u));
    }
    env.gc_handles.erase(h_link1); --env.live_handle_count;
    env.gc_handles.erase(h_cam1); --env.live_handle_count;
    env.gc_handles.erase(h_ui1); --env.live_handle_count;
    env.gc_handles.erase(h_doc1); --env.live_handle_count;
    env.gc_handles.erase(h_link2); --env.live_handle_count;
    env.gc_handles.erase(h_cam2); --env.live_handle_count;
    env.gc_handles.erase(h_ui2); --env.live_handle_count;
    env.gc_handles.erase(h_doc2); --env.live_handle_count;
    REQUIRE(env.live_handle_count == 0u);
}

void TestDirectStaticFieldFastPathAndIdleDeferredAssetPurge() {
    // Direct IL2CPP static-field fast path binds verified static addresses, avoids
    //    per-switch field_static_get_value/set_value FFI calls when write barriers are off,
    //    and falls back safely for thread-static offsets (-1) and strict write barriers.
    {
        FakeEnv env{};
        FakeEnv::active = &env;

        struct FakeStaticBlock {
            void* ref_normal = nullptr;
            std::uint32_t val_normal = 0u;
            std::uint32_t pad = 0u;
        };
        static FakeStaticBlock s_block{};
        static void* s_tls_ref = nullptr;
        static int s_cls_holder = 970;
        static int s_f_ref_normal = 971;
        static int s_f_ref_tls = 972;
        static int s_f_val_normal = 973;
        static int s_cls_val_u32 = 974;
        static bool s_strict_wbarriers = false;
        static int s_ref_normal_get_calls = 0;
        static int s_ref_normal_set_calls = 0;
        static int s_val_normal_get_calls = 0;
        static int s_val_normal_set_calls = 0;
        static void* s_fields[] = {&s_f_ref_normal, &s_f_ref_tls, &s_f_val_normal, nullptr};

        FakeObject* primary_link = env.MakeObj(&env.cls_other, "link0");
        FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "comp0");
        primary_comp->bus = env.MakeObj(&env.cls_event_bus, "bus0");
        FakeObject* sec1_link = env.MakeObj(&env.cls_other, "link1");
        FakeObject* sec1_bus = env.MakeObj(&env.cls_event_bus, "bus1");
        FakeObject* doc1 = env.MakeObj(&env.cls_other, "doc1");
        doc1->root_element = env.MakeObj(&env.cls_other, "root1");
        FakeObject* primary_ref_obj = env.MakeObj(&env.cls_other, "primary_ref");
        FakeObject* slot1_ref_obj = env.MakeObj(&env.cls_other, "slot1_ref");
        FakeObject* primary_tls_obj = env.MakeObj(&env.cls_other, "primary_tls");
        FakeObject* slot1_tls_obj = env.MakeObj(&env.cls_other, "slot1_tls");

        env.static_zaap_link = primary_link;
        FakeObject* primary_list = env.MakeObj(&env.cls_layer_list, "layers0");
        env.static_layers_list = primary_list;
        for (std::size_t i = 0u; i < 10u; ++i) {
            FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "layer0");
            layer->layer_order = static_cast<std::int32_t>(i);
            layer->layer_name = env.MakeStr(L"L" + std::to_wstring(i));
            env.static_layers[i] = layer;
            primary_list->list_items.push_back(layer);
        }
        s_block.ref_normal = primary_ref_obj;
        s_block.val_normal = 0x11223344u;
        s_tls_ref = primary_tls_obj;
        s_strict_wbarriers = false;
        s_ref_normal_get_calls = 0;
        s_ref_normal_set_calls = 0;
        s_val_normal_get_calls = 0;
        s_val_normal_set_calls = 0;

        auto b = env.MakeBindings();
        static auto s_base_static_get = b.field_static_get_value;
        static auto s_base_static_set = b.field_static_set_value;
        s_base_static_get = b.field_static_get_value;
        s_base_static_set = b.field_static_set_value;

        b.field_static_get_value = [](void* field, void* out) {
            if (field == &s_f_ref_normal) {
                ++s_ref_normal_get_calls;
                std::memcpy(out, &s_block.ref_normal, sizeof(void*));
                return;
            }
            if (field == &s_f_ref_tls) {
                std::memcpy(out, &s_tls_ref, sizeof(void*));
                return;
            }
            if (field == &s_f_val_normal) {
                ++s_val_normal_get_calls;
                std::memcpy(out, &s_block.val_normal, sizeof(s_block.val_normal));
                return;
            }
            s_base_static_get(field, out);
        };
        b.field_static_set_value = [](void* field, void* val) {
            if (field == &s_f_ref_normal) {
                ++s_ref_normal_set_calls;
                s_block.ref_normal = val;
                return;
            }
            if (field == &s_f_ref_tls) {
                s_tls_ref = val;
                return;
            }
            if (field == &s_f_val_normal) {
                ++s_val_normal_set_calls;
                std::memcpy(&s_block.val_normal, val, sizeof(s_block.val_normal));
                return;
            }
            s_base_static_set(field, val);
        };
        b.class_get_fields = [](void* klass, void** iter) -> void* {
            if (klass != &s_cls_holder) return nullptr;
            auto** pos = *iter ? static_cast<void**>(*iter) : s_fields;
            *iter = pos + 1;
            return *pos;
        };
        b.field_get_flags = [](void*) -> int { return 0x0010; };  // FIELD_ATTRIBUTE_STATIC (mutable)
        b.field_get_name = [](void* f) -> const char* {
            if (f == &s_f_ref_normal) return "s_ref_normal";
            if (f == &s_f_ref_tls) return "s_ref_tls";
            if (f == &s_f_val_normal) return "s_val_normal";
            return "unknown";
        };
        b.field_get_type = [](void* f) -> const void* {
            return f == &s_f_val_normal ? static_cast<const void*>(&s_cls_val_u32)
                                        : static_cast<const void*>(&FakeEnv::active->cls_other);
        };
        b.class_from_type = [](const void* t) -> void* { return const_cast<void*>(t); };
        b.class_is_valuetype = [](void* c) -> bool { return c == &s_cls_val_u32; };
        b.class_value_size = [](void* c, std::uint32_t*) -> std::int32_t { return c == &s_cls_val_u32 ? 4 : 0; };
        b.class_get_name = [](void* c) -> const char* { return c == &s_cls_val_u32 ? "UInt32" : "Other"; };
        b.class_get_namespace = [](void* c) -> const char* { return c == &s_cls_val_u32 ? "System" : ""; };
        b.field_get_parent = [](void* f) -> void* {
            if (f == &s_f_ref_normal || f == &s_f_ref_tls || f == &s_f_val_normal) return &s_cls_holder;
            return nullptr;
        };
        b.field_get_offset = [](void* f) -> std::size_t {
            if (f == &s_f_ref_normal) return offsetof(FakeStaticBlock, ref_normal);
            if (f == &s_f_ref_tls) return static_cast<std::size_t>(-1);  // Thread-static must stay on FFI
            if (f == &s_f_val_normal) return offsetof(FakeStaticBlock, val_normal);
            return static_cast<std::size_t>(-1);
        };
        b.class_get_static_field_data = [](void* klass) -> void* {
            return klass == &s_cls_holder ? static_cast<void*>(&s_block) : nullptr;
        };
        b.gc_has_strict_wbarriers = []() -> bool { return s_strict_wbarriers; };

        const std::uintptr_t h_link1 = env.Pin(sec1_link);
        const std::uintptr_t h_cam1 = env.Pin(env.MakeObj(&env.cls_other, "cam1"));
        const std::uintptr_t h_ui1 = env.Pin(env.MakeObj(&env.cls_game_object, "ui1"));
        const std::uintptr_t h_doc1 = env.Pin(doc1);

        {
            SecondaryCompositorBootstrap boot(b);
            REQUIRE(boot.RegisterStaticIsolationClass(&s_cls_holder, false) ==
                    StaticIsolationClassStatus::FullySupported);
            REQUIRE(boot.IsolatedStaticRefCount() == 2u);
            REQUIRE(boot.IsolatedStaticValCount() == 1u);
            boot.RegisterPrimaryCompositor(primary_comp);

            std::string err;
            env.next_secondary_bus = sec1_bus;
            REQUIRE(boot.SpawnSecondaryCompositor(1u, {601, h_link1, h_cam1, h_ui1, h_doc1, 0, 0}, &err));
            REQUIRE(boot.DirectStaticRefBoundCount() == 1u);  // ref_normal bound, ref_tls stayed FFI
            REQUIRE(boot.DirectStaticValBoundCount() == 1u);  // val_normal bound

            const int gets_after_spawn = s_ref_normal_get_calls;
            const int sets_after_spawn = s_ref_normal_set_calls;
            const int vgets_after_spawn = s_val_normal_get_calls;
            const int vsets_after_spawn = s_val_normal_set_calls;

            // Mutate slot 1 values inside slot 1 context, then switch back and forth 10 times.
            {
                ScopedContextGuard g1(&boot, boot.EnterSlotContext(1u));
                s_block.ref_normal = slot1_ref_obj;
                s_block.val_normal = 0xAABBCCDDu;
                s_tls_ref = slot1_tls_obj;
            }
            REQUIRE(s_block.ref_normal == primary_ref_obj);
            REQUIRE(s_block.val_normal == 0x11223344u);
            REQUIRE(s_tls_ref == primary_tls_obj);

            for (int iter = 0; iter < 10; ++iter) {
                ScopedContextGuard g1(&boot, boot.EnterSlotContext(1u));
                REQUIRE(s_block.ref_normal == slot1_ref_obj);
                REQUIRE(s_block.val_normal == 0xAABBCCDDu);
                REQUIRE(s_tls_ref == slot1_tls_obj);
            }
            REQUIRE(s_block.ref_normal == primary_ref_obj);
            REQUIRE(s_block.val_normal == 0x11223344u);
            REQUIRE(s_tls_ref == primary_tls_obj);
            // Zero FFI calls for directly bound ref/val fields during all 22 switches!
            REQUIRE(s_ref_normal_get_calls == gets_after_spawn);
            REQUIRE(s_ref_normal_set_calls == sets_after_spawn);
            REQUIRE(s_val_normal_get_calls == vgets_after_spawn);
            REQUIRE(s_val_normal_set_calls == vsets_after_spawn);

            REQUIRE(boot.DestroySecondaryCompositor(1u));
        }

        // Strict write barriers -> direct reads still bind, ref writes stay on field_static_set_value.
        s_strict_wbarriers = true;
        s_block.ref_normal = primary_ref_obj;
        s_block.val_normal = 0x11223344u;
        s_ref_normal_get_calls = 0;
        s_ref_normal_set_calls = 0;
        {
            SecondaryCompositorBootstrap boot(b);
            REQUIRE(boot.RegisterStaticIsolationClass(&s_cls_holder, false) ==
                    StaticIsolationClassStatus::FullySupported);
            boot.RegisterPrimaryCompositor(primary_comp);
            std::string err;
            env.next_secondary_bus = sec1_bus;
            REQUIRE(boot.SpawnSecondaryCompositor(1u, {602, h_link1, h_cam1, h_ui1, h_doc1, 0, 0}, &err));
            const int gets_after_spawn = s_ref_normal_get_calls;
            const int sets_after_spawn = s_ref_normal_set_calls;
            {
                ScopedContextGuard g1(&boot, boot.EnterSlotContext(1u));
                s_block.ref_normal = slot1_ref_obj;
            }
            REQUIRE(s_ref_normal_get_calls == gets_after_spawn);
            REQUIRE(s_ref_normal_set_calls > sets_after_spawn);
            REQUIRE(boot.DestroySecondaryCompositor(1u));
        }

        env.gc_handles.erase(h_link1); --env.live_handle_count;
        env.gc_handles.erase(h_cam1); --env.live_handle_count;
        env.gc_handles.erase(h_ui1); --env.live_handle_count;
        env.gc_handles.erase(h_doc1); --env.live_handle_count;
        REQUIRE(env.live_handle_count == 0u);
    }

    // PurgeIdleDeferredAnimatedAssets releases deferred assets once no scene references them,
    //    even if CleanAnimatedDefinitions / CleanAnimatedSkins never fires again (e.g. idle/login).
    {
        FakeEnv env{};
        FakeEnv::active = &env;

        FakeObject* primary_link = env.MakeObj(&env.cls_other, "link0");
        FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "comp0");
        primary_comp->bus = env.MakeObj(&env.cls_event_bus, "bus0");
        FakeObject* sec1_link = env.MakeObj(&env.cls_other, "link1");
        FakeObject* sec1_bus = env.MakeObj(&env.cls_event_bus, "bus1");
        FakeObject* doc1 = env.MakeObj(&env.cls_other, "doc1");
        doc1->root_element = env.MakeObj(&env.cls_other, "root1");
        env.static_zaap_link = primary_link;
        FakeObject* primary_list2 = env.MakeObj(&env.cls_layer_list, "layers0");
        env.static_layers_list = primary_list2;
        for (std::size_t i = 0u; i < 10u; ++i) {
            FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "layer0");
            layer->layer_order = static_cast<std::int32_t>(i);
            layer->layer_name = env.MakeStr(L"L" + std::to_wstring(i));
            env.static_layers[i] = layer;
            primary_list2->list_items.push_back(layer);
        }

        static int cls_anim = 980;
        static int cls_list = 981;
        static int m_list_ctor = 982;
        static int f_def = 983;
        FakeObject* def_asset = env.MakeObj(&env.cls_other, "def_idle");
        FakeObject* anim_comp = env.MakeObj(&cls_anim, "anim1");
        FakeObject* root_go = env.MakeObj(&env.cls_game_object, "root1");

        static std::vector<void*> s_roots;
        static std::vector<void*> s_anims;
        static FakeObject* s_def = nullptr;
        static std::vector<void*> s_released;
        static SecondaryCompositorBootstrap* s_boot2 = nullptr;

        s_roots = {root_go};
        s_anims = {anim_comp};
        s_def = def_asset;
        s_released.clear();

        auto b = env.MakeBindings();
        b.new_weak_handle = b.gchandle_new;
        b.array_header_bytes = 0u;
        b.array_length = [](void* arr) -> std::uint32_t {
            return arr == s_anims.data() ? static_cast<std::uint32_t>(s_anims.size()) : 0u;
        };
        b.get_components_in_children = [](void* go, void*, bool, const void*) -> void* {
            return (!s_roots.empty() && go == s_roots[0] && !s_anims.empty()) ? s_anims.data() : nullptr;
        };
        static auto s_base_get2 = b.field_get_value;
        s_base_get2 = b.field_get_value;
        b.field_get_value = [](void* obj, void* field, void* out) {
            if (field == &f_def) {
                void* v = s_def;
                std::memcpy(out, &v, sizeof(void*));
                return;
            }
            s_base_get2(obj, field, out);
        };
        static auto s_base_inv2 = b.runtime_invoke;
        s_base_inv2 = b.runtime_invoke;
        b.runtime_invoke = [](const void* m, void* obj, void** p, void** exc) -> void* {
            if (m == &m_list_ctor) {
                if (exc) *exc = nullptr;
                return nullptr;
            }
            return s_base_inv2(m, obj, p, exc);
        };
        b.asset_retention.animator2d_class = &cls_anim;
        b.asset_retention.animator_asset_ref_fields = {&f_def};
        b.asset_retention.scene_is_valid = [](std::int32_t* s, const void*) { return s != nullptr && *s != 0; };
        b.asset_retention.scene_is_loaded = [](std::int32_t* s, const void*) { return s != nullptr && *s != 0; };
        b.asset_retention.scene_get_root_count = [](std::int32_t* s, const void*) -> std::int32_t {
            return (s && *s == 701) ? static_cast<std::int32_t>(s_roots.size()) : 0;
        };
        b.asset_retention.scene_get_root_game_objects = [](std::int32_t* s, void* list_obj, const void*) {
            auto* lst = static_cast<FakeObject*>(list_obj);
            lst->list_items.clear();
            if (s && *s == 701) lst->list_items = s_roots;
        };
        b.asset_retention.game_object_list_class = &cls_list;
        b.asset_retention.game_object_list_ctor = &m_list_ctor;
        b.asset_retention.game_object_list_get_count = [](void* list_obj, const void*) -> std::int32_t {
            return static_cast<std::int32_t>(static_cast<FakeObject*>(list_obj)->list_items.size());
        };
        b.asset_retention.game_object_list_get_item = [](void* list_obj, std::int32_t idx, const void*) -> void* {
            return static_cast<FakeObject*>(list_obj)->list_items[static_cast<std::size_t>(idx)];
        };
        b.asset_retention.game_object_list_clear = [](void* list_obj, const void*) {
            static_cast<FakeObject*>(list_obj)->list_items.clear();
        };
        b.asset_retention.time_get_frame_count = [](const void*) -> std::int32_t { return 1; };
        b.asset_retention.ready = true;

        const std::uintptr_t h_link1 = env.Pin(sec1_link);
        const std::uintptr_t h_cam1 = env.Pin(env.MakeObj(&env.cls_other, "cam1"));
        const std::uintptr_t h_ui1 = env.Pin(env.MakeObj(&env.cls_game_object, "ui1"));
        const std::uintptr_t h_doc1 = env.Pin(doc1);

        auto rel_cb = [](void* asset, const void*) { s_released.push_back(asset); };
        static decltype(rel_cb) s_rel_cb = rel_cb;

        {
            SecondaryCompositorBootstrap boot(b);
            s_boot2 = &boot;
            boot.RegisterPrimaryCompositor(primary_comp);
            std::string err;
            env.next_secondary_bus = sec1_bus;
            REQUIRE(boot.SpawnSecondaryCompositor(1u, {701, h_link1, h_cam1, h_ui1, h_doc1, 0, 0}, &err));

            static int s_tag = 1;
            (void)boot.HandleCleanAnimatedDefinitions(
                nullptr,
                [](void*, const void*) -> void* {
                    s_boot2->HandleReleaseLiveAnimatedAsset(s_def, s_rel_cb, &s_tag);
                    return nullptr;
                },
                nullptr);
            REQUIRE(boot.DeferredAnimatedAssetCount() == 1u);
            REQUIRE(s_released.empty());

            // Still live -> idle purge keeps it protected.
            REQUIRE(boot.PurgeIdleDeferredAnimatedAssets(rel_cb) == 0u);
            REQUIRE(boot.DeferredAnimatedAssetCount() == 1u);

            // Scene clears (e.g. account disconnected to login) -> idle purge releases it!
            s_roots.clear();
            REQUIRE(boot.PurgeIdleDeferredAnimatedAssets(rel_cb) == 1u);
            REQUIRE(boot.DeferredAnimatedAssetCount() == 0u);
            REQUIRE(s_released.size() == 1u && s_released[0] == def_asset);
            REQUIRE(boot.DestroySecondaryCompositor(1u));
        }

        env.gc_handles.erase(h_link1); --env.live_handle_count;
        env.gc_handles.erase(h_cam1); --env.live_handle_count;
        env.gc_handles.erase(h_ui1); --env.live_handle_count;
        env.gc_handles.erase(h_doc1); --env.live_handle_count;
        REQUIRE(env.live_handle_count == 0u);
    }
}

void TestWindowFocusBringToFrontRequestsTabSwitch() {
    FakeEnv env;
    FakeEnv::active = &env;

    FakeObject* primary_link = env.MakeObj(&env.cls_other, "link_A");
    FakeObject* sec1_link = env.MakeObj(&env.cls_other, "link_1");
    FakeObject* sec2_link = env.MakeObj(&env.cls_other, "link_2");
    FakeObject* primary_bus = env.MakeObj(&env.cls_event_bus, "bus_A");
    FakeObject* sec1_bus = env.MakeObj(&env.cls_event_bus, "bus_1");
    FakeObject* sec2_bus = env.MakeObj(&env.cls_event_bus, "bus_2");
    FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "comp_A");
    primary_comp->bus = primary_bus;
    primary_comp->is_running = 1u;

    FakeObject* doc1 = env.MakeObj(&env.cls_other, "doc_1");
    doc1->root_element = env.MakeObj(&env.cls_other, "root_1");
    FakeObject* doc2 = env.MakeObj(&env.cls_other, "doc_2");
    doc2->root_element = env.MakeObj(&env.cls_other, "root_2");
    FakeObject* primary_list = env.MakeObj(&env.cls_layer_list, "layers_A");
    env.static_zaap_link = primary_link;
    env.static_layers_list = primary_list;
    for (std::size_t i = 0u; i < 10u; ++i) {
        FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "layer_A");
        layer->layer_order = static_cast<std::int32_t>(i);
        layer->layer_name = env.MakeStr(L"L" + std::to_wstring(i));
        env.static_layers[i] = layer;
        primary_list->list_items.push_back(layer);
    }

    auto b = env.MakeBindings();
    const std::uintptr_t h_link1 = env.Pin(sec1_link);
    const std::uintptr_t h_cam1 = env.Pin(env.MakeObj(&env.cls_other, "cam1"));
    const std::uintptr_t h_ui1 = env.Pin(env.MakeObj(&env.cls_game_object, "ui1"));
    const std::uintptr_t h_doc1 = env.Pin(doc1);
    const std::uintptr_t h_link2 = env.Pin(sec2_link);
    const std::uintptr_t h_cam2 = env.Pin(env.MakeObj(&env.cls_other, "cam2"));
    const std::uintptr_t h_ui2 = env.Pin(env.MakeObj(&env.cls_game_object, "ui2"));
    const std::uintptr_t h_doc2 = env.Pin(doc2);

    static int s_os_bring_to_front_calls = 0;
    s_os_bring_to_front_calls = 0;
    auto os_bring_to_front = [](const void*) { ++s_os_bring_to_front_calls; };
    static auto destroy = b.object_destroy;
    static bool request_during_teardown = false;
    b.object_destroy = [](void* obj, const void* info) {
        if (request_during_teardown) {
            FakeEnv::active->observe_bootstrap->HandleWindowFocusBringToFront(nullptr, nullptr);
        }
        destroy(obj, info);
    };

    {
        SecondaryCompositorBootstrap boot(b);
        env.observe_bootstrap = &boot;
        boot.SetNeutralHostMode(true);
        boot.RegisterPrimaryCompositor(primary_comp);

        std::string err;
        env.next_secondary_bus = sec1_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, {801, h_link1, h_cam1, h_ui1, h_doc1, 0, 0}, &err));
        env.next_secondary_bus = sec2_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, {802, h_link2, h_cam2, h_ui2, h_doc2, 0, 0}, &err));
        boot.SetVisibleSlot(1u);

        // Neutral slot 0 never requests a tab switch in neutral-host mode, but still forwards OS focus.
        boot.HandleWindowFocusBringToFront(os_bring_to_front, nullptr);
        REQUIRE(s_os_bring_to_front_calls == 1);
        REQUIRE(!boot.ConsumePendingFocusRequest().has_value());

        // Visible slot 1 calling bring-to-front forwards OS focus without redundant tab switch.
        {
            const std::uintptr_t tok = boot.EnterSlotContext(1u);
            boot.HandleWindowFocusBringToFront(os_bring_to_front, nullptr);
            boot.LeaveContext(tok);
        }
        REQUIRE(s_os_bring_to_front_calls == 2);
        REQUIRE(!boot.ConsumePendingFocusRequest().has_value());

        // Background slot 2 calling bring-to-front (e.g. turn start auto-focus) queues a switch to slot 2.
        {
            const std::uintptr_t tok = boot.EnterSlotContext(2u);
            boot.HandleWindowFocusBringToFront(os_bring_to_front, nullptr);
            boot.LeaveContext(tok);
        }
        REQUIRE(s_os_bring_to_front_calls == 3);
        REQUIRE(boot.WindowFocusRequestsCount() == 3u);
        REQUIRE(boot.WindowFocusSwitchesRequestedCount() == 1u);
        const auto req = boot.ConsumePendingFocusRequest();
        REQUIRE(req.has_value() && *req == 2u);
        REQUIRE(!boot.ConsumePendingFocusRequest().has_value());

        // Closing slot 2 clears any pending focus request targeting slot 2.
        {
            const std::uintptr_t tok = boot.EnterSlotContext(2u);
            boot.HandleWindowFocusBringToFront(os_bring_to_front, nullptr);
            boot.LeaveContext(tok);
        }
        REQUIRE(boot.DestroySecondaryCompositor(2u));
        REQUIRE(!boot.ConsumePendingFocusRequest().has_value());

        // A synchronous teardown callback can queue focus after the initial cancellation.
        // Reuse the slot before polling, so checking only that it is live would select a stranger.
        for (int cycle = 0; cycle < 20; ++cycle) {
            env.next_secondary_bus = sec2_bus;
            REQUIRE(boot.SpawnSecondaryCompositor(2u, {802, h_link2, h_cam2, h_ui2, h_doc2, 0, 0}, &err));
            const auto prior = boot.WindowFocusRequestsCount();
            request_during_teardown = true;
            REQUIRE(boot.DestroySecondaryCompositor(2u));
            request_during_teardown = false;
            REQUIRE(boot.WindowFocusRequestsCount() == prior + 1u);
            REQUIRE(boot.SpawnSecondaryCompositor(2u, {802, h_link2, h_cam2, h_ui2, h_doc2, 0, 0}, &err));
            REQUIRE(!boot.ConsumePendingFocusRequest().has_value());
            REQUIRE(boot.DestroySecondaryCompositor(2u));
        }

        REQUIRE(boot.DestroySecondaryCompositor(1u));
    }

    env.gc_handles.erase(h_link1); --env.live_handle_count;
    env.gc_handles.erase(h_cam1); --env.live_handle_count;
    env.gc_handles.erase(h_ui1); --env.live_handle_count;
    env.gc_handles.erase(h_doc1); --env.live_handle_count;
    env.gc_handles.erase(h_link2); --env.live_handle_count;
    env.gc_handles.erase(h_cam2); --env.live_handle_count;
    env.gc_handles.erase(h_ui2); --env.live_handle_count;
    env.gc_handles.erase(h_doc2); --env.live_handle_count;
    REQUIRE(env.live_handle_count == 0u);
}

void TestSharedUiAnimatedPoolRelocationAndReparentedSkinDrain() {
    FakeEnv env{};
    FakeEnv::active = &env;

    struct PoolTestState {
        int cls_animated = 9101;
        int cls_world_entity = 9102;
        int cls_anim2d = 9103;
        int cls_renderer = 9104;
        int cls_transform = 9105;
        int f_go = 9201;
        int f_anim = 9202;
        int f_look = 9203;
        int f_factory_root_a = 9204;

        std::unordered_map<void*, void*> field_go;
        std::unordered_map<void*, void*> field_anim;
        std::unordered_map<void*, void*> field_look;
        std::unordered_map<void*, void*> go_to_tr;
        std::unordered_map<void*, void*> tr_to_go;
        std::unordered_map<void*, void*> tr_to_root_tr;
        std::unordered_map<void*, std::int32_t> scenes;
        std::unordered_map<void*, std::int32_t> layers;
        std::unordered_map<void*, std::vector<void*>> child_renderers;
        std::unordered_map<void*, void*> renderer_owner_go;
        std::unordered_map<void*, std::int32_t> hide_flags;
        std::unordered_map<void*, bool> renderer_enabled;
        std::vector<void*> moved_roots;
        std::vector<void*> ddol_roots;
        void* static_factory_root = nullptr;
        int direct_apply_calls = 0;
        int drained_apply_calls = 0;
        std::size_t last_drain_slot = 99u;
        SecondaryCompositorBootstrap* boot = nullptr;

        struct FakeCompArray {
            void* hdr[4]{};
            void* items[4]{};
            std::uint32_t count = 0u;
        };
        std::deque<FakeCompArray> arrays;
    } st{};
    static PoolTestState* s_st = nullptr;
    s_st = &st;

    auto b = env.MakeBindings();
    b.renderer_class = &st.cls_renderer;
    b.animated_entity_object_field = &st.f_go;
    b.entity_factory_root_a_field = &st.f_factory_root_a;
    b.skin.animated_class = &st.cls_animated;
    b.skin.animator2d_class = &st.cls_anim2d;
    b.skin.animated_animator_field = &st.f_anim;
    b.skin.animated_look_field = &st.f_look;
    b.skin.deferral_ready = true;
    b.new_weak_handle = b.gchandle_new;
    b.array_header_bytes = offsetof(PoolTestState::FakeCompArray, items);

    static decltype(b.field_get_value) s_base_get = nullptr;
    s_base_get = b.field_get_value;
    b.field_get_value = [](void* obj, void* field, void* out) {
        if (field == &s_st->f_go) {
            void* p = s_st->field_go[obj];
            std::memcpy(out, &p, sizeof(p));
            return;
        }
        if (field == &s_st->f_anim) {
            void* p = s_st->field_anim[obj];
            std::memcpy(out, &p, sizeof(p));
            return;
        }
        if (field == &s_st->f_look) {
            void* p = s_st->field_look[obj];
            std::memcpy(out, &p, sizeof(p));
            return;
        }
        s_base_get(obj, field, out);
    };
    static decltype(b.field_static_get_value) s_base_sget = nullptr;
    s_base_sget = b.field_static_get_value;
    b.field_static_get_value = [](void* field, void* out) {
        if (field == &s_st->f_factory_root_a) {
            std::memcpy(out, &s_st->static_factory_root, sizeof(void*));
            return;
        }
        s_base_sget(field, out);
    };
    b.object_get_hide_flags = [](void* obj, const void*) -> std::int32_t {
        const auto it = s_st->hide_flags.find(obj);
        return it != s_st->hide_flags.end() ? it->second : 0;
    };
    b.game_object_get_transform = [](void* go, const void*) -> void* {
        auto it = s_st->go_to_tr.find(go);
        return it != s_st->go_to_tr.end() ? it->second : nullptr;
    };
    b.transform_get_root = [](void* tr, const void*) -> void* {
        auto it = s_st->tr_to_root_tr.find(tr);
        return it != s_st->tr_to_root_tr.end() ? it->second : tr;
    };
    b.component_get_game_object = [](void* comp, const void*) -> void* {
        if (auto it = s_st->tr_to_go.find(comp); it != s_st->tr_to_go.end()) return it->second;
        if (auto it = s_st->renderer_owner_go.find(comp); it != s_st->renderer_owner_go.end()) return it->second;
        return nullptr;
    };
    b.game_object_get_scene = [](void* go, const void*) -> std::int32_t {
        if (auto it = s_st->go_to_tr.find(go); it != s_st->go_to_tr.end()) {
            void* root_tr = s_st->tr_to_root_tr.count(it->second) ? s_st->tr_to_root_tr[it->second] : it->second;
            if (auto git = s_st->tr_to_go.find(root_tr); git != s_st->tr_to_go.end()) {
                go = git->second;
            }
        }
        auto it = s_st->scenes.find(go);
        return it != s_st->scenes.end() ? it->second : 100;
    };
    b.object_dont_destroy_on_load = [](void* go, const void*) {
        s_st->scenes[go] = 999;
        s_st->ddol_roots.push_back(go);
    };
    b.scene_manager_move_game_object = [](void* go, std::int32_t scene, const void*) {
        s_st->scenes[go] = scene;
        s_st->moved_roots.push_back(go);
    };
    b.game_object_get_layer = [](void* go, const void*) -> std::int32_t {
        auto it = s_st->layers.find(go);
        return it != s_st->layers.end() ? it->second : 0;
    };
    b.game_object_set_layer = [](void* go, std::int32_t layer, const void*) {
        s_st->layers[go] = layer;
    };
    b.renderer_get_enabled = [](void* r, const void*) -> bool {
        auto it = s_st->renderer_enabled.find(r);
        return it != s_st->renderer_enabled.end() ? it->second : true;
    };
    b.renderer_set_enabled = [](void* r, bool val, const void*) {
        s_st->renderer_enabled[r] = val;
    };
    b.array_length = [](void* arr) -> std::uint32_t {
        return static_cast<PoolTestState::FakeCompArray*>(arr)->count;
    };
    b.get_components_in_children = [](void* go, void*, bool, const void*) -> void* {
        s_st->arrays.emplace_back();
        auto& a = s_st->arrays.back();
        auto it = s_st->child_renderers.find(go);
        if (it != s_st->child_renderers.end()) {
            for (void* r : it->second) {
                if (a.count < 4u) a.items[a.count++] = r;
            }
        }
        return &a;
    };

    auto make_go = [&](const char* name, std::int32_t scene, std::int32_t layer,
                       FakeObject* root_tr_override = nullptr, std::int32_t flags = 0) {
        FakeObject* go = env.MakeObj(&env.cls_game_object, name);
        FakeObject* tr = env.MakeObj(&st.cls_transform, name);
        st.go_to_tr[go] = tr;
        st.tr_to_go[tr] = go;
        st.tr_to_root_tr[tr] = root_tr_override ? root_tr_override : tr;
        st.scenes[go] = scene;
        st.layers[go] = layer;
        st.hide_flags[go] = flags;
        return std::pair<FakeObject*, FakeObject*>{go, tr};
    };

    SecondaryCompositorBootstrap boot(b);
    st.boot = &boot;
    env.observe_bootstrap = &boot;

    FakeObject* primary_link = env.MakeObj(&env.cls_other, "link_0");
    FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "comp_0");
    FakeObject* primary_bus = env.MakeObj(&env.cls_event_bus, "bus_0");
    primary_comp->bus = primary_bus;
    primary_comp->is_running = 1u;
    FakeObject* primary_list = env.MakeObj(&env.cls_layer_list, "layers_0");
    env.static_zaap_link = primary_link;
    env.static_layers_list = primary_list;
    for (std::size_t i = 0u; i < 10u; ++i) {
        FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "layer_0");
        layer->layer_order = static_cast<std::int32_t>(i);
        layer->layer_name = env.MakeStr(L"L" + std::to_wstring(i));
        env.static_layers[i] = layer;
        primary_list->list_items.push_back(layer);
    }
    boot.RegisterPrimaryCompositor(primary_comp);

    auto make_bind = [&](std::int32_t sc, std::int32_t layer) {
        SecondarySlotViewBinding vb{};
        vb.scene_handle = sc;
        vb.isolated_layer = layer;
        vb.zaap_link_gchandle = env.Pin(env.MakeObj(&env.cls_other, "link"));
        vb.camera_gchandle = env.Pin(env.MakeObj(&env.cls_other, "cam"));
        vb.ui_object_gchandle = env.Pin(env.MakeObj(&env.cls_game_object, "ui"));
        vb.ui_document_gchandle = env.Pin(env.MakeObj(&env.cls_other, "doc"));
        return vb;
    };
    std::string err;
    env.next_secondary_bus = env.MakeObj(&env.cls_event_bus, "bus_1");
    REQUIRE(boot.SpawnSecondaryCompositor(1u, make_bind(601, 30), &err));
    env.next_secondary_bus = env.MakeObj(&env.cls_event_bus, "bus_2");
    REQUIRE(boot.SpawnSecondaryCompositor(2u, make_bind(602, 29), &err));
    boot.SetVisibleSlot(1u);

    // Shared UI AnimatedPool root (HideFlags.DontSave = 0x34) living in hidden slot 2.
    auto [pool_root_go, pool_root_tr] = make_go("AnimatedPool", 602, 29, nullptr, 0x34);
    auto [rider_go, rider_tr] = make_go("RiderUI", 602, 29, pool_root_tr, 0x34);
    FakeObject* rider_rend = env.MakeObj(&st.cls_renderer, "rider_rend");
    st.renderer_owner_go[rider_rend] = rider_go;
    st.renderer_enabled[rider_rend] = false;
    st.child_renderers[rider_go] = {rider_rend};
    st.child_renderers[pool_root_go] = {rider_rend};

    FakeObject* rider_anim = env.MakeObj(&st.cls_animated, "rider_ui");
    FakeObject* anim2d_obj = env.MakeObj(&st.cls_anim2d, "anim2d");
    FakeObject* look_obj = env.MakeObj(&env.cls_other, "look");
    st.field_go[rider_anim] = rider_go;
    st.field_anim[rider_anim] = anim2d_obj;
    st.field_look[rider_anim] = look_obj;

    const std::size_t moves_before = st.moved_roots.size();
    const std::size_t ddol_before = st.ddol_roots.size();
    auto direct_apply = [](void*, const void*) { ++s_st->direct_apply_calls; };
    {
        // Active slot 1 opens UI showcase -> recycled UI rider MUST NOT defer; shared pool root
        // detaches once into DontDestroyOnLoad (scene 999), layer resets to 0, renderer restores.
        const std::uintptr_t tok = boot.EnterSlotContext(1u);
        boot.HandleApplyAnimatedSkins(rider_anim, direct_apply, nullptr);
        boot.LeaveContext(tok);
    }
    REQUIRE(st.direct_apply_calls == 1);
    REQUIRE(boot.InspectContextSwitchProfile().skins_deferred == 0u);
    REQUIRE(st.scenes[pool_root_go] == 999);
    REQUIRE(st.layers[pool_root_go] == 0);
    REQUIRE(st.layers[rider_go] == 0);
    REQUIRE(st.renderer_enabled[rider_rend] == true);
    REQUIRE(st.ddol_roots.size() == ddol_before + 1u);
    REQUIRE(st.ddol_roots.back() == pool_root_go);
    REQUIRE(st.moved_roots.size() == moves_before);

    // Regression: a bare Animated interactive map element (e.g. tree/stump) under a normal
    // scene root (HideFlags == 0, outside EntityFactory) skinned while slot 1 is visible MUST
    // NEVER be detached into DontDestroyOnLoad or relocated into slot 2 on tab switch.
    auto [map_interactive_root_go, map_interactive_root_tr] = make_go("InteractiveElements1", 601, 30);
    auto [map_tree_go, map_tree_tr] = make_go("MapTree1", 601, 30, map_interactive_root_tr, 0x34);
    FakeObject* map_tree_anim = env.MakeObj(&st.cls_animated, "map_tree_1");
    st.field_go[map_tree_anim] = map_tree_go;
    st.field_anim[map_tree_anim] = anim2d_obj;
    st.field_look[map_tree_anim] = look_obj;
    {
        const std::uintptr_t tok = boot.EnterSlotContext(1u);
        boot.HandleApplyAnimatedSkins(map_tree_anim, direct_apply, nullptr);
        boot.LeaveContext(tok);
    }
    REQUIRE(st.direct_apply_calls == 2);
    REQUIRE(st.ddol_roots.size() == ddol_before + 1u);
    REQUIRE(st.moved_roots.size() == moves_before);

    // Switching visible tab to slot 2 performs zero scene relocations: AnimatedPool stays in
    // DontDestroyOnLoad (999, layer 0) and slot 1's map interactive elements stay in slot 1 (601, layer 30).
    boot.SetVisibleSlot(2u);
    REQUIRE(st.ddol_roots.size() == ddol_before + 1u);
    REQUIRE(st.moved_roots.size() == moves_before);
    REQUIRE(st.scenes[pool_root_go] == 999);
    REQUIRE(st.layers[pool_root_go] == 0);
    REQUIRE(st.layers[rider_go] == 0);
    REQUIRE(st.renderer_enabled[rider_rend] == true);
    REQUIRE(st.scenes[map_interactive_root_go] == 601);
    REQUIRE(st.layers[map_interactive_root_go] == 30);
    REQUIRE(st.layers[map_tree_go] == 30);

    // Regression: hidden slot 1 pulling a fresh pooled Animated from the shared DontDestroyOnLoad
    // pool must immediately tag its layer to slot 1 (30) and defer onto slot 1.
    auto [bg_pooled_go, bg_pooled_tr] = make_go("BgPooledTree", 999, 0, pool_root_tr, 0x34);
    FakeObject* bg_pooled_anim = env.MakeObj(&st.cls_animated, "bg_pooled_tree");
    st.field_go[bg_pooled_anim] = bg_pooled_go;
    st.field_anim[bg_pooled_anim] = anim2d_obj;
    st.field_look[bg_pooled_anim] = look_obj;
    {
        const std::uintptr_t tok = boot.EnterSlotContext(1u);
        boot.HandleApplyAnimatedSkins(bg_pooled_anim, direct_apply, nullptr);
        boot.LeaveContext(tok);
    }
    REQUIRE(st.direct_apply_calls == 2);
    REQUIRE(st.layers[bg_pooled_go] == 30);
    REQUIRE(boot.InspectContextSwitchProfile().skins_deferred == 1u);
    st.tr_to_root_tr[bg_pooled_tr] = map_interactive_root_tr;

    // Hidden world AnimatedEntity subclass under slot 1's EntityFactory root MUST still defer
    // and MUST NOT be relocated even if skinned while slot 2 is visible.
    auto [factory_root_go, factory_root_tr] = make_go("EntityFactoryRoot1", 601, 30);
    st.static_factory_root = factory_root_go;
    auto [world_go, world_tr] = make_go("WorldChar1", 601, 30, factory_root_tr);
    FakeObject* world_ent = env.MakeObj(&st.cls_world_entity, "world_ent");
    st.field_go[world_ent] = world_go;
    st.field_anim[world_ent] = anim2d_obj;
    st.field_look[world_ent] = look_obj;
    {
        const std::uintptr_t tok = boot.EnterSlotContext(1u);
        boot.HandleApplyAnimatedSkins(world_ent, direct_apply, nullptr);
        boot.LeaveContext(tok);
    }
    REQUIRE(st.direct_apply_calls == 2);
    REQUIRE(boot.InspectContextSwitchProfile().skins_deferred == 2u);
    REQUIRE(st.scenes[factory_root_go] == 601);

    // Regression: a pooled rider enqueued into hidden slot 1's pending_skins and then
    // reparented onto the DontDestroyOnLoad shared pool MUST NOT be dropped by DrainDeferredSkins.
    auto [late_rider_go, late_rider_tr] = make_go("LateRider", 601, 30);
    FakeObject* late_rend = env.MakeObj(&st.cls_renderer, "late_rend");
    st.renderer_owner_go[late_rend] = late_rider_go;
    st.renderer_enabled[late_rend] = false;
    st.child_renderers[late_rider_go] = {late_rend};
    FakeObject* late_rider = env.MakeObj(&st.cls_animated, "late_rider");
    st.field_go[late_rider] = late_rider_go;
    st.field_anim[late_rider] = anim2d_obj;
    st.field_look[late_rider] = look_obj;
    {
        const std::uintptr_t tok = boot.EnterSlotContext(1u);
        boot.HandleApplyAnimatedSkins(late_rider, direct_apply, nullptr);
        boot.LeaveContext(tok);
    }
    REQUIRE(boot.InspectContextSwitchProfile().skins_deferred == 3u);
    // Transform.SetParent moves late_rider onto a mount under DontDestroyOnLoad AnimatedPool,
    // leaving stale layer 30 and disabled renderer. DrainDeferredSkins must apply in visible slot 2!
    st.tr_to_root_tr[late_rider_tr] = pool_root_tr;
    auto drain_apply = [](void*, const void*) {
        ++s_st->drained_apply_calls;
        s_st->last_drain_slot = s_st->boot->ActiveContextSlot();
    };
    boot.DrainDeferredSkins(drain_apply);
    boot.DrainDeferredSkins(drain_apply);
    boot.DrainDeferredSkins(drain_apply);
    REQUIRE(st.drained_apply_calls == 3);
    REQUIRE(st.last_drain_slot == 2u);
    REQUIRE(st.layers[late_rider_go] == 0);
    REQUIRE(st.renderer_enabled[late_rend] == true);

    // Closing slots never touches or destroys the DontDestroyOnLoad pool root.
    REQUIRE(boot.DestroySecondaryCompositor(2u));
    REQUIRE(boot.DestroySecondaryCompositor(1u));
    REQUIRE(st.scenes[pool_root_go] == 999);
    REQUIRE(st.ddol_roots.size() == ddol_before + 1u);
    REQUIRE(st.moved_roots.size() == moves_before);
}

void TestSharedMapEnvironmentDeduplicatesSameMapTabSwitches() {
    FakeEnv env{};
    FakeEnv::active = &env;

    FakeObject* primary_link = env.MakeObj(&env.cls_other, "link_A");
    FakeObject* primary_bus = env.MakeObj(&env.cls_other, "bus_A");
    FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "comp_A");
    primary_comp->bus = primary_bus;
    primary_comp->is_running = 1u;

    FakeObject* primary_list = env.MakeObj(&env.cls_layer_list, "layers_A");
    env.static_zaap_link = primary_link;
    env.static_layers_list = primary_list;
    for (std::size_t i = 0u; i < 10u; ++i) {
        FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "layer_A");
        layer->layer_order = static_cast<std::int32_t>(i);
        layer->layer_name = env.MakeStr(L"L" + std::to_wstring(i));
        env.static_layers[i] = layer;
        primary_list->list_items.push_back(layer);
    }

    FakeObject* mr1 = env.MakeObj(&env.cls_other, "mr1");
    FakeObject* mr2 = env.MakeObj(&env.cls_other, "mr2");
    FakeObject* shared_tex = env.MakeObj(&env.cls_other, "shared_noise_tex");

    static int s_float_writes = 0;
    static int s_tex_writes = 0;
    static float s_last_float = 0.0f;
    s_float_writes = 0;
    s_tex_writes = 0;
    s_last_float = 0.0f;

    auto b = env.MakeBindings();
    b.shader_set_global_float_id = [](std::int32_t, float v, const void*) {
        ++s_float_writes;
        s_last_float = v;
    };
    b.shader_set_global_texture_id = [](std::int32_t, void*, const void*) {
        ++s_tex_writes;
    };

    const std::uintptr_t h_link1 = env.Pin(env.MakeObj(&env.cls_other, "l1"));
    const std::uintptr_t h_cam1 = env.Pin(env.MakeObj(&env.cls_other, "c1"));
    const std::uintptr_t h_ui1 = env.Pin(env.MakeObj(&env.cls_game_object, "u1"));
    const std::uintptr_t h_doc1 = env.Pin(env.MakeObj(&env.cls_other, "d1"));
    const std::uintptr_t h_link2 = env.Pin(env.MakeObj(&env.cls_other, "l2"));
    const std::uintptr_t h_cam2 = env.Pin(env.MakeObj(&env.cls_other, "c2"));
    const std::uintptr_t h_ui2 = env.Pin(env.MakeObj(&env.cls_game_object, "u2"));
    const std::uintptr_t h_doc2 = env.Pin(env.MakeObj(&env.cls_other, "d2"));

    {
        SecondaryCompositorBootstrap boot(b);
        boot.RegisterPrimaryCompositor(primary_comp);

        std::string err;
        env.next_secondary_bus = env.MakeObj(&env.cls_other, "bus_1");
        REQUIRE(boot.SpawnSecondaryCompositor(1u, {501, h_link1, h_cam1, h_ui1, h_doc1, 0, 0}, &err));
        env.next_secondary_bus = env.MakeObj(&env.cls_other, "bus_2");
        REQUIRE(boot.SpawnSecondaryCompositor(2u, {502, h_link2, h_cam2, h_ui2, h_doc2, 0, 0}, &err));
        boot.SetVisibleSlot(1u);

        struct EnvCtx {
            SecondaryCompositorBootstrap* boot = nullptr;
            void* tex = nullptr;
            float wind = 0.0f;
        };
        static EnvCtx* s_env = nullptr;
        EnvCtx ctx{&boot, shared_tex, 3.5f};
        s_env = &ctx;

        auto apply_env = [](void*, const void*) {
            s_env->boot->HandleShaderSetGlobalFloatId(
                10, s_env->wind,
                [](std::int32_t, float v, const void*) { ++s_float_writes; s_last_float = v; },
                nullptr);
            s_env->boot->HandleShaderSetGlobalTextureId(
                20, s_env->tex,
                [](std::int32_t, void*, const void*) { ++s_tex_writes; },
                nullptr);
        };

        // Slot 1 (visible) applies map A environment -> live GPU writes run once.
        {
            const auto t1 = boot.EnterSlotContext(1u);
            boot.HandleMapRendererApplyEnvironment(mr1, apply_env, nullptr);
            boot.LeaveContext(t1);
        }
        REQUIRE(s_float_writes == 1 && s_tex_writes == 1 && s_last_float == 3.5f);

        // Slot 2 (background) loads the exact same map A environment -> suppressed from live GPU.
        {
            const auto t2 = boot.EnterSlotContext(2u);
            boot.HandleMapRendererApplyEnvironment(mr2, apply_env, nullptr);
            boot.LeaveContext(t2);
        }
        REQUIRE(s_float_writes == 1 && s_tex_writes == 1);

        // Switching 1 -> 2 -> 1 on the same map skips shader replay completely!
        boot.SetVisibleSlot(2u);
        boot.SetVisibleSlot(1u);
        REQUIRE(s_float_writes == 1 && s_tex_writes == 1);
        REQUIRE(boot.InspectRenderArbiter().map_environment_replayed == 0u);
        REQUIRE(boot.InspectRenderArbiter().map_environment_shared_skips == 2u);

        // Slot 2 enters a different map (wind = 7.25f) -> switching to slot 2 replays!
        ctx.wind = 7.25f;
        {
            const auto t2 = boot.EnterSlotContext(2u);
            boot.HandleMapRendererApplyEnvironment(mr2, apply_env, nullptr);
            boot.LeaveContext(t2);
        }
        boot.SetVisibleSlot(2u);
        REQUIRE(s_float_writes == 2 && s_tex_writes == 2 && s_last_float == 7.25f);
        REQUIRE(boot.InspectRenderArbiter().map_environment_replayed == 1u);

        // Disabling shared map environment forces replay even on identical maps.
        boot.SetSharedMapEnvironmentEnabled(false);
        {
            const auto t1 = boot.EnterSlotContext(1u);
            boot.HandleMapRendererApplyEnvironment(mr1, apply_env, nullptr);
            boot.LeaveContext(t1);
        }
        boot.SetVisibleSlot(1u);
        REQUIRE(s_float_writes == 3 && s_tex_writes == 3);
        REQUIRE(boot.InspectRenderArbiter().map_environment_replayed == 2u);

        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(boot.DestroySecondaryCompositor(2u));
    }
    env.gc_handles.erase(h_link1); --env.live_handle_count;
    env.gc_handles.erase(h_cam1); --env.live_handle_count;
    env.gc_handles.erase(h_ui1); --env.live_handle_count;
    env.gc_handles.erase(h_doc1); --env.live_handle_count;
    env.gc_handles.erase(h_link2); --env.live_handle_count;
    env.gc_handles.erase(h_cam2); --env.live_handle_count;
    env.gc_handles.erase(h_ui2); --env.live_handle_count;
    env.gc_handles.erase(h_doc2); --env.live_handle_count;
    REQUIRE(env.live_handle_count == 0u);
}

}  // namespace

int main() {
    TestMapFeatureKeyBinding();
    TestMinimapWorldBinding();
    TestWorldCameraEntityPanelAndTitleIsolation();
    TestSequencerRegenTooltipAndCartographyIsolation();
    TestGlobalRenderArbitrationAndPostProcessVolumeSync();
    TestMapEnvironmentReplayFailureAndRecovery();
    TestTargetFrameRateArbitrationAcrossOverlappingMapLoads();
    TestAuthoritativeFpsOptionBlocksTransient30Fps();
    TestBackgroundMinimapDeferralSkinCoalesceDeferralAndLruO1();
    TestLiveAnimatedAssetRetentionAcrossMapCleanups();
    TestEntityLookCacheFallbackAndDeferredPopulationReplay();
    TestDirectStaticFieldFastPathAndIdleDeferredAssetPurge();
    TestWindowFocusBringToFrontRequestsTabSwitch();
    TestSharedUiAnimatedPoolRelocationAndReparentedSkinDrain();
    TestSharedMapEnvironmentDeduplicatesSameMapTabSwitches();
    std::cout << "adapters_secondary_compositor_world_assets PASSED (15 tests)\n";
    return 0;
}
