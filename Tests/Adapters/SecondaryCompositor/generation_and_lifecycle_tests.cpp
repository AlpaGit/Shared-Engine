#include "Tests/Adapters/SecondaryCompositor/TestHarness.h"

namespace {

using namespace single_window::tests::secondary_compositor;

void TestPrologueAnalysisAndRipRebasing() {
    // Standard non-RIP prologue: push rbx (40 53) ; sub rsp, 0x50 (48 83 ec 50)
    const std::uint8_t standard_bytes[16] = {
        0x40, 0x53, 0x48, 0x83, 0xEC, 0x50, 0x80, 0x3D,
        0x84, 0xF7, 0x92, 0x04, 0x00, 0x48, 0x8B, 0xD9
    };
    const auto std_plan = AnalyzeSafeX64Prologue(standard_bytes, sizeof(standard_bytes));
    REQUIRE(std_plan.stolen_bytes == 6u);
    REQUIRE(!std_plan.has_rip_cmp_imm8);

    // IL2CPP once-init prologue (Camera::get_main / SceneManager::GetActiveScene / Application::Quit):
    // sub rsp, 0x28 (48 83 ec 28) ; cmp byte ptr [rip + 0x01BF3BDD], 0 (80 3d dd 3b bf 01 00)
    const std::uint8_t rip_cmp_bytes[16] = {
        0x48, 0x83, 0xEC, 0x28, 0x80, 0x3D, 0xDD, 0x3B,
        0xBF, 0x01, 0x00, 0x75, 0x13, 0x48, 0x8D, 0x0D
    };
    const auto rip_plan = AnalyzeSafeX64Prologue(rip_cmp_bytes, sizeof(rip_cmp_bytes));
    REQUIRE(rip_plan.stolen_bytes == 11u);
    REQUIRE(rip_plan.has_rip_cmp_imm8);
    REQUIRE(rip_plan.rip_cmp_offset == 4u);
    REQUIRE(rip_plan.original_disp32 == 0x01BF3BDD);

    const std::uintptr_t src_addr = 0x00007FF810000000ULL;
    const std::uintptr_t dst_addr = 0x00007FF810010020ULL;
    std::array<std::uint8_t, 16> out{};
    REQUIRE(EmitRelocatedPrologue(rip_cmp_bytes, src_addr, rip_plan, out.data(), dst_addr));
    std::int32_t new_disp = 0;
    std::memcpy(&new_disp, out.data() + 6u, sizeof(new_disp));
    const std::uintptr_t old_target = src_addr + 4u + 7u + static_cast<std::uintptr_t>(rip_plan.original_disp32);
    const std::uintptr_t new_target = dst_addr + 4u + 7u + static_cast<std::uintptr_t>(new_disp);
    REQUIRE(old_target == new_target);

    // Overflow (> 2 GiB distance) must fail closed.
    const std::uintptr_t far_addr = 0x00007FFA50000000ULL;
    REQUIRE(!EmitRelocatedPrologue(rip_cmp_bytes, src_addr, rip_plan, out.data(), far_addr));

    // Tail-call thunk (GameObject::FindWithTag: 66 90 33 d2 e9 ...) must fail closed.
    const std::uint8_t thunk_bytes[16] = {
        0x66, 0x90, 0x33, 0xD2, 0xE9, 0x67, 0xFA, 0xFF,
        0xFF, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC
    };
    const auto thunk_plan = AnalyzeSafeX64Prologue(thunk_bytes, sizeof(thunk_bytes));
    REQUIRE(thunk_plan.stolen_bytes == 0u);

    // 8-bit register save (44 88 4c 24 20 44 89 44 24 18 ...) must succeed.
    const std::uint8_t mov8_bytes[16] = {
        0x44, 0x88, 0x4C, 0x24, 0x20, 0x44, 0x89, 0x44,
        0x24, 0x18, 0x41, 0x55, 0x41, 0x56, 0x48, 0x81
    };
    const auto mov8_plan = AnalyzeSafeX64Prologue(mov8_bytes, sizeof(mov8_bytes));
    REQUIRE(mov8_plan.stolen_bytes == 5u);

    // Frame-pointer LEA prologue (push rbp; push rbx; lea rbp, [rsp - 0x3C8]) must succeed.
    const std::uint8_t frame_lea_bytes[16] = {
        0x40, 0x55, 0x53, 0x48, 0x8D, 0xAC, 0x24, 0x38,
        0xFC, 0xFF, 0xFF, 0x48, 0x81, 0xEC, 0xC8, 0x04
    };
    const auto frame_lea_plan = AnalyzeSafeX64Prologue(frame_lea_bytes, sizeof(frame_lea_bytes));
    REQUIRE(frame_lea_plan.stolen_bytes == 11u);
    REQUIRE(!frame_lea_plan.has_rip_cmp_imm8);
    REQUIRE(EmitRelocatedPrologue(frame_lea_bytes, src_addr, frame_lea_plan, out.data(), dst_addr));
    REQUIRE(std::memcmp(out.data(), frame_lea_bytes, 11u) == 0);

    // RIP-relative LEA (lea rcx, [rip + disp32]) must still fail closed.
    const std::uint8_t rip_lea_bytes[16] = {
        0x48, 0x8D, 0x0D, 0x10, 0x20, 0x30, 0x00, 0x48,
        0x83, 0xEC, 0x28, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC
    };
    REQUIRE(AnalyzeSafeX64Prologue(rip_lea_bytes, sizeof(rip_lea_bytes)).stolen_bytes == 0u);

    // Invalid register-operand LEA (mod == 3) must fail closed.
    const std::uint8_t invalid_lea_bytes[16] = {
        0x48, 0x8D, 0xC0, 0x48, 0x83, 0xEC, 0x28, 0xCC,
        0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC
    };
    REQUIRE(AnalyzeSafeX64Prologue(invalid_lea_bytes, sizeof(invalid_lea_bytes)).stolen_bytes == 0u);
}

void TestAuctionCollectionSelection() {
    FakeEnv env{};
    FakeEnv::active = &env;
    auto bindings = env.MakeBindings();
    bindings.class_get_field_from_name = [](void* type, const char* name) -> void* {
        if (std::strcmp(name, "_items") != 0) return nullptr;
        if (type == &FakeEnv::active->cls_int32_list) return &FakeEnv::active->f_iso_action_lines;
        if (type == &FakeEnv::active->cls_pool_queue) return &FakeEnv::active->f_iso_pool_queue;
        return nullptr;
    };
    bindings.class_get_element_class = [](void* type) { return type; };
    {
        SecondaryCompositorBootstrap boot(bindings);
        REQUIRE(!boot.RegisterAuctionCollection(&env.cls_isolated_world, &env.cls_other));
        REQUIRE(boot.IsolatedStaticRefCount() == 0u);
        REQUIRE(boot.RegisterAuctionCollection(&env.cls_isolated_world, &env.cls_int32_list));
        REQUIRE(boot.IsolatedStaticRefCount() == 1u);
        REQUIRE(!boot.RegisterStaticIsolationRefField(&env.cls_isolated_world, &env.f_iso_action_lines,
                                                      nullptr, false, false, false));
    }
    bindings.class_get_element_class = [](void*) -> void* { return &FakeEnv::active->cls_int32_list; };
    SecondaryCompositorBootstrap ambiguous(bindings);
    REQUIRE(!ambiguous.RegisterAuctionCollection(&env.cls_isolated_world, &env.cls_int32_list));
    REQUIRE(ambiguous.IsolatedStaticRefCount() == 0u);
}

void TestSecondaryCompositorIsolationAndTeardown() {
    FakeEnv env{};
    FakeEnv::active = &env;

    FakeObject* primary_link = env.MakeObj(&env.cls_other, "link_A");
    FakeObject* secondary_link = env.MakeObj(&env.cls_other, "link_B");
    FakeObject* primary_bus = env.MakeObj(&env.cls_event_bus, "bus_A");
    FakeObject* secondary_bus = env.MakeObj(&env.cls_event_bus, "bus_B");
    FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "comp_A");
    primary_comp->bus = primary_bus;
    primary_comp->is_running = 1u;

    FakeObject* primary_cam = env.MakeObj(&env.cls_other, "cam_A");
    FakeObject* secondary_cam = env.MakeObj(&env.cls_other, "cam_B");
    FakeObject* primary_ui_go = env.MakeObj(&env.cls_game_object, "ui_go_A");
    env.primary_cam_ptr = primary_cam;
    env.primary_ui_go_ptr = primary_ui_go;
    FakeObject* secondary_ui_go = env.MakeObj(&env.cls_game_object, "ui_go_B");
    FakeObject* primary_root = env.MakeObj(&env.cls_other, "root_A");
    FakeObject* secondary_root = env.MakeObj(&env.cls_other, "root_B");
    FakeObject* primary_doc = env.MakeObj(&env.cls_other, "doc_A");
    primary_doc->root_element = primary_root;
    FakeObject* secondary_doc = env.MakeObj(&env.cls_other, "doc_B");
    secondary_doc->root_element = secondary_root;

    // Seed primary static singletons (ZaapLink, Options flags, UI tracker doc/root, 10 UI layers + list).
    env.static_zaap_link = primary_link;
    env.static_opt_flags = {{1u, 1u, 1u}};
    env.static_tracker_doc = primary_doc;
    env.static_tracker_root = primary_root;
    FakeObject* primary_list = env.MakeObj(&env.cls_layer_list, "layers_A");
    env.static_layers_list = primary_list;
    for (std::size_t i = 0u; i < 10u; ++i) {
        FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "layer_A");
        layer->layer_order = static_cast<std::int32_t>(i);
        layer->layer_name = env.MakeStr(L"Layer" + std::to_wstring(i));
        env.static_layers[i] = layer;
        primary_list->list_items.push_back(layer);
    }
    FakeObject* primary_map_root = env.MakeObj(&env.cls_game_object, "map_A");
    FakeObject* primary_entity_root = env.MakeObj(&env.cls_game_object, "entities_A");
    FakeObject* primary_pool_queue = env.MakeObj(&env.cls_pool_queue, "pool_q_A");
    FakeObject* primary_action_lines = env.MakeObj(&env.cls_int32_list, "lines_A");
    FakeObject* primary_registry = env.MakeObj(&env.cls_other, "reg_A");
    FakeObject* secondary_registry = env.MakeObj(&env.cls_other, "reg_B");
    primary_registry->bus = primary_bus;
    secondary_registry->bus = secondary_bus;
    primary_comp->registry = env.MakeObj(&env.cls_other, "services_A");
    env.static_iso_map_root = primary_map_root;
    env.static_iso_entity_root = primary_entity_root;
    env.static_iso_pool_queue = primary_pool_queue;
    env.static_iso_action_lines = primary_action_lines;
    env.static_iso_tile_bound = 2147483647;
    env.static_iso_actor_registry = primary_registry;
    env.active_scene = 1;

    const std::uintptr_t link_b_handle = env.Pin(secondary_link);
    const std::uintptr_t cam_b_handle = env.Pin(secondary_cam);
    const std::uintptr_t ui_go_b_handle = env.Pin(secondary_ui_go);
    const std::uintptr_t ui_doc_b_handle = env.Pin(secondary_doc);

    const std::size_t caller_handles_before = env.live_handle_count;
    REQUIRE(caller_handles_before == 4u);

    {
        SecondaryCompositorBootstrap boot(env.MakeBindings());
        REQUIRE(boot.IsResolved());
        REQUIRE(boot.RegisterStaticIsolationClass(&env.cls_isolated_world, true, &env.f_iso_action_lines) ==
                StaticIsolationClassStatus::FullySupported);
        REQUIRE(boot.RegisterStaticIsolationRefField(
            &env.cls_actor_conv_reg, &env.f_iso_actor_registry, nullptr, false, false, false));
        REQUIRE(boot.IsolatedStaticRefCount() == 5u);
        REQUIRE(boot.IsolatedStaticValCount() == 1u);
        env.observe_bootstrap = &boot;
        env.next_secondary_bus = secondary_bus;
        env.next_secondary_registry = env.MakeObj(&env.cls_other, "services_B");

        boot.RegisterPrimaryCompositor(primary_comp);
        REQUIRE(env.runtime_class_init_calls >= 2);
        // Simulate Account 1 mutating its own map tile bound after startup.
        env.static_iso_tile_bound = 512;

        SecondarySlotViewBinding binding{};
        binding.scene_handle = 42;
        binding.zaap_link_gchandle = link_b_handle;
        binding.camera_gchandle = cam_b_handle;
        binding.ui_object_gchandle = ui_go_b_handle;
        binding.ui_document_gchandle = ui_doc_b_handle;

        std::string err;
        boot.LeaveContext(1u);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        const auto handles_before_spawn = env.live_handle_count;
        for (auto* fault : {&env.fail_collection_ctor, &env.fail_collection_pin, &env.fail_layer_ctor}) {
            *fault = true;
            REQUIRE(!boot.SpawnSecondaryCompositor(1u, binding, &err));
            *fault = false;
            REQUIRE(boot.ActiveContextSlot() == 0u);
            REQUIRE(!boot.InspectSlot(1u).spawned);
            REQUIRE(boot.ContextSwitchCount() == 0u);
            REQUIRE(env.active_slot_during_activate == 0u);
            REQUIRE(env.static_zaap_link == primary_link);
            REQUIRE(env.static_iso_action_lines == primary_action_lines);
            REQUIRE(env.active_scene == 1);
            REQUIRE(env.live_handle_count == handles_before_spawn);
        }
        REQUIRE(boot.SpawnSecondaryCompositor(1u, binding, &err));
        REQUIRE(boot.ActiveContextSlot() == 0u);
        REQUIRE(boot.ContextSwitchCount() == 2u);
        const auto elapsed = boot.ContextSwitchWallNs();
        boot.LeaveContext(0u);
        REQUIRE(boot.ContextSwitchCount() == 2u && boot.ContextSwitchWallNs() == elapsed);
        REQUIRE(env.active_slot_during_activate == 1u);
        REQUIRE(env.zaap_link_during_activate == secondary_link);

        // Primary statics must be fully restored after SpawnSecondaryCompositor returns.
        REQUIRE(env.static_zaap_link == primary_link);
        REQUIRE(env.static_opt_flags[0] == 1u && env.static_opt_flags[1] == 1u && env.static_opt_flags[2] == 1u);
        REQUIRE(env.static_tracker_doc == primary_doc);
        REQUIRE(env.static_tracker_root == primary_root);
        REQUIRE(env.static_layers_list == primary_list);

        const auto snap = boot.InspectSlot(1u);
        REQUIRE(snap.spawned);
        REQUIRE(snap.bus_bound);
        REQUIRE(snap.layers_cloned);
        REQUIRE(snap.event_bus_instance == secondary_bus);
        REQUIRE(!snap.compositor_running);

        // PollSecondaryCompositorRunning stays false until isRunning == true.
        void* polled_comp = nullptr;
        REQUIRE(!boot.PollSecondaryCompositorRunning(1u, &polled_comp));
        REQUIRE(polled_comp == nullptr);

        // LauncherService bound to secondary_bus must enter slot 1 context cleanly.
        FakeObject* launcher_svc_b = env.MakeObj(&env.cls_launcher_service, "launcher_B");
        launcher_svc_b->launcher_bus = secondary_bus;

        FakeObject* ui_tag_str = env.MakeStr(L"UIDocument");
        FakeObject* other_tag_str = env.MakeStr(L"MainCamera");
        FakeObject* pool_go = env.MakeObj(&env.cls_game_object, "pool_B");

        auto fb_cam = [](const void*) -> void* {
            ++FakeEnv::active->fallback_camera_calls;
            return FakeEnv::active->primary_cam_ptr;
        };
        auto fb_find = [](void*, const void*) -> void* {
            ++FakeEnv::active->fallback_find_tag_calls;
            return FakeEnv::active->primary_ui_go_ptr;
        };
        auto fb_scene = [](const void*) -> std::int32_t {
            ++FakeEnv::active->fallback_active_scene_calls;
            return 1;
        };
        auto fb_ddol = [](void* o, const void*) {
            ++FakeEnv::active->fallback_ddol_calls;
            if (o) static_cast<FakeObject*>(o)->ddol_called = true;
        };
        auto fb_loc = [](const void*) { ++FakeEnv::active->fallback_loc_init_calls; };
        auto fb_dc_load = [](SecondaryUniTaskReturn* r, const void*) -> SecondaryUniTaskReturn* {
            ++FakeEnv::active->fallback_dc_load_calls;
            if (r) { r->source = reinterpret_cast<void*>(0x1234); r->token = 7; }
            return r;
        };
        auto fb_dc_phase = [](std::int32_t, const void*) { ++FakeEnv::active->fallback_dc_phase_calls; };
        auto fb_conn = [](SecondaryUniTaskReturn* r, const void*) -> SecondaryUniTaskReturn* {
            ++FakeEnv::active->fallback_launcher_connect_calls;
            if (r) { r->source = reinterpret_cast<void*>(0x5678); r->token = 9; }
            return r;
        };
        auto fb_disc = [](const void*) { ++FakeEnv::active->fallback_launcher_disconnect_calls; };
        auto fb_quit = [](const void*) { ++FakeEnv::active->fallback_app_quit_calls; };

        // Primary context must pass through untouched.
        REQUIRE(boot.ResolveContextCamera(fb_cam, nullptr) == primary_cam);
        REQUIRE(boot.ResolveFindGameObjectWithTag(ui_tag_str, fb_find, nullptr) == primary_ui_go);
        REQUIRE(boot.ResolveActiveScene(fb_scene, nullptr) == 1);
        boot.HandleLocalizedInit(fb_loc, nullptr);
        SecondaryUniTaskReturn ret_a{};
        boot.HandleDataCenterLoadData(&ret_a, fb_dc_load, nullptr);
        REQUIRE(ret_a.token == 7);
        boot.HandleDataCenterLoadPhase(1, fb_dc_phase, nullptr);
        boot.HandleLauncherConnect(&ret_a, fb_conn, nullptr);
        REQUIRE(ret_a.token == 9);
        boot.HandleLauncherDisconnect(fb_disc, nullptr);
        boot.HandleApplicationQuit(fb_quit, nullptr);
        REQUIRE(env.fallback_camera_calls == 1);
        REQUIRE(env.fallback_find_tag_calls == 1);
        REQUIRE(env.fallback_active_scene_calls == 1);
        REQUIRE(env.fallback_loc_init_calls == 1);
        REQUIRE(env.fallback_dc_load_calls == 1);
        REQUIRE(env.fallback_dc_phase_calls == 1);
        REQUIRE(env.fallback_launcher_connect_calls == 1);
        REQUIRE(env.fallback_launcher_disconnect_calls == 1);
        REQUIRE(env.fallback_app_quit_calls == 1);

        // Enter slot 1 via secondary_bus and verify ALL isolation guarantees.
        const auto t1 = boot.EnterBusContext(secondary_bus);
        REQUIRE(boot.ActiveContextSlot() == 1u);
        REQUIRE(env.static_zaap_link == secondary_link);
        REQUIRE(env.static_opt_flags[0] == 0u && env.static_opt_flags[1] == 0u && env.static_opt_flags[2] == 0u);
        REQUIRE(env.static_tracker_doc == secondary_doc);
        REQUIRE(env.static_tracker_root == secondary_root);
        REQUIRE(env.static_layers_list != primary_list);
        for (std::size_t i = 0u; i < 10u; ++i) {
            REQUIRE(env.static_layers[i] != nullptr);
            REQUIRE(env.static_layers[i] != primary_list->list_items[i]);
        }

        // Mutate secondary options flags and generic static-isolated refs/vals inside slot 1;
        // primary map/entity roots, tile bounds, ActionBar lines, actor registry, and logical active scene stay isolated.
        // Native SetActiveScene is deferred lazily until root GameObject creation.
        REQUIRE(env.active_scene == 1);
        REQUIRE(boot.ResolveActiveScene(fb_scene, nullptr) == 42);
        boot.HandleCreateGameObject(nullptr, nullptr, [](void*, void*, const void*) {
            REQUIRE(FakeEnv::active->active_scene == 42);
        }, nullptr);
        REQUIRE(env.active_scene == 42);
        REQUIRE(env.static_iso_map_root == nullptr);
        REQUIRE(env.static_iso_entity_root == nullptr);
        REQUIRE(env.static_iso_pool_queue != nullptr);
        REQUIRE(env.static_iso_pool_queue != primary_pool_queue);
        REQUIRE(env.static_iso_action_lines != nullptr);
        REQUIRE(env.static_iso_action_lines != primary_action_lines);
        {
            const auto* sec_lines = static_cast<const FakeObject*>(env.static_iso_action_lines);
            REQUIRE(sec_lines->int_items.size() == 12u);
            REQUIRE(sec_lines->int_items.front() == 1 && sec_lines->int_items.back() == 12);
        }
        // Secondary slot receives .cctor primitive default (INT32_MAX), not Account 1's mutated 512!
        REQUIRE(env.static_iso_tile_bound == 2147483647);
        // A compositor dictionary and the provider passed by the client are different objects.
        REQUIRE(env.static_iso_actor_registry == nullptr);
        boot.HandleActorConverterRegisterRegistry(secondary_registry, [](void* provider, const void*) {
            REQUIRE(FakeEnv::active->observe_bootstrap->ActiveContextSlot() == 1u);
            FakeEnv::active->static_iso_actor_registry = provider;
        }, nullptr);
        REQUIRE(env.static_iso_actor_registry == secondary_registry);
        FakeObject* secondary_map_root = env.MakeObj(&env.cls_game_object, "map_B");
        env.static_iso_map_root = secondary_map_root;
        env.static_iso_tile_bound = 777;
        env.static_opt_flags[0] = 1u;
        env.static_opt_flags[1] = 1u;

        // Unity presentation & DataCenter & Launcher guards inside slot 1.
        REQUIRE(boot.ResolveContextCamera(fb_cam, nullptr) == secondary_cam);
        REQUIRE(boot.ResolveFindGameObjectWithTag(ui_tag_str, fb_find, nullptr) == secondary_ui_go);
        REQUIRE(boot.ResolveFindGameObjectWithTag(other_tag_str, fb_find, nullptr) == primary_ui_go);
        REQUIRE(env.fallback_find_tag_calls == 2);
        REQUIRE(boot.ResolveActiveScene(fb_scene, nullptr) == 42);
        boot.HandleDontDestroyOnLoad(pool_go, fb_ddol, nullptr);
        REQUIRE(pool_go->moved_to_scene == 42);
        REQUIRE(!pool_go->ddol_called);

        boot.HandleLocalizedInit(fb_loc, nullptr);
        SecondaryUniTaskReturn ret_b{reinterpret_cast<void*>(0xDEAD), 5};
        boot.HandleDataCenterLoadData(&ret_b, fb_dc_load, nullptr);
        REQUIRE(ret_b.source == nullptr && ret_b.token == 0);
        boot.HandleDataCenterLoadPhase(2, fb_dc_phase, nullptr);
        ret_b = {reinterpret_cast<void*>(0xBEEF), 6};
        boot.HandleLauncherConnect(&ret_b, fb_conn, nullptr);
        REQUIRE(ret_b.source == nullptr && ret_b.token == 0);
        boot.HandleLauncherDisconnect(fb_disc, nullptr);

        // Nested re-entry to slot 0 and back to slot 1 must preserve both contexts without eager SetActiveScene.
        const auto t_nested_0 = boot.EnterCompositorContext(primary_comp);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        REQUIRE(boot.ResolveActiveScene(fb_scene, nullptr) == 1);
        REQUIRE(env.static_iso_map_root == primary_map_root);
        REQUIRE(env.static_iso_entity_root == primary_entity_root);
        REQUIRE(env.static_iso_pool_queue == primary_pool_queue);
        REQUIRE(env.static_iso_action_lines == primary_action_lines);
        REQUIRE(env.static_iso_tile_bound == 512);
        REQUIRE(env.static_iso_actor_registry == primary_registry);
        auto* population = env.MakeObj(&env.cls_other, "population_B");
        population->registry = secondary_registry;
        boot.HandleEntityPopulate(population, nullptr, [](void* service, void*, const void*) {
            auto& current = *FakeEnv::active;
            REQUIRE(current.observe_bootstrap->ActiveContextSlot() == 1u);
            REQUIRE(current.observe_bootstrap->ResolveActiveScene(nullptr, nullptr) == 42);
            REQUIRE(current.static_iso_actor_registry == static_cast<FakeObject*>(service)->registry);
        }, nullptr);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        REQUIRE(env.static_iso_actor_registry == primary_registry);
        REQUIRE(env.static_zaap_link == primary_link);
        REQUIRE(env.static_opt_flags[2] == 1u);
        boot.LeaveContext(t_nested_0);
        REQUIRE(boot.ActiveContextSlot() == 1u);
        REQUIRE(boot.InspectPopulation(1).resolved == 1);
        for (int cycle = 0; cycle < 20; ++cycle) {
            population->registry = primary_registry;
            boot.HandleEntityPopulate(population, nullptr, [](void*, void*, const void*) {
                REQUIRE(FakeEnv::active->observe_bootstrap->ActiveContextSlot() == 0u);
                REQUIRE(FakeEnv::active->observe_bootstrap->ResolveActiveScene(nullptr, nullptr) == 1);
            }, nullptr);
            REQUIRE(boot.ActiveContextSlot() == 1u);
            population->registry = secondary_registry;
            boot.HandleActorConverterInit(population, [](void* service, const void*) {
                REQUIRE(FakeEnv::active->static_iso_actor_registry == static_cast<FakeObject*>(service)->registry);
            }, nullptr);
        }
        REQUIRE(boot.InspectPopulation(0).resolved == 20);
        population->registry = nullptr;
        boot.HandleEntityPopulate(population, nullptr, [](void*, void*, const void*) {
            REQUIRE(FakeEnv::active->observe_bootstrap->ActiveContextSlot() == 1u);
        }, nullptr);
        REQUIRE(boot.InspectPopulation(1).unresolved == 1);
        REQUIRE(boot.ResolveActiveScene(fb_scene, nullptr) == 42);
        REQUIRE(env.static_iso_map_root == secondary_map_root);
        REQUIRE(env.static_iso_pool_queue != primary_pool_queue);
        REQUIRE(env.static_iso_action_lines != primary_action_lines);
        REQUIRE(env.static_iso_tile_bound == 777);
        REQUIRE(env.static_iso_actor_registry == secondary_registry);
        REQUIRE(env.static_zaap_link == secondary_link);
        REQUIRE(env.static_opt_flags[0] == 1u && env.static_opt_flags[1] == 1u && env.static_opt_flags[2] == 0u);

        // Secondary Application.Quit must NEVER terminate primary process.
        boot.HandleApplicationQuit(fb_quit, nullptr);
        REQUIRE(env.fallback_app_quit_calls == 1);
        REQUIRE(boot.InspectSlot(1u).quit_intercepted);

        boot.LeaveContext(t1);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        REQUIRE(env.static_zaap_link == primary_link);
        REQUIRE(env.static_opt_flags[0] == 1u && env.static_opt_flags[1] == 1u && env.static_opt_flags[2] == 1u);
        REQUIRE(env.static_layers_list == primary_list);

        // Quit-intercepted slot must NOT be reported as running even if isRunning toggles.
        static_cast<FakeObject*>(snap.compositor_instance)->is_running = 1u;
        REQUIRE(!boot.PollSecondaryCompositorRunning(1u, &polled_comp));

        // Regression: out-of-context Addressables UI view attachment via AddView must enter
        // slot 1 context and remap Account 1's Layer to Account 2's cloned Layer.
        FakeObject* ui_layers_b = env.MakeObj(&env.cls_other, "ui_layers_B");
        ui_layers_b->launcher_bus = secondary_bus;
        FakeObject* fake_view_b = env.MakeObj(&env.cls_other, "view_B");
        void* primary_layer_3 = primary_list->list_items[3];
        static void* s_received_layer = nullptr;
        static std::size_t s_slot_in_add_view = 0u;
        static SecondaryCompositorBootstrap* s_boot_for_cb = nullptr;
        s_received_layer = nullptr;
        s_slot_in_add_view = 0u;
        s_boot_for_cb = &boot;
        auto fb_add_view = [](void*, void* layer, void*, const void*) {
            s_received_layer = layer;
            s_slot_in_add_view = s_boot_for_cb->ActiveContextSlot();
        };
        REQUIRE(boot.ActiveContextSlot() == 0u);
        boot.HandleUiLayersAddView(ui_layers_b, primary_layer_3, fake_view_b, fb_add_view, nullptr);
        REQUIRE(s_slot_in_add_view == 1u);
        REQUIRE(s_received_layer != nullptr);
        REQUIRE(s_received_layer != primary_layer_3);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        // Regression: view-hub default-layer lookup enters slot 1 and remaps primary Layer.
        FakeObject* hub_a = env.MakeObj(&env.cls_view_hub, "hub_A");
        hub_a->launcher_bus = primary_bus;
        FakeObject* hub_b = env.MakeObj(&env.cls_view_hub, "hub_B");
        hub_b->launcher_bus = secondary_bus;
        static std::size_t s_slot_in_default_layer = 0u;
        static void* s_default_layer_return = nullptr;
        s_slot_in_default_layer = 0u;
        s_default_layer_return = primary_layer_3;
        auto fb_default_layer = [](void*, const void*) -> void* {
            s_slot_in_default_layer = s_boot_for_cb->ActiveContextSlot();
            return s_default_layer_return;
        };
        void* default_layer_res_b = boot.HandleViewHubDefaultLayer(hub_b, fb_default_layer, nullptr);
        REQUIRE(s_slot_in_default_layer == 1u);
        REQUIRE(default_layer_res_b != nullptr);
        REQUIRE(default_layer_res_b != primary_layer_3);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        // Regression: DelegateList<T>.Add unwraps AddressableUtility wrapper -> view loader,
        // remaps its layer field in-place, and records (slot, generation) ownership.
        void* primary_layer_2 = primary_list->list_items[2];
        FakeObject* loader_b = env.MakeObj(&env.cls_view_loader, "loader_B");
        loader_b->view_loader_hub = hub_b;
        loader_b->view_loader_layer = primary_layer_2;
        FakeObject* inner_act_b = env.MakeObj(&env.cls_delegate, "act_loader_B");
        inner_act_b->delegate_target = loader_b;
        FakeObject* addr_wrap_b = env.MakeObj(&env.cls_addr_wrapper, "addr_wrap_B");
        addr_wrap_b->completion_cb = inner_act_b;
        FakeObject* outer_act_b = env.MakeObj(&env.cls_delegate, "act_outer_B");
        outer_act_b->delegate_target = addr_wrap_b;

        FakeObject* dl = env.MakeObj(&env.cls_delegate_list, "dl");
        static void* s_layer_seen_in_add = nullptr;
        s_layer_seen_in_add = nullptr;
        auto fb_dl_add = [](void*, void* action, const void*) {
            auto* wrap = static_cast<FakeObject*>(static_cast<FakeObject*>(action)->delegate_target);
            auto* inner = static_cast<FakeObject*>(wrap->completion_cb);
            auto* loader = static_cast<FakeObject*>(inner->delegate_target);
            s_layer_seen_in_add = loader->view_loader_layer;
        };
        boot.HandleDelegateListAdd(dl, outer_act_b, fb_dl_add, nullptr);
        REQUIRE(s_layer_seen_in_add != nullptr);
        REQUIRE(s_layer_seen_in_add != primary_layer_2);
        REQUIRE(loader_b->view_loader_layer == s_layer_seen_in_add);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        // Regression: Homogeneous AsyncOperationBase<T>.InvokeCompletionEvent executes deferred
        // completion inside slot 1 and remaps any stale primary Layer reference in-place.
        loader_b->view_loader_layer = primary_layer_2;
        FakeObject* node_b = env.MakeObj(&env.cls_linked_node, "node_B");
        node_b->ll_item = outer_act_b;
        node_b->ll_next = node_b;
        FakeObject* ll = env.MakeObj(&env.cls_linked_list, "ll");
        ll->ll_head = node_b;
        ll->ll_count = 1;
        dl->delegate_list_callbacks = ll;

        std::int32_t handle_payload = 77;
        FakeObject* boxed_handle = env.MakeObj(&env.cls_boxed_handle, "boxed_handle");
        boxed_handle->async_handle_obj = &handle_payload;
        FakeObject* async_op = env.MakeObj(&env.cls_async_op, "async_op");
        async_op->async_completed_list = dl;
        async_op->async_handle_obj = boxed_handle;

        static std::size_t s_slot_in_invoke = 99u;
        static int s_invoke_fallback_calls = 0;
        s_slot_in_invoke = 99u;
        s_invoke_fallback_calls = 0;
        auto fb_invoke = [](void*, const void*) {
            ++s_invoke_fallback_calls;
            s_slot_in_invoke = s_boot_for_cb->ActiveContextSlot();
        };
        boot.HandleAsyncOpInvokeCompletionEvent(async_op, fb_invoke, nullptr);
        REQUIRE(s_slot_in_invoke == 1u);
        REQUIRE(s_invoke_fallback_calls == 1);
        REQUIRE(loader_b->view_loader_layer != nullptr);
        REQUIRE(loader_b->view_loader_layer != primary_layer_2);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        // Regression: Mixed primary (slot 0) + secondary (slot 1) UI callbacks on the SAME
        // AsyncOperationBase<T> must execute EACH callback inside its own owner context,
        // delegate list teardown to Unity's DelegateList<T>.Clear(), and still run fallback
        // to complete internal TaskCompletionSource / m_InDeferredComplete cleanup.
        FakeObject* loader_a = env.MakeObj(&env.cls_view_loader, "loader_A");
        loader_a->view_loader_hub = hub_a;
        loader_a->view_loader_layer = primary_layer_2;
        FakeObject* inner_act_a = env.MakeObj(&env.cls_delegate, "act_loader_A");
        inner_act_a->delegate_target = loader_a;
        FakeObject* addr_wrap_a = env.MakeObj(&env.cls_addr_wrapper, "addr_wrap_A");
        addr_wrap_a->completion_cb = inner_act_a;
        FakeObject* outer_act_a = env.MakeObj(&env.cls_delegate, "act_outer_A");
        outer_act_a->delegate_target = addr_wrap_a;

        std::size_t slot_seen_by_a = 99u;
        std::size_t slot_seen_by_b = 99u;
        outer_act_a->custom_invoke = [&](void* res, void**) {
            REQUIRE(res == &handle_payload);
            slot_seen_by_a = boot.ActiveContextSlot();
        };
        outer_act_b->custom_invoke = [&](void* res, void**) {
            REQUIRE(res == &handle_payload);
            slot_seen_by_b = boot.ActiveContextSlot();
        };

        loader_b->view_loader_layer = primary_layer_2;
        FakeObject* node_a = env.MakeObj(&env.cls_linked_node, "node_A");
        node_a->ll_item = outer_act_a;
        node_a->ll_next = node_b;
        node_b->ll_next = node_a;
        ll->ll_head = node_a;
        ll->ll_count = 2;

        s_invoke_fallback_calls = 0;
        const int clears_before = env.dl_clear_calls;
        boot.HandleAsyncOpInvokeCompletionEvent(async_op, fb_invoke, nullptr);
        REQUIRE(s_invoke_fallback_calls == 1);  // Unity finishes TaskCompletionSource + m_InDeferredComplete.
        REQUIRE(env.dl_clear_calls == clears_before + 1);
        REQUIRE(ll->ll_count == 0 && ll->ll_head == nullptr);
        REQUIRE(slot_seen_by_a == 0u);
        REQUIRE(slot_seen_by_b == 1u);
        REQUIRE(loader_a->view_loader_layer == primary_layer_2);
        REQUIRE(loader_b->view_loader_layer != primary_layer_2);
        REQUIRE(boot.InspectAsyncCallbacks().split_invokes == 1u);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        boot.HandleDelegateListClear(dl, [](void*, const void*) {}, nullptr);

        // Destroy slot 1 cleanly and verify idempotency.
        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(boot.InspectPopulation(1).resolved == 0);
        REQUIRE(boot.InspectPopulation(1).unresolved == 0);
        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(!boot.InspectSlot(1u).spawned);

        // The technical compositor cannot consume one of the eight playable slots.
        REQUIRE(boot.SpawnSecondaryCompositor(8u, binding, &err));
        REQUIRE(boot.InspectSlot(8u).spawned);
        REQUIRE(!boot.SpawnSecondaryCompositor(9u, binding, &err));
        REQUIRE(boot.DestroySecondaryCompositor(8u));

        // Re-spawn slot 1 without quit interception and verify PollSecondaryCompositorRunning succeeds.
        REQUIRE(boot.SpawnSecondaryCompositor(1u, binding, &err));
        const auto snap2 = boot.InspectSlot(1u);
        REQUIRE(snap2.spawned && snap2.bus_bound);
        static_cast<FakeObject*>(snap2.compositor_instance)->is_running = 1u;
        REQUIRE(boot.PollSecondaryCompositorRunning(1u, &polled_comp));
        REQUIRE(polled_comp == snap2.compositor_instance);

        // If secondary link handle becomes null, entering slot 1 must STILL clear s_zaapLink (no fallback to Account 1).
        env.gc_handles[link_b_handle] = nullptr;
        const auto t_null = boot.EnterBusContext(secondary_bus);
        REQUIRE(boot.ActiveContextSlot() == 1u);
        REQUIRE(env.static_zaap_link == nullptr);
        // Destroy while active in slot 1 must cleanly restore primary context (slot 0)!
        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(boot.ActiveContextSlot() == 0u);
        REQUIRE(env.static_zaap_link == primary_link);
        boot.LeaveContext(t_null);
    }

    // All internal 64-bit GC handles allocated by SecondaryCompositorBootstrap must be freed on destruction.
    REQUIRE(env.live_handle_count == caller_handles_before);

    // Regression: C# Release async state machines are unboxed value types (structs) whose
    // IL2CPP FieldInfo offset includes the 16-byte Il2CppObject header (e.g. +0x30 -> +0x20).
    {
        REQUIRE(SecondaryCompositorBootstrap::ComputeStateMachineThisOffset(0x30u, true) == 0x20u);
        REQUIRE(SecondaryCompositorBootstrap::ComputeStateMachineThisOffset(0x28u, true) == 0x18u);
        REQUIRE(SecondaryCompositorBootstrap::ComputeStateMachineThisOffset(0x30u, false) == 0x30u);

        struct alignas(8) FakeUnboxedStateMachine {
            std::int32_t state = 0;
            std::int32_t pad = 0;
            void* builder[3]{};
            void* this_ptr = nullptr;
        };
        static_assert(offsetof(FakeUnboxedStateMachine, this_ptr) == 0x20u);

        FakeUnboxedStateMachine sm{};
        sm.this_ptr = primary_comp;
        SecondaryCompositorBootstrap boot_check(env.MakeBindings());
        const std::size_t unboxed_off =
            SecondaryCompositorBootstrap::ComputeStateMachineThisOffset(0x30u, true);
        REQUIRE(boot_check.ReadStateMachineThis(&sm, nullptr, true, unboxed_off) == primary_comp);
    }
}

struct FakeRefArray {
    std::array<void*, 4> header{};
    std::array<void*, 4> elems{};
    std::uint32_t length = 0u;
};

struct StateEnv {
    static inline StateEnv* cur = nullptr;
    FakeEnv base{};

    int cls_obj = 200;
    int cls_vt = 201;
    int cls_delegate = 202;
    int cls_action = 203;
    int cls_color_vt = 204;
    int cls_big_mut_vt = 205;
    int cls_immut_ref = 206;
    int cls_mut_ref = 207;
    int cls_bus_iface = 208;
    int cls_arr_empty = 209;
    int cls_arr_lists = 210;
    int cls_no_mutable = 211;
    int cls_supported_ro = 212;
    int cls_unsup_mut_ro = 213;
    int cls_unsup_big_vt = 214;
    int cls_string = 215;

    int f_immut_inst_str = 300;
    int f_immut_inst_self = 301;
    int f_mut_inst = 302;
    int f_static_action = 303;
    int f_static_color = 304;
    int f_static_immut_ref = 305;
    int f_static_arr_empty = 306;
    int f_static_arr_lists = 307;
    int f_static_bus_iface = 308;
    int f_static_mut_before_bad = 309;
    int f_static_bad_ro_mut = 310;
    int f_static_bad_big_vt = 311;

    int m_bus_ctor = 400;

    void* st_arr_empty = nullptr;
    void* st_arr_lists = nullptr;
    void* st_bus_iface = nullptr;
    std::vector<std::unique_ptr<FakeRefArray>> arrays{};
};

void TestThreeStateStaticIsolationAndArrays() {
    StateEnv se{};
    StateEnv::cur = &se;
    FakeEnv::active = &se.base;

    auto b = se.base.MakeBindings();
    b.system_object_class = &se.cls_obj;
    b.system_value_type_class = &se.cls_vt;
    b.system_delegate_class = &se.cls_delegate;
    b.array_header_bytes = offsetof(FakeRefArray, elems);
    b.class_get_parent = [](void* k) -> void* {
        auto* s = StateEnv::cur;
        if (k == &s->cls_obj || k == &s->cls_bus_iface) return nullptr;
        if (k == &s->cls_color_vt || k == &s->cls_big_mut_vt || k == &s->base.cls_int32_val) return &s->cls_vt;
        if (k == &s->cls_action) return &s->cls_delegate;
        return &s->cls_obj;
    };
    b.class_get_flags = [](void* k) -> int {
        auto* s = StateEnv::cur;
        return k == &s->cls_bus_iface ? 0x20 : 0;  // interface flag
    };
    b.class_get_rank = [](void* k) -> int {
        auto* s = StateEnv::cur;
        if (k == &s->cls_arr_empty || k == &s->cls_arr_lists) return 1;
        return 0;
    };
    b.class_get_element_class = [](void* k) -> void* {
        auto* s = StateEnv::cur;
        if (k == &s->cls_arr_empty) return &s->base.cls_game_object;
        if (k == &s->cls_arr_lists) return &s->base.cls_int32_list;
        return nullptr;
    };
    b.class_is_assignable_from = [](void* dst, void* src) -> bool {
        auto* s = StateEnv::cur;
        if (dst == &s->cls_delegate && src == &s->cls_action) return true;
        if (dst == &s->cls_bus_iface && src == &s->base.cls_event_bus) return true;
        return dst == src;
    };
    b.class_is_valuetype = [](void* k) -> bool {
        auto* s = StateEnv::cur;
        return k == &s->base.cls_int32_val || k == &s->cls_color_vt || k == &s->cls_big_mut_vt;
    };
    b.class_value_size = [](void* k, std::uint32_t* align) -> std::int32_t {
        auto* s = StateEnv::cur;
        if (align) *align = 4u;
        if (k == &s->base.cls_int32_val) return 4;
        if (k == &s->cls_color_vt || k == &s->cls_big_mut_vt) return 16;
        return 0;
    };
    b.class_get_namespace = [](void* k) -> const char* {
        auto* s = StateEnv::cur;
        if (k == &s->cls_string || k == &s->cls_action || k == &s->cls_delegate) return "System";
        return "";
    };
    b.class_get_name = [](void* k) -> const char* {
        auto* s = StateEnv::cur;
        if (k == &s->cls_string) return "String";
        if (k == &s->base.cls_pool_queue) return "Queue`1";
        if (k == &s->base.cls_int32_list) return "List`1";
        if (k == &s->cls_arr_empty) return "UIActionBar[]";
        if (k == &s->cls_arr_lists) return "List`1[]";
        return "Custom";
    };
    b.class_get_method_from_name = [](void* k, const char* name, int argc) -> const void* {
        auto* s = StateEnv::cur;
        if (k == &s->base.cls_event_bus && std::strcmp(name, ".ctor") == 0 && argc == 0) return &s->m_bus_ctor;
        if (k == &s->base.cls_int32_list && std::strcmp(name, ".ctor") == 0 && argc == 0) return &s->base.m_int_list_ctor;
        if (k == &s->base.cls_pool_queue && std::strcmp(name, ".ctor") == 0 && argc == 0) return &s->base.m_queue_ctor;
        if (k == &s->base.cls_layer_list && std::strcmp(name, ".ctor") == 0 && argc == 0) return &s->base.m_list_ctor;
        if (k == &s->base.cls_layer_list && std::strcmp(name, "Add") == 0 && argc == 1) return &s->base.m_list_add;
        return nullptr;
    };
    b.class_get_fields = [](void* k, void** iter) -> void* {
        auto* s = StateEnv::cur;
        std::vector<void*> fs;
        if (k == &s->cls_no_mutable) fs = {&s->f_static_action, &s->f_static_color, &s->f_static_immut_ref};
        else if (k == &s->cls_immut_ref) fs = {&s->f_immut_inst_str, &s->f_immut_inst_self};
        else if (k == &s->cls_mut_ref) fs = {&s->f_mut_inst};
        else if (k == &s->cls_supported_ro) fs = {&s->f_static_arr_empty, &s->f_static_arr_lists};
        else if (k == &s->cls_unsup_mut_ro) fs = {&s->f_static_mut_before_bad, &s->f_static_bad_ro_mut};
        else if (k == &s->cls_unsup_big_vt) fs = {&s->f_static_mut_before_bad, &s->f_static_bad_big_vt};
        else if (k == &s->base.cls_isolated_world) fs = {&s->base.f_iso_pool_queue};
        std::uintptr_t idx = reinterpret_cast<std::uintptr_t>(*iter);
        if (idx >= fs.size()) return nullptr;
        *iter = reinterpret_cast<void*>(idx + 1u);
        return fs[idx];
    };
    b.field_get_name = [](void* f) -> const char* {
        auto* s = StateEnv::cur;
        if (f == &s->f_static_mut_before_bad) return "s_session_field";
        if (f == &s->f_static_bad_ro_mut) return "s_shareable_cache";
        return "other";
    };
    b.field_get_flags = [](void* f) -> int {
        auto* s = StateEnv::cur;
        if (f == &s->f_immut_inst_str || f == &s->f_immut_inst_self) return 0x0020;  // instance initonly
        if (f == &s->f_mut_inst) return 0x0000;                                      // instance mutable
        if (f == &s->f_static_mut_before_bad || f == &s->f_static_bad_big_vt) return 0x0010;
        return 0x0010 | 0x0020;  // static readonly
    };
    b.field_get_type = [](void* f) -> const void* {
        auto* s = StateEnv::cur;
        if (f == &s->f_immut_inst_str) return &s->cls_string;
        if (f == &s->f_immut_inst_self) return &s->cls_immut_ref;
        if (f == &s->f_mut_inst) return &s->cls_string;
        if (f == &s->f_static_action) return &s->cls_action;
        if (f == &s->f_static_color) return &s->cls_color_vt;
        if (f == &s->f_static_immut_ref) return &s->cls_immut_ref;
        if (f == &s->f_static_arr_empty) return &s->cls_arr_empty;
        if (f == &s->f_static_arr_lists) return &s->cls_arr_lists;
        if (f == &s->f_static_bus_iface) return &s->cls_bus_iface;
        if (f == &s->f_static_mut_before_bad) return &s->base.cls_game_object;
        if (f == &s->f_static_bad_ro_mut) return &s->cls_mut_ref;
        if (f == &s->f_static_bad_big_vt) return &s->cls_big_mut_vt;
        if (f == &s->base.f_iso_pool_queue) return &s->base.cls_pool_queue;
        return nullptr;
    };
    b.array_length = [](void* a) -> std::uint32_t {
        return a ? static_cast<FakeRefArray*>(a)->length : 0u;
    };
    b.array_new = [](void*, std::uintptr_t len) -> void* {
        auto arr = std::make_unique<FakeRefArray>();
        arr->length = static_cast<std::uint32_t>(len);
        void* raw = arr.get();
        StateEnv::cur->arrays.push_back(std::move(arr));
        return raw;
    };
    b.class_array_element_size = [](const void*) -> std::int32_t {
        return static_cast<std::int32_t>(sizeof(void*));
    };
    b.field_static_get_value = [](void* f, void* out_val) {
        auto* s = StateEnv::cur;
        if (f == &s->f_static_arr_empty) { std::memcpy(out_val, &s->st_arr_empty, sizeof(void*)); return; }
        if (f == &s->f_static_arr_lists) { std::memcpy(out_val, &s->st_arr_lists, sizeof(void*)); return; }
        if (f == &s->f_static_bus_iface) { std::memcpy(out_val, &s->st_bus_iface, sizeof(void*)); return; }
        if (f == &s->base.f_primary_link) { std::memcpy(out_val, &s->base.static_zaap_link, sizeof(void*)); return; }
        if (f == &s->base.f_layers_list) { std::memcpy(out_val, &s->base.static_layers_list, sizeof(void*)); return; }
        for (std::size_t i = 0u; i < 10u; ++i) {
            if (f == &s->base.f_layer_slots[i]) { std::memcpy(out_val, &s->base.static_layers[i], sizeof(void*)); return; }
        }
        for (std::size_t i = 0u; i < 3u; ++i) {
            if (f == &s->base.f_opt_loaded[i]) { std::memcpy(out_val, &s->base.static_opt_flags[i], 1u); return; }
        }
    };
    b.field_static_set_value = [](void* f, void* val) {
        auto* s = StateEnv::cur;
        if (f == &s->f_static_arr_empty) { s->st_arr_empty = val; return; }
        if (f == &s->f_static_arr_lists) { s->st_arr_lists = val; return; }
        if (f == &s->f_static_bus_iface) { s->st_bus_iface = val; return; }
        if (f == &s->base.f_primary_link) { s->base.static_zaap_link = val; return; }
        if (f == &s->base.f_layers_list) { s->base.static_layers_list = val; return; }
        for (std::size_t i = 0u; i < 10u; ++i) {
            if (f == &s->base.f_layer_slots[i]) { s->base.static_layers[i] = val; return; }
        }
        for (std::size_t i = 0u; i < 3u; ++i) {
            if (f == &s->base.f_opt_loaded[i]) { s->base.static_opt_flags[i] = *static_cast<const std::uint8_t*>(val); return; }
        }
    };

    // Confirmed NoMutableState (delegate + immutable valuetype + cyclic immutable ref type).
    {
        SecondaryCompositorBootstrap boot(b);
        REQUIRE(boot.RegisterStaticIsolationClass(&se.cls_no_mutable, false) ==
                StaticIsolationClassStatus::NoMutableState);
        REQUIRE(boot.IsolatedStaticRefCount() == 0u);
        REQUIRE(boot.IsolatedStaticValCount() == 0u);

        // UnsupportedMutableState: readonly mutable ref object rolls back partial descriptors.
        REQUIRE(boot.RegisterStaticIsolationClass(&se.cls_unsup_mut_ro, false) ==
                StaticIsolationClassStatus::UnsupportedMutableState);
        REQUIRE(boot.IsolatedStaticRefCount() == 0u);

        // Field-level exclusion: excluding a proven-shareable readonly cache field allows the
        // remaining per-session mutable field to isolate cleanly, while a non-existent excluded
        // field name fails closed with InvalidContract and rolls back.
        REQUIRE(boot.RegisterStaticIsolationClass(&se.cls_unsup_mut_ro, false, nullptr, {"missing_field"}) ==
                StaticIsolationClassStatus::InvalidContract);
        REQUIRE(boot.IsolatedStaticRefCount() == 0u);
        {
            SecondaryCompositorBootstrap boot_excl(b);
            REQUIRE(boot_excl.RegisterStaticIsolationClass(&se.cls_unsup_mut_ro, false, nullptr, {"s_shareable_cache"}) ==
                    StaticIsolationClassStatus::FullySupported);
            REQUIRE(boot_excl.IsolatedStaticRefCount() == 1u);
        }

        // UnsupportedMutableState: mutable >8B valuetype rolls back partial descriptors.
        REQUIRE(boot.RegisterStaticIsolationClass(&se.cls_unsup_big_vt, false) ==
                StaticIsolationClassStatus::UnsupportedMutableState);
        REQUIRE(boot.IsolatedStaticRefCount() == 0u);
        REQUIRE(boot.IsolatedStaticValCount() == 0u);

        // UnsupportedMutableState: readonly collection under mode=mutable (include_readonly=false) blocks!
        REQUIRE(boot.RegisterStaticIsolationClass(&se.base.cls_isolated_world, false) ==
                StaticIsolationClassStatus::UnsupportedMutableState);
        REQUIRE(boot.IsolatedStaticRefCount() == 0u);

        // FullySupported: readonly empty ref array + readonly list array.
        REQUIRE(boot.RegisterStaticIsolationClass(&se.cls_supported_ro, true) ==
                StaticIsolationClassStatus::FullySupported);
        REQUIRE(boot.IsolatedStaticRefCount() == 2u);

        auto* host_empty_arr = static_cast<FakeRefArray*>(b.array_new(&se.base.cls_game_object, 4u));
        auto* host_lists_arr = static_cast<FakeRefArray*>(b.array_new(&se.base.cls_int32_list, 2u));
        host_lists_arr->elems[0] = se.base.MakeObj(&se.base.cls_int32_list, "list0");
        host_lists_arr->elems[1] = se.base.MakeObj(&se.base.cls_int32_list, "list1");
        se.st_arr_empty = host_empty_arr;
        se.st_arr_lists = host_lists_arr;

        FakeObject* prim_bus = se.base.MakeObj(&se.base.cls_event_bus, "bus_A");
        FakeObject* sec_bus = se.base.MakeObj(&se.base.cls_event_bus, "bus_B");
        FakeObject* prim_comp = se.base.MakeObj(&se.base.cls_game_compositor, "comp_A");
        prim_comp->bus = prim_bus;
        se.base.static_zaap_link = se.base.MakeObj(&se.base.cls_other, "link_A");
        // Regression: RegisterPrimaryCompositor may run BEFORE UiLayers.InitLayers() populates layers!
        se.base.static_layers_list = nullptr;
        se.base.observe_bootstrap = &boot;
        se.base.next_secondary_bus = sec_bus;
        boot.RegisterPrimaryCompositor(prim_comp);

        // Now simulate UiLayers.InitLayers() completing later AND Account 1 opening an external action bar.
        FakeObject* prim_layers = se.base.MakeObj(&se.base.cls_layer_list, "layers_A");
        se.base.static_layers_list = prim_layers;
        for (std::size_t i = 0u; i < 10u; ++i) {
            FakeObject* layer = se.base.MakeObj(&se.base.cls_ui_layer, "layer_A");
            layer->layer_order = static_cast<std::int32_t>(i);
            layer->layer_name = se.base.MakeStr(L"L" + std::to_wstring(i));
            se.base.static_layers[i] = layer;
            prim_layers->list_items.push_back(layer);
        }
        host_empty_arr->elems[0] = se.base.MakeObj(&se.base.cls_game_object, "account1_action_bar");

        SecondarySlotViewBinding bind{};
        bind.scene_handle = 99;
        bind.zaap_link_gchandle = se.base.Pin(se.base.MakeObj(&se.base.cls_other, "link_B"));
        bind.camera_gchandle = se.base.Pin(se.base.MakeObj(&se.base.cls_other, "cam_B"));
        bind.ui_object_gchandle = se.base.Pin(se.base.MakeObj(&se.base.cls_game_object, "ui_B"));
        bind.ui_document_gchandle = se.base.Pin(se.base.MakeObj(&se.base.cls_other, "doc_B"));

        std::string err;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, bind, &err));
        const auto tok = boot.EnterBusContext(sec_bus);
        REQUIRE(boot.ActiveContextSlot() == 1u);
        REQUIRE(se.st_arr_empty != nullptr && se.st_arr_empty != host_empty_arr);
        REQUIRE(static_cast<FakeRefArray*>(se.st_arr_empty)->length == 4u);
        REQUIRE(static_cast<FakeRefArray*>(se.st_arr_empty)->elems[0] == nullptr);
        REQUIRE(se.st_arr_lists != nullptr && se.st_arr_lists != host_lists_arr);
        auto* sec_lists = static_cast<FakeRefArray*>(se.st_arr_lists);
        REQUIRE(sec_lists->length == 2u);
        REQUIRE(sec_lists->elems[0] != nullptr && sec_lists->elems[0] != host_lists_arr->elems[0]);
        REQUIRE(sec_lists->elems[1] != nullptr && sec_lists->elems[1] != host_lists_arr->elems[1]);
        boot.LeaveContext(tok);
        REQUIRE(se.st_arr_empty == host_empty_arr);
        REQUIRE(se.st_arr_lists == host_lists_arr);
        REQUIRE(boot.DestroySecondaryCompositor(1u));

        // Fail-closed: readonly ref array ALREADY pre-populated with non-collection objects at
        // primary capture must reject secondary spawn cleanly with 0 leaked handles.
        {
            SecondaryCompositorBootstrap boot_prepop(b);
            REQUIRE(boot_prepop.RegisterStaticIsolationClass(&se.cls_supported_ro, true) ==
                    StaticIsolationClassStatus::FullySupported);
            se.base.observe_bootstrap = &boot_prepop;
            boot_prepop.RegisterPrimaryCompositor(prim_comp);  // host_empty_arr->elems[0] is non-null here!
            const std::size_t handles_before = se.base.live_handle_count;
            REQUIRE(!boot_prepop.SpawnSecondaryCompositor(1u, bind, &err));
            REQUIRE(err == "static_isolation_prepare_failed");
            REQUIRE(!boot_prepop.InspectSlot(1u).spawned);
            REQUIRE(se.base.live_handle_count == handles_before);
        }
    }
    REQUIRE(se.base.live_handle_count == 4u);  // Only caller's 4 view handles remain.
}

void TestStaticRefShadowCacheAndUniTaskIndexedTracking() {
    FakeEnv env;
    FakeEnv::active = &env;

    FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "primary_comp");
    FakeObject* primary_bus = env.MakeObj(&env.cls_event_bus, "primary_bus");
    primary_comp->bus = primary_bus;
    FakeObject* primary_link = env.MakeObj(&env.cls_other, "primary_link");
    env.static_zaap_link = primary_link;
    FakeObject* primary_list = env.MakeObj(&env.cls_layer_list, "primary_layers");
    env.static_layers_list = primary_list;
    for (int i = 0; i < 10; ++i) {
        FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "layer");
        layer->layer_order = i;
        env.static_layers[i] = layer;
        primary_list->list_items.push_back(layer);
    }

    FakeObject* sec_bus = env.MakeObj(&env.cls_event_bus, "sec_bus");
    FakeObject* sec_reg = env.MakeObj(&env.cls_other, "sec_reg");
    FakeObject* sec_link = env.MakeObj(&env.cls_other, "sec_link");
    FakeObject* sec_cam = env.MakeObj(&env.cls_other, "sec_cam");
    FakeObject* sec_ui_go = env.MakeObj(&env.cls_game_object, "sec_ui_go");
    FakeObject* sec_doc = env.MakeObj(&env.cls_other, "sec_doc");

    FakeObject* host_ref_a = env.MakeObj(&env.cls_other, "host_ref_a");
    FakeObject* sec_ref_a = env.MakeObj(&env.cls_other, "sec_ref_a");
    static int s_extra_static_field = 0;
    static void* s_extra_static_val = nullptr;
    s_extra_static_val = host_ref_a;
    static std::uint64_t s_handle_resolves = 0u;
    s_handle_resolves = 0u;
    static FakeObject* s_dead_weak_runner = nullptr;
    s_dead_weak_runner = nullptr;

    auto b = env.MakeBindings();
    static auto orig_sget = b.field_static_get_value;
    static auto orig_sset = b.field_static_set_value;
    static auto orig_get_target = b.gchandle_get_target;
    orig_sget = b.field_static_get_value;
    orig_sset = b.field_static_set_value;
    orig_get_target = b.gchandle_get_target;

    b.field_static_get_value = [](void* field, void* out) {
        if (field == &s_extra_static_field) {
            *static_cast<void**>(out) = s_extra_static_val;
            return;
        }
        orig_sget(field, out);
    };
    b.field_static_set_value = [](void* field, void* val) {
        if (field == &s_extra_static_field) {
            s_extra_static_val = val;
            return;
        }
        orig_sset(field, val);
    };
    b.gchandle_get_target = [](std::uintptr_t h) -> void* {
        ++s_handle_resolves;
        void* obj = orig_get_target(h);
        if (s_dead_weak_runner != nullptr && obj == s_dead_weak_runner) {
            return nullptr;
        }
        return obj;
    };
    b.new_weak_handle = b.gchandle_new;

    const auto link_h = env.Pin(sec_link);
    const auto cam_h = env.Pin(sec_cam);
    const auto ui_go_h = env.Pin(sec_ui_go);
    const auto ui_doc_h = env.Pin(sec_doc);

    {
        SecondaryCompositorBootstrap boot(b);
        REQUIRE(boot.RegisterStaticIsolationRefField(
            &env.cls_other, &s_extra_static_field, &env.cls_other, false, false, false));
        boot.RegisterPrimaryCompositor(primary_comp);

        env.next_secondary_bus = sec_bus;
        env.next_secondary_registry = sec_reg;
        SecondarySlotViewBinding bind{};
        bind.scene_handle = 81;
        bind.zaap_link_gchandle = link_h;
        bind.camera_gchandle = cam_h;
        bind.ui_object_gchandle = ui_go_h;
        bind.ui_document_gchandle = ui_doc_h;
        bind.isolated_layer = 30;
        bind.culling_mask = (1 << 30);
        std::string err;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, bind, &err));

        // Seed slot 1's static ref once and verify repeated swaps keep both slots isolated.
        {
            const auto t1 = boot.EnterSlotContext(1u);
            REQUIRE(s_extra_static_val == nullptr);
            s_extra_static_val = sec_ref_a;
            boot.LeaveContext(t1);
            REQUIRE(s_extra_static_val == host_ref_a);
        }

        // Measure gchandle_get_target calls across a swap with 1 isolated static ref:
        // StaticIsolation itself must perform 0 gchandle_get_target calls on unchanged refs.
        const auto resolves_before = s_handle_resolves;
        const auto t_enter = boot.EnterSlotContext(1u);
        REQUIRE(s_extra_static_val == sec_ref_a);
        boot.LeaveContext(t_enter);
        REQUIRE(s_extra_static_val == host_ref_a);
        const auto resolves_per_roundtrip_1 = s_handle_resolves - resolves_before;

        // O(1) UniTask runner tracking: track 270 runners to cross the 256 prune threshold,
        // kill one weak entry, verify amortized prune runs and O(1) lookup resolves every live runner.
        std::vector<FakeObject*> runners;
        runners.reserve(270u);
        for (int i = 0; i < 270; ++i) {
            runners.push_back(env.MakeObj(&env.cls_other, "ut_runner"));
        }
        const auto t_slot1 = boot.EnterSlotContext(1u);
        for (std::size_t i = 0u; i < runners.size(); ++i) {
            void* runner_ptr = runners[i];
            if (i == 260u) {
                s_dead_weak_runner = runners[0];
            }
            boot.HandleUniTaskSetStateMachine(nullptr, &runner_ptr, nullptr, nullptr);
        }
        boot.LeaveContext(t_slot1);

        const auto prof = boot.InspectContextSwitchProfile();
        REQUIRE(prof.unitask_max_tracked >= 256u);
        REQUIRE(prof.unitask_prunes >= 1u);

        // Single lookup on a live runner must invoke gchandle_get_target only once (O(1)).
        const auto resolves_before_lookup = s_handle_resolves;
        static std::size_t s_ut_seen_slot = 99u;
        static SecondaryCompositorBootstrap* s_ut_boot = nullptr;
        s_ut_seen_slot = 99u;
        s_ut_boot = &boot;
        boot.HandleUniTaskRun(
            runners[200],
            [](void*, const void*) { s_ut_seen_slot = s_ut_boot->ActiveContextSlot(); },
            nullptr, 0u);
        REQUIRE(s_ut_seen_slot == 1u);
        // Lookup itself is 1 resolve + EnterSlotContext/LeaveContext handles (far below N=270).
        REQUIRE((s_handle_resolves - resolves_before_lookup) < 32u);

        for (auto* r : runners) {
            boot.HandleUniTaskReturn(r, nullptr, nullptr);
        }
        // Regression: context switches never call native SetActiveScene eagerly; root creations
        // lazily sync once per scene change and deduplicate consecutive creations in the same slot;
        // destroying the active native scene restores primary scene cleanly before unload.
        const auto syncs_before_sw = boot.InspectContextSwitchProfile().active_scene_syncs;
        for (int i = 0; i < 20; ++i) {
            const auto tok = boot.EnterSlotContext(1u);
            REQUIRE(boot.ResolveActiveScene(b.scene_manager_get_active_scene, nullptr) == 81);
            boot.LeaveContext(tok);
            REQUIRE(boot.ResolveActiveScene(b.scene_manager_get_active_scene, nullptr) == 1);
        }
        REQUIRE(boot.InspectContextSwitchProfile().active_scene_syncs == syncs_before_sw);
        {
            const auto tok = boot.EnterSlotContext(1u);
            boot.HandleCreateGameObject(nullptr, nullptr, [](void*, void*, const void*) {
                REQUIRE(FakeEnv::active->active_scene == 81);
            }, nullptr);
            REQUIRE(boot.InspectContextSwitchProfile().active_scene_syncs == syncs_before_sw + 1u);
            // Second creation in same slot performs 0 extra SetActiveScene calls.
            boot.HandleCloneSingleObject(nullptr, [](void*, const void*) -> void* {
                REQUIRE(FakeEnv::active->active_scene == 81);
                return nullptr;
            }, nullptr);
            boot.HandleInstantiateSingleObject(nullptr, nullptr, nullptr, [](void*, const void*, const void*, const void*) -> void* {
                REQUIRE(FakeEnv::active->active_scene == 81);
                return nullptr;
            }, nullptr);
            REQUIRE(boot.InspectContextSwitchProfile().active_scene_syncs == syncs_before_sw + 1u);
            boot.LeaveContext(tok);
        }
        // Native active scene stays lazily on 81 after LeaveContext(0), yet slot 0 resolves to primary scene 1.
        REQUIRE(env.active_scene == 81);
        REQUIRE(boot.ResolveActiveScene(nullptr, nullptr) == 1);
        // Destroying slot 1 restores native active scene back to primary (1) before UnloadSceneAsync.
        s_dead_weak_runner = nullptr;
        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(env.active_scene == 1);

        // Register 33 static refs on a fresh bootstrap and verify handle resolves do NOT scale with N.
        SecondaryCompositorBootstrap boot33(b);
        REQUIRE(boot33.RegisterStaticIsolationRefField(
            &env.cls_other, &s_extra_static_field, &env.cls_other, false, false, false));
        static std::array<int, 32> s_more_fields{};
        for (int& f : s_more_fields) {
            REQUIRE(boot33.RegisterStaticIsolationRefField(
                &env.cls_other, &f, &env.cls_other, false, false, false));
        }
        boot33.RegisterPrimaryCompositor(primary_comp);
        env.next_secondary_bus = sec_bus;
        env.next_secondary_registry = sec_reg;
        REQUIRE(boot33.SpawnSecondaryCompositor(1u, bind, &err));
        const auto resolves_before_33 = s_handle_resolves;
        const auto t_enter_33 = boot33.EnterSlotContext(1u);
        boot33.LeaveContext(t_enter_33);
        const auto resolves_per_roundtrip_33 = s_handle_resolves - resolves_before_33;
        REQUIRE(resolves_per_roundtrip_33 == resolves_per_roundtrip_1);
        REQUIRE(boot33.DestroySecondaryCompositor(1u));
    }
    FakeEnv::active = nullptr;
}

void TestExtractedSecondaryCompositorComponents() {
    using namespace single_window::adapters::sessions::dofus::secondary_compositor;

    // PanelLookupCache: bounded capacity, deduplication, and explicit invalidation.
    {
        PanelLookupCache cache{};
        int p1 = 1, p2 = 2, p3 = 3, p4 = 4, p5 = 5;
        REQUIRE(!cache.Contains(&p1));
        REQUIRE(cache.TryRemember(&p1));
        REQUIRE(cache.TryRemember(&p1));  // deduplicated
        REQUIRE(cache.Count() == 1u);
        REQUIRE(cache.Contains(&p1));
        REQUIRE(cache.TryRemember(&p2));
        REQUIRE(cache.TryRemember(&p3));
        REQUIRE(cache.TryRemember(&p4));
        REQUIRE(!cache.TryRemember(&p5));  // bounded
        cache.Clear();
        REQUIRE(cache.Count() == 0u && !cache.Contains(&p1));
    }

    // AsyncReflectionCache: invokes factory once per class and returns cached metadata.
    {
        AsyncReflectionCache cache{};
        int cls_a = 1, field_a = 2, mi_a = 3;
        int builds = 0;
        auto& m1 = cache.GetOrCreateAsyncOp(&cls_a, [&]() {
            ++builds;
            AsyncOpClassMeta meta{};
            meta.completed_field = &field_a;
            return meta;
        });
        auto& m2 = cache.GetOrCreateAsyncOp(&cls_a, [&]() {
            ++builds;
            return AsyncOpClassMeta{};
        });
        REQUIRE(builds == 1 && m1.completed_field == &field_a && &m1 == &m2);
        const void* inv1 = cache.GetOrCreateDelegateInvoke(&cls_a, [&]() {
            ++builds;
            return static_cast<const void*>(&mi_a);
        });
        const void* inv2 = cache.GetOrCreateDelegateInvoke(&cls_a, [&]() {
            ++builds;
            return static_cast<const void*>(nullptr);
        });
        REQUIRE(builds == 2 && inv1 == &mi_a && inv2 == &mi_a);
        cache.Clear();
    }

    // MapEnvironmentStore: records per-slot properties & frees texture handles on clear.
    {
        MapEnvironmentStore<4u> store{};
        ShaderEnvEntry tex{};
        tex.kind = ShaderEnvEntry::Kind::Texture;
        tex.name_id = 77;
        tex.texture_weak_gchandle = 9001u;
        store.RecordProperty(1u, tex);
        store.SetSyncTime(1u, SlotSyncTime{true, 88, 1.5f});
        REQUIRE(store.SnapshotOf(1u).size() == 1u);
        REQUIRE(store.SyncTimeOf(1u).captured && store.SyncTimeOf(1u).shader_id == 88);
        std::uintptr_t freed = 0u;
        store.ClearAll([&](std::uintptr_t& h) noexcept {
            freed = h;
            h = 0u;
        });
        REQUIRE(freed == 9001u);
        REQUIRE(store.SnapshotOf(1u).empty() && !store.SyncTimeOf(1u).captured);
    }
}

void TestNestedContextGuardUnwindOnCppException() {
    // Audit P1.1: nested ScopedContextGuard unwind triggered by a C++ exception after the
    // outer slot (A) was destroyed, and again after slot A was destroyed and respawned with
    // a newer generation, MUST fall back to neutral slot 0 and never reactivate stale/respawned A.
    FakeEnv env{};
    FakeEnv::active = &env;

    FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "primary_comp");
    primary_comp->bus = env.MakeObj(&env.cls_event_bus, "primary_bus");
    primary_comp->is_running = 1u;
    env.static_zaap_link = env.MakeObj(&env.cls_other, "primary_link");
    FakeObject* primary_list = env.MakeObj(&env.cls_layer_list, "layers_0");
    env.static_layers_list = primary_list;
    for (std::size_t i = 0u; i < 10u; ++i) {
        FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "layer_0");
        layer->layer_order = static_cast<std::int32_t>(i);
        layer->layer_name = env.MakeStr(L"L" + std::to_wstring(i));
        env.static_layers[i] = layer;
        primary_list->list_items.push_back(layer);
    }
    FakeObject* bus_1a = env.MakeObj(&env.cls_event_bus, "bus_1a");
    FakeObject* bus_1b = env.MakeObj(&env.cls_event_bus, "bus_1b");
    FakeObject* bus_2 = env.MakeObj(&env.cls_event_bus, "bus_2");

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

    const auto b = env.MakeBindings();
    {
        SecondaryCompositorBootstrap boot(b);
        boot.RegisterPrimaryCompositor(primary_comp);

        std::string err;
        env.next_secondary_bus = bus_1a;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, make_bind(501), &err));
        env.next_secondary_bus = bus_2;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, make_bind(502), &err));

        // Enter slot 1 -> enter slot 2 -> destroy slot 1 -> throw inside slot 2.
        bool caught_1 = false;
        try {
            ScopedContextGuard g1(&boot, boot.EnterSlotContext(1u));
            REQUIRE(boot.ActiveContextSlot() == 1u);
            {
                ScopedContextGuard g2(&boot, boot.EnterSlotContext(2u));
                REQUIRE(boot.ActiveContextSlot() == 2u);
                REQUIRE(boot.DestroySecondaryCompositor(1u));
                throw std::runtime_error("simulated_inner_failure_1");
            }
        } catch (const std::runtime_error&) {
            caught_1 = true;
        }
        REQUIRE(caught_1);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        REQUIRE(boot.InspectContextSwitchProfile().retired_context_restores == 1u);

        // Re-spawn slot 1 (new generation), enter slot 1 -> enter slot 2 ->
        // destroy slot 1 & respawn slot 1 again -> throw inside slot 2.
        env.next_secondary_bus = bus_1a;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, make_bind(503), &err));
        bool caught_2 = false;
        std::size_t slot_after_inner_unwind = 99u;
        try {
            ScopedContextGuard g1(&boot, boot.EnterSlotContext(1u));
            REQUIRE(boot.ActiveContextSlot() == 1u);
            try {
                ScopedContextGuard g2(&boot, boot.EnterSlotContext(2u));
                REQUIRE(boot.ActiveContextSlot() == 2u);
                REQUIRE(boot.DestroySecondaryCompositor(1u));
                env.next_secondary_bus = bus_1b;
                REQUIRE(boot.SpawnSecondaryCompositor(1u, make_bind(504), &err));
                throw std::runtime_error("simulated_inner_failure_2");
            } catch (const std::runtime_error&) {
                // Immediately after g2 unwinds, slot 1's new generation MUST NOT be active!
                slot_after_inner_unwind = boot.ActiveContextSlot();
                throw;
            }
        } catch (const std::runtime_error&) {
            caught_2 = true;
        }
        REQUIRE(caught_2);
        REQUIRE(slot_after_inner_unwind == 0u);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        REQUIRE(boot.InspectContextSwitchProfile().retired_context_restores == 2u);

        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(boot.DestroySecondaryCompositor(2u));
    }
    FakeEnv::active = nullptr;
}

}  // namespace

int main() {
    TestPrologueAnalysisAndRipRebasing();
    TestAuctionCollectionSelection();
    TestSecondaryCompositorIsolationAndTeardown();
    TestThreeStateStaticIsolationAndArrays();
    TestStaticRefShadowCacheAndUniTaskIndexedTracking();
    TestExtractedSecondaryCompositorComponents();
    TestNestedContextGuardUnwindOnCppException();
    std::cout << "adapters_secondary_compositor_generation PASSED (7 tests)\n";
    return 0;
}
