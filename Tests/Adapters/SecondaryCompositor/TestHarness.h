#pragma once

#include <stdexcept>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/ScopedContextGuard.h"
#include "Runtime/Adapters/Sessions/Dofus/SessionMethodDetour.h"
#include "Tests/Adapters/Require.h"

namespace single_window::tests::secondary_compositor {

using namespace single_window::adapters::sessions::dofus;

// Fake managed objects for deterministic offline verification.
struct FakeObject {
    void* klass = nullptr;
    std::string tag{};
    bool active = true;
    bool destroyed = false;
    bool other_blocker = false;
    bool ddol_called = false;
    std::int32_t moved_to_scene = 0;

    bool hidden_by_style = false;
    bool transparent = false;
    bool invisible = false;
    int map_updates = 0;
    int display_requests = 0;
    bool display_throws = false;
    void* map_world = nullptr;
    void* banner_view = nullptr;
    // Compositor fields
    void* bus = nullptr;
    void* registry = nullptr;
    std::uint8_t is_running = 0u;

    // Launcher service fields
    void* launcher_bus = nullptr;
    void* console_obj = nullptr;

    // Layer fields
    std::int32_t layer_order = 0;
    void* layer_name = nullptr;

    // List<Layer> / List<int> items
    std::vector<void*> list_items{};
    std::vector<std::int32_t> int_items{};

    // UIDocument root
    void* root_element = nullptr;

    // String payload (UTF-16)
    std::wstring utf16{};

    // ZaapLink status
    bool link_open = true;

    // UI view-hub / Addressables delegate-chain test fields
    void* delegate_target = nullptr;
    void* completion_cb = nullptr;
    void* view_loader_hub = nullptr;
    void* view_loader_layer = nullptr;
    void* async_completed_list = nullptr;
    void* async_handle_obj = nullptr;
    void* delegate_list_callbacks = nullptr;
    void* delegate_list_release = nullptr;
    std::uint8_t delegate_list_invoking = 0u;
    void* ll_head = nullptr;
    std::int32_t ll_count = 0;
    void* ll_item = nullptr;
    void* ll_next = nullptr;
    int runner_return_calls = 0;
    int runner_set_exception_calls = 0;
    void* runner_last_exception = nullptr;
    std::function<void(void*, void**)> custom_invoke{};
};

struct FakeEnv {
    static inline FakeEnv* active = nullptr;

    // Distinct class tokens
    int cls_game_object = 1;
    int cls_game_compositor = 2;
    int cls_event_bus = 3;
    int cls_launcher_service = 4;
    int cls_ui_layer = 5;
    int cls_layer_list = 6;
    int cls_other = 7;
    int cls_view_hub = 8;
    int cls_view_loader = 9;
    int cls_addr_wrapper = 10;
    int cls_delegate = 11;
    int cls_async_op = 12;
    int cls_delegate_list = 13;
    int cls_linked_list = 14;
    int cls_linked_node = 15;
    int cls_release_delegate = 21;
    int cls_pool_queue = 16;
    int cls_int32_list = 17;
    int cls_int32_val = 18;
    int cls_isolated_world = 19;
    int cls_actor_conv_reg = 20;
    int cls_unitask_runner = 22;
    int cls_oce = 23;
    int cls_boxed_handle = 24;

    // Distinct field tokens
    int f_comp_bus = 10;
    int f_comp_registry = 109;
    int f_comp_running = 11;
    int f_launcher_bus = 12;
    int f_primary_link = 13;
    std::array<int, 3> f_opt_loaded{{14, 15, 16}};
    int f_tracker_doc = 17;
    int f_tracker_root = 18;
    int f_layers_bus = 180;
    int f_layers_list = 19;
    std::array<int, 10> f_layer_slots{{20, 21, 22, 23, 24, 25, 26, 27, 28, 29}};
    int f_layer_order = 30;
    int f_layer_name = 31;
    int f_delegate_target = 32;
    int f_addr_cb = 33;
    int f_loader_hub = 34;
    int f_loader_layer = 35;
    int f_hub_bus = 36;
    int f_op_completed = 37;
    int f_dl_callbacks = 38;
    int f_dl_invoking = 138;
    int f_dl_release = 139;
    int f_ll_head = 39;
    int f_ll_count = 40;
    int f_ll_item = 41;
    int f_ll_next = 42;
    int m_delegate_invoke_vt = 140;
    int m_ll_remove_node = 141;
    int m_release_invoke = 142;
    int m_op_get_handle = 143;
    int m_dl_clear = 144;
    int m_runner_return = 145;
    int m_runner_set_exception = 146;
    int m_oce_ctor = 147;
    int debug_log_exception_calls = 0;
    int dl_clear_calls = 0;
    int oce_ctor_calls = 0;
    int f_iso_map_root = 43;
    int f_iso_entity_root = 44;
    int f_iso_pool_queue = 45;
    int f_iso_action_lines = 46;
    int f_iso_tile_bound = 47;
    int f_iso_actor_registry = 48;
    int m_queue_ctor = 49;
    int m_int_list_ctor = 50;
    int m_int_list_add = 51;

    // Method tokens
    int m_go_ctor = 40;
    int m_layer_ctor = 41;
    int m_list_ctor = 42;
    int m_list_add = 43;

    // Simulated static fields
    void* static_zaap_link = nullptr;
    std::array<std::uint8_t, 3> static_opt_flags{{1u, 1u, 1u}};
    void* static_tracker_doc = nullptr;
    void* static_tracker_root = nullptr;
    void* static_layers_list = nullptr;
    std::array<void*, 10> static_layers{};
    void* static_iso_map_root = nullptr;
    void* static_iso_entity_root = nullptr;
    void* static_iso_pool_queue = nullptr;
    void* static_iso_action_lines = nullptr;
    std::int32_t static_iso_tile_bound = 2147483647;
    void* static_iso_actor_registry = nullptr;
    std::int32_t active_scene = 1;
    int runtime_class_init_calls = 0;

    // 64-bit GC handle table (>32-bit addresses to catch uint32_t truncation).
    std::uintptr_t next_handle = 0x000001A200000001ULL;
    std::unordered_map<std::uintptr_t, void*> gc_handles{};
    std::size_t live_handle_count = 0u;

    // Owned heap allocations for fake objects
    std::vector<std::unique_ptr<FakeObject>> arena{};

    // Callback observation during SetActive(true)
    SecondaryCompositorBootstrap* observe_bootstrap = nullptr;
    bool fail_layer_ctor = false;
    bool fail_collection_ctor = false;
    bool fail_collection_pin = false;
    std::size_t active_slot_during_activate = 0u;
    void* zaap_link_during_activate = nullptr;
    void* next_secondary_bus = nullptr;
    void* next_secondary_registry = nullptr;
    void* primary_cam_ptr = nullptr;
    void* primary_ui_go_ptr = nullptr;
    int fallback_camera_calls = 0;
    int fallback_find_tag_calls = 0;
    int fallback_active_scene_calls = 0;
    int fallback_ddol_calls = 0;
    int fallback_loc_init_calls = 0;
    int fallback_dc_load_calls = 0;
    int fallback_dc_phase_calls = 0;
    int fallback_launcher_connect_calls = 0;
    int fallback_launcher_disconnect_calls = 0;
    int fallback_app_quit_calls = 0;

    FakeObject* MakeObj(void* klass, const char* tag = "") {
        auto obj = std::make_unique<FakeObject>();
        obj->klass = klass;
        obj->tag = tag;
        FakeObject* raw = obj.get();
        arena.push_back(std::move(obj));
        return raw;
    }

    FakeObject* MakeStr(const std::wstring& s) {
        FakeObject* obj = MakeObj(&cls_other, "str");
        obj->utf16 = s;
        return obj;
    }

    std::uintptr_t Pin(void* obj) {
        const std::uintptr_t h = next_handle++;
        gc_handles[h] = obj;
        ++live_handle_count;
        return h;
    }

    SecondaryCompositorBindings MakeBindings() {
        SecondaryCompositorBindings b{};
        b.object_new = [](void* klass) -> void* { return active->MakeObj(klass); };
        b.object_get_class = [](void* obj) -> void* {
            return obj ? static_cast<FakeObject*>(obj)->klass : nullptr;
        };
        b.object_unbox = [](void* obj) -> void* {
            auto* f = static_cast<FakeObject*>(obj);
            return (f && f->async_handle_obj) ? f->async_handle_obj : obj;
        };
        b.runtime_invoke = [](const void* method, void* obj, void** params, void** exc) -> void* {
            if (exc) *exc = nullptr;
            auto* f = static_cast<FakeObject*>(obj);
            if (method == &active->m_go_ctor && f && params && params[0]) {
                f->tag = "go";
            } else if (method == &active->m_layer_ctor && f && params) {
                if (active->fail_layer_ctor && exc) *exc = obj;
                f->layer_order = *static_cast<const std::int32_t*>(params[0]);
                f->layer_name = params[1];
            } else if (method == &active->m_list_ctor && f) {
                f->list_items.clear();
            } else if (method == &active->m_list_add && f && params) {
                f->list_items.push_back(params[0]);
            } else if (method == &active->m_queue_ctor && f) {
                f->list_items.clear();
            } else if (method == &active->m_int_list_ctor && f) {
                if (active->fail_collection_ctor && exc) *exc = obj;
                f->int_items.clear();
            } else if (method == &active->m_int_list_add && f && params && params[0]) {
                f->int_items.push_back(*static_cast<const std::int32_t*>(params[0]));
            } else if (method == &active->m_delegate_invoke_vt && f && f->custom_invoke) {
                f->custom_invoke(params ? params[0] : nullptr, exc);
            } else if (method == &active->m_op_get_handle && f) {
                if (f->display_throws) {
                    if (exc) *exc = f;
                    return nullptr;
                }
                return f->async_handle_obj;
            } else if (method == &active->m_dl_clear && f) {
                ++active->dl_clear_calls;
                if (f->display_throws) {
                    if (exc) *exc = f;
                    return nullptr;
                }
                if (auto* ll = static_cast<FakeObject*>(f->delegate_list_callbacks)) {
                    ll->ll_head = nullptr;
                    ll->ll_count = 0;
                }
            } else if (method == &active->m_runner_return && f) {
                ++f->runner_return_calls;
            } else if (method == &active->m_runner_set_exception && f && params) {
                ++f->runner_set_exception_calls;
                f->runner_last_exception = params[0];
            } else if (method == &active->m_oce_ctor && f) {
                ++active->oce_ctor_calls;
            }
            return nullptr;
        };
        b.string_new = [](const char* utf8) -> void* {
            std::wstring ws;
            if (utf8) {
                for (const char* p = utf8; *p != '\0'; ++p) ws.push_back(static_cast<wchar_t>(*p));
            }
            return active->MakeStr(ws);
        };
        b.string_length = [](void* str) -> std::int32_t {
            return str ? static_cast<std::int32_t>(static_cast<FakeObject*>(str)->utf16.size()) : 0;
        };
        b.string_chars = [](void* str) -> const wchar_t* {
            return str ? static_cast<FakeObject*>(str)->utf16.c_str() : nullptr;
        };
        b.class_get_type = [](void* klass) -> const void* { return klass; };
        b.type_get_object = [](const void* type) -> void* { return const_cast<void*>(type); };
        b.field_get_value = [](void* obj, void* field, void* out_val) {
            auto* f = static_cast<FakeObject*>(obj);
            if (!f || !out_val) return;
            if (field == &active->f_comp_bus) {
                std::memcpy(out_val, &f->bus, sizeof(void*));
            } else if (field == &active->f_comp_registry) {
                std::memcpy(out_val, &f->registry, sizeof(void*));
            } else if (field == &active->f_comp_running) {
                std::memcpy(out_val, &f->is_running, sizeof(std::uint8_t));
            } else if (field == &active->f_launcher_bus || field == &active->f_layers_bus) {
                std::memcpy(out_val, &f->launcher_bus, sizeof(void*));
            } else if (field == &active->f_layer_order) {
                std::memcpy(out_val, &f->layer_order, sizeof(std::int32_t));
            } else if (field == &active->f_layer_name) {
                std::memcpy(out_val, &f->layer_name, sizeof(void*));
            } else if (field == &active->f_delegate_target) {
                std::memcpy(out_val, &f->delegate_target, sizeof(void*));
            } else if (field == &active->f_addr_cb) {
                std::memcpy(out_val, &f->completion_cb, sizeof(void*));
            } else if (field == &active->f_loader_hub) {
                std::memcpy(out_val, &f->view_loader_hub, sizeof(void*));
            } else if (field == &active->f_loader_layer) {
                std::memcpy(out_val, &f->view_loader_layer, sizeof(void*));
            } else if (field == &active->f_hub_bus) {
                std::memcpy(out_val, &f->launcher_bus, sizeof(void*));
            } else if (field == &active->f_op_completed) {
                std::memcpy(out_val, &f->async_completed_list, sizeof(void*));
            } else if (field == &active->f_dl_callbacks) {
                std::memcpy(out_val, &f->delegate_list_callbacks, sizeof(void*));
            } else if (field == &active->f_dl_invoking) {
                std::memcpy(out_val, &f->delegate_list_invoking, sizeof(std::uint8_t));
            } else if (field == &active->f_dl_release) {
                std::memcpy(out_val, &f->delegate_list_release, sizeof(void*));
            } else if (field == &active->f_ll_head) {
                std::memcpy(out_val, &f->ll_head, sizeof(void*));
            } else if (field == &active->f_ll_count) {
                std::memcpy(out_val, &f->ll_count, sizeof(std::int32_t));
            } else if (field == &active->f_ll_item) {
                std::memcpy(out_val, &f->ll_item, sizeof(void*));
            } else if (field == &active->f_ll_next) {
                std::memcpy(out_val, &f->ll_next, sizeof(void*));
            }
        };
        b.field_set_value = [](void* obj, void* field, void* val) {
            auto* f = static_cast<FakeObject*>(obj);
            if (!f || !val) return;
            if (field == &active->f_dl_invoking) {
                std::memcpy(&f->delegate_list_invoking, val, sizeof(std::uint8_t));
            }
        };
        b.field_set_value_object = [](void* obj, void* field, void* val) {
            auto* f = static_cast<FakeObject*>(obj);
            if (!f) return;
            if (field == &active->f_loader_layer) {
                f->view_loader_layer = val;
            }
        };
        b.class_get_field_from_name = [](void* klass, const char* name) -> void* {
            if (!klass || !name) return nullptr;
            if (klass == &active->cls_addr_wrapper && std::strcmp(name, "completionHandlerCallback") == 0) {
                return &active->f_addr_cb;
            }
            if (klass == &active->cls_view_loader && std::strcmp(name, "loader_hub") == 0) {
                return &active->f_loader_hub;
            }
            if (klass == &active->cls_view_loader && std::strcmp(name, "loader_layer") == 0) {
                return &active->f_loader_layer;
            }
            if (klass == &active->cls_view_hub && std::strcmp(name, "hub_bus") == 0) {
                return &active->f_hub_bus;
            }
            if (klass == &active->cls_async_op && std::strcmp(name, "m_CompletedActionT") == 0) {
                return &active->f_op_completed;
            }
            if (klass == &active->cls_delegate_list && std::strcmp(name, "m_callbacks") == 0) {
                return &active->f_dl_callbacks;
            }
            if (klass == &active->cls_delegate_list && std::strcmp(name, "m_invoking") == 0) {
                return &active->f_dl_invoking;
            }
            if (klass == &active->cls_delegate_list && std::strcmp(name, "m_releaseFunc") == 0) {
                return &active->f_dl_release;
            }
            if (klass == &active->cls_linked_list && std::strcmp(name, "head") == 0) {
                return &active->f_ll_head;
            }
            if (klass == &active->cls_linked_list && std::strcmp(name, "count") == 0) {
                return &active->f_ll_count;
            }
            if (klass == &active->cls_linked_node && std::strcmp(name, "item") == 0) {
                return &active->f_ll_item;
            }
            if (klass == &active->cls_linked_node && std::strcmp(name, "next") == 0) {
                return &active->f_ll_next;
            }
            return nullptr;
        };
        b.field_static_get_value = [](void* field, void* out_val) {
            if (!out_val) return;
            if (field == &active->f_primary_link) {
                std::memcpy(out_val, &active->static_zaap_link, sizeof(void*));
                return;
            }
            for (std::size_t i = 0u; i < 3u; ++i) {
                if (field == &active->f_opt_loaded[i]) {
                    std::memcpy(out_val, &active->static_opt_flags[i], sizeof(std::uint8_t));
                    return;
                }
            }
            if (field == &active->f_tracker_doc) {
                std::memcpy(out_val, &active->static_tracker_doc, sizeof(void*));
                return;
            }
            if (field == &active->f_tracker_root) {
                std::memcpy(out_val, &active->static_tracker_root, sizeof(void*));
                return;
            }
            if (field == &active->f_layers_list) {
                std::memcpy(out_val, &active->static_layers_list, sizeof(void*));
                return;
            }
            for (std::size_t i = 0u; i < 10u; ++i) {
                if (field == &active->f_layer_slots[i]) {
                    std::memcpy(out_val, &active->static_layers[i], sizeof(void*));
                    return;
                }
            }
            if (field == &active->f_iso_map_root) {
                std::memcpy(out_val, &active->static_iso_map_root, sizeof(void*));
                return;
            }
            if (field == &active->f_iso_entity_root) {
                std::memcpy(out_val, &active->static_iso_entity_root, sizeof(void*));
                return;
            }
            if (field == &active->f_iso_pool_queue) {
                std::memcpy(out_val, &active->static_iso_pool_queue, sizeof(void*));
                return;
            }
            if (field == &active->f_iso_action_lines) {
                std::memcpy(out_val, &active->static_iso_action_lines, sizeof(void*));
                return;
            }
            if (field == &active->f_iso_tile_bound) {
                std::memcpy(out_val, &active->static_iso_tile_bound, sizeof(std::int32_t));
                return;
            }
            if (field == &active->f_iso_actor_registry) {
                std::memcpy(out_val, &active->static_iso_actor_registry, sizeof(void*));
                return;
            }
        };
        b.field_static_set_value = [](void* field, void* val) {
            if (field == &active->f_primary_link) {
                active->static_zaap_link = val;
                return;
            }
            for (std::size_t i = 0u; i < 3u; ++i) {
                if (field == &active->f_opt_loaded[i]) {
                    active->static_opt_flags[i] = *static_cast<const std::uint8_t*>(val);
                    return;
                }
            }
            if (field == &active->f_tracker_doc) {
                active->static_tracker_doc = val;
                return;
            }
            if (field == &active->f_tracker_root) {
                active->static_tracker_root = val;
                return;
            }
            if (field == &active->f_layers_list) {
                active->static_layers_list = val;
                return;
            }
            for (std::size_t i = 0u; i < 10u; ++i) {
                if (field == &active->f_layer_slots[i]) {
                    active->static_layers[i] = val;
                    return;
                }
            }
            if (field == &active->f_iso_map_root) {
                active->static_iso_map_root = val;
                return;
            }
            if (field == &active->f_iso_entity_root) {
                active->static_iso_entity_root = val;
                return;
            }
            if (field == &active->f_iso_pool_queue) {
                active->static_iso_pool_queue = val;
                return;
            }
            if (field == &active->f_iso_action_lines) {
                active->static_iso_action_lines = val;
                return;
            }
            if (field == &active->f_iso_tile_bound) {
                std::memcpy(&active->static_iso_tile_bound, val, sizeof(std::int32_t));
                return;
            }
            if (field == &active->f_iso_actor_registry) {
                active->static_iso_actor_registry = val;
                return;
            }
        };
        b.class_get_method_from_name = [](void* klass, const char* name, int argc) -> const void* {
            if (klass == &active->cls_layer_list && std::strcmp(name, ".ctor") == 0 && argc == 0) {
                return &active->m_list_ctor;
            }
            if (klass == &active->cls_layer_list && std::strcmp(name, "Add") == 0 && argc == 1) {
                return &active->m_list_add;
            }
            if (klass == &active->cls_pool_queue && std::strcmp(name, ".ctor") == 0 && argc == 0) {
                return &active->m_queue_ctor;
            }
            if (klass == &active->cls_int32_list && std::strcmp(name, ".ctor") == 0 && argc == 0) {
                return &active->m_int_list_ctor;
            }
            if (klass == &active->cls_int32_list && std::strcmp(name, "Add") == 0 && argc == 1) {
                return &active->m_int_list_add;
            }
            if (klass == &active->cls_delegate && std::strcmp(name, "Invoke") == 0 && argc == 1) {
                return &active->m_delegate_invoke_vt;
            }
            if (klass == &active->cls_async_op && std::strcmp(name, "get_Handle") == 0 && argc == 0) {
                return &active->m_op_get_handle;
            }
            if (klass == &active->cls_delegate_list && std::strcmp(name, "Clear") == 0 && argc == 0) {
                return &active->m_dl_clear;
            }
            if (klass == &active->cls_unitask_runner && std::strcmp(name, "Return") == 0 && argc == 0) {
                return &active->m_runner_return;
            }
            if (klass == &active->cls_unitask_runner && std::strcmp(name, "SetException") == 0 && argc == 1) {
                return &active->m_runner_set_exception;
            }
            if (klass == &active->cls_oce && std::strcmp(name, ".ctor") == 0 && argc == 0) {
                return &active->m_oce_ctor;
            }
            return nullptr;
        };
        b.class_get_methods = [](void* klass, void** iter) -> const void* {
            if (klass != &active->cls_linked_list || iter == nullptr) {
                return nullptr;
            }
            const std::uintptr_t idx = reinterpret_cast<std::uintptr_t>(*iter);
            if (idx > 0u) {
                return nullptr;
            }
            *iter = reinterpret_cast<void*>(idx + 1u);
            return &active->m_ll_remove_node;
        };
        b.method_get_name = [](const void* m) -> const char* {
            if (m == &active->m_ll_remove_node) return "Remove";
            if (m == &active->m_delegate_invoke_vt) return "Invoke";
            return "";
        };
        b.method_get_param_count = [](const void* m) -> std::uint32_t {
            if (m == &active->m_ll_remove_node || m == &active->m_delegate_invoke_vt) return 1u;
            return 0u;
        };
        b.method_get_param = [](const void* m, std::uint32_t idx) -> const void* {
            if (idx != 0u) return nullptr;
            if (m == &active->m_ll_remove_node) return &active->cls_linked_node;
            if (m == &active->m_delegate_invoke_vt) return &active->cls_int32_val;
            return nullptr;
        };
        b.debug_log_exception = [](void*, const void*) {
            ++active->debug_log_exception_calls;
        };
        b.operation_canceled_exception_class = &cls_oce;
        b.operation_canceled_exception_ctor = &m_oce_ctor;
        b.new_weak_handle = [](void* obj, bool) -> std::uintptr_t {
            return active->Pin(obj);
        };
        b.class_get_fields = [](void* klass, void** iter) -> void* {
            if (klass != &active->cls_isolated_world || iter == nullptr) {
                return nullptr;
            }
            std::array<void*, 5> fields{{
                &active->f_iso_map_root,
                &active->f_iso_entity_root,
                &active->f_iso_pool_queue,
                &active->f_iso_action_lines,
                &active->f_iso_tile_bound,
            }};
            std::uintptr_t idx = reinterpret_cast<std::uintptr_t>(*iter);
            if (idx >= fields.size()) {
                return nullptr;
            }
            *iter = reinterpret_cast<void*>(idx + 1u);
            return fields[idx];
        };
        b.field_get_flags = [](void* field) -> int {
            if (field == &active->f_iso_pool_queue || field == &active->f_iso_action_lines) {
                return 0x0010 | 0x0020;  // static | initonly (readonly)
            }
            return 0x0010;  // static mutable
        };
        b.field_get_type = [](void* field) -> const void* {
            if (field == &active->f_iso_pool_queue) return &active->cls_pool_queue;
            if (field == &active->f_iso_action_lines) return &active->cls_int32_list;
            if (field == &active->f_iso_tile_bound) return &active->cls_int32_val;
            return &active->cls_game_object;
        };
        b.class_from_type = [](const void* type) -> void* { return const_cast<void*>(type); };
        b.class_is_valuetype = [](void* klass) -> bool {
            return klass == &active->cls_int32_val || klass == &active->cls_boxed_handle;
        };
        b.class_value_size = [](void* klass, std::uint32_t* align) -> std::int32_t {
            if (align) *align = 4u;
            return klass == &active->cls_int32_val ? 4 : 0;
        };
        b.class_get_name = [](void* klass) -> const char* {
            if (klass == &active->cls_pool_queue) return "Queue`1";
            if (klass == &active->cls_int32_list) return "List`1";
            if (klass == &active->cls_int32_val) return "Int32";
            return "GameObject";
        };
        b.runtime_class_init = [](void*) { ++active->runtime_class_init_calls; };
        b.gchandle_new = [](void* obj, bool) -> std::uintptr_t {
            if (active->fail_collection_pin && obj &&
                static_cast<FakeObject*>(obj)->klass == &active->cls_int32_list) return 0u;
            return active->Pin(obj);
        };
        b.gchandle_get_target = [](std::uintptr_t h) -> void* {
            const auto it = active->gc_handles.find(h);
            return it != active->gc_handles.end() ? it->second : nullptr;
        };
        b.gchandle_free = [](std::uintptr_t h) {
            const auto it = active->gc_handles.find(h);
            if (it != active->gc_handles.end()) {
                active->gc_handles.erase(it);
                --active->live_handle_count;
            }
        };

        b.game_object_class = &cls_game_object;
        b.game_compositor_class = &cls_game_compositor;
        b.event_bus_class = &cls_event_bus;
        b.launcher_service_class = &cls_launcher_service;
        b.ui_layer_class = &cls_ui_layer;

        b.compositor_bus_field = &f_comp_bus;
        b.world_provider_class = &cls_other;
        b.world_provider_bus_field = &f_comp_bus;
        b.class_is_assignable_from = [](void* base, void* concrete) { return base == concrete; };
        b.entity_population_registry_field = &f_comp_registry;
        b.actor_converter_service_registry_field = &f_comp_registry;
        b.compositor_running_field = &f_comp_running;
        b.launcher_service_bus_field = &f_launcher_bus;
        b.launcher_primary_link_static_field = &f_primary_link;
        for (std::size_t i = 0u; i < 3u; ++i) b.options_loaded_static_fields[i] = &f_opt_loaded[i];
        b.ui_tracker_document_static_field = &f_tracker_doc;
        b.ui_tracker_root_static_field = &f_tracker_root;
        b.ui_layers_bus_field = &f_layers_bus;
        b.ui_layers_list_static_field = &f_layers_list;
        for (std::size_t i = 0u; i < 10u; ++i) b.ui_layers_slot_static_fields[i] = &f_layer_slots[i];
        b.ui_layer_order_field = &f_layer_order;
        b.ui_layer_name_field = &f_layer_name;
        b.delegate_target_field = &f_delegate_target;
        b.view_hub_bus_field_name = "hub_bus";
        b.view_loader_hub_field_name = "loader_hub";
        b.view_loader_layer_field_name = "loader_layer";
        b.actor_converter_registry_field = &f_iso_actor_registry;

        b.game_object_ctor = &m_go_ctor;
        b.ui_layer_ctor = &m_layer_ctor;
        b.game_object_set_active = [](void* go, bool act, const void*) {
            auto* f = static_cast<FakeObject*>(go);
            f->active = act;
            if (act && active->observe_bootstrap != nullptr) {
                active->active_slot_during_activate = active->observe_bootstrap->ActiveContextSlot();
                active->zaap_link_during_activate = active->static_zaap_link;
                // Simulate Awake() attaching the secondary EventBus and service registry on GameCompositor.
                const auto snap = active->observe_bootstrap->InspectSlot(active->active_slot_during_activate);
                if (snap.compositor_instance != nullptr && active->next_secondary_bus != nullptr) {
                    auto* sec_comp = static_cast<FakeObject*>(snap.compositor_instance);
                    sec_comp->bus = active->next_secondary_bus;
                    const auto prior = active->observe_bootstrap->EnterBusContext(sec_comp->bus);
                    REQUIRE(active->observe_bootstrap->ActiveContextSlot() == active->active_slot_during_activate);
                    active->observe_bootstrap->LeaveContext(prior);
                    sec_comp->registry = active->next_secondary_registry;
                }
            }
        };
        b.game_object_add_component = [](void*, void*, const void*) -> void* {
            return active->MakeObj(&active->cls_game_compositor, "sec_comp");
        };
        b.object_destroy = [](void* obj, const void*) {
            if (obj) static_cast<FakeObject*>(obj)->destroyed = true;
        };
        b.object_dont_destroy_on_load = [](void* obj, const void*) {
            if (obj) static_cast<FakeObject*>(obj)->ddol_called = true;
        };
        b.scene_manager_move_game_object = [](void* go, std::int32_t scene, const void*) {
            if (go) static_cast<FakeObject*>(go)->moved_to_scene = scene;
        };
        b.scene_manager_get_active_scene = [](const void*) -> std::int32_t {
            return active->active_scene;
        };
        b.scene_manager_set_active_scene = [](std::int32_t scene, const void*) -> bool {
            active->active_scene = scene;
            return true;
        };
        b.document_get_root_element = [](void* doc, const void*) -> void* {
            return doc ? static_cast<FakeObject*>(doc)->root_element : nullptr;
        };
        return b;
    }
};


}  // namespace single_window::tests::secondary_compositor
