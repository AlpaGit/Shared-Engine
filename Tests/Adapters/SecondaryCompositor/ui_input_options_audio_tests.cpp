#include "Tests/Adapters/SecondaryCompositor/TestHarness.h"
#include "Runtime/Adapters/Sessions/Dofus/UiMemoryCleanupAdapter.h"

namespace single_window::adapters::sessions::dofus {

struct UiMemoryCleanupAdapterProbe {
    static void CheckPreserves64BitGcHandle() {
        UiMemoryCleanupAdapter adapter{};
        static constexpr std::uintptr_t kHigh64BitHandle = static_cast<std::uintptr_t>(0x000002AACB5BC420ULL);
        static std::uintptr_t s_seen_handle = 0u;
        static int s_fake_doc = 0;
        static int s_fake_root = 0;
        static int s_fake_panel = 0;
        s_seen_handle = 0u;

        adapter.stats_.bound = true;
        adapter.gchandle_get_target_ = [](std::uintptr_t h) -> void* {
            s_seen_handle = h;
            return h == kHigh64BitHandle ? &s_fake_doc : nullptr;
        };
        adapter.object_is_alive_ = [](void* obj, const void*) -> bool {
            return obj == &s_fake_doc;
        };
        adapter.doc_get_root_ = [](void* doc, const void*) -> void* {
            return doc == &s_fake_doc ? &s_fake_root : nullptr;
        };
        adapter.ve_get_panel_ = [](void* root, const void*) -> void* {
            return root == &s_fake_root ? &s_fake_panel : nullptr;
        };

        (void)adapter.PurgeClosedDocumentHandleVisualElements(kHigh64BitHandle);
        if (s_seen_handle != kHigh64BitHandle) {
            std::cerr << "FAIL: UiMemoryCleanupAdapter truncated 64-bit GCHandle: got 0x"
                      << std::hex << s_seen_handle << "\n";
            std::exit(1);
        }
    }
};

}  // namespace single_window::adapters::sessions::dofus

namespace {

using namespace single_window::tests::secondary_compositor;

void TestHiddenPanelInputIsolationAndLifecyclePassThrough() {
    FakeEnv env{};
    FakeEnv::active = &env;

    FakeObject* primary_link = env.MakeObj(&env.cls_other, "ui_link_0");
    FakeObject* link_1 = env.MakeObj(&env.cls_other, "ui_link_1");
    FakeObject* link_2 = env.MakeObj(&env.cls_other, "ui_link_2");
    FakeObject* bus_0 = env.MakeObj(&env.cls_event_bus, "ui_bus_0");
    FakeObject* bus_1 = env.MakeObj(&env.cls_event_bus, "ui_bus_1");
    FakeObject* bus_2 = env.MakeObj(&env.cls_event_bus, "ui_bus_2");
    FakeObject* comp_0 = env.MakeObj(&env.cls_game_compositor, "ui_comp_0");
    comp_0->bus = bus_0;
    comp_0->is_running = 1u;

    FakeObject* cam_1 = env.MakeObj(&env.cls_other, "ui_cam_1");
    FakeObject* cam_2 = env.MakeObj(&env.cls_other, "ui_cam_2");
    FakeObject* ui_1 = env.MakeObj(&env.cls_game_object, "ui_go_1");
    FakeObject* ui_2 = env.MakeObj(&env.cls_game_object, "ui_go_2");
    FakeObject* doc_1 = env.MakeObj(&env.cls_other, "ui_doc_1");
    FakeObject* doc_2 = env.MakeObj(&env.cls_other, "ui_doc_2");
    FakeObject* panel_1 = env.MakeObj(&env.cls_other, "panel_1");
    FakeObject* panel_2 = env.MakeObj(&env.cls_other, "panel_2");
    FakeObject* root_1 = env.MakeObj(&env.cls_other, "ui_root_1");
    FakeObject* root_2 = env.MakeObj(&env.cls_other, "ui_root_2");
    root_1->registry = panel_1;
    root_2->registry = panel_2;
    doc_1->root_element = root_1;
    doc_2->root_element = root_2;

    env.static_zaap_link = primary_link;
    FakeObject* primary_list = env.MakeObj(&env.cls_layer_list, "ui_layers_0");
    env.static_layers_list = primary_list;
    for (std::size_t i = 0u; i < 10u; ++i) {
        FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "ui_layer_0");
        layer->layer_order = static_cast<std::int32_t>(i);
        layer->layer_name = env.MakeStr(L"P" + std::to_wstring(i));
        env.static_layers[i] = layer;
        primary_list->list_items.push_back(layer);
    }

    SecondarySlotViewBinding b1{};
    b1.scene_handle = 310;
    b1.isolated_layer = 30;
    b1.camera_gchandle = env.Pin(cam_1);
    b1.ui_object_gchandle = env.Pin(ui_1);
    b1.ui_document_gchandle = env.Pin(doc_1);
    b1.zaap_link_gchandle = env.Pin(link_1);

    SecondarySlotViewBinding b2{};
    b2.scene_handle = 320;
    b2.isolated_layer = 29;
    b2.camera_gchandle = env.Pin(cam_2);
    b2.ui_object_gchandle = env.Pin(ui_2);
    b2.ui_document_gchandle = env.Pin(doc_2);
    b2.zaap_link_gchandle = env.Pin(link_2);

    int cls_pointer_down = 1;
    int cls_key_down = 2;
    int cls_focus_in = 3;
    int cls_tooltip = 4;
    int cls_geometry = 5;
    int cls_change = 6;
    int cls_blur = 7;
    int cls_focus_out = 8;
    int cls_pointer_leave = 9;
    int cls_pointer_capture_out = 10;
    int cls_pointer_cancel = 11;

    // Store synthetic EventCategory bitmask in FakeObject::layer_order and stop flag in moved_to_scene.
    auto bindings = env.MakeBindings();
    bindings.visual_element_get_panel = [](void* ve, const void*) -> void* {
        return ve ? static_cast<FakeObject*>(ve)->registry : nullptr;
    };
    bindings.event_base_get_categories = [](void* evt, const void*) -> std::int32_t {
        return evt ? static_cast<FakeObject*>(evt)->layer_order : 0;
    };
    bindings.event_base_stop_immediate = [](void* evt, const void*) {
        if (evt) static_cast<FakeObject*>(evt)->moved_to_scene = 1;
    };
    bindings.hidden_panel_allowed_event_classes = {{
        &cls_blur,
        &cls_focus_out,
        &cls_pointer_leave,
        nullptr,
        &cls_pointer_cancel,
        &cls_pointer_capture_out,
        nullptr,
        nullptr,
    }};

    const std::size_t caller_handles = env.live_handle_count;
    {
        SecondaryCompositorBootstrap boot(bindings);
        env.observe_bootstrap = &boot;
        boot.RegisterPrimaryCompositor(comp_0);

        std::string err;
        env.next_secondary_bus = bus_1;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, b1, &err));
        env.next_secondary_bus = bus_2;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, b2, &err));
        boot.SetVisibleSlot(1u);

        static SecondaryCompositorBootstrap* s_boot = nullptr;
        static int s_dispatch_calls = 0;
        static std::size_t s_dispatch_slot = 99u;
        s_boot = &boot;
        auto dispatch_fn = [](void*, void*, void*, const void*) {
            ++s_dispatch_calls;
            s_dispatch_slot = s_boot->ActiveContextSlot();
        };

        auto make_evt = [&](void* cls, const char* name, std::int32_t category_mask) {
            FakeObject* e = env.MakeObj(cls, name);
            e->layer_order = category_mask;
            e->moved_to_scene = 0;
            return e;
        };

        // Hidden Slot 2 MUST block interactive user input events (Pointer, Keyboard, FocusIn, Tooltip).
        s_dispatch_calls = 0;
        FakeObject* e_pdown = make_evt(&cls_pointer_down, "PointerDown", 1 << 3);
        FakeObject* e_kdown = make_evt(&cls_key_down, "KeyDown", 1 << 6);
        FakeObject* e_focus = make_evt(&cls_focus_in, "FocusIn", 1 << 11);
        FakeObject* e_tip = make_evt(&cls_tooltip, "Tooltip", 1 << 16);
        boot.HandleEventDispatcherProcessEvent(nullptr, e_pdown, panel_2, dispatch_fn, nullptr);
        boot.HandleEventDispatcherProcessEvent(nullptr, e_kdown, panel_2, dispatch_fn, nullptr);
        boot.HandleEventDispatcherProcessEvent(nullptr, e_focus, panel_2, dispatch_fn, nullptr);
        boot.HandleEventDispatcherProcessEvent(nullptr, e_tip, panel_2, dispatch_fn, nullptr);
        REQUIRE(s_dispatch_calls == 0);
        REQUIRE(e_pdown->moved_to_scene == 1 && e_kdown->moved_to_scene == 1 &&
                e_focus->moved_to_scene == 1 && e_tip->moved_to_scene == 1);
        REQUIRE(boot.HiddenPanelInputsBlockedCount() == 4u);

        // Hidden Slot 2 MUST still pass layout/data lifecycle events AND teardown events in Slot 2 context.
        FakeObject* e_geom = make_evt(&cls_geometry, "Geometry", 1 << 7);
        FakeObject* e_chg = make_evt(&cls_change, "Change", 1 << 9);
        FakeObject* e_blur = make_evt(&cls_blur, "Blur", 1 << 11);
        FakeObject* e_leave = make_evt(&cls_pointer_leave, "PointerLeave", 1 << 4);
        FakeObject* e_capout = make_evt(&cls_pointer_capture_out, "PointerCaptureOut", 1 << 1);
        FakeObject* e_cancel = make_evt(&cls_pointer_cancel, "PointerCancel", 1 << 1);
        for (FakeObject* allowed : {e_geom, e_chg, e_blur, e_leave, e_capout, e_cancel}) {
            s_dispatch_slot = 99u;
            boot.HandleEventDispatcherProcessEvent(nullptr, allowed, panel_2, dispatch_fn, nullptr);
            REQUIRE(s_dispatch_slot == 2u && allowed->moved_to_scene == 0);
            REQUIRE(boot.ActiveContextSlot() == 0u);
        }
        REQUIRE(s_dispatch_calls == 6);

        // Visible Slot 1 MUST receive interactive user inputs normally in Slot 1 context.
        e_pdown->moved_to_scene = 0;
        e_kdown->moved_to_scene = 0;
        boot.HandleEventDispatcherProcessEvent(nullptr, e_pdown, panel_1, dispatch_fn, nullptr);
        REQUIRE(s_dispatch_slot == 1u && e_pdown->moved_to_scene == 0);
        boot.HandleEventDispatcherProcessEvent(nullptr, e_kdown, panel_1, dispatch_fn, nullptr);
        REQUIRE(s_dispatch_slot == 1u && e_kdown->moved_to_scene == 0);
        REQUIRE(s_dispatch_calls == 8);

        // 20-cycle rapid tab switch: active tab always receives input, hidden tab always blocks it.
        for (int cycle = 0; cycle < 20; ++cycle) {
            const std::size_t vis = (cycle % 2 == 0) ? 2u : 1u;
            const std::size_t hid = (vis == 2u) ? 1u : 2u;
            void* vis_panel = (vis == 2u) ? panel_2 : panel_1;
            void* hid_panel = (hid == 2u) ? panel_2 : panel_1;
            boot.SetVisibleSlot(vis);

            const int before = s_dispatch_calls;
            e_pdown->moved_to_scene = 0;
            boot.HandleEventDispatcherProcessEvent(nullptr, e_pdown, hid_panel, dispatch_fn, nullptr);
            REQUIRE(s_dispatch_calls == before && e_pdown->moved_to_scene == 1);

            e_pdown->moved_to_scene = 0;
            boot.HandleEventDispatcherProcessEvent(nullptr, e_pdown, vis_panel, dispatch_fn, nullptr);
            REQUIRE(s_dispatch_calls == before + 1 && s_dispatch_slot == vis && e_pdown->moved_to_scene == 0);
        }
        REQUIRE(boot.HiddenPanelInputsBlockedCount() == 24u);

        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(boot.DestroySecondaryCompositor(2u));
    }
    REQUIRE(env.live_handle_count == caller_handles);
}

void TestInputActionCallListenersComparativeRouting() {
    FakeEnv env{};
    FakeEnv::active = &env;

    FakeObject* primary_link = env.MakeObj(&env.cls_other, "link_A");
    FakeObject* sec1_link = env.MakeObj(&env.cls_other, "link_1");
    FakeObject* sec2_link = env.MakeObj(&env.cls_other, "link_2");
    FakeObject* primary_bus = env.MakeObj(&env.cls_event_bus, "bus_A");
    FakeObject* sec1_bus = env.MakeObj(&env.cls_event_bus, "bus_1");
    FakeObject* sec2_bus = env.MakeObj(&env.cls_event_bus, "bus_2");
    FakeObject* sec2_reopen_bus = env.MakeObj(&env.cls_event_bus, "bus_2_reopen");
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

    static int f_input_bus = 950;
    static int f_action_manager = 951;
    static int f_mgr_player_input = 952;
    static int f_player_input_actions = 953;
    static int f_action_map_asset = 954;

    auto b = env.MakeBindings();
    b.new_weak_handle = b.gchandle_new;
    b.visual_element_get_panel = [](void* ve, const void*) -> void* {
        return ve ? static_cast<FakeObject*>(ve)->registry : nullptr;
    };
    b.input_bus_field = &f_input_bus;
    b.action_manager_field = &f_action_manager;
    b.actions_manager_player_input_field = &f_mgr_player_input;
    b.player_input_actions_field = &f_player_input_actions;
    b.input_action_map_asset_field = &f_action_map_asset;
    b.block_actions = [](void* mgr, void*, const void*) {
        if (auto* f = static_cast<FakeObject*>(mgr)) f->active = false;
    };
    b.unblock_actions = [](void* mgr, void*, const void*) {
        if (auto* f = static_cast<FakeObject*>(mgr)) f->active = true;
    };
    static auto s_base_get = b.field_get_value;
    s_base_get = b.field_get_value;
    b.field_get_value = [](void* obj, void* field, void* out) {
        auto* f = static_cast<FakeObject*>(obj);
        if (!f || !out) return;
        if (field == &f_input_bus) {
            std::memcpy(out, &f->bus, sizeof(void*));
            return;
        }
        if (field == &f_action_manager) {
            std::memcpy(out, &f->registry, sizeof(void*));
            return;
        }
        if (field == &f_mgr_player_input) {
            std::memcpy(out, &f->delegate_target, sizeof(void*));
            return;
        }
        if (field == &f_player_input_actions) {
            std::memcpy(out, &f->completion_cb, sizeof(void*));
            return;
        }
        if (field == &f_action_map_asset) {
            std::memcpy(out, &f->view_loader_layer, sizeof(void*));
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
    const std::size_t caller_handles = env.live_handle_count;

    {
        SecondaryCompositorBootstrap boot(b);
        env.observe_bootstrap = &boot;
        boot.RegisterPrimaryCompositor(primary_comp);

        auto make_binding = [](std::int32_t scene, std::uintptr_t link, std::uintptr_t cam,
                               std::uintptr_t ui, std::uintptr_t doc) {
            SecondarySlotViewBinding vb{};
            vb.scene_handle = scene;
            vb.zaap_link_gchandle = link;
            vb.camera_gchandle = cam;
            vb.ui_object_gchandle = ui;
            vb.ui_document_gchandle = doc;
            return vb;
        };

        std::string err;
        env.next_secondary_bus = sec1_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, make_binding(501, h_link1, h_cam1, h_ui1, h_doc1), &err));
        env.next_secondary_bus = sec2_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, make_binding(502, h_link2, h_cam2, h_ui2, h_doc2), &err));

        struct SessionInputRig {
            FakeObject* service = nullptr;
            FakeObject* manager = nullptr;
            FakeObject* player_input = nullptr;
            FakeObject* asset = nullptr;
            FakeObject* action_map = nullptr;
        };
        auto build_rig = [&](FakeObject* bus, const char* suffix) -> SessionInputRig {
            SessionInputRig r{};
            r.service = env.MakeObj(&env.cls_other, suffix);
            r.manager = env.MakeObj(&env.cls_other, suffix);
            r.player_input = env.MakeObj(&env.cls_other, suffix);
            r.asset = env.MakeObj(&env.cls_other, suffix);
            r.action_map = env.MakeObj(&env.cls_other, suffix);
            r.service->bus = bus;
            r.service->registry = r.manager;
            r.manager->delegate_target = r.player_input;
            r.player_input->completion_cb = r.asset;
            r.action_map->view_loader_layer = r.asset;
            return r;
        };

        SessionInputRig rig1 = build_rig(sec1_bus, "slot1");
        SessionInputRig rig2 = build_rig(sec2_bus, "slot2");
        auto assign_noop = [](void*, void*, const void*) {};
        boot.HandleActionsAssigned(rig1.service, rig1.manager, assign_noop, nullptr);
        boot.HandleActionsAssigned(rig2.service, rig2.manager, assign_noop, nullptr);

        struct DispatchProbe {
            SecondaryCompositorBootstrap* boot = nullptr;
            std::size_t expected_slot = 0u;
            std::size_t observed_listener_slot = 99u;
        };
        static DispatchProbe* s_probe = nullptr;
        auto dispatch_listener = [](void*, std::int32_t, void*, std::int32_t, void*, void*, const void*) {
            s_probe->observed_listener_slot = s_probe->boot->ActiveContextSlot();
        };

        // Shortcuts I & Z on Slot 1 and Slot 2 route directly via InputActionState.CallActionListeners.
        boot.SetVisibleSlot(1u);
        DispatchProbe probe1{&boot, 1u};
        s_probe = &probe1;
        boot.HandleInputActionCallListeners(nullptr, 0, rig1.action_map, 3, nullptr, nullptr, dispatch_listener, nullptr);
        REQUIRE(probe1.observed_listener_slot == 1u);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        boot.SetVisibleSlot(2u);
        DispatchProbe probe2{&boot, 2u};
        s_probe = &probe2;
        boot.HandleInputActionCallListeners(nullptr, 1, rig2.action_map, 3, nullptr, nullptr, dispatch_listener, nullptr);
        REQUIRE(probe2.observed_listener_slot == 2u);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        // Held key across tab switch + post-switch canceled release (20 cycles).
        for (int cycle = 0; cycle < 20; ++cycle) {
            boot.SetVisibleSlot(1u);
            DispatchProbe press{&boot, 1u};
            s_probe = &press;
            boot.HandleInputActionCallListeners(nullptr, 0, rig1.action_map, 3, nullptr, nullptr, dispatch_listener, nullptr);
            REQUIRE(press.observed_listener_slot == 1u);

            // Switch to Slot 2 while key is held; canceled release arrives on Slot 1's map even from Slot 2 ambient context.
            boot.SetVisibleSlot(2u);
            const auto ambient_slot2 = boot.EnterBusContext(sec2_bus);
            DispatchProbe release{&boot, 1u};
            s_probe = &release;
            boot.HandleInputActionCallListeners(nullptr, 0, rig1.action_map, 4, nullptr, nullptr, dispatch_listener, nullptr);
            REQUIRE(release.observed_listener_slot == 1u);
            REQUIRE(boot.ActiveContextSlot() == 2u);  // Caller context cleanly restored.
            boot.LeaveContext(ambient_slot2);
            REQUIRE(boot.ActiveContextSlot() == 0u);
        }

        const auto stats_mid = boot.InspectInputRouting();
        REQUIRE(stats_mid.listeners_routed == 42u);
        REQUIRE(stats_mid.listeners_context_switches == 42u);
        REQUIRE(stats_mid.listeners_unmatched == 0u);
        REQUIRE(stats_mid.asset_shared_conflicts == 0u);

        // Close and reopen Slot 2: stale InputActionMap from closed Slot 2 must NOT route into reopened Slot 2.
        REQUIRE(boot.DestroySecondaryCompositor(2u));
        DispatchProbe stale_closed{&boot, 0u};
        s_probe = &stale_closed;
        boot.HandleInputActionCallListeners(nullptr, 0, rig2.action_map, 4, nullptr, nullptr, dispatch_listener, nullptr);
        REQUIRE(stale_closed.observed_listener_slot == 0u);
        REQUIRE(boot.InspectInputRouting().listeners_unmatched == 1u);

        env.next_secondary_bus = sec2_reopen_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, make_binding(503, h_link2, h_cam2, h_ui2, h_doc2), &err));
        SessionInputRig rig2_new = build_rig(sec2_reopen_bus, "slot2_reopen");
        boot.HandleActionsAssigned(rig2_new.service, rig2_new.manager, assign_noop, nullptr);

        // Old action_map still stays unmatched; new action_map routes cleanly to reopened Slot 2.
        DispatchProbe stale_after_reopen{&boot, 0u};
        s_probe = &stale_after_reopen;
        boot.HandleInputActionCallListeners(nullptr, 0, rig2.action_map, 4, nullptr, nullptr, dispatch_listener, nullptr);
        REQUIRE(stale_after_reopen.observed_listener_slot == 0u);
        REQUIRE(boot.InspectInputRouting().listeners_unmatched == 2u);

        DispatchProbe reopened_ok{&boot, 2u};
        s_probe = &reopened_ok;
        boot.HandleInputActionCallListeners(nullptr, 0, rig2_new.action_map, 3, nullptr, nullptr, dispatch_listener, nullptr);
        REQUIRE(reopened_ok.observed_listener_slot == 2u);

        // PlayerInput can replace an asset without notifying the assignment service.
        rig1.player_input->completion_cb = rig2_new.asset;
        rig2_new.player_input->completion_cb = rig1.asset;
        DispatchProbe transferred{&boot, 2u};
        s_probe = &transferred;
        boot.HandleInputActionCallListeners(nullptr, 0, rig1.action_map, 3, nullptr, nullptr, dispatch_listener, nullptr);
        REQUIRE(transferred.observed_listener_slot == 2u);
        rig1.player_input->completion_cb = rig1.asset;
        rig2_new.player_input->completion_cb = rig2_new.asset;

        // Shared-asset conflict fails closed: if Slot 2 shares Slot 1's InputActionAsset, do NOT guess a slot.
        rig2_new.player_input->completion_cb = rig1.asset;
        boot.HandleActionsAssigned(rig2_new.service, rig2_new.manager, assign_noop, nullptr);
        const auto conflicts_before = boot.InspectInputRouting().asset_shared_conflicts;
        REQUIRE(conflicts_before >= 1u);
        DispatchProbe shared_probe{&boot, 0u};
        s_probe = &shared_probe;
        boot.HandleInputActionCallListeners(nullptr, 0, rig1.action_map, 3, nullptr, nullptr, dispatch_listener, nullptr);
        REQUIRE(shared_probe.observed_listener_slot == 0u);  // Failed closed (did not guess Slot 1).
        const auto stats_final = boot.InspectInputRouting();
        REQUIRE(stats_final.asset_shared_conflicts > conflicts_before);
        REQUIRE(stats_final.listeners_unmatched == 3u);

        // Neither a retired map nor an ambiguous one may inherit the nested caller's session.
        const auto caller = boot.EnterBusContext(sec1_bus);
        for (auto* map : {rig2.action_map, rig1.action_map, static_cast<FakeObject*>(nullptr)}) {
            DispatchProbe nested{&boot, 0u};
            s_probe = &nested;
            boot.HandleInputActionCallListeners(nullptr, 0, map, 4, nullptr, nullptr, dispatch_listener, nullptr);
            REQUIRE(nested.observed_listener_slot == 0u);
            REQUIRE(boot.ActiveContextSlot() == 1u);
        }
        boot.LeaveContext(caller);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(boot.DestroySecondaryCompositor(2u));
    }
    REQUIRE(env.live_handle_count == caller_handles);
}

void TestReloginTokenWaitAndAuthScreenRecovery() {
    FakeEnv env{};
    FakeEnv::active = &env;

    FakeObject* primary_link = env.MakeObj(&env.cls_other, "link_A");
    FakeObject* sec1_link = env.MakeObj(&env.cls_other, "link_1");
    FakeObject* sec2_link = env.MakeObj(&env.cls_other, "link_2");
    FakeObject* primary_bus = env.MakeObj(&env.cls_event_bus, "bus_A");
    FakeObject* sec1_bus = env.MakeObj(&env.cls_event_bus, "bus_1");
    FakeObject* sec2_bus = env.MakeObj(&env.cls_event_bus, "bus_2");
    FakeObject* sec2_reopen_bus = env.MakeObj(&env.cls_event_bus, "bus_2_reopen");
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

    struct FakeReloginStateMachine {
        std::int32_t state = -1;
        std::int32_t pad = 0;
        void* builder = nullptr;
        void* self_conn = nullptr;
        float elapsed = 0.0f;
        bool token_arrived = false;
        bool empty_token = false;
        float simulated_dt = 0.016f;
        bool reconnected = false;
    };

    static int f_conn_bus = 960;
    static int f_console_bus = 961;
    static int f_console_obj = 962;
    static std::uint64_t s_clock_ms = 10000u;
    s_clock_ms = 10000u;

    auto b = env.MakeBindings();
    b.connection_bus_field = &f_conn_bus;
    b.console_service_bus_field = &f_console_bus;
    b.console_service_console_field = &f_console_obj;
    b.relogin_sm_state_offset = offsetof(FakeReloginStateMachine, state);
    b.relogin_sm_this_offset = offsetof(FakeReloginStateMachine, self_conn);
    b.relogin_sm_elapsed_offset = offsetof(FakeReloginStateMachine, elapsed);
    b.relogin_sm_offsets_valid = true;
    b.monotonic_ms_clock = []() -> std::uint64_t { return s_clock_ms; };

    static auto s_base_get = b.field_get_value;
    s_base_get = b.field_get_value;
    b.field_get_value = [](void* obj, void* field, void* out) {
        auto* f = static_cast<FakeObject*>(obj);
        if (!f || !out) return;
        if (field == &f_conn_bus || field == &f_console_bus) {
            std::memcpy(out, &f->bus, sizeof(void*));
            return;
        }
        if (field == &f_console_obj) {
            std::memcpy(out, &f->console_obj, sizeof(void*));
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
    const std::size_t caller_handles = env.live_handle_count;

    {
        SecondaryCompositorBootstrap boot(b);
        env.observe_bootstrap = &boot;
        boot.RegisterPrimaryCompositor(primary_comp);

        auto make_binding = [](std::int32_t scene, std::uintptr_t link, std::uintptr_t cam,
                               std::uintptr_t ui, std::uintptr_t doc) {
            SecondarySlotViewBinding vb{};
            vb.scene_handle = scene;
            vb.zaap_link_gchandle = link;
            vb.camera_gchandle = cam;
            vb.ui_object_gchandle = ui;
            vb.ui_document_gchandle = doc;
            return vb;
        };

        std::string err;
        env.next_secondary_bus = sec1_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, make_binding(601, h_link1, h_cam1, h_ui1, h_doc1), &err));
        env.next_secondary_bus = sec2_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, make_binding(602, h_link2, h_cam2, h_ui2, h_doc2), &err));

        FakeObject* conn1 = env.MakeObj(&env.cls_other, "pu_1");
        conn1->bus = sec1_bus;
        FakeObject* conn2 = env.MakeObj(&env.cls_other, "pu_2");
        conn2->bus = sec2_bus;

        struct AuthObs {
            SecondaryCompositorBootstrap* boot = nullptr;
            std::size_t last_move_next_slot = 99u;
            bool last_auto_connect = false;
            bool last_show_login_ui = false;
            int auth_ctor_calls = 0;
        };
        static AuthObs* s_obs = nullptr;
        AuthObs obs{&boot};
        s_obs = &obs;

        auto fake_auth_ctor = [](void*, bool auto_connect, bool show_login_ui, const void*) {
            s_obs->last_auto_connect = auto_connect;
            s_obs->last_show_login_ui = show_login_ui;
            ++s_obs->auth_ctor_calls;
        };

        // Mirrors the client's WaitForReloginToken async state machine MoveNext:
        // on state == -1: elapsed = 0, yields (state = 0).
        // on state == 0: elapsed += unscaledDeltaTime; if (!token_arrived && elapsed < 3.0f) yield;
        // else if (token_arrived && !empty_token) reconnect; else emit AuthScreenEvent(false, false).
        auto fake_wait_move_next = [](void* sm_ptr, const void*) {
            auto* sm = static_cast<FakeReloginStateMachine*>(sm_ptr);
            s_obs->last_move_next_slot = s_obs->boot->ActiveContextSlot();
            if (sm->state == -1) {
                sm->elapsed = 0.0f;
                if (!sm->token_arrived) {
                    sm->state = 0;
                    return;
                }
            } else if (sm->state == 0) {
                sm->elapsed += sm->simulated_dt;
                if (!sm->token_arrived && sm->elapsed < 3.0f) {
                    return;
                }
            }
            if (sm->token_arrived && !sm->empty_token) {
                sm->reconnected = true;
            } else {
                s_obs->boot->HandleAuthScreenCtor(
                    nullptr, false, false,
                    [](void*, bool a, bool show, const void*) {
                        s_obs->last_auto_connect = a;
                        s_obs->last_show_login_ui = show;
                        ++s_obs->auth_ctor_calls;
                    },
                    nullptr);
            }
            sm->state = -2;
        };

        // Slot 1 hits a 4.5s GC pause during character switch -> guard absorbs it, token arrives -> clean reconnect!
        FakeReloginStateMachine stack_sm1{};
        stack_sm1.self_conn = conn1;
        boot.HandleReloginTokenWait(&stack_sm1, fake_wait_move_next, nullptr);
        REQUIRE(obs.last_move_next_slot == 1u);
        REQUIRE(stack_sm1.state == 0);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        // Move to pooled heap runner + 4.5s GC pause (well above native 3.0f timeout, inside 8s grace).
        FakeReloginStateMachine heap_sm1 = stack_sm1;
        heap_sm1.simulated_dt = 4.5f;
        s_clock_ms += 4500u;
        boot.HandleReloginTokenWait(&heap_sm1, fake_wait_move_next, nullptr);
        REQUIRE(obs.last_move_next_slot == 1u);
        REQUIRE(heap_sm1.state == 0);  // Must NOT time out during GC spike!
        REQUIRE(obs.auth_ctor_calls == 0);

        // ReloginTokenEvent arrives 500ms later -> reconnects cleanly without showing login form.
        s_clock_ms += 500u;
        heap_sm1.simulated_dt = 0.016f;
        heap_sm1.token_arrived = true;
        boot.HandleReloginTokenWait(&heap_sm1, fake_wait_move_next, nullptr);
        REQUIRE(heap_sm1.state == -2);
        REQUIRE(heap_sm1.reconnected);
        REQUIRE(obs.auth_ctor_calls == 0);
        REQUIRE(boot.InspectRelogin().auth_promoted == 0u);
        REQUIRE(boot.InspectRelogin().timeouts == 0u);

        // Slot 2 genuinely times out after 8000ms -> AuthScreenEvent(false, false) promoted to (false, true)!
        FakeReloginStateMachine sm2{};
        sm2.self_conn = conn2;
        boot.HandleReloginTokenWait(&sm2, fake_wait_move_next, nullptr);
        REQUIRE(obs.last_move_next_slot == 2u);
        REQUIRE(sm2.state == 0);

        s_clock_ms += single_window::adapters::sessions::dofus::kReloginTokenGraceTimeoutMs;
        sm2.simulated_dt = 0.016f;
        boot.HandleReloginTokenWait(&sm2, fake_wait_move_next, nullptr);
        REQUIRE(sm2.state == -2);
        REQUIRE(!sm2.reconnected);
        REQUIRE(obs.auth_ctor_calls == 1);
        REQUIRE(!obs.last_auto_connect && obs.last_show_login_ui);
        REQUIRE(boot.InspectRelogin().timeouts == 1u);
        REQUIRE(boot.InspectRelogin().auth_promoted == 1u);

        // Regression: empty relogin token during normal Launcher relogin (no timeout) triggers
        // LauncherService.GetAuthenticationToken() + AuthScreenEvent(false, false). Must NOT be
        // promoted to (false, true), otherwise the Play/Login screen flashes before Character Select!
        FakeReloginStateMachine sm1_empty{};
        sm1_empty.self_conn = conn1;
        sm1_empty.token_arrived = true;
        sm1_empty.empty_token = true;
        boot.HandleReloginTokenWait(&sm1_empty, fake_wait_move_next, nullptr);
        REQUIRE(sm1_empty.state == -2);
        REQUIRE(obs.auth_ctor_calls == 2);
        REQUIRE(!obs.last_auto_connect && !obs.last_show_login_ui);
        REQUIRE(boot.InspectRelogin().auth_promoted == 1u);
        REQUIRE(boot.InspectRelogin().empty_auth_outside_wait == 1u);

        // Startup AuthScreenEvent(false, false) outside WaitForReloginToken -> untouched, counted separately.
        boot.HandleAuthScreenCtor(nullptr, false, false, fake_auth_ctor, nullptr);
        REQUIRE(obs.auth_ctor_calls == 3);
        REQUIRE(!obs.last_auto_connect && !obs.last_show_login_ui);
        REQUIRE(boot.InspectRelogin().auth_promoted == 1u);
        REQUIRE(boot.InspectRelogin().empty_auth_outside_wait == 2u);

        // Destroy and reopen Slot 2 -> guard is reset cleanly, new relogin gets a full 8s grace window.
        FakeReloginStateMachine sm2_stale{};
        sm2_stale.self_conn = conn2;
        boot.HandleReloginTokenWait(&sm2_stale, fake_wait_move_next, nullptr);
        REQUIRE(sm2_stale.state == 0);
        REQUIRE(boot.DestroySecondaryCompositor(2u));

        s_clock_ms += 10000u;
        env.next_secondary_bus = sec2_reopen_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, make_binding(603, h_link2, h_cam2, h_ui2, h_doc2), &err));
        FakeObject* conn2_new = env.MakeObj(&env.cls_other, "pu_2_new");
        conn2_new->bus = sec2_reopen_bus;
        FakeReloginStateMachine sm2_new{};
        sm2_new.self_conn = conn2_new;
        boot.HandleReloginTokenWait(&sm2_new, fake_wait_move_next, nullptr);
        s_clock_ms += 4000u;
        sm2_new.simulated_dt = 4.0f;
        boot.HandleReloginTokenWait(&sm2_new, fake_wait_move_next, nullptr);
        REQUIRE(sm2_new.state == 0);  // Fresh 8s grace window honored after reopen.

        // A nested screen belonging to another session must not inherit the timeout.
        s_clock_ms += 5000u;
        boot.HandleReloginTokenWait(&sm2_new, [](void*, const void*) {
            auto& host = *s_obs->boot;
            REQUIRE(host.ActiveContextSlot() == 2u);
            {
                ScopedContextGuard scope(&host, host.EnterSlotContext(1u));
                host.HandleAuthScreenCtor(nullptr, false, false,
                    [](void*, bool, bool show, const void*) { REQUIRE(!show); }, nullptr);
            }
            host.HandleAuthScreenCtor(nullptr, false, false,
                [](void*, bool, bool show, const void*) { REQUIRE(show); }, nullptr);
        }, nullptr);

        // Regression: ConsoleService.Reset() during ResetGame ("Changer de personnage/serveur").
        // Secondary sessions lack the host's scene QuantumConsole (would NRE and abort ResetGame
        // before AuthScreenEvent is published), and must never clear the host's global console.
        static int s_console_reset_calls = 0;
        s_console_reset_calls = 0;
        auto fake_console_reset = [](void*, const void*) { ++s_console_reset_calls; };
        FakeObject* host_qc = env.MakeObj(&env.cls_other, "host_quantum_console");

        FakeObject* sec1_console_svc = env.MakeObj(&env.cls_other, "console_svc_1");
        sec1_console_svc->bus = sec1_bus;
        sec1_console_svc->console_obj = nullptr;  // Missing QuantumConsole on secondary session.
        boot.HandleConsoleServiceReset(sec1_console_svc, fake_console_reset, nullptr);
        REQUIRE(s_console_reset_calls == 0);
        REQUIRE(boot.InspectRelogin().console_resets_skipped == 1u);

        FakeObject* sec2_console_svc = env.MakeObj(&env.cls_other, "console_svc_2");
        sec2_console_svc->bus = sec2_reopen_bus;
        sec2_console_svc->console_obj = host_qc;  // Even if populated, secondary must never reset host console.
        boot.HandleConsoleServiceReset(sec2_console_svc, fake_console_reset, nullptr);
        REQUIRE(s_console_reset_calls == 0);
        REQUIRE(boot.InspectRelogin().console_resets_skipped == 2u);

        FakeObject* host_console_svc = env.MakeObj(&env.cls_other, "console_svc_0");
        host_console_svc->bus = primary_bus;
        host_console_svc->console_obj = nullptr;
        boot.HandleConsoleServiceReset(host_console_svc, fake_console_reset, nullptr);
        REQUIRE(s_console_reset_calls == 0);
        REQUIRE(boot.InspectRelogin().console_resets_skipped == 3u);

        host_console_svc->console_obj = host_qc;
        boot.HandleConsoleServiceReset(host_console_svc, fake_console_reset, nullptr);
        REQUIRE(s_console_reset_calls == 1);
        REQUIRE(boot.InspectRelogin().console_resets_skipped == 3u);

        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(boot.DestroySecondaryCompositor(2u));
    }
    REQUIRE(env.live_handle_count == caller_handles);
}

void TestAudioMasterStartForcesSingleWindowMasterWithoutSocketLoop() {
    FakeEnv env;
    struct FakeAudioMaster {
        std::uint8_t is_master = 0u;
    };
    static int f_is_master = 980;
    static std::uint32_t s_fallback_calls = 0u;
    s_fallback_calls = 0u;

    auto b = env.MakeBindings();
    b.audio_master_is_master_field = &f_is_master;
    b.field_set_value = [](void* obj, void* field, void* val) {
        if (obj != nullptr && field == &f_is_master && val != nullptr) {
            static_cast<FakeAudioMaster*>(obj)->is_master = *static_cast<std::uint8_t*>(val);
        }
    };

    SecondaryCompositorBootstrap boot(b);
    FakeAudioMaster slot0_master{};
    FakeAudioMaster slot1_master{};
    FakeAudioMaster slot2_master{};
    auto fallback = [](void*, const void*) { ++s_fallback_calls; };

    boot.HandleAudioMasterStart(&slot0_master, fallback, nullptr);
    boot.HandleAudioMasterStart(&slot1_master, fallback, nullptr);
    boot.HandleAudioMasterStart(&slot2_master, fallback, nullptr);

    REQUIRE(slot0_master.is_master == 1u);
    REQUIRE(slot1_master.is_master == 1u);
    REQUIRE(slot2_master.is_master == 1u);
    REQUIRE(s_fallback_calls == 0u);
    REQUIRE(boot.AudioMasterOverridesCount() == 3u);

    // Null instance falls back safely without crashing.
    boot.HandleAudioMasterStart(nullptr, fallback, nullptr);
    REQUIRE(s_fallback_calls == 1u);
}

void TestAnimatedAndVfxSoundContextRoutingFromNeutralPlayerLoop() {
    FakeEnv env;
    FakeEnv::active = &env;
    struct FakeAnimatedEntity {
        void* game_object = nullptr;
    };
    struct FakeAnimatedSoundSm {
        std::int32_t state = -1;
        void* self_animated = nullptr;
    };
    struct FakeComponent {
        void* klass = nullptr;
        void* game_object = nullptr;
    };
    struct FakeAudioExc {
        int code = 0;
    };
    static int cls_vfx_comp = 991;
    static int f_anim_go = 992;
    static FakeObject* s_delegate_slot0 = nullptr;
    static FakeObject* s_delegate_slot1 = nullptr;
    static FakeObject* s_delegate_slot2 = nullptr;

    FakeObject* primary_link = env.MakeObj(&env.cls_other, "link_A");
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
    b.component_class = &cls_vfx_comp;
    b.animated_entity_object_field = &f_anim_go;
    b.animated_sound_sm_is_valuetype = true;
    b.animated_sound_sm_this_offset = offsetof(FakeAnimatedSoundSm, self_animated);
    auto orig_field_get = b.field_get_value;
    static decltype(orig_field_get) s_orig_field_get = nullptr;
    s_orig_field_get = orig_field_get;
    b.field_get_value = [](void* obj, void* field, void* out_val) {
        if (field == &f_anim_go) {
            void* go = obj ? static_cast<FakeAnimatedEntity*>(obj)->game_object : nullptr;
            std::memcpy(out_val, &go, sizeof(go));
            return;
        }
        s_orig_field_get(obj, field, out_val);
    };
    b.object_get_class = [](void* obj) -> void* {
        if (obj == nullptr) return nullptr;
        return *static_cast<void**>(obj);
    };
    b.class_is_assignable_from = [](void* base, void* derived) -> bool {
        return base != nullptr && base == derived;
    };
    b.component_get_game_object = [](void* comp, const void*) -> void* {
        return comp ? static_cast<FakeComponent*>(comp)->game_object : nullptr;
    };
    b.game_object_get_scene = [](void* go, const void*) -> std::int32_t {
        return go ? static_cast<FakeObject*>(go)->moved_to_scene : 0;
    };
    b.object_is_alive = [](void* obj, const void*) -> bool {
        return obj != nullptr;
    };

    FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "primary_comp");
    FakeObject* primary_bus = env.MakeObj(&env.cls_event_bus, "primary_bus");
    primary_comp->bus = primary_bus;
    primary_comp->is_running = 1u;
    FakeObject* sec1_bus = env.MakeObj(&env.cls_event_bus, "sec1_bus");
    FakeObject* sec2_bus = env.MakeObj(&env.cls_event_bus, "sec2_bus");
    s_delegate_slot0 = env.MakeObj(&env.cls_delegate, "play_sound_slot0");
    s_delegate_slot1 = env.MakeObj(&env.cls_delegate, "play_sound_slot1");
    s_delegate_slot2 = env.MakeObj(&env.cls_delegate, "play_sound_slot2");
    env.static_iso_map_root = s_delegate_slot0;

    auto make_view = [&](std::int32_t scene) {
        FakeObject* doc = env.MakeObj(&env.cls_other, "doc");
        doc->root_element = env.MakeObj(&env.cls_other, "root");
        SecondarySlotViewBinding v{};
        v.scene_handle = scene;
        v.zaap_link_gchandle = env.Pin(env.MakeObj(&env.cls_other, "link"));
        v.camera_gchandle = env.Pin(env.MakeObj(&env.cls_other, "cam"));
        v.ui_object_gchandle = env.Pin(env.MakeObj(&env.cls_game_object, "ui"));
        v.ui_document_gchandle = env.Pin(doc);
        return v;
    };

    {
        SecondaryCompositorBootstrap boot(b);
        env.observe_bootstrap = &boot;
        REQUIRE(boot.RegisterStaticIsolationRefField(
            &env.cls_isolated_world, &env.f_iso_map_root, &env.cls_delegate, false, false, false));
        boot.RegisterPrimaryCompositor(primary_comp);

        std::string err;
        env.next_secondary_bus = sec1_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, make_view(701), &err));
        env.next_secondary_bus = sec2_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, make_view(702), &err));

        // Seed isolated PlaySoundDelegate per slot (simulating AudioService.InitializeAudioManager).
        {
            const auto t1 = boot.EnterBusContext(sec1_bus);
            env.static_iso_map_root = s_delegate_slot1;
            boot.LeaveContext(t1);
            const auto t2 = boot.EnterBusContext(sec2_bus);
            env.static_iso_map_root = s_delegate_slot2;
            boot.LeaveContext(t2);
        }
        REQUIRE(boot.ActiveContextSlot() == 0u);
        REQUIRE(env.static_iso_map_root == s_delegate_slot0);

        // Footstep sound triggered from neutral PlayerLoop (slot 0) on Slot 1's Animated entity
        //    must enter Slot 1 (seeing Slot 1's PlaySoundDelegate) and restore Slot 0 afterward.
        FakeObject* go1 = env.MakeObj(&env.cls_game_object, "avatar_slot1");
        go1->moved_to_scene = 701;
        FakeAnimatedEntity anim1{go1};
        FakeAnimatedSoundSm sm1{-1, &anim1};

        static SecondaryCompositorBootstrap* s_boot = nullptr;
        static std::size_t s_seen_slot = 99u;
        static void* s_seen_delegate = nullptr;
        s_boot = &boot;
        s_seen_slot = 99u;
        s_seen_delegate = nullptr;
        auto observe_cb = [](void*, const void*) {
            s_seen_slot = s_boot->ActiveContextSlot();
            s_seen_delegate = FakeEnv::active->static_iso_map_root;
        };

        boot.HandleAnimatedSoundTrigger(&sm1, observe_cb, nullptr);
        REQUIRE(s_seen_slot == 1u);
        REQUIRE(s_seen_delegate == s_delegate_slot1);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        REQUIRE(env.static_iso_map_root == s_delegate_slot0);
        REQUIRE(boot.AudioAnimatedSoundsRoutedCount() == 1u);

        // Slot 2 Animated entity routes to Slot 2.
        FakeObject* go2 = env.MakeObj(&env.cls_game_object, "avatar_slot2");
        go2->moved_to_scene = 702;
        FakeAnimatedEntity anim2{go2};
        FakeAnimatedSoundSm sm2{-1, &anim2};
        boot.HandleAnimatedSoundTrigger(&sm2, observe_cb, nullptr);
        REQUIRE(s_seen_slot == 2u);
        REQUIRE(s_seen_delegate == s_delegate_slot2);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        REQUIRE(boot.AudioAnimatedSoundsRoutedCount() == 2u);

        // Unowned/neutral entity does NOT downgrade an active Slot 1 context.
        FakeObject* go0 = env.MakeObj(&env.cls_game_object, "neutral_anim");
        go0->moved_to_scene = 1;
        FakeAnimatedEntity anim0{go0};
        FakeAnimatedSoundSm sm0{-1, &anim0};
        {
            const auto t1 = boot.EnterBusContext(sec1_bus);
            boot.HandleAnimatedSoundTrigger(&sm0, observe_cb, nullptr);
            REQUIRE(s_seen_slot == 1u);
            REQUIRE(s_seen_delegate == s_delegate_slot1);
            REQUIRE(boot.AudioAnimatedSoundsRoutedCount() == 2u);
            boot.LeaveContext(t1);
        }

        // VfxSoundEvents.Update from neutral PlayerLoop routes to VFX GameObject's scene slot.
        FakeObject* vfx_go1 = env.MakeObj(&env.cls_game_object, "vfx_slot1");
        vfx_go1->moved_to_scene = 701;
        FakeComponent vfx_comp1{&cls_vfx_comp, vfx_go1};
        s_seen_slot = 99u;
        s_seen_delegate = nullptr;
        boot.HandleVfxSoundUpdate(&vfx_comp1, observe_cb, nullptr);
        REQUIRE(s_seen_slot == 1u);
        REQUIRE(s_seen_delegate == s_delegate_slot1);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        REQUIRE(boot.AudioVfxSoundsRoutedCount() == 1u);

        // Core.Services.Fight.InputChecker.Update routes visible slot into its context
        //     and suppresses hidden background slots so foreground input never leaks into them.
        boot.SetVisibleSlot(1u);
        FakeObject* ic_go1 = env.MakeObj(&env.cls_game_object, "ic_slot1");
        ic_go1->moved_to_scene = 701;
        FakeComponent ic_comp1{&cls_vfx_comp, ic_go1};
        FakeObject* ic_go2 = env.MakeObj(&env.cls_game_object, "ic_slot2");
        ic_go2->moved_to_scene = 702;
        FakeComponent ic_comp2{&cls_vfx_comp, ic_go2};

        s_seen_slot = 99u;
        s_seen_delegate = nullptr;
        boot.HandleFightInputCheckerUpdate(&ic_comp1, observe_cb, nullptr);
        REQUIRE(s_seen_slot == 1u);
        REQUIRE(s_seen_delegate == s_delegate_slot1);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        REQUIRE(boot.FightInputCheckerRoutedCount() == 1u);
        REQUIRE(boot.FightInputCheckerSuppressedCount() == 0u);

        s_seen_slot = 99u;
        boot.HandleFightInputCheckerUpdate(&ic_comp2, observe_cb, nullptr);
        REQUIRE(s_seen_slot == 99u);  // Suppressed while slot 2 is hidden.
        REQUIRE(boot.ActiveContextSlot() == 0u);
        REQUIRE(boot.FightInputCheckerSuppressedCount() == 1u);

        // Switching focus to slot 2 flips routing/suppression immediately.
        boot.SetVisibleSlot(2u);
        s_seen_slot = 99u;
        s_seen_delegate = nullptr;
        boot.HandleFightInputCheckerUpdate(&ic_comp2, observe_cb, nullptr);
        REQUIRE(s_seen_slot == 2u);
        REQUIRE(s_seen_delegate == s_delegate_slot2);
        REQUIRE(boot.FightInputCheckerRoutedCount() == 2u);
        boot.SetVisibleSlot(1u);

        // Managed exception inside either handler propagates and restores neutral context.
        bool caught = false;
        try {
            boot.HandleAnimatedSoundTrigger(&sm1, [](void*, const void*) {
                throw FakeAudioExc{11};
            }, nullptr);
        } catch (const FakeAudioExc& e) {
            caught = (e.code == 11);
        }
        REQUIRE(caught);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        caught = false;
        try {
            boot.HandleVfxSoundUpdate(&vfx_comp1, [](void*, const void*) {
                throw FakeAudioExc{12};
            }, nullptr);
        } catch (const FakeAudioExc& e) {
            caught = (e.code == 12);
        }
        REQUIRE(caught);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(boot.DestroySecondaryCompositor(2u));
    }
}

void TestPanelUpdatesScopedAndOptionsPersistenceAndLiveGlobalSync() {
    using namespace single_window::core::sessions;

    // Verify portable Core OptionsSyncPolicy rules directly.
    REQUIRE(!ShouldAllowOptionSave(SessionPersistenceRole::AccountlessShell));
    REQUIRE(ShouldAllowOptionSave(SessionPersistenceRole::PlayerSession));
    REQUIRE(!ShouldCreateOptionsBackup(SessionPersistenceRole::AccountlessShell, true, false));
    REQUIRE(!ShouldCreateOptionsBackup(SessionPersistenceRole::PlayerSession, false, false));
    REQUIRE(!ShouldCreateOptionsBackup(SessionPersistenceRole::PlayerSession, true, true));
    REQUIRE(ShouldCreateOptionsBackup(SessionPersistenceRole::PlayerSession, true, false));
    REQUIRE(ShouldPropagateOptionChange(
        SessionPersistenceRole::PlayerSession, OptionScope::Computer, false, true));
    REQUIRE(!ShouldPropagateOptionChange(
        SessionPersistenceRole::AccountlessShell, OptionScope::Computer, false, true));
    REQUIRE(!ShouldPropagateOptionChange(
        SessionPersistenceRole::PlayerSession, OptionScope::Account, false, true));
    REQUIRE(!ShouldPropagateOptionChange(
        SessionPersistenceRole::PlayerSession, OptionScope::Character, false, true));
    REQUIRE(!ShouldPropagateOptionChange(
        SessionPersistenceRole::PlayerSession, OptionScope::Computer, true, true));
    REQUIRE(!ShouldPropagateOptionChange(
        SessionPersistenceRole::PlayerSession, OptionScope::Computer, false, false));
    REQUIRE(ShouldPromotePlayerConnectedForOptionsTab(true, false));
    REQUIRE(!ShouldPromotePlayerConnectedForOptionsTab(true, true));
    REQUIRE(!ShouldPromotePlayerConnectedForOptionsTab(false, false));

    FakeEnv env{};
    FakeEnv::active = &env;

    FakeObject* primary_link = env.MakeObj(&env.cls_other, "link_0");
    FakeObject* primary_bus = env.MakeObj(&env.cls_event_bus, "bus_0");
    FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "comp_0");
    primary_comp->bus = primary_bus;
    primary_comp->is_running = 1u;

    FakeObject* sec1_link = env.MakeObj(&env.cls_other, "link_1");
    FakeObject* sec1_bus = env.MakeObj(&env.cls_event_bus, "bus_1");
    FakeObject* sec1_cam = env.MakeObj(&env.cls_other, "cam_1");
    FakeObject* sec1_ui_go = env.MakeObj(&env.cls_game_object, "ui_1");
    FakeObject* sec1_doc = env.MakeObj(&env.cls_other, "doc_1");
    FakeObject* sec1_root = env.MakeObj(&env.cls_other, "root_1");
    FakeObject* sec1_panel = env.MakeObj(&env.cls_other, "panel_1");
    sec1_doc->root_element = sec1_root;
    sec1_root->registry = sec1_panel;

    FakeObject* sec2_link = env.MakeObj(&env.cls_other, "link_2");
    FakeObject* sec2_bus = env.MakeObj(&env.cls_event_bus, "bus_2");
    FakeObject* sec2_cam = env.MakeObj(&env.cls_other, "cam_2");
    FakeObject* sec2_ui_go = env.MakeObj(&env.cls_game_object, "ui_2");
    FakeObject* sec2_doc = env.MakeObj(&env.cls_other, "doc_2");
    FakeObject* sec2_root = env.MakeObj(&env.cls_other, "root_2");
    FakeObject* sec2_panel = env.MakeObj(&env.cls_other, "panel_2");
    sec2_doc->root_element = sec2_root;
    sec2_root->registry = sec2_panel;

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

    // Fake option containers & OptionJson<T> objects (bool, int, slider, account-scoped).
    struct FakeOption {
        std::int32_t scope = 0;
        std::uint8_t bool_val = 0u;
        std::int32_t int_val = 60;
        void* slider_val = nullptr;
    };
    struct FakeSliderValue {
        std::uint8_t is_mute = 0u;
        std::int32_t value = 50;
    };
    struct FakeContainer {
        FakeOption* vsync = nullptr;
        FakeOption* fps = nullptr;
        FakeOption* volume_music = nullptr;
        FakeOption* account_opt = nullptr;
    };
    struct FakeOptionsService {
        void* bus = nullptr;
        FakeContainer* game_container = nullptr;
    };

    static int f_opt_bus = 5001, f_opt_game = 5002;
    static int f_c_vsync = 5003, f_c_fps = 5004, f_c_vol = 5005, f_c_acct = 5006;
    static int f_opt_scope = 5007, f_opt_bool = 5008, f_opt_int = 5009, f_opt_slider = 5010;
    static int f_sv_mute = 5011, f_sv_val = 5012, cls_sv = 5013;
    static int m_set_bool = 5014, m_set_int = 5015, m_set_slider = 5016, m_save_all = 5017;

    struct OptTestState {
        std::vector<std::unique_ptr<FakeSliderValue>> sliders{};
        SecondaryCompositorBootstrap* boot = nullptr;
        int set_bool_invokes = 0;
        int set_int_invokes = 0;
        int set_slider_invokes = 0;
        int save_all_invokes = 0;
        std::size_t last_invoke_slot = 99u;
    };
    static OptTestState* s_ot = nullptr;
    OptTestState ot{};
    s_ot = &ot;

    auto b = env.MakeBindings();
    b.new_weak_handle = b.gchandle_new;
    b.visual_element_get_panel = [](void* ve, const void*) -> void* {
        return ve ? static_cast<FakeObject*>(ve)->registry : nullptr;
    };
    b.options_bus_field = &f_opt_bus;
    b.option_container_fields = {&f_opt_game, nullptr};
    b.option_fields = {
        {&f_opt_game, &f_c_vsync, &f_opt_scope},
        {&f_opt_game, &f_c_fps, &f_opt_scope},
        {&f_opt_game, &f_c_vol, &f_opt_scope},
        {&f_opt_game, &f_c_acct, &f_opt_scope},
    };
    b.shared_options = {
        {&f_c_vsync, &f_opt_bool, &f_opt_scope, &m_set_bool, SharedOptionKind::Boolean},
        {&f_c_fps, &f_opt_int, &f_opt_scope, &m_set_int, SharedOptionKind::Integer},
        {&f_c_vol, &f_opt_slider, &f_opt_scope, &m_set_slider, SharedOptionKind::Slider},
    };
    b.options_save_all_method = &m_save_all;
    b.slider_value_class = &cls_sv;
    b.slider_mute_field = &f_sv_mute;
    b.slider_value_field = &f_sv_val;
    b.option_tab_is_visual_element = true;

    static auto s_base_get = b.field_get_value;
    s_base_get = b.field_get_value;
    b.field_get_value = [](void* obj, void* field, void* out_val) {
        if (field == &f_opt_bus) {
            *static_cast<void**>(out_val) = static_cast<FakeOptionsService*>(obj)->bus;
            return;
        }
        if (field == &f_opt_game) {
            *static_cast<void**>(out_val) = static_cast<FakeOptionsService*>(obj)->game_container;
            return;
        }
        if (field == &f_c_vsync) {
            *static_cast<void**>(out_val) = static_cast<FakeContainer*>(obj)->vsync;
            return;
        }
        if (field == &f_c_fps) {
            *static_cast<void**>(out_val) = static_cast<FakeContainer*>(obj)->fps;
            return;
        }
        if (field == &f_c_vol) {
            *static_cast<void**>(out_val) = static_cast<FakeContainer*>(obj)->volume_music;
            return;
        }
        if (field == &f_c_acct) {
            *static_cast<void**>(out_val) = static_cast<FakeContainer*>(obj)->account_opt;
            return;
        }
        if (field == &f_opt_scope) {
            *static_cast<std::int32_t*>(out_val) = static_cast<FakeOption*>(obj)->scope;
            return;
        }
        if (field == &f_opt_bool) {
            *static_cast<std::uint8_t*>(out_val) = static_cast<FakeOption*>(obj)->bool_val;
            return;
        }
        if (field == &f_opt_int) {
            *static_cast<std::int32_t*>(out_val) = static_cast<FakeOption*>(obj)->int_val;
            return;
        }
        if (field == &f_opt_slider) {
            *static_cast<void**>(out_val) = static_cast<FakeOption*>(obj)->slider_val;
            return;
        }
        if (field == &f_sv_mute) {
            *static_cast<std::uint8_t*>(out_val) = static_cast<FakeSliderValue*>(obj)->is_mute;
            return;
        }
        if (field == &f_sv_val) {
            *static_cast<std::int32_t*>(out_val) = static_cast<FakeSliderValue*>(obj)->value;
            return;
        }
        s_base_get(obj, field, out_val);
    };

    static auto s_base_set = b.field_set_value;
    s_base_set = b.field_set_value;
    b.field_set_value = [](void* obj, void* field, void* val) {
        if (field == &f_sv_mute) {
            static_cast<FakeSliderValue*>(obj)->is_mute = *static_cast<std::uint8_t*>(val);
            return;
        }
        if (field == &f_sv_val) {
            static_cast<FakeSliderValue*>(obj)->value = *static_cast<std::int32_t*>(val);
            return;
        }
        if (s_base_set) s_base_set(obj, field, val);
    };

    static auto s_base_new = b.object_new;
    s_base_new = b.object_new;
    b.object_new = [](void* cls) -> void* {
        if (cls == &cls_sv) {
            s_ot->sliders.push_back(std::make_unique<FakeSliderValue>());
            return s_ot->sliders.back().get();
        }
        return s_base_new(cls);
    };

    static auto s_base_invoke = b.runtime_invoke;
    s_base_invoke = b.runtime_invoke;
    b.runtime_invoke = [](const void* method, void* obj, void** params, void** exc) -> void* {
        if (exc) *exc = nullptr;
        if (method == &m_set_bool) {
            s_ot->last_invoke_slot = s_ot->boot->ActiveContextSlot();
            ++s_ot->set_bool_invokes;
            // Re-enter HandleOptionWrite as real IL2CPP set_property would; re-entrancy guard must stop recursion.
            const std::uint8_t v = *static_cast<std::uint8_t*>(params[0]);
            s_ot->boot->HandleOptionWrite(
                obj, v,
                [](void* opt, std::uintptr_t val, const void*) {
                    static_cast<FakeOption*>(opt)->bool_val = static_cast<std::uint8_t>(val);
                },
                nullptr);
            return nullptr;
        }
        if (method == &m_set_int) {
            s_ot->last_invoke_slot = s_ot->boot->ActiveContextSlot();
            ++s_ot->set_int_invokes;
            if (static_cast<FakeOption*>(obj)->int_val == -777) {
                if (exc) *exc = obj;
                return nullptr;
            }
            static_cast<FakeOption*>(obj)->int_val = *static_cast<std::int32_t*>(params[0]);
            return nullptr;
        }
        if (method == &m_set_slider) {
            s_ot->last_invoke_slot = s_ot->boot->ActiveContextSlot();
            ++s_ot->set_slider_invokes;
            static_cast<FakeOption*>(obj)->slider_val = params[0];
            return nullptr;
        }
        if (method == &m_save_all) {
            s_ot->last_invoke_slot = s_ot->boot->ActiveContextSlot();
            ++s_ot->save_all_invokes;
            return nullptr;
        }
        return s_base_invoke(method, obj, params, exc);
    };

    {
        SecondaryCompositorBootstrap boot(b);
        ot.boot = &boot;
        env.observe_bootstrap = &boot;
        boot.SetNeutralHostMode(true);
        boot.RegisterPrimaryCompositor(primary_comp);

    auto make_bind = [&](FakeObject* link, FakeObject* cam, FakeObject* ui_go, FakeObject* doc, std::int32_t sc) {
        SecondarySlotViewBinding vb{};
        vb.scene_handle = sc;
        vb.zaap_link_gchandle = env.Pin(link);
        vb.camera_gchandle = env.Pin(cam);
        vb.ui_object_gchandle = env.Pin(ui_go);
        vb.ui_document_gchandle = env.Pin(doc);
        return vb;
    };

    std::string err;
    env.next_secondary_bus = sec1_bus;
    REQUIRE(boot.SpawnSecondaryCompositor(1u, make_bind(sec1_link, sec1_cam, sec1_ui_go, sec1_doc, 201), &err));
    env.next_secondary_bus = sec2_bus;
    REQUIRE(boot.SpawnSecondaryCompositor(2u, make_bind(sec2_link, sec2_cam, sec2_ui_go, sec2_doc, 202), &err));

    // Regression: UI Toolkit panel updates/repaints (e.g. MarketPrice AreaChartElement.DrawHover)
    // run from neutral slot 0 and must enter the owning panel's slot context cleanly.
    static std::size_t s_panel_ctx = 99u;
    s_panel_ctx = 99u;
    REQUIRE(boot.ActiveContextSlot() == 0u);
    boot.HandlePanelScopedZeroArg(
        sec1_panel,
        [](void*, const void*) { s_panel_ctx = s_ot->boot->ActiveContextSlot(); },
        nullptr);
    REQUIRE(s_panel_ctx == 1u);
    REQUIRE(boot.ActiveContextSlot() == 0u);

    s_panel_ctx = 99u;
    boot.HandlePanelRepaint(
        sec2_panel, nullptr,
        [](void*, void*, const void*) { s_panel_ctx = s_ot->boot->ActiveContextSlot(); },
        nullptr);
    REQUIRE(s_panel_ctx == 2u);
    REQUIRE(boot.ActiveContextSlot() == 0u);
    REQUIRE(boot.PanelUpdatesScopedCount() == 2u);

    // Even when slot 1 is visible, hidden slot 2 panel updates and repaints must continue
    // executing in slot 2's isolated context so Unity UI Toolkit processes root.visible = false
    // transitions cleanly without ghosting B's UI onto A.
    boot.SetVisibleSlot(1u);
    s_panel_ctx = 99u;
    boot.HandlePanelRepaint(
        sec2_panel, nullptr,
        [](void*, void*, const void*) { s_panel_ctx = s_ot->boot->ActiveContextSlot(); },
        nullptr);
    REQUIRE(s_panel_ctx == 2u);
    REQUIRE(boot.ActiveContextSlot() == 0u);
    boot.SetVisibleSlot(0u);

    // Options persistence: neutral slot 0 saves skipped; secondary saves isolated.
    FakeSliderValue sv0{0u, 10}, sv1{0u, 50}, sv2{0u, 50};
    FakeOption opt0_vsync{0, 0u, 0, nullptr};
    FakeOption opt1_vsync{0, 0u, 0, nullptr}, opt1_fps{0, 0u, 60, nullptr}, opt1_vol{0, 0u, 0, &sv1}, opt1_acct{1, 0u, 10, nullptr};
    FakeOption opt2_vsync{0, 0u, 0, nullptr}, opt2_fps{0, 0u, 60, nullptr}, opt2_vol{0, 0u, 0, &sv2}, opt2_acct{1, 0u, 20, nullptr};
    FakeContainer c0{&opt0_vsync, nullptr, nullptr, nullptr};
    FakeContainer c1{&opt1_vsync, &opt1_fps, &opt1_vol, &opt1_acct};
    FakeContainer c2{&opt2_vsync, &opt2_fps, &opt2_vol, &opt2_acct};
    FakeOptionsService svc0{primary_bus, &c0};
    FakeOptionsService svc1{sec1_bus, &c1};
    FakeOptionsService svc2{sec2_bus, &c2};
    (void)sv0;

    boot.HandleOptionsLoadAll(&svc1, 0, nullptr, nullptr);
    boot.HandleOptionsLoadAll(&svc2, 0, nullptr, nullptr);

    static int s_save_calls = 0;
    static std::size_t s_save_slot = 99u;
    s_save_calls = 0;
    // Neutral slot 0 SaveAll, OnGameStopped, and ContainerSave are skipped in neutral mode.
    boot.HandleOptionsSaveAll(&svc0, false, [](void*, bool, const void*) { ++s_save_calls; }, nullptr);
    boot.HandleOptionsGameStopped(&svc0, nullptr, [](void*, void*, const void*) { ++s_save_calls; }, nullptr);
    boot.HandleOptionsContainerSave(&c0, [](void*, const void*) { ++s_save_calls; }, nullptr);
    REQUIRE(s_save_calls == 0);
    REQUIRE(boot.InspectOptionsStats().neutral_saves_skipped == 3u);

    // Secondary container save isolates into slot 1's context.
    boot.HandleOptionsContainerSave(
        &c1,
        [](void*, const void*) {
            ++s_save_calls;
            s_save_slot = s_ot->boot->ActiveContextSlot();
        },
        nullptr);
    REQUIRE(s_save_calls == 1);
    REQUIRE(s_save_slot == 1u);
    REQUIRE(boot.InspectOptionsStats().container_saves_isolated == 1u);

    // While sibling session 2 is active, SaveAllOptionsManager(createBackup=true) on slot 1
    // still saves JSON options in slot 1's context but defers the blocking directory backup.
    static bool s_last_backup_arg = true;
    s_last_backup_arg = true;
    boot.HandleOptionsSaveAll(
        &svc1, true,
        [](void*, bool backup, const void*) {
            ++s_save_calls;
            s_last_backup_arg = backup;
            s_save_slot = s_ot->boot->ActiveContextSlot();
        },
        nullptr);
    REQUIRE(s_save_calls == 2);
    REQUIRE(s_save_slot == 1u);
    REQUIRE(!s_last_backup_arg);
    REQUIRE(boot.InspectOptionsStats().backups_deferred_while_active == 1u);

    // Live global option sync: Computer-scoped allowlisted Bool, Int, Slider propagate 1 -> 2;
    // Account-scoped option stays strictly independent.
    boot.HandleOptionWrite(
        &opt1_vsync, 1u,
        [](void* opt, std::uintptr_t v, const void*) { static_cast<FakeOption*>(opt)->bool_val = static_cast<std::uint8_t>(v); },
        nullptr);
    REQUIRE(opt1_vsync.bool_val == 1u);
    REQUIRE(opt2_vsync.bool_val == 1u);
    REQUIRE(ot.set_bool_invokes == 1);  // No infinite recursion!
    REQUIRE(ot.last_invoke_slot == 2u);

    boot.HandleOptionWrite(
        &opt1_fps, 144u,
        [](void* opt, std::uintptr_t v, const void*) { static_cast<FakeOption*>(opt)->int_val = static_cast<std::int32_t>(v); },
        nullptr);
    REQUIRE(opt2_fps.int_val == 144);
    REQUIRE(ot.set_int_invokes == 1);

    FakeSliderValue new_sv1{1u, 85};
    boot.HandleOptionWrite(
        &opt1_vol, reinterpret_cast<std::uintptr_t>(&new_sv1),
        [](void* opt, std::uintptr_t v, const void*) { static_cast<FakeOption*>(opt)->slider_val = reinterpret_cast<void*>(v); },
        nullptr);
    REQUIRE(ot.set_slider_invokes == 1);
    auto* propagated_sv = static_cast<FakeSliderValue*>(opt2_vol.slider_val);
    REQUIRE(propagated_sv != nullptr && propagated_sv != &new_sv1);
    REQUIRE(propagated_sv->is_mute == 1u && propagated_sv->value == 85);

    // Account-scoped option (scope == 1) must NOT propagate to slot 2.
    boot.HandleOptionWrite(
        &opt1_acct, 99u,
        [](void* opt, std::uintptr_t v, const void*) { static_cast<FakeOption*>(opt)->int_val = static_cast<std::int32_t>(v); },
        nullptr);
    REQUIRE(opt1_acct.int_val == 99);
    REQUIRE(opt2_acct.int_val == 20);
    REQUIRE(boot.InspectOptionsStats().global_option_syncs == 3u);

    // A -> B & C where B fails to write: C STILL updates cleanly,
    // failure and divergence are explicitly counted, and unchanged writes are distinguished.
    {
        FakeObject* bus3 = env.MakeObj(&env.cls_event_bus, "sec_bus_3_opt");
        env.next_secondary_bus = bus3;
        REQUIRE(boot.SpawnSecondaryCompositor(
            3u,
            make_bind(env.MakeObj(&env.cls_other, "link3"),
                      env.MakeObj(&env.cls_other, "cam3"),
                      env.MakeObj(&env.cls_game_object, "ui3"),
                      env.MakeObj(&env.cls_other, "doc3"),
                      303),
            &err));
        FakeOption opt3_vsync{0, 1u, 0, nullptr};
        FakeOption opt3_fps{0, 0u, 60, nullptr};
        FakeOption opt3_vol{0, 0u, 0, nullptr};
        FakeOption opt3_acct{1, 0u, 30, nullptr};
        FakeContainer c3{&opt3_vsync, &opt3_fps, &opt3_vol, &opt3_acct};
        FakeOptionsService svc3{bus3, &c3};
        boot.HandleOptionsLoadAll(&svc3, 0, nullptr, nullptr);

        // Sentinel -777 makes slot 2 (B) fail m_set_int with an exception; slot 3 (C) must still update!
        opt2_fps.int_val = -777;
        boot.HandleOptionWrite(
            &opt1_fps, 120u,
            [](void* opt, std::uintptr_t v, const void*) {
                static_cast<FakeOption*>(opt)->int_val = static_cast<std::int32_t>(v);
            },
            nullptr);
        REQUIRE(opt1_fps.int_val == 120);
        REQUIRE(opt2_fps.int_val == -777);  // B failed to apply
        REQUIRE(opt3_fps.int_val == 120);   // C still received the update!
        REQUIRE(boot.InspectOptionsStats().global_option_sync_failures == 1u);
        REQUIRE(boot.InspectOptionsStats().global_option_sync_divergences == 1u);
        REQUIRE(boot.InspectOptionsStats().global_option_syncs == 4u);

        // Re-writing same value (120) on A with B restored to 120 counts unchanged (not failure).
        opt2_fps.int_val = 120;
        const auto unchanged_before = boot.InspectOptionsStats().global_option_sync_unchanged;
        boot.HandleOptionWrite(
            &opt1_fps, 120u,
            [](void* opt, std::uintptr_t v, const void*) {
                static_cast<FakeOption*>(opt)->int_val = static_cast<std::int32_t>(v);
            },
            nullptr);
        REQUIRE(boot.InspectOptionsStats().global_option_sync_unchanged == unchanged_before + 2u);
        REQUIRE(boot.InspectOptionsStats().global_option_sync_failures == 1u);
        REQUIRE(boot.DestroySecondaryCompositor(3u));
    }

    // OptionTabUi.Init restores playerConnected when character options are loaded on slot 1.
    {
        const auto tok = boot.EnterSlotContext(1u);
        env.static_opt_flags[2] = 1u;
        boot.LeaveContext(tok);
    }
    FakeObject* tab1 = env.MakeObj(&env.cls_other, "option_tab_1");
    tab1->registry = sec1_panel;
    static bool s_tab_connected = false;
    static std::size_t s_tab_slot = 99u;
    s_tab_connected = false;
    s_tab_slot = 99u;
    boot.HandleOptionsTabInit(
        tab1, false, /*player_connected=*/false, 0,
        [](void*, bool, bool connected, std::int32_t, const void*) {
            s_tab_connected = connected;
            s_tab_slot = s_ot->boot->ActiveContextSlot();
        },
        nullptr);
    REQUIRE(s_tab_connected);
    REQUIRE(s_tab_slot == 1u);
    REQUIRE(boot.InspectOptionsStats().options_tab_restored == 1u);

    // SaveSlotOptions persists slot 1 cleanly in slot 1's context before shutdown teardown.
    REQUIRE(boot.SaveSlotOptions(1u));
    REQUIRE(ot.save_all_invokes == 1);
    REQUIRE(ot.last_invoke_slot == 1u);
    REQUIRE(boot.InspectOptionsStats().shutdown_saves == 1u);

        REQUIRE(boot.DestroySecondaryCompositor(2u));
        // A destroyed secondary slot or an uncaptured bus in neutral mode must also be blocked
        // from writing options to disk.
        const auto skipped_before_extra = boot.InspectOptionsStats().neutral_saves_skipped;
        int blocked_extra_calls = 0;
        static int* s_blocked_extra_calls = nullptr;
        s_blocked_extra_calls = &blocked_extra_calls;
        FakeOptionsService svc_unknown{env.MakeObj(&env.cls_event_bus, "bus_unknown"), &c0};
        boot.HandleOptionsSaveAll(
            &svc2, true, [](void*, bool, const void*) { ++(*s_blocked_extra_calls); }, nullptr);
        boot.HandleOptionsGameStopped(
            &svc_unknown, nullptr, [](void*, void*, const void*) { ++(*s_blocked_extra_calls); }, nullptr);
        REQUIRE(blocked_extra_calls == 0);
        REQUIRE(boot.InspectOptionsStats().neutral_saves_skipped == skipped_before_extra + 2u);

        // Once no sibling player session remains active, createBackup=true is preserved.
        s_last_backup_arg = false;
        boot.HandleOptionsSaveAll(
            &svc1, true,
            [](void*, bool backup, const void*) {
                ++s_save_calls;
                s_last_backup_arg = backup;
            },
            nullptr);
        REQUIRE(s_last_backup_arg);
        REQUIRE(boot.InspectOptionsStats().backups_deferred_while_active == 1u);
        REQUIRE(boot.DestroySecondaryCompositor(1u));
    }
    FakeEnv::active = nullptr;
}

void TestCursorResetOnTabSwitchAndBackgroundGuard() {
    FakeEnv env{};
    FakeEnv::active = &env;

    FakeObject* primary_link = env.MakeObj(&env.cls_other, "link_0");
    FakeObject* primary_bus = env.MakeObj(&env.cls_event_bus, "bus_0");
    FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "comp_0");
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

    struct CursorDouble {
        int array_allocs = 0;
        int lock_false_calls = 0;
        int enable_false_calls = 0;
        std::array<std::int32_t, 4> last_layers{-1, -1, -1, -1};
        std::array<std::uint8_t, 64> array_storage{};
        int set_calls = 0;
        int remove_calls = 0;
    };
    static CursorDouble* s_cd = nullptr;
    CursorDouble cd{};
    s_cd = &cd;
    static int cls_cursor_layer_enum = 7001;

    auto b = env.MakeBindings();
    b.array_header_bytes = 16u;
    b.cursor_layer_enum_class = &cls_cursor_layer_enum;
    b.cursor_layer_values = {0, 1, 2, 3};
    static auto s_base_arr = b.array_new;
    s_base_arr = b.array_new;
    b.array_new = [](void* elem_cls, std::uintptr_t len) -> void* {
        if (elem_cls == &cls_cursor_layer_enum && len == 4u) {
            ++s_cd->array_allocs;
            return s_cd->array_storage.data();
        }
        return s_base_arr ? s_base_arr(elem_cls, len) : nullptr;
    };
    b.dofus_cursor_set_lock_state = [](bool locked, const void*) {
        if (!locked) ++s_cd->lock_false_calls;
    };
    b.dofus_cursor_enable_layers = [](bool enabled, void* layers_arr, const void*) {
        if (!enabled && layers_arr != nullptr) {
            ++s_cd->enable_false_calls;
            const auto* elems = reinterpret_cast<const std::int32_t*>(
                static_cast<const std::uint8_t*>(layers_arr) + 16u);
            for (std::size_t i = 0u; i < 4u; ++i) s_cd->last_layers[i] = elems[i];
        }
    };

    {
        SecondaryCompositorBootstrap boot(b);
        env.observe_bootstrap = &boot;
        boot.RegisterPrimaryCompositor(primary_comp);

        auto make_bind = [&](std::int32_t sc) {
            SecondarySlotViewBinding vb{};
            vb.scene_handle = sc;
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
        REQUIRE(boot.SpawnSecondaryCompositor(1u, make_bind(301), &err));
        env.next_secondary_bus = bus2;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, make_bind(302), &err));

        // 20 tab switches reuse the cached managed array (only 1 allocation total) and clear all 4 layers.
        for (int i = 0; i < 20; ++i) {
            const std::size_t target = (i % 2 == 0) ? 1u : 2u;
            boot.SetVisibleSlot(target);
            boot.SetVisibleSlot(target);  // Idempotent no-op for same slot.
        }
        REQUIRE(cd.array_allocs == 1);
        REQUIRE(cd.lock_false_calls == 20);
        REQUIRE(cd.enable_false_calls == 20);
        REQUIRE(boot.CursorResetsOnSwitchCount() == 20u);
        REQUIRE((cd.last_layers == std::array<std::int32_t, 4>{0, 1, 2, 3}));

        // Background slot (1) cannot mutate cursor while slot 2 is visible; visible slot (2) passes through.
        auto set_fb = [](std::int32_t, std::int64_t, std::int32_t, void*, const void*) { ++s_cd->set_calls; };
        auto rem_fb = [](std::int32_t, void*, const void*) { ++s_cd->remove_calls; };
        {
            const auto tok1 = boot.EnterSlotContext(1u);
            boot.HandleDofusCursorSet(1, 5, 0, nullptr, set_fb, nullptr);
            boot.HandleDofusCursorRemove(1, nullptr, rem_fb, nullptr);
            boot.LeaveContext(tok1);
        }
        REQUIRE(cd.set_calls == 0 && cd.remove_calls == 0);
        REQUIRE(boot.CursorBgMutationsBlockedCount() == 2u);
        {
            const auto tok2 = boot.EnterSlotContext(2u);
            boot.HandleDofusCursorSet(1, 5, 0, nullptr, set_fb, nullptr);
            boot.HandleDofusCursorRemove(1, nullptr, rem_fb, nullptr);
            boot.LeaveContext(tok2);
        }
        REQUIRE(cd.set_calls == 1 && cd.remove_calls == 1);

        REQUIRE(boot.DestroySecondaryCompositor(2u));
        REQUIRE(boot.DestroySecondaryCompositor(1u));
    }
    FakeEnv::active = nullptr;
}

void TestPanelRootCachingAndEntityFactoryScanSkipping() {
    FakeEnv env{};
    FakeEnv::active = &env;
    {
        struct PerfTestState {
            FakeEnv* env = nullptr;
            SecondaryCompositorBootstrap* boot = nullptr;
            FakeObject* doc1 = nullptr;
            FakeObject* doc2 = nullptr;
            FakeObject* root1 = nullptr;
            FakeObject* root1_rebuilt = nullptr;
            FakeObject* root2 = nullptr;
            FakeObject* panel0 = nullptr;
            FakeObject* panel1 = nullptr;
            FakeObject* panel1_rebuilt = nullptr;
            FakeObject* panel2 = nullptr;
            bool use_rebuilt_root1 = false;
            int get_root_calls = 0;
            int get_panel_calls = 0;
            int get_components_calls = 0;
            FakeObject* factory_root_a = nullptr;
            FakeObject* factory_root_b = nullptr;
            FakeObject* factory_pool = nullptr;
            void* field_root_a = nullptr;
            void* field_root_b = nullptr;
            void* field_pool = nullptr;
            void* field_entity_go = nullptr;
            FakeObject* entity_go = nullptr;
            FakeObject* floor_go = nullptr;
            FakeObject* anim_ent = nullptr;
            SecondarySlotViewBinding entity_view{};
            void (*during_update)() = nullptr;
            std::unordered_map<void*, std::int32_t> scenes{};
            std::unordered_map<void*, std::int32_t> layers{};
        } st{};
        static PerfTestState* s_pt = nullptr;
        s_pt = &st;
        st.env = &env;

        int f_root_a = 1, f_root_b = 2, f_pool = 3, f_entity_go = 4;
        int cls_renderer = 9001;
        int cls_canvas = 9002;

        st.doc1 = env.MakeObj(&env.cls_other, "doc1");
        st.doc2 = env.MakeObj(&env.cls_other, "doc2");
        st.root1 = env.MakeObj(&env.cls_other, "root1");
        st.root1_rebuilt = env.MakeObj(&env.cls_other, "root1_rebuilt");
        st.root2 = env.MakeObj(&env.cls_other, "root2");
        st.panel0 = env.MakeObj(&env.cls_other, "panel0");
        st.panel1 = env.MakeObj(&env.cls_other, "panel1");
        st.panel1_rebuilt = env.MakeObj(&env.cls_other, "panel1_rebuilt");
        st.panel2 = env.MakeObj(&env.cls_other, "panel2");

        st.factory_root_a = env.MakeObj(&env.cls_game_object, "factory_a");
        st.factory_root_b = env.MakeObj(&env.cls_game_object, "factory_b");
        st.factory_pool = env.MakeObj(&env.cls_game_object, "factory_pool");
        st.entity_go = env.MakeObj(&env.cls_game_object, "entity_go");
        st.floor_go = env.MakeObj(&env.cls_game_object, "floor_go");
        st.anim_ent = env.MakeObj(&env.cls_other, "anim_ent");
        st.scenes[st.factory_root_a] = 1;
        st.scenes[st.factory_root_b] = 1;
        st.scenes[st.factory_pool] = 1;
        st.scenes[st.entity_go] = 401;
        st.scenes[st.floor_go] = 401;
        st.layers[st.factory_root_a] = 0;
        st.layers[st.factory_root_b] = 0;
        st.layers[st.factory_pool] = 0;
        st.layers[st.entity_go] = 0;
        st.layers[st.floor_go] = 0;

        auto b = env.MakeBindings();
        b.renderer_class = &cls_renderer;
        b.canvas_class = &cls_canvas;
        b.entity_factory_root_a_field = &f_root_a;
        b.entity_factory_root_b_field = &f_root_b;
        b.entity_factory_pool_parent_field = &f_pool;
        b.animated_entity_object_field = &f_entity_go;

        static decltype(b.field_get_value) s_base_field_get = nullptr;
        s_base_field_get = b.field_get_value;
        b.field_get_value = [](void* obj, void* field, void* out) {
            if (field == s_pt->field_entity_go && obj == s_pt->anim_ent) {
                void* p = s_pt->entity_go;
                std::memcpy(out, &p, sizeof(p));
                return;
            }
            s_base_field_get(obj, field, out);
        };
        static decltype(b.field_static_get_value) s_base_static_get = nullptr;
        s_base_static_get = b.field_static_get_value;
        b.document_get_root_element = [](void* doc, const void*) -> void* {
            ++s_pt->get_root_calls;
            if (doc == s_pt->doc1) return s_pt->use_rebuilt_root1 ? s_pt->root1_rebuilt : s_pt->root1;
            if (doc == s_pt->doc2) return s_pt->root2;
            return nullptr;
        };
        b.visual_element_get_panel = [](void* ve, const void*) -> void* {
            ++s_pt->get_panel_calls;
            if (ve == s_pt->root1) return s_pt->panel1;
            if (ve == s_pt->root1_rebuilt) return s_pt->panel1_rebuilt;
            if (ve == s_pt->root2) return s_pt->panel2;
            return nullptr;
        };
        b.game_object_get_scene = [](void* go, const void*) -> std::int32_t {
            const auto it = s_pt->scenes.find(go);
            return it != s_pt->scenes.end() ? it->second : 1;
        };
        b.scene_manager_move_game_object = [](void* go, std::int32_t scene, const void*) {
            s_pt->scenes[go] = scene;
        };
        b.game_object_get_layer = [](void* go, const void*) -> std::int32_t {
            const auto it = s_pt->layers.find(go);
            return it != s_pt->layers.end() ? it->second : 0;
        };
        b.game_object_set_layer = [](void* go, std::int32_t layer, const void*) {
            s_pt->layers[go] = layer;
        };
        b.get_components_in_children = [](void*, void*, bool, const void*) -> void* {
            ++s_pt->get_components_calls;
            return nullptr;
        };
        b.array_length = [](void*) -> std::uint32_t { return 0u; };
        b.component_get_game_object = [](void* comp, const void*) -> void* { return comp; };
        b.field_static_get_value = [](void* field, void* out) {
            if (field == s_pt->field_root_a) {
                void* p = s_pt->factory_root_a;
                std::memcpy(out, &p, sizeof(p));
                return;
            }
            if (field == s_pt->field_root_b) {
                void* p = s_pt->factory_root_b;
                std::memcpy(out, &p, sizeof(p));
                return;
            }
            if (field == s_pt->field_pool) {
                void* p = s_pt->factory_pool;
                std::memcpy(out, &p, sizeof(p));
                return;
            }
            s_base_static_get(field, out);
        };
        st.field_root_a = &f_root_a;
        st.field_root_b = &f_root_b;
        st.field_pool = &f_pool;
        st.field_entity_go = &f_entity_go;

        SecondaryCompositorBootstrap boot(b);
        st.boot = &boot;
        env.observe_bootstrap = &boot;

        FakeObject* primary_link = env.MakeObj(&env.cls_other, "link_0");
        FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "primary_comp");
        FakeObject* primary_bus = env.MakeObj(&env.cls_event_bus, "primary_bus");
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

        auto make_bind = [&](FakeObject* doc, std::int32_t sc, std::int32_t layer) {
            SecondarySlotViewBinding vb{};
            vb.scene_handle = sc;
            vb.isolated_layer = layer;
            vb.zaap_link_gchandle = env.Pin(env.MakeObj(&env.cls_other, "link"));
            vb.camera_gchandle = env.Pin(env.MakeObj(&env.cls_other, "cam"));
            vb.ui_object_gchandle = env.Pin(env.MakeObj(&env.cls_game_object, "ui"));
            vb.ui_document_gchandle = env.Pin(doc);
            return vb;
        };
        FakeObject* bus1 = env.MakeObj(&env.cls_event_bus, "bus_1");
        FakeObject* bus2 = env.MakeObj(&env.cls_event_bus, "bus_2");
        std::string err;
        env.next_secondary_bus = bus1;
        st.entity_view = make_bind(st.doc1, 401, 30);
        REQUIRE(boot.SpawnSecondaryCompositor(1u, st.entity_view, &err));
        env.next_secondary_bus = bus2;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, make_bind(st.doc2, 402, 29), &err));

        // UI root caching across repeated context switches.
        st.get_root_calls = 0;
        for (int i = 0; i < 6; ++i) {
            const auto tok = boot.EnterSlotContext(1u);
            boot.LeaveContext(tok);
        }
        REQUIRE(st.get_root_calls == 0);  // Already cached during SpawnSecondaryCompositor's EnterCompositorContext.
        REQUIRE(boot.InspectContextSwitchProfile().ui_root_cache_hits >= 6u);

        // Panel lookup cache hits for both secondary panels and non-secondary (primary) panel.
        st.get_root_calls = 0;
        st.get_panel_calls = 0;
        static std::size_t s_seen_slot = 99u;
        auto cb = [](void*, const void*) { s_seen_slot = s_pt->boot->ActiveContextSlot(); };
        for (int i = 0; i < 5; ++i) {
            s_seen_slot = 99u;
            boot.HandlePanelScopedZeroArg(st.panel1, cb, nullptr);
            REQUIRE(s_seen_slot == 1u);
            s_seen_slot = 99u;
            boot.HandlePanelScopedZeroArg(st.panel2, cb, nullptr);
            REQUIRE(s_seen_slot == 2u);
            s_seen_slot = 99u;
            boot.HandlePanelScopedZeroArg(st.panel0, cb, nullptr);
            REQUIRE(s_seen_slot == 0u);
        }
        // Only the initial miss per unseen panel resolved via managed icalls; subsequent lookups hit cache.
        REQUIRE(boot.InspectContextSwitchProfile().panel_cache_misses <= 3u);
        REQUIRE(boot.InspectContextSwitchProfile().panel_cache_hits >= 12u);

        // SetVisibleSlot invalidates caches so a rebuilt UIDocument root/panel is picked up immediately.
        st.use_rebuilt_root1 = true;
        boot.SetVisibleSlot(1u);
        s_seen_slot = 99u;
        boot.HandlePanelScopedZeroArg(st.panel1_rebuilt, cb, nullptr);
        REQUIRE(s_seen_slot == 1u);

        // Factory root scan skipping: first populate moves & layers all 3 roots; subsequent
        // populates skip GetComponentsInChildren on already-attached roots.
        FakeObject* provider1 = env.MakeObj(&env.cls_other, "provider1");
        provider1->bus = bus1;
        FakeObject* pop1 = env.MakeObj(&env.cls_other, "pop1");
        pop1->registry = provider1;

        st.get_components_calls = 0;
        boot.HandleEntityPopulate(pop1, nullptr, [](void*, void*, const void*) {}, nullptr);
        REQUIRE(st.scenes[st.factory_root_a] == 401 && st.layers[st.factory_root_a] == 30);
        REQUIRE(st.scenes[st.factory_root_b] == 401 && st.layers[st.factory_root_b] == 30);
        REQUIRE(st.scenes[st.factory_pool] == 401 && st.layers[st.factory_pool] == 30);
        REQUIRE(st.get_components_calls == 6);  // 3 roots * (Renderer + Canvas).

        st.get_components_calls = 0;
        for (int i = 0; i < 10; ++i) {
            boot.HandleEntityPopulate(pop1, nullptr, [](void*, void*, const void*) {}, nullptr);
        }
        REQUIRE(st.get_components_calls == 0);
        REQUIRE(boot.InspectContextSwitchProfile().factory_root_scans_skipped >= 30u);

        // Entity move / visibility / floor OnEnable skip GetComponentsInChildren once on isolated layer,
        //    and still re-layer immediately if an entity's layer is reset to 0.
        st.get_components_calls = 0;
        boot.HandleEntityMove(st.anim_ent, 123, [](void*, std::int32_t, const void*) {}, nullptr);
        REQUIRE(st.layers[st.entity_go] == 30);
        REQUIRE(st.get_components_calls == 2);

        st.get_components_calls = 0;
        boot.HandleEntityMove(st.anim_ent, 124, [](void*, std::int32_t, const void*) {}, nullptr);
        boot.HandleEntityVisibility(st.anim_ent, [](void*, const void*) -> bool { return true; }, nullptr);
        boot.HandleFloorElementOnEnable(st.floor_go, [](void*, const void*) {}, nullptr);
        REQUIRE(st.layers[st.floor_go] == 30);
        REQUIRE(st.get_components_calls == 2);  // Only floor_go (was layer 0); anim_ent skipped twice.
        boot.HandleFloorElementOnEnable(st.floor_go, [](void*, const void*) {}, nullptr);
        REQUIRE(st.get_components_calls == 2);  // floor_go now layer 30 -> skipped.
        REQUIRE(boot.InspectContextSwitchProfile().entity_layer_scans_skipped >= 3u);

        for (bool visibility : {false, true}) {
            const auto update = [&](void (*during_update)()) {
                st.scenes[st.entity_go] = 401;
                st.layers[st.entity_go] = 30;
                st.during_update = during_update;
                if (visibility) {
                    REQUIRE(boot.HandleEntityVisibility(st.anim_ent, [](void*, const void*) {
                        s_pt->during_update();
                        return true;
                    }, nullptr));
                } else {
                    boot.HandleEntityMove(st.anim_ent, 125, [](void*, std::int32_t, const void*) {
                        s_pt->during_update();
                    }, nullptr);
                }
                REQUIRE(boot.ActiveContextSlot() == 0u);
            };
            for (int cycle = 0; cycle < 20; ++cycle) {
                update([] { s_pt->layers[s_pt->entity_go] = 0; });
                REQUIRE(st.layers[st.entity_go] == 30);
                update([] {
                    s_pt->scenes[s_pt->entity_go] = 402;
                    s_pt->layers[s_pt->entity_go] = 29;
                });
                REQUIRE(st.layers[st.entity_go] == 29);
                update([] {
                    // Even the scene handle can be reused by the next generation.
                    REQUIRE(s_pt->boot->ActiveContextSlot() == 1u);
                    REQUIRE(s_pt->boot->DestroySecondaryCompositor(1u));
                    s_pt->env->next_secondary_bus = s_pt->env->MakeObj(&s_pt->env->cls_event_bus, "replacement");
                    std::string error;
                    REQUIRE(s_pt->boot->SpawnSecondaryCompositor(1u, s_pt->entity_view, &error));
                    s_pt->layers[s_pt->entity_go] = 0;
                });
                REQUIRE(st.layers[st.entity_go] == 0);
            }
        }

        REQUIRE(boot.DestroySecondaryCompositor(2u));
        REQUIRE(boot.DestroySecondaryCompositor(1u));
    }
    FakeEnv::active = nullptr;
}

void TestCombatSlotRefreshRoutesToOwningPanelSession() {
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

    FakeObject* panel0 = env.MakeObj(&env.cls_other, "panel_0");
    FakeObject* panel1 = env.MakeObj(&env.cls_other, "panel_1");
    FakeObject* panel2 = env.MakeObj(&env.cls_other, "panel_2");
    FakeObject* doc1 = env.MakeObj(&env.cls_other, "doc_1");
    doc1->root_element = env.MakeObj(&env.cls_other, "root_1");
    static_cast<FakeObject*>(doc1->root_element)->registry = panel1;
    FakeObject* doc2 = env.MakeObj(&env.cls_other, "doc_2");
    doc2->root_element = env.MakeObj(&env.cls_other, "root_2");
    static_cast<FakeObject*>(doc2->root_element)->registry = panel2;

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

    FakeObject* fight_host = env.MakeObj(&env.cls_game_object, "fight_host");
    FakeObject* fight_s1 = env.MakeObj(&env.cls_game_object, "fight_s1");
    FakeObject* fight_s2 = env.MakeObj(&env.cls_game_object, "fight_s2");
    env.static_iso_map_root = fight_host;

    auto b = env.MakeBindings();
    b.visual_element_get_panel = [](void* ve, const void*) -> void* {
        return ve ? static_cast<FakeObject*>(ve)->registry : nullptr;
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
        boot.RegisterPrimaryCompositor(primary_comp);

        std::string err;
        env.next_secondary_bus = sec1_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, {301, h_link1, h_cam1, h_ui1, h_doc1, 0, 0}, &err));
        env.next_secondary_bus = sec2_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, {302, h_link2, h_cam2, h_ui2, h_doc2, 0, 0}, &err));

        {
            const auto t1 = boot.EnterSlotContext(1u);
            env.static_iso_map_root = fight_s1;
            boot.LeaveContext(t1);
            const auto t2 = boot.EnterSlotContext(2u);
            env.static_iso_map_root = fight_s2;
            boot.LeaveContext(t2);
        }

        FakeObject* slot_ui_0 = env.MakeObj(&env.cls_other, "spell_slot_0");
        slot_ui_0->registry = panel0;
        FakeObject* slot_ui_2 = env.MakeObj(&env.cls_other, "spell_slot_2");
        slot_ui_2->registry = panel2;

        static SecondaryCompositorBootstrap* s_boot = nullptr;
        static std::size_t s_seen_slot = 99u;
        static void* s_seen_fight = nullptr;
        s_boot = &boot;

        auto refresh_cb = [](void*, const void*) {
            s_seen_slot = s_boot->ActiveContextSlot();
            s_seen_fight = FakeEnv::active->static_iso_map_root;
        };

        // Simulate SlotRefreshHandler running in Slot 1's context while refreshing Slot 2's Pandawa spell slot.
        {
            ScopedContextGuard ctx1(&boot, boot.EnterSlotContext(1u));
            s_seen_slot = 99u;
            s_seen_fight = nullptr;
            boot.HandleSlotRefresh(slot_ui_2, refresh_cb, nullptr);
            REQUIRE(s_seen_slot == 2u);
            REQUIRE(s_seen_fight == fight_s2);
            REQUIRE(boot.ActiveContextSlot() == 1u);
            REQUIRE(env.static_iso_map_root == fight_s1);
        }

        // Simulate SlotRefreshHandler running in Slot 2's context while refreshing Slot 0's spell slot.
        {
            ScopedContextGuard ctx2(&boot, boot.EnterSlotContext(2u));
            s_seen_slot = 99u;
            s_seen_fight = nullptr;
            boot.HandleSlotRefresh(slot_ui_0, refresh_cb, nullptr);
            REQUIRE(s_seen_slot == 0u);
            REQUIRE(s_seen_fight == fight_host);
            REQUIRE(boot.ActiveContextSlot() == 2u);
            REQUIRE(env.static_iso_map_root == fight_s2);
        }

        REQUIRE(boot.SlotRefreshesRoutedCount() == 2u);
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

void TestLazyBackgroundUiDeferralSettleAndCriticalBypass() {
    static std::uint64_t s_clock_ms = 1000u;
    s_clock_ms = 1000u;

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

    FakeObject* link1 = env.MakeObj(&env.cls_other, "link1");
    FakeObject* cam1 = env.MakeObj(&env.cls_other, "cam1");
    FakeObject* ui1 = env.MakeObj(&env.cls_game_object, "ui1");
    FakeObject* doc1 = env.MakeObj(&env.cls_other, "doc1");
    FakeObject* root1 = env.MakeObj(&env.cls_other, "root1");
    FakeObject* panel1 = env.MakeObj(&env.cls_other, "panel1");
    doc1->root_element = root1;
    root1->registry = panel1;

    FakeObject* link2 = env.MakeObj(&env.cls_other, "link2");
    FakeObject* cam2 = env.MakeObj(&env.cls_other, "cam2");
    FakeObject* ui2 = env.MakeObj(&env.cls_game_object, "ui2");
    FakeObject* doc2 = env.MakeObj(&env.cls_other, "doc2");
    FakeObject* root2 = env.MakeObj(&env.cls_other, "root2");
    FakeObject* panel2 = env.MakeObj(&env.cls_other, "panel2");
    doc2->root_element = root2;
    root2->registry = panel2;

    FakeObject* sec1_bus = env.MakeObj(&env.cls_other, "sec1_bus");
    FakeObject* sec2_bus = env.MakeObj(&env.cls_other, "sec2_bus");

    const std::uintptr_t h_link1 = env.Pin(link1);
    const std::uintptr_t h_cam1 = env.Pin(cam1);
    const std::uintptr_t h_ui1 = env.Pin(ui1);
    const std::uintptr_t h_doc1 = env.Pin(doc1);
    const std::uintptr_t h_link2 = env.Pin(link2);
    const std::uintptr_t h_cam2 = env.Pin(cam2);
    const std::uintptr_t h_ui2 = env.Pin(ui2);
    const std::uintptr_t h_doc2 = env.Pin(doc2);

    {
        auto bindings = env.MakeBindings();
        bindings.visual_element_get_panel = [](void* ve, const void*) -> void* {
            return ve ? static_cast<FakeObject*>(ve)->registry : nullptr;
        };
        bindings.monotonic_ms_clock = []() noexcept -> std::uint64_t { return s_clock_ms; };

        SecondaryCompositorBootstrap boot(bindings);
        boot.RegisterPrimaryCompositor(primary_comp);

        std::string err;
        env.next_secondary_bus = sec1_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, {401, h_link1, h_cam1, h_ui1, h_doc1, 0, 0}, &err));
        env.next_secondary_bus = sec2_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, {402, h_link2, h_cam2, h_ui2, h_doc2, 0, 0}, &err));
        boot.SetVisibleSlot(1u);

        static int s_tick_runs = 0;
        static int s_update_runs = 0;
        static int s_repaint_runs = 0;
        s_tick_runs = 0;
        s_update_runs = 0;
        s_repaint_runs = 0;

        auto tick_cb = [](void*, const void*) { ++s_tick_runs; };
        auto update_cb = [](void*, const void*) { ++s_update_runs; };
        auto repaint_cb = [](void*, void*, const void*) { ++s_repaint_runs; };

        // Foreground slot 1 always runs UpdateForRepaint and Repaint without deferral.
        for (int i = 0; i < 5; ++i) {
            boot.HandlePanelUpdateForRepaint(panel1, update_cb, nullptr);
            boot.HandlePanelRepaint(panel1, nullptr, repaint_cb, nullptr);
        }
        REQUIRE(s_update_runs == 5);
        REQUIRE(s_repaint_runs == 5);

        // Hidden slot 2: TickSchedulingUpdaters (HandlePanelScopedZeroArg) is never deferred.
        for (int i = 0; i < 4; ++i) {
            boot.HandlePanelScopedZeroArg(panel2, tick_cb, nullptr);
        }
        REQUIRE(s_tick_runs == 4);

        // Hidden slot 2 gets 2 settle passes so root.visible = false flushes cleanly,
        // then subsequent passes within 500 ms are deferred.
        s_update_runs = 0;
        s_repaint_runs = 0;
        for (int i = 0; i < 5; ++i) {
            s_clock_ms += 16u;
            boot.HandlePanelUpdateForRepaint(panel2, update_cb, nullptr);
            boot.HandlePanelRepaint(panel2, nullptr, repaint_cb, nullptr);
        }
        REQUIRE(s_update_runs == 2);
        REQUIRE(s_repaint_runs == 2);
        REQUIRE(boot.InspectBackgroundUiDeferral().updates_deferred == 3u);
        REQUIRE(boot.InspectBackgroundUiDeferral().repaints_deferred == 3u);

        // A critical alert (combat turn / MP focus bring-to-front) on slot 2 bypasses update deferral immediately.
        {
            ScopedContextGuard ctx2(&boot, boot.EnterSlotContext(2u));
            boot.HandleWindowFocusBringToFront([](const void*) {}, nullptr);
        }
        s_clock_ms += 16u;
        boot.HandlePanelUpdateForRepaint(panel2, update_cb, nullptr);
        REQUIRE(s_update_runs == 3);
        REQUIRE(boot.InspectBackgroundUiDeferral().critical_bypasses == 1u);

        // Periodic 500 ms safety-net refresh lets one hidden UpdateForRepaint run without starving layout.
        s_clock_ms += 500u;
        boot.HandlePanelUpdateForRepaint(panel2, update_cb, nullptr);
        REQUIRE(s_update_runs == 4);
        REQUIRE(boot.InspectBackgroundUiDeferral().periodic_refreshes == 1u);

        // Switching visibility to slot 2 immediately resumes full-rate updates and repaints.
        boot.SetVisibleSlot(2u);
        s_update_runs = 0;
        s_repaint_runs = 0;
        for (int i = 0; i < 4; ++i) {
            s_clock_ms += 16u;
            boot.HandlePanelUpdateForRepaint(panel2, update_cb, nullptr);
            boot.HandlePanelRepaint(panel2, nullptr, repaint_cb, nullptr);
        }
        REQUIRE(s_update_runs == 4);
        REQUIRE(s_repaint_runs == 4);

        // Disabling lazy background UI lets hidden slot 1 run every pass immediately.
        boot.SetLazyBackgroundUiEnabled(false);
        s_update_runs = 0;
        s_repaint_runs = 0;
        for (int i = 0; i < 4; ++i) {
            s_clock_ms += 16u;
            boot.HandlePanelUpdateForRepaint(panel1, update_cb, nullptr);
            boot.HandlePanelRepaint(panel1, nullptr, repaint_cb, nullptr);
        }
        REQUIRE(s_update_runs == 4);
        REQUIRE(s_repaint_runs == 4);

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
    TestHiddenPanelInputIsolationAndLifecyclePassThrough();
    TestInputActionCallListenersComparativeRouting();
    TestReloginTokenWaitAndAuthScreenRecovery();
    TestAudioMasterStartForcesSingleWindowMasterWithoutSocketLoop();
    TestAnimatedAndVfxSoundContextRoutingFromNeutralPlayerLoop();
    TestPanelUpdatesScopedAndOptionsPersistenceAndLiveGlobalSync();
    TestCursorResetOnTabSwitchAndBackgroundGuard();
    TestPanelRootCachingAndEntityFactoryScanSkipping();
    TestCombatSlotRefreshRoutesToOwningPanelSession();
    TestLazyBackgroundUiDeferralSettleAndCriticalBypass();
    single_window::adapters::sessions::dofus::UiMemoryCleanupAdapterProbe::CheckPreserves64BitGcHandle();
    std::cout << "adapters_secondary_compositor_ui_options PASSED (11 tests)\n";
    return 0;
}
