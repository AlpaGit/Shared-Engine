#include "Tests/Adapters/SecondaryCompositor/TestHarness.h"

namespace {

using namespace single_window::tests::secondary_compositor;

void TestPreviewClosureOwner() {
    FakeEnv env{};
    FakeEnv::active = &env;
    auto b = env.MakeBindings();
    // A next-frame closure stores the service argument instead of capturing this.
    static int service, unrelated, callback, duplicate;
    static void* fields[] = {&unrelated, &callback, &service, nullptr};
    b.class_get_fields = [](void* type, void** iter) -> void* {
        if (type != &callback) return nullptr;
        auto** pos = *iter ? static_cast<void**>(*iter) : fields;
        *iter = pos + 1;
        return *pos;
    };
    b.field_get_type = [](void* field) -> const void* {
        return field == &duplicate || field == &callback ? &service : field;
    };
    b.field_get_flags = [](void* field) { return field == &service ? 0x0010 : 0; };
    static int derived;
    b.class_get_parent = [](void* type) -> void* { return type == &derived ? &callback : nullptr; };
    SecondaryCompositorBootstrap boot(b);
    REQUIRE(boot.FindUniqueInstanceField(&callback, &service) == &callback);
    REQUIRE(boot.FindUniqueInstanceField(&derived, &service, true) == &callback);
    fields[0] = &duplicate;
    REQUIRE(boot.FindUniqueInstanceField(&callback, &service) == nullptr);
    fields[0] = &unrelated;
    REQUIRE(boot.FindUniqueInstanceField(&callback, &duplicate) == nullptr);
}

void TestCombatPreviewInlineThreadPoolExecution() {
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

    FakeObject* stat_host = env.MakeObj(&env.cls_game_object, "fight_static_host");
    FakeObject* stat_s1 = env.MakeObj(&env.cls_game_object, "fight_static_s1");
    FakeObject* stat_s2 = env.MakeObj(&env.cls_game_object, "fight_static_s2");
    env.static_iso_map_root = stat_host;

    static int m_action_invoke = 900;
    static SecondaryCompositorBootstrap* s_boot = nullptr;
    static std::size_t s_inline_slot = 99u;
    static void* s_inline_static = nullptr;
    static int s_inline_calls = 0;
    static int s_fallback_calls = 0;
    static void (*s_orig_invoke)(const void*, void*, void**, void**) = nullptr;

    auto b = env.MakeBindings();
    b.action_invoke_mi = &m_action_invoke;
    static int preview_type, runner_class, captured;
    b.preview_task_class = &preview_type;
    b.class_get_fields = [](void* type, void** iter) -> void* {
        if (type != &runner_class || *iter) return nullptr;
        return *iter = &captured;
    };
    b.field_get_flags = [](void*) { return 0; };
    b.field_get_type = [](void* field) -> const void* { return field == &captured ? &preview_type : nullptr; };
    static auto s_base_invoke = b.runtime_invoke;
    s_base_invoke = b.runtime_invoke;
    b.runtime_invoke = [](const void* method, void* obj, void** params, void** exc) -> void* {
        if (method == &m_action_invoke) {
            if (exc) *exc = nullptr;
            ++s_inline_calls;
            s_inline_slot = s_boot->ActiveContextSlot();
            s_inline_static = FakeEnv::active->static_iso_map_root;
            return nullptr;
        }
        return s_base_invoke(method, obj, params, exc);
    };
    (void)s_orig_invoke;

    SecondaryCompositorBootstrap boot(b);
    s_boot = &boot;
    REQUIRE(boot.RegisterStaticIsolationRefField(
        &env.cls_isolated_world, &env.f_iso_map_root, &env.cls_game_object, false, false, false));
    env.observe_bootstrap = &boot;
    boot.RegisterPrimaryCompositor(primary_comp);

    auto make_bind = [&](FakeObject* link, FakeObject* doc, std::int32_t scene) {
        SecondarySlotViewBinding vb{};
        vb.scene_handle = scene;
        vb.zaap_link_gchandle = env.Pin(link);
        vb.camera_gchandle = env.Pin(env.MakeObj(&env.cls_other, "cam"));
        vb.ui_object_gchandle = env.Pin(env.MakeObj(&env.cls_game_object, "ui"));
        vb.ui_document_gchandle = env.Pin(doc);
        return vb;
    };

    std::string err;
    env.next_secondary_bus = sec1_bus;
    REQUIRE(boot.SpawnSecondaryCompositor(1u, make_bind(sec1_link, doc1, 101), &err));
    env.next_secondary_bus = sec2_bus;
    REQUIRE(boot.SpawnSecondaryCompositor(2u, make_bind(sec2_link, doc2, 102), &err));

    // Seed distinct isolated fight statics per slot.
    {
        const auto t1 = boot.EnterBusContext(sec1_bus);
        env.static_iso_map_root = stat_s1;
        boot.LeaveContext(t1);
        const auto t2 = boot.EnterBusContext(sec2_bus);
        env.static_iso_map_root = stat_s2;
        boot.LeaveContext(t2);
    }

    FakeObject* continuation = env.MakeObj(&env.cls_delegate, "preview_cont");
    continuation->delegate_target = env.MakeObj(&runner_class, "preview_runner");
    auto threadpool_fallback = [](void*, void*, const void*) { ++s_fallback_calls; };
    auto preview_step = [](void* cont, const void*) {
        s_boot->HandleSwitchToThreadPool(
            nullptr, cont, [](void*, void*, const void*) { ++s_fallback_calls; }, nullptr);
    };

    // Outside preview step (even in slot 1), ThreadPool switch falls through untouched.
    s_inline_calls = 0;
    s_fallback_calls = 0;
    {
        const auto t1 = boot.EnterBusContext(sec1_bus);
        boot.HandleSwitchToThreadPool(nullptr, continuation, threadpool_fallback, nullptr);
        boot.LeaveContext(t1);
    }
    REQUIRE(s_fallback_calls == 1 && s_inline_calls == 0);

    // Inside preview step in Slot 0 (neutral host), ThreadPool switch falls through untouched.
    boot.HandlePreviewInlineStep(continuation, preview_step, nullptr);
    REQUIRE(s_fallback_calls == 2 && s_inline_calls == 0);

    // A different task can schedule work while the preview is running.
    auto* unrelated = env.MakeObj(&env.cls_delegate, "unrelated_task");
    unrelated->delegate_target = env.MakeObj(&env.cls_other, "other_runner");
    const auto outer = boot.EnterBusContext(sec1_bus);
    boot.HandlePreviewInlineStep(unrelated, preview_step, nullptr);
    boot.LeaveContext(outer);
    REQUIRE(s_fallback_calls == 3 && s_inline_calls == 0);

    // Inside preview step in Slot 1 & Slot 2 (20 cycles + nested), runs inline with exact slot statics.
    for (int cycle = 0; cycle < 20; ++cycle) {
        const bool first = (cycle % 2 == 0);
        const auto tok = boot.EnterBusContext(first ? sec1_bus : sec2_bus);
        s_inline_slot = 99u;
        s_inline_static = nullptr;
        boot.HandlePreviewInlineStep(continuation, [](void* cont, const void*) {
            // Nested preview step (Preview -> PreviewContext) must keep depth balanced.
            s_boot->HandlePreviewInlineStep(cont, [](void* inner_cont, const void*) {
                s_boot->HandleSwitchToThreadPool(
                    nullptr, inner_cont, [](void*, void*, const void*) { ++s_fallback_calls; }, nullptr);
            }, nullptr);
        }, nullptr);
        REQUIRE(s_inline_slot == (first ? 1u : 2u));
        REQUIRE(s_inline_static == (first ? stat_s1 : stat_s2));
        // After preview step exits, non-preview ThreadPool switch in the same slot must still fall through.
        const int before_fb = s_fallback_calls;
        boot.HandleSwitchToThreadPool(nullptr, continuation, threadpool_fallback, nullptr);
        REQUIRE(s_fallback_calls == before_fb + 1);
        boot.LeaveContext(tok);
    }
    REQUIRE(s_inline_calls == 20);
    REQUIRE(boot.InspectPopulation(1u).preview_inline_runs == 10u);
    REQUIRE(boot.InspectPopulation(2u).preview_inline_runs == 10u);
    REQUIRE(boot.ActiveContextSlot() == 0u);
    REQUIRE(env.static_iso_map_root == stat_host);
}

void TestDelegateListPerCallbackContextAndGeneration() {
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

    SecondarySlotViewBinding b1{};
    b1.scene_handle = 101;
    b1.zaap_link_gchandle = env.Pin(link_1);
    b1.camera_gchandle = env.Pin(cam_1);
    b1.ui_object_gchandle = env.Pin(ui_1);
    b1.ui_document_gchandle = env.Pin(doc_1);

    SecondarySlotViewBinding b2{};
    b2.scene_handle = 102;
    b2.zaap_link_gchandle = env.Pin(link_2);
    b2.camera_gchandle = env.Pin(cam_2);
    b2.ui_object_gchandle = env.Pin(ui_2);
    b2.ui_document_gchandle = env.Pin(doc_2);

    const std::size_t caller_handles = env.live_handle_count;
    {
        SecondaryCompositorBootstrap boot(env.MakeBindings());
        env.observe_bootstrap = &boot;
        boot.RegisterPrimaryCompositor(comp_0);

        std::string err;
        env.next_secondary_bus = bus_1;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, b1, &err));
        env.next_secondary_bus = bus_2;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, b2, &err));

        // Non-ViewHub callbacks (e.g. map/texture/minimap assets) from Slot 1 and Slot 2
        // sharing the same AsyncOperationBase<T>: each callback executes in its own session context.
        FakeObject* dl = env.MakeObj(&env.cls_delegate_list, "shared_dl");
        FakeObject* ll = env.MakeObj(&env.cls_linked_list, "shared_ll");
        dl->delegate_list_callbacks = ll;

        std::int32_t res_val = 1234;
        FakeObject* boxed_handle = env.MakeObj(&env.cls_boxed_handle, "shared_handle");
        boxed_handle->async_handle_obj = &res_val;
        FakeObject* op = env.MakeObj(&env.cls_async_op, "shared_op");
        op->async_completed_list = dl;
        op->async_handle_obj = boxed_handle;

        FakeObject* cb_slot1 = env.MakeObj(&env.cls_delegate, "plain_cb_1");
        FakeObject* cb_slot2 = env.MakeObj(&env.cls_delegate, "plain_cb_2");

        {
            const auto t1 = boot.EnterBusContext(bus_1);
            boot.HandleDelegateListAdd(dl, cb_slot1, [](void*, void*, const void*) {}, nullptr);
            boot.LeaveContext(t1);
        }
        {
            const auto t2 = boot.EnterBusContext(bus_2);
            boot.HandleDelegateListAdd(dl, cb_slot2, [](void*, void*, const void*) {}, nullptr);
            boot.LeaveContext(t2);
        }

        FakeObject* n1 = env.MakeObj(&env.cls_linked_node, "n1");
        FakeObject* n2 = env.MakeObj(&env.cls_linked_node, "n2");
        n1->ll_item = cb_slot1;
        n1->ll_next = n2;
        n2->ll_item = cb_slot2;
        n2->ll_next = n1;
        ll->ll_head = n1;
        ll->ll_count = 2;

        std::size_t seen_slot_1 = 99u;
        std::size_t seen_slot_2 = 99u;
        void* seen_link_1 = nullptr;
        void* seen_link_2 = nullptr;
        static int s_completion_fallback_calls = 0;
        s_completion_fallback_calls = 0;

        cb_slot1->custom_invoke = [&](void* res, void**) {
            REQUIRE(res == &res_val);
            seen_slot_1 = boot.ActiveContextSlot();
            seen_link_1 = env.static_zaap_link;
        };
        cb_slot2->custom_invoke = [&](void* res, void**) {
            REQUIRE(res == &res_val);
            seen_slot_2 = boot.ActiveContextSlot();
            seen_link_2 = env.static_zaap_link;
        };

        // Trigger InvokeCompletionEvent while ambient context is slot 0 (neutral host):
        // Unity's DelegateList.Clear() runs before callbacks, each callback executes in its
        // own owner slot, fallback runs to finish TaskCompletionSource + m_InDeferredComplete,
        // and slot 0 is restored afterwards.
        const int clears_start = env.dl_clear_calls;
        boot.HandleAsyncOpInvokeCompletionEvent(op, [](void*, const void*) {
            ++s_completion_fallback_calls;
        }, nullptr);
        REQUIRE(s_completion_fallback_calls == 1);
        REQUIRE(env.dl_clear_calls == clears_start + 1);
        REQUIRE(ll->ll_count == 0 && ll->ll_head == nullptr);
        REQUIRE(seen_slot_1 == 1u && seen_link_1 == link_1);
        REQUIRE(seen_slot_2 == 2u && seen_link_2 == link_2);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        REQUIRE(env.static_zaap_link == primary_link);
        REQUIRE(boot.InspectAsyncCallbacks().split_invokes == 1u);

        // Exception isolation + reentrant Add during split completion:
        // Slot 1 throws and registers a follow-up callback cb_reentrant inside Slot 1;
        // exception is logged, Slot 2 STILL runs cleanly inside Slot 2, and cb_reentrant
        // is drained in Slot 1 before Unity finishes InvokeCompletionEvent.
        FakeObject* cb_reentrant = env.MakeObj(&env.cls_delegate, "reentrant_cb");
        FakeObject* n_re = env.MakeObj(&env.cls_linked_node, "n_reentrant");
        std::size_t seen_slot_re = 99u;
        cb_reentrant->custom_invoke = [&](void* res, void**) {
            REQUIRE(res == &res_val);
            seen_slot_re = boot.ActiveContextSlot();
        };

        {
            const auto t1 = boot.EnterBusContext(bus_1);
            boot.HandleDelegateListAdd(dl, cb_slot1, [](void*, void*, const void*) {}, nullptr);
            boot.LeaveContext(t1);
        }
        {
            const auto t2 = boot.EnterBusContext(bus_2);
            boot.HandleDelegateListAdd(dl, cb_slot2, [](void*, void*, const void*) {}, nullptr);
            boot.LeaveContext(t2);
        }
        n1->ll_item = cb_slot1;
        n1->ll_next = n2;
        n2->ll_item = cb_slot2;
        n2->ll_next = n1;
        ll->ll_head = n1;
        ll->ll_count = 2;

        FakeObject* fake_exc = env.MakeObj(&env.cls_other, "managed_exc");
        seen_slot_2 = 99u;
        cb_slot1->custom_invoke = [&](void*, void** exc) {
            REQUIRE(boot.ActiveContextSlot() == 1u);
            boot.HandleDelegateListAdd(dl, cb_reentrant, [](void*, void*, const void*) {}, nullptr);
            n_re->ll_item = cb_reentrant;
            n_re->ll_next = n_re;
            ll->ll_head = n_re;
            ll->ll_count = 1;
            if (exc) *exc = fake_exc;
        };
        s_completion_fallback_calls = 0;
        boot.HandleAsyncOpInvokeCompletionEvent(op, [](void*, const void*) {
            ++s_completion_fallback_calls;
        }, nullptr);
        REQUIRE(env.debug_log_exception_calls == 1);
        REQUIRE(seen_slot_2 == 2u);
        REQUIRE(seen_slot_re == 1u);
        REQUIRE(s_completion_fallback_calls == 1);
        REQUIRE(ll->ll_count == 0 && ll->ll_head == nullptr);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        // Duplicate cached delegate instance across Slot 0, Slot 1, and Slot 2 (e.g. static
        // lambda <>c.<>9): each registration keeps its individual FIFO owner without overwriting.
        FakeObject* shared_lambda = env.MakeObj(&env.cls_delegate, "cached_static_lambda");
        std::vector<std::size_t> shared_lambda_slots;
        shared_lambda->custom_invoke = [&](void* res, void**) {
            REQUIRE(res == &res_val);
            shared_lambda_slots.push_back(boot.ActiveContextSlot());
        };
        // Register in order: Slot 0 -> Slot 1 -> Slot 2.
        boot.HandleDelegateListAdd(dl, shared_lambda, [](void*, void*, const void*) {}, nullptr);
        {
            const auto t1 = boot.EnterBusContext(bus_1);
            boot.HandleDelegateListAdd(dl, shared_lambda, [](void*, void*, const void*) {}, nullptr);
            boot.LeaveContext(t1);
        }
        {
            const auto t2 = boot.EnterBusContext(bus_2);
            boot.HandleDelegateListAdd(dl, shared_lambda, [](void*, void*, const void*) {}, nullptr);
            boot.LeaveContext(t2);
        }
        FakeObject* dup0 = env.MakeObj(&env.cls_linked_node, "dup0");
        FakeObject* dup1 = env.MakeObj(&env.cls_linked_node, "dup1");
        FakeObject* dup2 = env.MakeObj(&env.cls_linked_node, "dup2");
        dup0->ll_item = shared_lambda;
        dup0->ll_next = dup1;
        dup1->ll_item = shared_lambda;
        dup1->ll_next = dup2;
        dup2->ll_item = shared_lambda;
        dup2->ll_next = dup0;
        ll->ll_head = dup0;
        ll->ll_count = 3;

        boot.HandleAsyncOpInvokeCompletionEvent(op, [](void*, const void*) {}, nullptr);
        REQUIRE(shared_lambda_slots.size() == 3u);
        REQUIRE(shared_lambda_slots[0] == 0u);
        REQUIRE(shared_lambda_slots[1] == 1u);
        REQUIRE(shared_lambda_slots[2] == 2u);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        // FIFO Remove: register shared_lambda in Slot 1 then Slot 2, remove once -> removes
        // Slot 1 (first), leaving Slot 2 as the sole homogeneous owner!
        {
            const auto t1 = boot.EnterBusContext(bus_1);
            boot.HandleDelegateListAdd(dl, shared_lambda, [](void*, void*, const void*) {}, nullptr);
            boot.LeaveContext(t1);
        }
        {
            const auto t2 = boot.EnterBusContext(bus_2);
            boot.HandleDelegateListAdd(dl, shared_lambda, [](void*, void*, const void*) {}, nullptr);
            boot.LeaveContext(t2);
        }
        boot.HandleDelegateListRemove(dl, shared_lambda, [](void*, void*, const void*) {}, nullptr);
        dup2->ll_item = shared_lambda;
        dup2->ll_next = dup2;
        ll->ll_head = dup2;
        ll->ll_count = 1;
        static SecondaryCompositorBootstrap* s_boot = nullptr;
        static std::size_t s_homogeneous_slot = 99u;
        s_boot = &boot;
        s_homogeneous_slot = 99u;
        boot.HandleAsyncOpInvokeCompletionEvent(op, [](void*, const void*) {
            s_homogeneous_slot = s_boot->ActiveContextSlot();
        }, nullptr);
        REQUIRE(s_homogeneous_slot == 2u);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        boot.HandleDelegateListClear(dl, [](void*, const void*) {}, nullptr);

        // Stale generation guard: Slot 1 (gen N) registers cb_stale, then closes and
        // reopens as Slot 1 (gen N+1) registering cb_fresh on the SAME AsyncOperationBase<T>.
        // cb_stale MUST BE SKIPPED (never run in neutral or reopened slot!), while cb_fresh
        // runs in Slot 1 and Unity's Clear + fallback still finish internal op teardown.
        FakeObject* cb_stale = env.MakeObj(&env.cls_delegate, "cb_stale_gen");
        {
            const auto t1 = boot.EnterBusContext(bus_1);
            boot.HandleDelegateListAdd(dl, cb_stale, [](void*, void*, const void*) {}, nullptr);
            boot.LeaveContext(t1);
        }
        REQUIRE(boot.DestroySecondaryCompositor(1u));
        FakeObject* bus_1_reopened = env.MakeObj(&env.cls_event_bus, "bus_1_gen2");
        env.next_secondary_bus = bus_1_reopened;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, b1, &err));

        FakeObject* cb_fresh = env.MakeObj(&env.cls_delegate, "cb_fresh_gen");
        {
            const auto t1_new = boot.EnterBusContext(bus_1_reopened);
            boot.HandleDelegateListAdd(dl, cb_fresh, [](void*, void*, const void*) {}, nullptr);
            boot.LeaveContext(t1_new);
        }

        FakeObject* ns = env.MakeObj(&env.cls_linked_node, "node_stale");
        FakeObject* nf = env.MakeObj(&env.cls_linked_node, "node_fresh");
        ns->ll_item = cb_stale;
        ns->ll_next = nf;
        nf->ll_item = cb_fresh;
        nf->ll_next = ns;
        ll->ll_head = ns;
        ll->ll_count = 2;

        int stale_calls = 0;
        std::size_t slot_seen_by_fresh = 99u;
        cb_stale->custom_invoke = [&](void*, void**) { ++stale_calls; };
        cb_fresh->custom_invoke = [&](void*, void**) { slot_seen_by_fresh = boot.ActiveContextSlot(); };

        // Even if ambient context is currently Slot 1 (reopened), cb_stale is skipped and
        // caller context is preserved.
        s_completion_fallback_calls = 0;
        const auto outer_t1 = boot.EnterBusContext(bus_1_reopened);
        boot.HandleAsyncOpInvokeCompletionEvent(op, [](void*, const void*) {
            ++s_completion_fallback_calls;
        }, nullptr);
        REQUIRE(boot.ActiveContextSlot() == 1u);  // Outer caller context restored!
        boot.LeaveContext(outer_t1);

        REQUIRE(stale_calls == 0);
        REQUIRE(slot_seen_by_fresh == 1u);
        REQUIRE(s_completion_fallback_calls == 1);
        REQUIRE(boot.InspectAsyncCallbacks().stale_callbacks == 1u);
        boot.HandleDelegateListClear(dl, [](void*, const void*) {}, nullptr);

        // Regression: mid-drain close + reopen of Slot 2 by Slot 1's callback.
        // Slot 1 (A) and Slot 2 (B, gen N) await the same load. A's callback destroys and reopens
        // Slot 2 (gen N+1); old B's queued callback MUST be skipped and never run in the new B.
        FakeObject* cb_a_reopens_b = env.MakeObj(&env.cls_delegate, "cb_a_reopens_b");
        FakeObject* cb_old_b = env.MakeObj(&env.cls_delegate, "cb_old_b");
        {
            const auto t1 = boot.EnterBusContext(bus_1_reopened);
            boot.HandleDelegateListAdd(dl, cb_a_reopens_b, [](void*, void*, const void*) {}, nullptr);
            boot.LeaveContext(t1);
        }
        {
            const auto t2 = boot.EnterBusContext(bus_2);
            boot.HandleDelegateListAdd(dl, cb_old_b, [](void*, void*, const void*) {}, nullptr);
            boot.LeaveContext(t2);
        }
        FakeObject* na_reopen = env.MakeObj(&env.cls_linked_node, "node_a_reopen");
        FakeObject* nb_old = env.MakeObj(&env.cls_linked_node, "node_b_old");
        na_reopen->ll_item = cb_a_reopens_b;
        na_reopen->ll_next = nb_old;
        nb_old->ll_item = cb_old_b;
        nb_old->ll_next = na_reopen;
        ll->ll_head = na_reopen;
        ll->ll_count = 2;

        FakeObject* bus_2_reopened = env.MakeObj(&env.cls_event_bus, "bus_2_gen2");
        int cb_a_runs = 0;
        int cb_old_b_runs = 0;
        cb_a_reopens_b->custom_invoke = [&](void*, void**) {
            ++cb_a_runs;
            REQUIRE(boot.DestroySecondaryCompositor(2u));
            env.next_secondary_bus = bus_2_reopened;
            std::string reopen_err;
            REQUIRE(boot.SpawnSecondaryCompositor(2u, b2, &reopen_err));
        };
        cb_old_b->custom_invoke = [&](void*, void**) { ++cb_old_b_runs; };

        boot.HandleAsyncOpInvokeCompletionEvent(op, [](void*, const void*) {}, nullptr);
        REQUIRE(cb_a_runs == 1);
        REQUIRE(cb_old_b_runs == 0);
        REQUIRE(boot.InspectAsyncCallbacks().stale_callbacks == 2u);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        boot.HandleDelegateListClear(dl, [](void*, const void*) {}, nullptr);

        // Regression: two callbacks on the SAME slot (Slot 2) where the first closes & reopens
        // Slot 2; the second queued callback MUST also be skipped rather than using the fast path.
        FakeObject* cb_b1_reopens_b = env.MakeObj(&env.cls_delegate, "cb_b1_reopens_b");
        FakeObject* cb_b2_stale = env.MakeObj(&env.cls_delegate, "cb_b2_stale");
        {
            const auto t2 = boot.EnterBusContext(bus_2_reopened);
            boot.HandleDelegateListAdd(dl, cb_b1_reopens_b, [](void*, void*, const void*) {}, nullptr);
            boot.HandleDelegateListAdd(dl, cb_b2_stale, [](void*, void*, const void*) {}, nullptr);
            boot.LeaveContext(t2);
        }
        FakeObject* nb1 = env.MakeObj(&env.cls_linked_node, "node_b1_reopen");
        FakeObject* nb2 = env.MakeObj(&env.cls_linked_node, "node_b2_stale");
        nb1->ll_item = cb_b1_reopens_b;
        nb1->ll_next = nb2;
        nb2->ll_item = cb_b2_stale;
        nb2->ll_next = nb1;
        ll->ll_head = nb1;
        ll->ll_count = 2;

        FakeObject* bus_2_gen3 = env.MakeObj(&env.cls_event_bus, "bus_2_gen3");
        int cb_b1_runs = 0;
        int cb_b2_runs = 0;
        cb_b1_reopens_b->custom_invoke = [&](void*, void**) {
            ++cb_b1_runs;
            REQUIRE(boot.DestroySecondaryCompositor(2u));
            env.next_secondary_bus = bus_2_gen3;
            std::string reopen_err;
            REQUIRE(boot.SpawnSecondaryCompositor(2u, b2, &reopen_err));
        };
        cb_b2_stale->custom_invoke = [&](void*, void**) { ++cb_b2_runs; };

        boot.HandleAsyncOpInvokeCompletionEvent(op, [](void*, const void*) {}, nullptr);
        REQUIRE(cb_b1_runs == 1);
        REQUIRE(cb_b2_runs == 0);
        REQUIRE(boot.InspectAsyncCallbacks().stale_callbacks == 3u);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        boot.HandleDelegateListClear(dl, [](void*, const void*) {}, nullptr);

        // Regression: DelegateList<T>.Clear() throws an exception (partial failure) while A
        // and B await the same load. Both callbacks MUST execute exactly once in their respective
        // owner contexts — never a second time in the neutral host via pass 1 or fallback.
        FakeObject* cb_clear_fail_a = env.MakeObj(&env.cls_delegate, "cb_clear_fail_a");
        FakeObject* cb_clear_fail_b = env.MakeObj(&env.cls_delegate, "cb_clear_fail_b");
        {
            const auto t1 = boot.EnterBusContext(bus_1_reopened);
            boot.HandleDelegateListAdd(dl, cb_clear_fail_a, [](void*, void*, const void*) {}, nullptr);
            boot.LeaveContext(t1);
        }
        {
            const auto t2 = boot.EnterBusContext(bus_2_gen3);
            boot.HandleDelegateListAdd(dl, cb_clear_fail_b, [](void*, void*, const void*) {}, nullptr);
            boot.LeaveContext(t2);
        }
        FakeObject* nca = env.MakeObj(&env.cls_linked_node, "node_clear_fail_a");
        FakeObject* ncb = env.MakeObj(&env.cls_linked_node, "node_clear_fail_b");
        nca->ll_item = cb_clear_fail_a;
        nca->ll_next = ncb;
        ncb->ll_item = cb_clear_fail_b;
        ncb->ll_next = nca;
        ll->ll_head = nca;
        ll->ll_count = 2;

        int clear_fail_a_runs = 0;
        int clear_fail_b_runs = 0;
        std::size_t clear_fail_a_slot = 99u;
        std::size_t clear_fail_b_slot = 99u;
        cb_clear_fail_a->custom_invoke = [&](void*, void**) {
            ++clear_fail_a_runs;
            clear_fail_a_slot = boot.ActiveContextSlot();
        };
        cb_clear_fail_b->custom_invoke = [&](void*, void**) {
            ++clear_fail_b_runs;
            clear_fail_b_slot = boot.ActiveContextSlot();
        };
        dl->display_throws = true;  // Makes FakeEnv's DelegateList.Clear() throw without clearing ll.
        s_completion_fallback_calls = 0;
        boot.HandleAsyncOpInvokeCompletionEvent(op, [](void*, const void*) {
            ++s_completion_fallback_calls;
        }, nullptr);
        dl->display_throws = false;
        REQUIRE(clear_fail_a_runs == 1 && clear_fail_a_slot == 1u);
        REQUIRE(clear_fail_b_runs == 1 && clear_fail_b_slot == 2u);
        REQUIRE(s_completion_fallback_calls == 0);  // Uncleared list never passed to fallback!
        REQUIRE(boot.ActiveContextSlot() == 0u);
        ll->ll_head = nullptr;
        ll->ll_count = 0;
        boot.HandleDelegateListClear(dl, [](void*, const void*) {}, nullptr);

        // Regression (P1.2): get_Handle() returning null with stale + live callbacks MUST
        // NOT hand the uncleaned list to the generic fallback.
        {
            FakeObject* cb_stale_null = env.MakeObj(&env.cls_delegate, "cb_stale_null");
            {
                const auto t1 = boot.EnterBusContext(bus_1_reopened);
                boot.HandleDelegateListAdd(dl, cb_stale_null, [](void*, void*, const void*) {}, nullptr);
                boot.LeaveContext(t1);
            }
            REQUIRE(boot.DestroySecondaryCompositor(1u));
            FakeObject* bus_1_gen3 = env.MakeObj(&env.cls_event_bus, "bus_1_gen3");
            env.next_secondary_bus = bus_1_gen3;
            REQUIRE(boot.SpawnSecondaryCompositor(1u, b1, &err));
            bus_1_reopened = bus_1_gen3;

            FakeObject* cb_live_null = env.MakeObj(&env.cls_delegate, "cb_live_null");
            {
                const auto t1 = boot.EnterBusContext(bus_1_reopened);
                boot.HandleDelegateListAdd(dl, cb_live_null, [](void*, void*, const void*) {}, nullptr);
                boot.LeaveContext(t1);
            }
            FakeObject* n_sn = env.MakeObj(&env.cls_linked_node, "node_sn");
            FakeObject* n_ln = env.MakeObj(&env.cls_linked_node, "node_ln");
            n_sn->ll_item = cb_stale_null;
            n_sn->ll_next = n_ln;
            n_ln->ll_item = cb_live_null;
            n_ln->ll_next = n_sn;
            ll->ll_head = n_sn;
            ll->ll_count = 2;

            static FakeObject* s_observed_ll = nullptr;
            static int s_unsafe_entries = 0;
            static bool s_observed_stale_head = false;
            s_observed_ll = ll;
            s_unsafe_entries = 0;
            s_observed_stale_head = false;
            int stale_null_runs = 0;
            cb_stale_null->custom_invoke = [&](void*, void**) { ++stale_null_runs; };

            op->async_handle_obj = nullptr;
            boot.HandleAsyncOpInvokeCompletionEvent(op, [](void*, const void*) {
                s_unsafe_entries = s_observed_ll->ll_count;
                s_observed_stale_head = (s_observed_ll->ll_head != nullptr);
            }, nullptr);
            op->async_handle_obj = boxed_handle;

            REQUIRE(stale_null_runs == 0);
            REQUIRE(s_unsafe_entries == 0);
            REQUIRE(!s_observed_stale_head);
            REQUIRE(ll->ll_head == nullptr && ll->ll_count == 0);

            // Regression (P1.2): get_Handle() throwing a managed exception with stale + live
            // callbacks MUST also never hand an uncleaned list to the generic fallback.
            FakeObject* cb_stale_exc = env.MakeObj(&env.cls_delegate, "cb_stale_exc");
            {
                const auto t1 = boot.EnterBusContext(bus_1_reopened);
                boot.HandleDelegateListAdd(dl, cb_stale_exc, [](void*, void*, const void*) {}, nullptr);
                boot.LeaveContext(t1);
            }
            REQUIRE(boot.DestroySecondaryCompositor(1u));
            FakeObject* bus_1_gen4 = env.MakeObj(&env.cls_event_bus, "bus_1_gen4");
            env.next_secondary_bus = bus_1_gen4;
            REQUIRE(boot.SpawnSecondaryCompositor(1u, b1, &err));
            bus_1_reopened = bus_1_gen4;

            FakeObject* cb_live_exc = env.MakeObj(&env.cls_delegate, "cb_live_exc");
            {
                const auto t1 = boot.EnterBusContext(bus_1_reopened);
                boot.HandleDelegateListAdd(dl, cb_live_exc, [](void*, void*, const void*) {}, nullptr);
                boot.LeaveContext(t1);
            }
            FakeObject* n_se = env.MakeObj(&env.cls_linked_node, "node_se");
            FakeObject* n_le = env.MakeObj(&env.cls_linked_node, "node_le");
            n_se->ll_item = cb_stale_exc;
            n_se->ll_next = n_le;
            n_le->ll_item = cb_live_exc;
            n_le->ll_next = n_se;
            ll->ll_head = n_se;
            ll->ll_count = 2;

            // Even if Clear() also fails while get_Handle() throws, fallback MUST NOT run.
            s_unsafe_entries = 0;
            s_completion_fallback_calls = 0;
            op->display_throws = true;
            dl->display_throws = true;
            boot.HandleAsyncOpInvokeCompletionEvent(op, [](void*, const void*) {
                ++s_completion_fallback_calls;
                s_unsafe_entries = s_observed_ll->ll_count;
            }, nullptr);
            op->display_throws = false;
            dl->display_throws = false;
            REQUIRE(s_completion_fallback_calls == 0);
            REQUIRE(s_unsafe_entries == 0);
            ll->ll_head = nullptr;
            ll->ll_count = 0;
            boot.HandleDelegateListClear(dl, [](void*, const void*) {}, nullptr);

            // Regression (P1.2): unreadable node class with ll_count > 0 is a read failure,
            // NOT an empty list -> MUST NOT hand uninspected entries to generic fallback.
            FakeObject* bad_node = env.MakeObj(&env.cls_other, "uninspectable_node");
            ll->ll_head = bad_node;
            ll->ll_count = 1;
            s_completion_fallback_calls = 0;
            boot.HandleAsyncOpInvokeCompletionEvent(op, [](void*, const void*) {
                ++s_completion_fallback_calls;
            }, nullptr);
            REQUIRE(s_completion_fallback_calls == 0);
            ll->ll_head = nullptr;
            ll->ll_count = 0;

            // Regression (P1.2): exceeding 8 reentrant drain passes MUST stop without calling
            // generic fallback while queued callbacks still remain.
            int reentrant_invocations = 0;
            FakeObject* cb_reentrant_cap = env.MakeObj(&env.cls_delegate, "cb_reentrant_cap");
            FakeObject* cb_reentrant_cap_b = env.MakeObj(&env.cls_delegate, "cb_reentrant_cap_b");
            FakeObject* n_r1 = env.MakeObj(&env.cls_linked_node, "node_r1");
            FakeObject* n_r2 = env.MakeObj(&env.cls_linked_node, "node_r2");
            n_r1->ll_item = cb_reentrant_cap;
            n_r1->ll_next = n_r2;
            n_r2->ll_item = cb_reentrant_cap_b;
            n_r2->ll_next = n_r1;
            {
                const auto t1 = boot.EnterBusContext(bus_1_reopened);
                boot.HandleDelegateListAdd(dl, cb_reentrant_cap, [](void*, void*, const void*) {}, nullptr);
                boot.LeaveContext(t1);
            }
            {
                const auto t2 = boot.EnterBusContext(bus_2_gen3);
                boot.HandleDelegateListAdd(dl, cb_reentrant_cap_b, [](void*, void*, const void*) {}, nullptr);
                boot.LeaveContext(t2);
            }
            cb_reentrant_cap->custom_invoke = [&](void*, void**) {
                ++reentrant_invocations;
                // Re-add callbacks into the list on every pass to exceed the 8-pass cap.
                ll->ll_head = n_r1;
                ll->ll_count = 2;
                const auto t1 = boot.EnterBusContext(bus_1_reopened);
                boot.HandleDelegateListAdd(dl, cb_reentrant_cap, [](void*, void*, const void*) {}, nullptr);
                boot.LeaveContext(t1);
            };
            cb_reentrant_cap_b->custom_invoke = [&](void*, void**) {};
            ll->ll_head = n_r1;
            ll->ll_count = 2;
            s_completion_fallback_calls = 0;
            boot.HandleAsyncOpInvokeCompletionEvent(op, [](void*, const void*) {
                ++s_completion_fallback_calls;
            }, nullptr);
            REQUIRE(reentrant_invocations == 8);
            REQUIRE(s_completion_fallback_calls == 0);
            REQUIRE(boot.InspectAsyncCallbacks().completion_drain_failures >= 4u);
            REQUIRE(boot.InspectAsyncCallbacks().reentrant_drain_limit_exceeded == 1u);
            ll->ll_head = nullptr;
            ll->ll_count = 0;
            boot.HandleDelegateListClear(dl, [](void*, const void*) {}, nullptr);
        }

        // Regression (P1.1): Context restoration MUST verify previous owner's generation.
        // Retired or reused slots MUST fall back to safe neutral context (slot 0), including
        // across nested 3-owner scopes and C++ exception unwinding.
        {
            // Enter A (1), enter B (2), destroy A, leave B -> safe neutral (0), NOT stuck in B (2).
            auto outer = boot.EnterSlotContext(1u);
            auto previous = boot.EnterSlotContext(2u);
            REQUIRE(boot.ActiveContextSlot() == 2u);
            REQUIRE(boot.DestroySecondaryCompositor(1u));
            boot.LeaveContext(previous);
            REQUIRE(boot.ActiveContextSlot() == 0u);
            boot.LeaveContext(outer);
            REQUIRE(boot.ActiveContextSlot() == 0u);

            // Enter A (1, gen N), enter B (2), destroy A, respawn A (1, gen N+1), leave B
            // -> old token MUST NOT reactivate new occupant of slot 1! Must fall back to 0.
            env.next_secondary_bus = env.MakeObj(&env.cls_event_bus, "fresh_bus_p11");
            REQUIRE(boot.SpawnSecondaryCompositor(1u, b1, &err));
            outer = boot.EnterSlotContext(1u);
            previous = boot.EnterSlotContext(2u);
            REQUIRE(boot.DestroySecondaryCompositor(1u));
            env.next_secondary_bus = env.MakeObj(&env.cls_event_bus, "reused_bus_p11");
            REQUIRE(boot.SpawnSecondaryCompositor(1u, b1, &err));
            boot.LeaveContext(previous);
            REQUIRE(boot.ActiveContextSlot() == 0u);
            boot.LeaveContext(outer);
            REQUIRE(boot.ActiveContextSlot() == 0u);

            // Close B while inside B -> leaving B restores still-live A (1), then leaving A restores 0.
            outer = boot.EnterSlotContext(1u);
            previous = boot.EnterSlotContext(2u);
            REQUIRE(boot.DestroySecondaryCompositor(2u));
            REQUIRE(boot.ActiveContextSlot() == 0u);
            boot.LeaveContext(previous);
            REQUIRE(boot.ActiveContextSlot() == 1u);
            boot.LeaveContext(outer);
            REQUIRE(boot.ActiveContextSlot() == 0u);
            env.next_secondary_bus = env.MakeObj(&env.cls_event_bus, "respawn_b_p11");
            REQUIRE(boot.SpawnSecondaryCompositor(2u, b2, &err));

            // 3-owner nested exception unwinding (A -> B -> C): destroy A & respawn A'
            // and destroy B inside C before throwing; ScopedContextGuard unwinds safely to 0.
            SecondarySlotViewBinding b3 = b2;
            env.next_secondary_bus = env.MakeObj(&env.cls_event_bus, "bus_3_p11");
            REQUIRE(boot.SpawnSecondaryCompositor(3u, b3, &err));
            bool caught = false;
            try {
                ScopedContextGuard guard_a(&boot, boot.EnterSlotContext(1u));
                REQUIRE(boot.ActiveContextSlot() == 1u);
                ScopedContextGuard guard_b(&boot, boot.EnterSlotContext(2u));
                REQUIRE(boot.ActiveContextSlot() == 2u);
                ScopedContextGuard guard_c(&boot, boot.EnterSlotContext(3u));
                REQUIRE(boot.ActiveContextSlot() == 3u);
                REQUIRE(boot.DestroySecondaryCompositor(1u));
                env.next_secondary_bus = env.MakeObj(&env.cls_event_bus, "bus_1_gen_exc");
                REQUIRE(boot.SpawnSecondaryCompositor(1u, b1, &err));
                REQUIRE(boot.DestroySecondaryCompositor(2u));
                throw std::runtime_error("nested context unwind");
            } catch (const std::runtime_error&) {
                caught = true;
            }
            REQUIRE(caught);
            REQUIRE(boot.ActiveContextSlot() == 0u);
            REQUIRE(boot.DestroySecondaryCompositor(3u));
        }

        // 20-cycle close/reopen endurance with DelegateList Add/Clear/Remove: zero leaks.
        for (int cycle = 0; cycle < 20; ++cycle) {
            FakeObject* cbus = env.MakeObj(&env.cls_event_bus, "cyc_bus");
            FakeObject* cdl = env.MakeObj(&env.cls_delegate_list, "cyc_dl");
            FakeObject* ccb = env.MakeObj(&env.cls_delegate, "cyc_cb");
            REQUIRE(boot.DestroySecondaryCompositor(1u));
            env.next_secondary_bus = cbus;
            REQUIRE(boot.SpawnSecondaryCompositor(1u, b1, &err));
            const auto tc = boot.EnterBusContext(cbus);
            boot.HandleDelegateListAdd(cdl, ccb, [](void*, void*, const void*) {}, nullptr);
            boot.LeaveContext(tc);
            if ((cycle % 2) == 0) {
                boot.HandleDelegateListClear(cdl, [](void*, const void*) {}, nullptr);
            } else {
                boot.HandleDelegateListRemove(cdl, ccb, [](void*, void*, const void*) {}, nullptr);
            }
        }
        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(boot.DestroySecondaryCompositor(2u));
    }
    REQUIRE(env.live_handle_count == caller_handles);
}

void TestDotweenContextGenerationAndRecycling() {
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

    SecondarySlotViewBinding b1{};
    b1.scene_handle = 201;
    b1.zaap_link_gchandle = env.Pin(link_1);
    b1.camera_gchandle = env.Pin(cam_1);
    b1.ui_object_gchandle = env.Pin(ui_1);
    b1.ui_document_gchandle = env.Pin(doc_1);

    SecondarySlotViewBinding b2{};
    b2.scene_handle = 202;
    b2.zaap_link_gchandle = env.Pin(link_2);
    b2.camera_gchandle = env.Pin(cam_2);
    b2.ui_object_gchandle = env.Pin(ui_2);
    b2.ui_document_gchandle = env.Pin(doc_2);

    static int s_cap_calls = 0;
    static std::int32_t s_cap_tweeners = 0;
    static std::int32_t s_cap_sequences = 0;
    s_cap_calls = 0;
    s_cap_tweeners = 0;
    s_cap_sequences = 0;

    auto bindings = env.MakeBindings();
    bindings.dotween_set_capacity = [](std::int32_t tweeners, std::int32_t sequences, const void*) {
        ++s_cap_calls;
        s_cap_tweeners = tweeners;
        s_cap_sequences = sequences;
    };

    const std::size_t caller_handles = env.live_handle_count;
    {
        SecondaryCompositorBootstrap boot(bindings);
        env.observe_bootstrap = &boot;
        boot.RegisterPrimaryCompositor(comp_0);

        std::string err;
        env.next_secondary_bus = bus_1;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, b1, &err));
        REQUIRE(s_cap_calls == 1 && s_cap_tweeners == 1000 && s_cap_sequences == 125);
        env.next_secondary_bus = bus_2;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, b2, &err));
        REQUIRE(s_cap_calls == 1);  // Capacity set once per host.

        // Concurrent tweens owned by Slot 1 and Slot 2 execute in their own contexts,
        // even when triggered from Slot 0 or nested inside the other slot.
        FakeObject* tween_1 = env.MakeObj(&env.cls_other, "tween_1");
        FakeObject* tween_2 = env.MakeObj(&env.cls_other, "tween_2");
        FakeObject* cb_obj = env.MakeObj(&env.cls_delegate, "tween_cb");

        {
            const auto t1 = boot.EnterBusContext(bus_1);
            boot.HandleTweenAddActive(tween_1, [](void*, const void*) {}, nullptr);
            boot.LeaveContext(t1);
        }
        {
            const auto t2 = boot.EnterBusContext(bus_2);
            boot.HandleTweenAddActive(tween_2, [](void*, const void*) {}, nullptr);
            boot.LeaveContext(t2);
        }

        static SecondaryCompositorBootstrap* s_boot = nullptr;
        static std::size_t s_seen_slot = 99u;
        static void* s_seen_link = nullptr;
        s_boot = &boot;

        auto observe_tween_cb = [](void*, void*, const void*) -> bool {
            s_seen_slot = s_boot->ActiveContextSlot();
            s_seen_link = FakeEnv::active->static_zaap_link;
            return true;
        };

        REQUIRE(boot.HandleTweenOnCallback(cb_obj, tween_1, observe_tween_cb, nullptr));
        REQUIRE(s_seen_slot == 1u && s_seen_link == link_1);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        // Trigger tween_2 while nested inside Slot 1: must switch to Slot 2 then restore Slot 1.
        {
            const auto outer = boot.EnterBusContext(bus_1);
            REQUIRE(boot.HandleTweenOnCallback(cb_obj, tween_2, observe_tween_cb, nullptr));
            REQUIRE(s_seen_slot == 2u && s_seen_link == link_2);
            REQUIRE(boot.ActiveContextSlot() == 1u);
            boot.LeaveContext(outer);
        }
        REQUIRE(boot.InspectAsyncCallbacks().tween_callbacks_routed == 2u);

        // Despawn runs onKill inside tween_1's owner context FIRST, then clears tracking
        // so recycling the exact same Tween object into Slot 0 never inherits Slot 1.
        static FakeObject* s_kill_cb = nullptr;
        s_kill_cb = cb_obj;
        s_seen_slot = 99u;
        boot.HandleTweenDespawn(tween_1, true, [](void* tw, bool, const void*) {
            // Simulate TweenManager.Despawn invoking Tween.OnTweenCallback(onKill, t).
            REQUIRE(s_boot->HandleTweenOnCallback(s_kill_cb, tw, [](void*, void*, const void*) -> bool {
                s_seen_slot = s_boot->ActiveContextSlot();
                s_seen_link = FakeEnv::active->static_zaap_link;
                return true;
            }, nullptr));
        }, nullptr);
        REQUIRE(s_seen_slot == 1u && s_seen_link == link_1);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        // Recycle tween_1 for Slot 0 (AddActiveTween from Slot 0): must execute in Slot 0!
        boot.HandleTweenAddActive(tween_1, [](void*, const void*) {}, nullptr);
        {
            const auto outer = boot.EnterBusContext(bus_2);
            REQUIRE(boot.HandleTweenOnCallback(cb_obj, tween_1, observe_tween_cb, nullptr));
            REQUIRE(s_seen_slot == 0u && s_seen_link == primary_link);
            REQUIRE(boot.ActiveContextSlot() == 2u);
            boot.LeaveContext(outer);
        }

        // Stale generation guard: tween created in Slot 1 (gen N) fires after Slot 1 closes
        // and reopens (gen N+1) -> MUST BE SKIPPED (returns true without executing user callback)
        // while keeping caller context intact and allowing Despawn to recycle cleanly.
        FakeObject* stale_tween = env.MakeObj(&env.cls_other, "stale_tween");
        {
            const auto t1 = boot.EnterBusContext(bus_1);
            boot.HandleTweenAddActive(stale_tween, [](void*, const void*) {}, nullptr);
            boot.LeaveContext(t1);
        }
        REQUIRE(boot.DestroySecondaryCompositor(1u));
        FakeObject* bus_1_reopened = env.MakeObj(&env.cls_event_bus, "bus_1_reopened");
        env.next_secondary_bus = bus_1_reopened;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, b1, &err));

        {
            s_seen_slot = 99u;
            const auto outer = boot.EnterBusContext(bus_1_reopened);
            REQUIRE(boot.HandleTweenOnCallback(cb_obj, stale_tween, observe_tween_cb, nullptr));
            REQUIRE(s_seen_slot == 99u);  // Stale callback skipped!
            REQUIRE(boot.ActiveContextSlot() == 1u);
            boot.LeaveContext(outer);
        }
        REQUIRE(boot.InspectAsyncCallbacks().tween_stale_callbacks == 1u);
        boot.HandleTweenDespawn(stale_tween, true, [](void*, bool, const void*) {}, nullptr);
        boot.HandleTweenDespawn(tween_2, true, [](void*, bool, const void*) {}, nullptr);

        // 20-cycle close/reopen + tween pool recycle endurance: zero GC handle leaks.
        FakeObject* pooled_tween = env.MakeObj(&env.cls_other, "pooled_tween");
        for (int cycle = 0; cycle < 20; ++cycle) {
            FakeObject* cbus = env.MakeObj(&env.cls_event_bus, "tween_cyc_bus");
            REQUIRE(boot.DestroySecondaryCompositor(1u));
            env.next_secondary_bus = cbus;
            REQUIRE(boot.SpawnSecondaryCompositor(1u, b1, &err));
            const auto tc = boot.EnterBusContext(cbus);
            boot.HandleTweenAddActive(pooled_tween, [](void*, const void*) {}, nullptr);
            boot.LeaveContext(tc);
            REQUIRE(boot.HandleTweenOnCallback(cb_obj, pooled_tween, observe_tween_cb, nullptr));
            REQUIRE(s_seen_slot == 1u);
            boot.HandleTweenDespawn(pooled_tween, true, [](void*, bool, const void*) {}, nullptr);
        }

        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(boot.DestroySecondaryCompositor(2u));
    }
    REQUIRE(env.live_handle_count == caller_handles);
}

void TestUniTaskRunnerContextGenerationAndRecycling() {
    FakeEnv env{};
    FakeEnv::active = &env;

    FakeObject* primary_link = env.MakeObj(&env.cls_other, "ut_link_0");
    FakeObject* link_1 = env.MakeObj(&env.cls_other, "ut_link_1");
    FakeObject* link_2 = env.MakeObj(&env.cls_other, "ut_link_2");
    FakeObject* bus_0 = env.MakeObj(&env.cls_event_bus, "ut_bus_0");
    FakeObject* bus_1 = env.MakeObj(&env.cls_event_bus, "ut_bus_1");
    FakeObject* bus_2 = env.MakeObj(&env.cls_event_bus, "ut_bus_2");
    FakeObject* comp_0 = env.MakeObj(&env.cls_game_compositor, "ut_comp_0");
    comp_0->bus = bus_0;
    comp_0->is_running = 1u;

    FakeObject* cam_1 = env.MakeObj(&env.cls_other, "ut_cam_1");
    FakeObject* cam_2 = env.MakeObj(&env.cls_other, "ut_cam_2");
    FakeObject* ui_1 = env.MakeObj(&env.cls_game_object, "ut_ui_1");
    FakeObject* ui_2 = env.MakeObj(&env.cls_game_object, "ut_ui_2");
    FakeObject* doc_1 = env.MakeObj(&env.cls_other, "ut_doc_1");
    FakeObject* doc_2 = env.MakeObj(&env.cls_other, "ut_doc_2");
    doc_1->root_element = env.MakeObj(&env.cls_other, "ut_root_1");
    doc_2->root_element = env.MakeObj(&env.cls_other, "ut_root_2");

    env.static_zaap_link = primary_link;
    FakeObject* primary_list = env.MakeObj(&env.cls_layer_list, "ut_layers_0");
    env.static_layers_list = primary_list;
    for (std::size_t i = 0u; i < 10u; ++i) {
        FakeObject* layer = env.MakeObj(&env.cls_ui_layer, "ut_layer_0");
        layer->layer_order = static_cast<std::int32_t>(i);
        layer->layer_name = env.MakeStr(L"U" + std::to_wstring(i));
        env.static_layers[i] = layer;
        primary_list->list_items.push_back(layer);
    }

    SecondarySlotViewBinding b1{};
    b1.scene_handle = 110;
    b1.isolated_layer = 29;
    b1.camera_gchandle = env.Pin(cam_1);
    b1.ui_object_gchandle = env.Pin(ui_1);
    b1.ui_document_gchandle = env.Pin(doc_1);
    b1.zaap_link_gchandle = env.Pin(link_1);

    SecondarySlotViewBinding b2{};
    b2.scene_handle = 220;
    b2.isolated_layer = 28;
    b2.camera_gchandle = env.Pin(cam_2);
    b2.ui_object_gchandle = env.Pin(ui_2);
    b2.ui_document_gchandle = env.Pin(doc_2);
    b2.zaap_link_gchandle = env.Pin(link_2);
    const std::size_t caller_handles = env.live_handle_count;

    {
        SecondaryCompositorBootstrap boot(env.MakeBindings());
        env.observe_bootstrap = &boot;
        boot.RegisterPrimaryCompositor(comp_0);

        std::string err;
        env.next_secondary_bus = bus_1;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, b1, &err));
        env.next_secondary_bus = bus_2;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, b2, &err));

        FakeObject* runner_0 = env.MakeObj(&env.cls_other, "runner_0");
        FakeObject* runner_1 = env.MakeObj(&env.cls_other, "runner_1");
        FakeObject* runner_2 = env.MakeObj(&env.cls_other, "runner_2");
        auto assign_runner = [](void* sm_ref, void** field_ref, const void*) {
            *field_ref = sm_ref;
        };

        // Register runners in Slot 0, Slot 1, and Slot 2.
        {
            void* field = nullptr;
            boot.HandleUniTaskSetStateMachine(runner_0, &field, assign_runner, nullptr);
            const auto t1 = boot.EnterBusContext(bus_1);
            boot.HandleUniTaskSetStateMachine(runner_1, &field, assign_runner, nullptr);
            boot.LeaveContext(t1);
            const auto t2 = boot.EnterBusContext(bus_2);
            boot.HandleUniTaskSetStateMachine(runner_2, &field, assign_runner, nullptr);
            boot.LeaveContext(t2);
        }

        static SecondaryCompositorBootstrap* s_boot = nullptr;
        static FakeEnv* s_env = nullptr;
        static std::size_t s_seen_slot = 99u;
        static void* s_seen_link = nullptr;
        s_boot = &boot;
        s_env = &env;
        auto observe_run = [](void*, const void*) {
            s_seen_slot = s_boot->ActiveContextSlot();
            s_seen_link = s_env->static_zaap_link;
        };

        // Concurrent execution + reentrant Slot 0 primary continuation inside Slot 1.
        boot.HandleUniTaskRun(runner_1, observe_run, nullptr);
        REQUIRE(s_seen_slot == 1u && s_seen_link == link_1);
        REQUIRE(boot.ActiveContextSlot() == 0u && env.static_zaap_link == primary_link);

        boot.HandleUniTaskRun(runner_2, observe_run, nullptr);
        REQUIRE(s_seen_slot == 2u && s_seen_link == link_2);
        REQUIRE(boot.ActiveContextSlot() == 0u && env.static_zaap_link == primary_link);

        {
            const auto outer = boot.EnterBusContext(bus_1);
            boot.HandleUniTaskRun(runner_0, observe_run, nullptr);
            REQUIRE(s_seen_slot == 0u && s_seen_link == primary_link);
            REQUIRE(boot.ActiveContextSlot() == 1u && env.static_zaap_link == link_1);
            boot.LeaveContext(outer);
        }
        REQUIRE(boot.InspectAsyncCallbacks().unitask_runs_routed == 2u);

        // TryReturn preserves bool result (COMDAT-folded Return/TryReturn) and clears tracking
        //    so a pooled runner recycled to Slot 0 never leaks Slot 1 context.
        REQUIRE(boot.HandleUniTaskTryReturn(runner_1, [](void*, const void*) { return true; }, nullptr));
        REQUIRE(!boot.HandleUniTaskTryReturn(runner_1, [](void*, const void*) { return false; }, nullptr));
        boot.HandleUniTaskRun(runner_1, observe_run, nullptr);
        REQUIRE(s_seen_slot == 0u && s_seen_link == primary_link);

        // Recycle runner_1 from TaskPool into Slot 2.
        {
            void* field = nullptr;
            const auto t2 = boot.EnterBusContext(bus_2);
            boot.HandleUniTaskSetStateMachine(runner_1, &field, assign_runner, nullptr);
            boot.LeaveContext(t2);
        }
        boot.HandleUniTaskRun(runner_1, observe_run, nullptr);
        REQUIRE(s_seen_slot == 2u && s_seen_link == link_2);
        boot.HandleUniTaskReturn(runner_1, [](void*, const void*) {}, nullptr);

        // Stale generation after Slot 1 close + reopen:
        //    - AsyncUniTaskVoid (kind 0): skips MoveNext and calls runner.Return().
        //    - AsyncUniTask<T> (kind 1) & AsyncUniTask<T, R> (kind 2): skips MoveNext and calls
        //      runner.SetException(OperationCanceledException) so awaiters unblock cleanly.
        FakeObject* stale_void_runner = env.MakeObj(&env.cls_unitask_runner, "stale_void_runner");
        FakeObject* stale_task_runner = env.MakeObj(&env.cls_unitask_runner, "stale_task_runner");
        FakeObject* stale_task_t_runner = env.MakeObj(&env.cls_unitask_runner, "stale_task_t_runner");
        {
            void* field = nullptr;
            const auto t1 = boot.EnterBusContext(bus_1);
            boot.HandleUniTaskSetStateMachine(stale_void_runner, &field, assign_runner, nullptr);
            boot.HandleUniTaskSetStateMachine(stale_task_runner, &field, assign_runner, nullptr);
            boot.HandleUniTaskSetStateMachine(stale_task_t_runner, &field, assign_runner, nullptr);
            boot.LeaveContext(t1);
        }
        REQUIRE(boot.DestroySecondaryCompositor(1u));
        FakeObject* bus_1_reopened = env.MakeObj(&env.cls_event_bus, "ut_bus_1_reopened");
        env.next_secondary_bus = bus_1_reopened;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, b1, &err));
        {
            s_seen_slot = 99u;
            const auto outer = boot.EnterBusContext(bus_1_reopened);
            boot.HandleUniTaskRun(stale_void_runner, observe_run, nullptr, 0u);
            boot.HandleUniTaskRun(stale_task_runner, observe_run, nullptr, 1u);
            boot.HandleUniTaskRun(stale_task_t_runner, observe_run, nullptr, 2u);
            REQUIRE(s_seen_slot == 99u);  // None of the retired MoveNext() callbacks ran!
            REQUIRE(stale_void_runner->runner_return_calls == 1);
            REQUIRE(stale_void_runner->runner_set_exception_calls == 0);
            REQUIRE(stale_task_runner->runner_set_exception_calls == 1);
            REQUIRE(stale_task_runner->runner_last_exception != nullptr);
            REQUIRE(static_cast<FakeObject*>(stale_task_runner->runner_last_exception)->klass == &env.cls_oce);
            REQUIRE(stale_task_t_runner->runner_set_exception_calls == 1);
            REQUIRE(stale_task_t_runner->runner_last_exception != nullptr);
            REQUIRE(static_cast<FakeObject*>(stale_task_t_runner->runner_last_exception)->klass == &env.cls_oce);
            REQUIRE(env.oce_ctor_calls == 2);
            REQUIRE(boot.ActiveContextSlot() == 1u && env.static_zaap_link == link_1);
            boot.LeaveContext(outer);
        }
        REQUIRE(boot.InspectAsyncCallbacks().unitask_stale_runs == 3u);
        REQUIRE(boot.InspectAsyncCallbacks().unitask_stale_cleaned == 3u);

        // Worker-thread SwitchToThreadPool -> SwitchToMainThread round-trip:
        //    worker thread never mutates main-thread statics and never steals main-thread slot.
        FakeObject* tp_runner = env.MakeObj(&env.cls_other, "tp_runner");
        FakeObject* worker_only_runner = env.MakeObj(&env.cls_other, "worker_only_runner");
        {
            void* field = nullptr;
            const auto t1 = boot.EnterBusContext(bus_1_reopened);
            boot.HandleUniTaskSetStateMachine(tp_runner, &field, assign_runner, nullptr);

            std::atomic<bool> worker_ran{false};
            std::thread worker([&]() {
                // Worker-thread Run on a main-thread-owned runner must NOT touch main-thread statics.
                boot.HandleUniTaskRun(
                    tp_runner,
                    [](void* ptr, const void*) {
                        (void)ptr;
                    },
                    nullptr);
                // Worker-thread SetStateMachine while main thread is in Slot 1 must NOT adopt Slot 1.
                void* wfield = nullptr;
                boot.HandleUniTaskSetStateMachine(worker_only_runner, &wfield, assign_runner, nullptr);
                worker_ran.store(true, std::memory_order_release);
            });
            worker.join();
            REQUIRE(worker_ran.load(std::memory_order_acquire));
            REQUIRE(boot.ActiveContextSlot() == 1u && env.static_zaap_link == link_1);
            boot.LeaveContext(t1);
        }
        // Main-thread resume after SwitchToMainThread MUST still enter Slot 1 for tp_runner,
        // while worker_only_runner MUST stay in Slot 0.
        boot.HandleUniTaskRun(tp_runner, observe_run, nullptr);
        REQUIRE(s_seen_slot == 1u && s_seen_link == link_1);
        boot.HandleUniTaskRun(worker_only_runner, observe_run, nullptr);
        REQUIRE(s_seen_slot == 0u && s_seen_link == primary_link);
        boot.HandleUniTaskReturn(tp_runner, [](void*, const void*) {}, nullptr);
        boot.HandleUniTaskReturn(worker_only_runner, [](void*, const void*) {}, nullptr);
        boot.HandleUniTaskReturn(runner_2, [](void*, const void*) {}, nullptr);

        // 20-cycle close/reopen + TaskPool recycle endurance: zero GC handle leaks.
        FakeObject* pooled_runner = env.MakeObj(&env.cls_other, "pooled_runner");
        for (int cycle = 0; cycle < 20; ++cycle) {
            FakeObject* cbus = env.MakeObj(&env.cls_event_bus, "ut_cyc_bus");
            REQUIRE(boot.DestroySecondaryCompositor(1u));
            env.next_secondary_bus = cbus;
            REQUIRE(boot.SpawnSecondaryCompositor(1u, b1, &err));
            void* field = nullptr;
            const auto tc = boot.EnterBusContext(cbus);
            boot.HandleUniTaskSetStateMachine(pooled_runner, &field, assign_runner, nullptr);
            boot.LeaveContext(tc);
            boot.HandleUniTaskRun(pooled_runner, observe_run, nullptr);
            REQUIRE(s_seen_slot == 1u);
            REQUIRE(boot.HandleUniTaskTryReturn(pooled_runner, [](void*, const void*) { return true; }, nullptr));
        }

        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(boot.DestroySecondaryCompositor(2u));
    }
    REQUIRE(env.live_handle_count == caller_handles);
}

void TestManagedExceptionPropagationThroughDetourHandlers() {
    // Regression for ucrtbase.dll 0xc0000409 subcode 7 (std::terminate) during server switch:
    // On Windows x64 IL2CPP, managed C# exceptions unwind as native C++ exceptions
    // (Il2CppExceptionWrapper). Any detour handler marked noexcept converts a caught C# exception
    // into std::terminate(). Verify propagation AND RAII cleanup across detour boundaries.
    struct FakeIl2CppExceptionWrapper {
        int code = 42;
    };

    FakeEnv env;
    FakeEnv::active = &env;

    FakeObject* primary_comp = env.MakeObj(&env.cls_game_compositor, "comp_A");
    FakeObject* primary_bus = env.MakeObj(&env.cls_event_bus, "bus_A");
    primary_comp->bus = primary_bus;
    FakeObject* primary_link = env.MakeObj(&env.cls_other, "link_A");
    FakeObject* sec1_bus = env.MakeObj(&env.cls_event_bus, "bus_B");
    FakeObject* sec2_bus = env.MakeObj(&env.cls_event_bus, "bus_C");
    FakeObject* sec1_link = env.MakeObj(&env.cls_other, "link_B");
    FakeObject* sec2_link = env.MakeObj(&env.cls_other, "link_C");
    FakeObject* doc1 = env.MakeObj(&env.cls_other, "doc_1");
    FakeObject* root1 = env.MakeObj(&env.cls_other, "root_1");
    doc1->root_element = root1;
    FakeObject* doc2 = env.MakeObj(&env.cls_other, "doc_2");
    FakeObject* root2 = env.MakeObj(&env.cls_other, "root_2");
    doc2->root_element = root2;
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

    struct FakeReloginSm {
        std::int32_t state = -1;
        std::int32_t pad = 0;
        void* self_conn = nullptr;
        float elapsed = 0.0f;
    };
    static int f_conn_bus = 970;
    static int f_ui_bus = 971;
    static int f_console_bus = 972;
    static int f_console_obj = 973;
    static std::uint64_t s_clock_ms = 20000u;
    s_clock_ms = 20000u;

    FakeObject* vol_0 = env.MakeObj(&env.cls_other, "vol_0");
    FakeObject* vol_2 = env.MakeObj(&env.cls_other, "vol_2");
    env.static_iso_map_root = vol_0;

    auto b = env.MakeBindings();
    b.connection_bus_field = &f_conn_bus;
    b.ui_layers_bus_field = &f_ui_bus;
    b.console_service_bus_field = &f_console_bus;
    b.console_service_console_field = &f_console_obj;
    b.post_process_volume_field = &env.f_iso_map_root;
    b.behaviour_get_enabled = [](void* obj, const void*) -> bool {
        return obj != nullptr && static_cast<FakeObject*>(obj)->active;
    };
    b.behaviour_set_enabled = [](void* obj, bool enabled, const void*) {
        if (obj != nullptr) static_cast<FakeObject*>(obj)->active = enabled;
    };
    b.relogin_sm_state_offset = offsetof(FakeReloginSm, state);
    b.relogin_sm_this_offset = offsetof(FakeReloginSm, self_conn);
    b.relogin_sm_elapsed_offset = offsetof(FakeReloginSm, elapsed);
    b.relogin_sm_offsets_valid = true;
    b.monotonic_ms_clock = []() -> std::uint64_t { return s_clock_ms; };

    static FakeObject* s_root1 = nullptr;
    static FakeObject* s_root2 = nullptr;
    static int s_panel1 = 1;
    static int s_panel2 = 2;
    s_root1 = root1;
    s_root2 = root2;
    b.visual_element_get_panel = [](void* ve, const void*) -> void* {
        if (ve == s_root1) return &s_panel1;
        if (ve == s_root2) return &s_panel2;
        return nullptr;
    };

    static auto s_base_get = b.field_get_value;
    s_base_get = b.field_get_value;
    b.field_get_value = [](void* obj, void* field, void* out) {
        auto* f = static_cast<FakeObject*>(obj);
        if (!f || !out) return;
        if (field == &f_conn_bus || field == &f_ui_bus || field == &f_console_bus) {
            std::memcpy(out, &f->bus, sizeof(void*));
            return;
        }
        if (field == &f_console_obj) {
            std::memcpy(out, &f->console_obj, sizeof(void*));
            return;
        }
        s_base_get(obj, field, out);
    };

    static bool s_throw_on_disable = false;
    s_throw_on_disable = false;
    static auto s_base_set_active = b.game_object_set_active;
    s_base_set_active = b.game_object_set_active;
    b.game_object_set_active = [](void* go, bool active, const void* mi) {
        if (s_base_set_active) s_base_set_active(go, active, mi);
        if (!active && s_throw_on_disable) {
            throw FakeIl2CppExceptionWrapper{99};
        }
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
        REQUIRE(boot.RegisterStaticIsolationRefField(
            &env.cls_isolated_world, &env.f_iso_map_root, &env.cls_other, false, false, false));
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
        REQUIRE(boot.SpawnSecondaryCompositor(1u, make_binding(701, h_link1, h_cam1, h_ui1, h_doc1), &err));
        env.next_secondary_bus = sec2_bus;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, make_binding(702, h_link2, h_cam2, h_ui2, h_doc2), &err));
        boot.SetVisibleSlot(1u);

        // UI layers zero-arg detour throws -> propagates & restores ActiveContextSlot to 0.
        FakeObject* ui_svc1 = env.MakeObj(&env.cls_other, "gms_1");
        ui_svc1->bus = sec1_bus;
        bool caught = false;
        try {
            boot.HandleUiLayersZeroArg(ui_svc1, [](void*, const void*) {
                throw FakeIl2CppExceptionWrapper{1};
            }, nullptr);
        } catch (const FakeIl2CppExceptionWrapper& e) {
            caught = (e.code == 1);
        }
        REQUIRE(caught);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        // EventDispatcher.ProcessEvent detour throws -> propagates & restores ActiveContextSlot to 0.
        caught = false;
        try {
            boot.HandleEventDispatcherProcessEvent(
                nullptr, nullptr, &s_panel1,
                [](void*, void*, void*, const void*) {
                    throw FakeIl2CppExceptionWrapper{2};
                },
                nullptr);
        } catch (const FakeIl2CppExceptionWrapper& e) {
            caught = (e.code == 2);
        }
        REQUIRE(caught);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        // ReloginTokenWait throws during timed-out MoveNext -> propagates, restores context,
        // decrements timeout depth (next AuthScreenCtor not promoted), and runs FinishMoveNext.
        FakeObject* conn1 = env.MakeObj(&env.cls_other, "pu_1");
        conn1->bus = sec1_bus;
        FakeReloginSm sm{};
        sm.self_conn = conn1;
        boot.HandleReloginTokenWait(&sm, [](void* p, const void*) {
            static_cast<FakeReloginSm*>(p)->state = 0;
        }, nullptr);
        s_clock_ms += single_window::adapters::sessions::dofus::kReloginTokenGraceTimeoutMs;
        caught = false;
        try {
            boot.HandleReloginTokenWait(&sm, [](void* p, const void*) {
                static_cast<FakeReloginSm*>(p)->state = -2;
                throw FakeIl2CppExceptionWrapper{3};
            }, nullptr);
        } catch (const FakeIl2CppExceptionWrapper& e) {
            caught = (e.code == 3);
        }
        REQUIRE(caught);
        REQUIRE(boot.ActiveContextSlot() == 0u);
        static bool s_auth_show_ui = true;
        s_auth_show_ui = true;
        boot.HandleAuthScreenCtor(
            nullptr, false, false,
            [](void*, bool, bool show_ui, const void*) { s_auth_show_ui = show_ui; },
            nullptr);
        REQUIRE(!s_auth_show_ui);  // Timeout depth was cleanly unwound.

        // UniTask Run throws -> propagates & restores ActiveContextSlot to 0.
        FakeObject* runner = env.MakeObj(&env.cls_unitask_runner, "runner_1");
        {
            const auto t1 = boot.EnterBusContext(sec1_bus);
            void* runner_ref = runner;
            boot.HandleUniTaskSetStateMachine(nullptr, &runner_ref, [](void*, void**, const void*) {}, nullptr);
            boot.LeaveContext(t1);
        }
        caught = false;
        try {
            boot.HandleUniTaskRun(runner, [](void*, const void*) {
                throw FakeIl2CppExceptionWrapper{4};
            }, nullptr, 1u);
        } catch (const FakeIl2CppExceptionWrapper& e) {
            caught = (e.code == 4);
        }
        REQUIRE(caught);
        REQUIRE(boot.ActiveContextSlot() == 0u);

        // OptionLoaded throws -> propagates cleanly (even through const handler).
        caught = false;
        try {
            (void)boot.HandleOptionLoaded(
                nullptr,
                [](void*, const void*) -> bool { throw FakeIl2CppExceptionWrapper{5}; },
                nullptr);
        } catch (const FakeIl2CppExceptionWrapper& e) {
            caught = (e.code == 5);
        }
        REQUIRE(caught);

        // DelegateList.Add and TweenManager.AddActiveTween roll back tracking on throw.
        FakeObject* dl = env.MakeObj(&env.cls_delegate_list, "dl");
        FakeObject* act = env.MakeObj(&env.cls_delegate, "act");
        FakeObject* tw = env.MakeObj(&env.cls_other, "tw");
        {
            const auto t1 = boot.EnterBusContext(sec1_bus);
            caught = false;
            try {
                boot.HandleDelegateListAdd(dl, act, [](void*, void*, const void*) {
                    throw FakeIl2CppExceptionWrapper{6};
                }, nullptr);
            } catch (const FakeIl2CppExceptionWrapper& e) {
                caught = (e.code == 6);
            }
            REQUIRE(caught);

            caught = false;
            try {
                boot.HandleTweenAddActive(tw, [](void*, const void*) {
                    throw FakeIl2CppExceptionWrapper{7};
                }, nullptr);
            } catch (const FakeIl2CppExceptionWrapper& e) {
                caught = (e.code == 7);
            }
            REQUIRE(caught);
            boot.LeaveContext(t1);
        }
        // Tween rollback verified: callback on tw must run in slot 0, not slot 1.
        static std::size_t s_tw_slot = 99u;
        s_tw_slot = 99u;
        static SecondaryCompositorBootstrap* s_boot = nullptr;
        s_boot = &boot;
        boot.HandleTweenOnCallback(
            nullptr, tw,
            [](void*, void*, const void*) -> bool {
                s_tw_slot = s_boot->ActiveContextSlot();
                return true;
            },
            nullptr);
        REQUIRE(s_tw_slot == 0u);

        // Hidden Slot 2 HandlePostProcessUpdate throws -> re-syncs Volume back to disabled!
        {
            const auto t2 = boot.EnterBusContext(sec2_bus);
            env.static_iso_map_root = vol_2;
            boot.HandlePostProcessUpdate(nullptr, [](void*, const void*) {}, nullptr);
            REQUIRE(!vol_2->active);

            caught = false;
            try {
                boot.HandlePostProcessUpdate(nullptr, [](void*, const void*) {
                    throw FakeIl2CppExceptionWrapper{8};
                }, nullptr);
            } catch (const FakeIl2CppExceptionWrapper& e) {
                caught = (e.code == 8);
            }
            REQUIRE(caught);
            REQUIRE(!vol_2->active);  // Arbiter re-disabled hidden slot's Volume despite throw!
            boot.LeaveContext(t2);
        }

        // ConsoleServiceReset on host slot with live console throws -> propagates cleanly.
        FakeObject* host_console_svc = env.MakeObj(&env.cls_other, "console_0");
        host_console_svc->bus = primary_bus;
        host_console_svc->console_obj = env.MakeObj(&env.cls_other, "qc_live");
        caught = false;
        try {
            boot.HandleConsoleServiceReset(host_console_svc, [](void*, const void*) {
                throw FakeIl2CppExceptionWrapper{9};
            }, nullptr);
        } catch (const FakeIl2CppExceptionWrapper& e) {
            caught = (e.code == 9);
        }
        REQUIRE(caught);

        // DestroySecondaryCompositor must never std::terminate if OnDisable throws.
        s_throw_on_disable = true;
        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(boot.DestroySecondaryCompositor(2u));
        s_throw_on_disable = false;
    }
    REQUIRE(env.live_handle_count == caller_handles);
}

void TestAsyncCallbackIndexedTrackingReflectionCacheAndAddressReuse() {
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

    SecondarySlotViewBinding b1{};
    b1.scene_handle = 601;
    b1.zaap_link_gchandle = env.Pin(link_1);
    b1.camera_gchandle = env.Pin(cam_1);
    b1.ui_object_gchandle = env.Pin(ui_1);
    b1.ui_document_gchandle = env.Pin(doc_1);

    SecondarySlotViewBinding b2{};
    b2.scene_handle = 602;
    b2.zaap_link_gchandle = env.Pin(link_2);
    b2.camera_gchandle = env.Pin(cam_2);
    b2.ui_object_gchandle = env.Pin(ui_2);
    b2.ui_document_gchandle = env.Pin(doc_2);
    const std::size_t caller_handles = env.live_handle_count;

    struct CallCounters {
        SecondaryCompositorBindings orig{};
        bool counting = false;
        std::uint64_t gchandle_get_calls = 0u;
        std::uint64_t field_lookup_calls = 0u;
        std::size_t last_fallback_slot = 99u;
        SecondaryCompositorBootstrap* boot = nullptr;
    };
    static CallCounters* s_cnt = nullptr;
    CallCounters cnt{};
    cnt.orig = env.MakeBindings();
    s_cnt = &cnt;

    auto bindings = cnt.orig;
    bindings.gchandle_get_target = [](std::uintptr_t h) -> void* {
        if (s_cnt->counting) {
            ++s_cnt->gchandle_get_calls;
        }
        return s_cnt->orig.gchandle_get_target(h);
    };
    bindings.class_get_field_from_name = [](void* klass, const char* name) -> void* {
        if (s_cnt->counting) {
            ++s_cnt->field_lookup_calls;
        }
        return s_cnt->orig.class_get_field_from_name(klass, name);
    };

    {
        SecondaryCompositorBootstrap boot(bindings);
        env.observe_bootstrap = &boot;
        cnt.boot = &boot;
        boot.RegisterPrimaryCompositor(comp_0);
        std::string err;
        env.next_secondary_bus = bus_1;
        REQUIRE(boot.SpawnSecondaryCompositor(1u, b1, &err));
        env.next_secondary_bus = bus_2;
        REQUIRE(boot.SpawnSecondaryCompositor(2u, b2, &err));

        // O(1) indexed tracking regression: 400 DelegateList.Add + single-callback completions
        // must NOT trigger O(N^2) gchandle_get_target scans (would be ~320,000+ calls before fix).
        std::vector<FakeObject*> dls;
        std::vector<FakeObject*> ops;
        dls.reserve(400u);
        ops.reserve(400u);
        cnt.gchandle_get_calls = 0u;
        cnt.field_lookup_calls = 0u;

        for (std::size_t i = 0u; i < 400u; ++i) {
            FakeObject* dl = env.MakeObj(&env.cls_delegate_list, "dl");
            FakeObject* ll = env.MakeObj(&env.cls_linked_list, "ll");
            FakeObject* cb = env.MakeObj(&env.cls_delegate, "cb");
            FakeObject* node = env.MakeObj(&env.cls_linked_node, "node");
            FakeObject* op = env.MakeObj(&env.cls_async_op, "op");
            node->ll_item = cb;
            node->ll_next = node;
            ll->ll_head = node;
            ll->ll_count = 1;
            dl->delegate_list_callbacks = ll;
            op->async_completed_list = dl;
            dls.push_back(dl);
            ops.push_back(op);

            const auto tok = boot.EnterBusContext((i % 2u == 0u) ? bus_1 : bus_2);
            cnt.counting = true;
            boot.HandleDelegateListAdd(dl, cb, [](void*, void*, const void*) {}, nullptr);
            cnt.counting = false;
            boot.LeaveContext(tok);
        }
        // Amortized pruning ran once at threshold 256 (512 weak checks), keeping GCHandle lookups
        // strictly O(N) instead of O(N^2) (~160,000 calls before indexing).
        REQUIRE(cnt.gchandle_get_calls < 1000u);
        REQUIRE(boot.InspectContextSwitchProfile().delegate_max_tracked >= 400u);
        REQUIRE(boot.InspectContextSwitchProfile().delegate_prunes >= 1u);

        // Reflection metadata cache + zero-allocation fast path: 400 completions must look up
        // reflection fields only ONCE per class (6 fields total across all 400 ops) and avoid
        // O(N^2) scans across tracked_delegate_callbacks_.
        cnt.field_lookup_calls = 0u;
        cnt.gchandle_get_calls = 0u;
        // Group by slot while already in that slot so gchandle_get_calls measures pure callback
        // resolution (zero context switches inside HandleAsyncOpInvokeCompletionEvent).
        for (std::size_t pass = 0u; pass < 2u; ++pass) {
            const auto tok = boot.EnterBusContext(pass == 0u ? bus_1 : bus_2);
            for (std::size_t i = pass; i < 400u; i += 2u) {
                cnt.last_fallback_slot = 99u;
                cnt.counting = true;
                boot.HandleAsyncOpInvokeCompletionEvent(ops[i], [](void*, const void*) {
                    s_cnt->last_fallback_slot = s_cnt->boot->ActiveContextSlot();
                }, nullptr);
                boot.HandleDelegateListClear(dls[i], [](void*, const void*) {}, nullptr);
                cnt.counting = false;
                const std::size_t expected_slot = (pass == 0u) ? 1u : 2u;
                REQUIRE(cnt.last_fallback_slot == expected_slot);
            }
            boot.LeaveContext(tok);
        }
        REQUIRE(cnt.field_lookup_calls <= 6u);
        REQUIRE(cnt.gchandle_get_calls < 1500u);

        // Address-reuse safety: simulate GC collecting a DelegateList and reusing its exact
        // raw pointer for a brand-new DelegateList belonging to Slot 2 instead of Slot 1.
        FakeObject* reused_dl = env.MakeObj(&env.cls_delegate_list, "reused_dl");
        FakeObject* old_cb = env.MakeObj(&env.cls_delegate, "old_cb");
        {
            const auto t1 = boot.EnterBusContext(bus_1);
            boot.HandleDelegateListAdd(reused_dl, old_cb, [](void*, void*, const void*) {}, nullptr);
            boot.LeaveContext(t1);
        }
        // Expire weak handles pointing to reused_dl as if Boehm GC collected the previous object.
        for (auto& [h, ptr] : env.gc_handles) {
            if (ptr == reused_dl) {
                ptr = nullptr;
            }
        }
        FakeObject* new_cb = env.MakeObj(&env.cls_delegate, "new_cb");
        FakeObject* reused_ll = env.MakeObj(&env.cls_linked_list, "reused_ll");
        FakeObject* reused_node = env.MakeObj(&env.cls_linked_node, "reused_node");
        FakeObject* reused_op = env.MakeObj(&env.cls_async_op, "reused_op");
        reused_node->ll_item = new_cb;
        reused_node->ll_next = reused_node;
        reused_ll->ll_head = reused_node;
        reused_ll->ll_count = 1;
        reused_dl->delegate_list_callbacks = reused_ll;
        reused_op->async_completed_list = reused_dl;
        {
            const auto t2 = boot.EnterBusContext(bus_2);
            boot.HandleDelegateListAdd(reused_dl, new_cb, [](void*, void*, const void*) {}, nullptr);
            boot.LeaveContext(t2);
        }
        cnt.last_fallback_slot = 99u;
        boot.HandleAsyncOpInvokeCompletionEvent(reused_op, [](void*, const void*) {
            s_cnt->last_fallback_slot = s_cnt->boot->ActiveContextSlot();
        }, nullptr);
        REQUIRE(cnt.last_fallback_slot == 2u);
        boot.HandleDelegateListClear(reused_dl, [](void*, const void*) {}, nullptr);

        // O(1) Tween tracking + amortized prune + address-reuse safety.
        cnt.gchandle_get_calls = 0u;
        std::vector<FakeObject*> tweens;
        tweens.reserve(300u);
        for (std::size_t i = 0u; i < 300u; ++i) {
            FakeObject* tw = env.MakeObj(&env.cls_other, "tw");
            tweens.push_back(tw);
            const auto tok = boot.EnterBusContext((i % 2u == 0u) ? bus_1 : bus_2);
            cnt.counting = true;
            boot.HandleTweenAddActive(tw, [](void*, const void*) {}, nullptr);
            cnt.counting = false;
            boot.LeaveContext(tok);
        }
        REQUIRE(cnt.gchandle_get_calls < 1000u);
        REQUIRE(boot.InspectContextSwitchProfile().tween_max_tracked >= 300u);
        REQUIRE(boot.InspectContextSwitchProfile().tween_prunes >= 1u);
        for (std::size_t i = 0u; i < 300u; ++i) {
            cnt.last_fallback_slot = 99u;
            boot.HandleTweenOnCallback(nullptr, tweens[i], [](void*, void*, const void*) -> bool {
                s_cnt->last_fallback_slot = s_cnt->boot->ActiveContextSlot();
                return true;
            }, nullptr);
            REQUIRE(cnt.last_fallback_slot == ((i % 2u == 0u) ? 1u : 2u));
            boot.HandleTweenDespawn(tweens[i], true, [](void*, bool, const void*) {}, nullptr);
        }

        REQUIRE(boot.DestroySecondaryCompositor(1u));
        REQUIRE(boot.DestroySecondaryCompositor(2u));
    }
    REQUIRE(env.live_handle_count == caller_handles);
    FakeEnv::active = nullptr;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--check-missing-fixture") {
        FakeObject runner{};
        REQUIRE(runner.runner_last_exception != nullptr);
        // Reaching the point of use means the failed requirement did not stop the test.
        return 0;
    }
    TestPreviewClosureOwner();
    TestCombatPreviewInlineThreadPoolExecution();
    TestDelegateListPerCallbackContextAndGeneration();
    TestDotweenContextGenerationAndRecycling();
    TestUniTaskRunnerContextGenerationAndRecycling();
    TestManagedExceptionPropagationThroughDetourHandlers();
    TestAsyncCallbackIndexedTrackingReflectionCacheAndAddressReuse();
    std::cout << "adapters_secondary_compositor_callbacks PASSED (7 tests)\n";
    return 0;
}
