#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/ScopedContextGuard.h"

#include <chrono>
#include <cmath>
#include <cstring>

namespace single_window::adapters::sessions::dofus {

bool SecondaryCompositorBootstrap::IsUiDocumentTag(void* il2cpp_str) const noexcept {
    if (il2cpp_str == nullptr || !bindings_.string_length || !bindings_.string_chars) {
        return false;
    }
    constexpr wchar_t kTag[] = L"UIDocument";
    constexpr std::int32_t kTagLen = 10;
    if (bindings_.string_length(il2cpp_str) != kTagLen) {
        return false;
    }
    const wchar_t* chars = bindings_.string_chars(il2cpp_str);
    return chars != nullptr && std::memcmp(chars, kTag, static_cast<std::size_t>(kTagLen) * sizeof(wchar_t)) == 0;
}

bool SecondaryCompositorBootstrap::EnsureSlotLayersCloned(std::size_t slot_index) noexcept {
    if (slot_index == 0u || slot_index >= kMaxSlots) {
        return false;
    }
    auto& slot = slots_[slot_index];
    if (slot.layers_cloned) {
        return true;
    }
    if (primary_layers_list_gchandle_ == 0u || !bindings_.class_get_method_from_name ||
        !bindings_.ui_layer_class || !bindings_.ui_layer_ctor ||
        !bindings_.ui_layer_order_field || !bindings_.ui_layer_name_field) {
        return false;
    }
    void* host_list = ResolveHandle(primary_layers_list_gchandle_);
    if (host_list == nullptr) {
        return false;
    }
    void* list_cls = bindings_.object_get_class(host_list);
    const void* list_ctor = list_cls ? bindings_.class_get_method_from_name(list_cls, ".ctor", 0) : nullptr;
    const void* list_add = list_cls ? bindings_.class_get_method_from_name(list_cls, "Add", 1) : nullptr;
    if (!list_ctor || !list_add) {
        return false;
    }

    void* cloned_list = bindings_.object_new(list_cls);
    if (cloned_list == nullptr) {
        return false;
    }
    void* exc = nullptr;
    bindings_.runtime_invoke(list_ctor, cloned_list, nullptr, &exc);
    if (exc != nullptr) {
        return false;
    }

    const std::uintptr_t list_handle = bindings_.gchandle_new(cloned_list, true);
    if (list_handle == 0u) {
        return false;
    }

    std::array<std::uintptr_t, kLayerCount> handles{};
    for (std::size_t i = 0u; i < kLayerCount; ++i) {
        void* orig_layer = ResolveHandle(primary_layer_gchandles_[i]);
        if (orig_layer == nullptr) {
            for (auto& h : handles) FreeHandle(h);
            std::uintptr_t tmp = list_handle;
            FreeHandle(tmp);
            return false;
        }
        std::int32_t order_val = 0;
        void* name_str = nullptr;
        bindings_.field_get_value(orig_layer, bindings_.ui_layer_order_field, &order_val);
        bindings_.field_get_value(orig_layer, bindings_.ui_layer_name_field, &name_str);
        void* new_layer = bindings_.object_new(bindings_.ui_layer_class);
        if (new_layer == nullptr) {
            for (auto& h : handles) FreeHandle(h);
            std::uintptr_t tmp = list_handle;
            FreeHandle(tmp);
            return false;
        }
        void* ctor_args[2]{&order_val, name_str};
        exc = nullptr;
        bindings_.runtime_invoke(bindings_.ui_layer_ctor, new_layer, ctor_args, &exc);
        if (exc != nullptr) {
            for (auto& h : handles) FreeHandle(h);
            std::uintptr_t tmp = list_handle;
            FreeHandle(tmp);
            return false;
        }
        void* add_args[1]{new_layer};
        exc = nullptr;
        bindings_.runtime_invoke(list_add, cloned_list, add_args, &exc);
        if (exc != nullptr) {
            for (auto& h : handles) FreeHandle(h);
            std::uintptr_t tmp = list_handle;
            FreeHandle(tmp);
            return false;
        }
        handles[i] = bindings_.gchandle_new(new_layer, true);
        if (handles[i] == 0u) {
            for (auto& h : handles) FreeHandle(h);
            std::uintptr_t tmp = list_handle;
            FreeHandle(tmp);
            return false;
        }
    }

    slot.ui_layers_list_gchandle = list_handle;
    slot.ui_layer_gchandles = handles;
    slot.layers_cloned = true;
    return true;
}

void* SecondaryCompositorBootstrap::ResolveContextCamera(
    void* (*fallback)(const void*), const void* method_info) {
    if (IsCurrentThreadMain() && active_context_slot_ > 0u && active_context_slot_ < kMaxSlots &&
        slots_[active_context_slot_].spawned) {
        if (void* cam = ResolveHandle(slots_[active_context_slot_].view.camera_gchandle)) {
            return cam;
        }
    }
    return fallback != nullptr ? fallback(method_info) : nullptr;
}

void* SecondaryCompositorBootstrap::ResolveFindGameObjectWithTag(
    void* tag_str, void* (*fallback)(void*, const void*), const void* method_info) {
    if (IsCurrentThreadMain() && active_context_slot_ > 0u && active_context_slot_ < kMaxSlots &&
        slots_[active_context_slot_].spawned && IsUiDocumentTag(tag_str)) {
        if (void* ui_go = ResolveHandle(slots_[active_context_slot_].view.ui_object_gchandle)) {
            return ui_go;
        }
    }
    return fallback != nullptr ? fallback(tag_str, method_info) : nullptr;
}

std::int32_t SecondaryCompositorBootstrap::ResolveActiveScene(
    std::int32_t (*fallback)(const void*), const void* method_info) {
    if (IsCurrentThreadMain()) {
        if (active_context_slot_ > 0u && active_context_slot_ < kMaxSlots &&
            slots_[active_context_slot_].spawned && slots_[active_context_slot_].view.scene_handle != 0) {
            return slots_[active_context_slot_].view.scene_handle;
        }
        // When native SetActiveScene is deferred lazily on a secondary scene, slot 0 still
        // observes its own primary scene without forcing an eager SetActiveScene round-trip.
        if (active_context_slot_ == 0u && primary_scene_handle_ != 0 &&
            last_native_active_scene_ != 0 && last_native_active_scene_ != primary_scene_handle_) {
            return primary_scene_handle_;
        }
    }
    return fallback != nullptr ? fallback(method_info) : 0;
}

void SecondaryCompositorBootstrap::HandleCreateGameObject(
    void* self,
    void* name,
    void (*fallback)(void*, void*, const void*),
    const void* method_info) {
    SyncNativeActiveSceneForCurrentContext();
    if (fallback != nullptr) {
        fallback(self, name, method_info);
    }
}

void* SecondaryCompositorBootstrap::HandleCloneSingleObject(
    void* data,
    void* (*fallback)(void*, const void*),
    const void* method_info) {
    SyncNativeActiveSceneForCurrentContext();
    return fallback != nullptr ? fallback(data, method_info) : nullptr;
}

void* SecondaryCompositorBootstrap::HandleInstantiateSingleObject(
    void* data,
    const void* pos_ptr,
    const void* rot_ptr,
    void* (*fallback)(void*, const void*, const void*, const void*),
    const void* method_info) {
    SyncNativeActiveSceneForCurrentContext();
    return fallback != nullptr ? fallback(data, pos_ptr, rot_ptr, method_info) : nullptr;
}

void SecondaryCompositorBootstrap::HandleDontDestroyOnLoad(
    void* obj, void (*fallback)(void*, const void*), const void* method_info) {
    if (IsCurrentThreadMain() && active_context_slot_ > 0u && active_context_slot_ < kMaxSlots &&
        slots_[active_context_slot_].spawned && obj != nullptr) {
        const auto& slot = slots_[active_context_slot_];
        void* comp_go = ResolveHandle(slot.compositor_go_gchandle);
        void* go = UnwrapGameObject(obj);
        if (go != nullptr && go != comp_go &&
            slot.view.scene_handle != 0 && bindings_.scene_manager_move_game_object != nullptr) {
            bindings_.scene_manager_move_game_object(go, slot.view.scene_handle, nullptr);
            ApplyLayerToSecondaryObject(active_context_slot_, go);
            ++world_roots_isolated_count_;
            return;
        }
    }
    if (fallback != nullptr) {
        fallback(obj, method_info);
    }
}

void* SecondaryCompositorBootstrap::RemapLayerForSlot(
    std::size_t slot_index, void* layer_obj) noexcept {
    if (slot_index == 0u || slot_index >= kMaxSlots || layer_obj == nullptr) {
        return layer_obj;
    }
    if (!EnsureSlotLayersCloned(slot_index)) {
        return layer_obj;
    }
    const auto& slot = slots_[slot_index];
    // A delayed view may have captured another player's clone, not just the host template.
    // Only translate known layers, preserving custom layers supplied by the client.
    const auto translate = [&](const auto& source) -> void* {
        for (std::size_t i = 0; i < kLayerCount; ++i) {
            if (ResolveHandle(source[i]) == layer_obj) return ResolveHandle(slot.ui_layer_gchandles[i]);
        }
        return nullptr;
    };
    if (void* own = translate(slot.ui_layer_gchandles)) return own;
    if (void* mapped = translate(primary_layer_gchandles_)) return mapped;
    for (std::size_t i = 1; i < kMaxSlots; ++i) {
        if (i == slot_index || !slots_[i].spawned || !slots_[i].layers_cloned) continue;
        if (void* mapped = translate(slots_[i].ui_layer_gchandles)) return mapped;
    }
    return layer_obj;
}

SecondaryCompositorBootstrap::UiAttachment SecondaryCompositorBootstrap::InspectUiAttachment(
    std::size_t index) const noexcept {
    UiAttachment result{};
    if (!resolved_ || !IsCurrentThreadMain() || !index || index >= kMaxSlots ||
        !slots_[index].spawned || !bindings_.document_get_root_element ||
        !bindings_.visual_element_get_panel || !bindings_.element_visible ||
        !bindings_.element_child_count || !bindings_.layer_element_field) {
        result.widgets = "unavailable";
        return result;
    }
    const auto& slot = slots_[index];
    void* doc = ResolveHandle(slot.view.ui_document_gchandle);
    void* root = doc ? bindings_.document_get_root_element(doc, nullptr) : nullptr;
    void* expected = root ? bindings_.visual_element_get_panel(root, nullptr) : nullptr;
    if (!expected) {
        result.widgets = "no_document_panel";
        return result;
    }
    result.minimap = InspectMinimap(index, &result.minimap_state);
    result.hud_events = slot.hud_events;
    result.hud_redirects = slot.hud_redirects;
    result.blocked = action_owners_[index].blocked;
    const auto viewport = bindings_.element_bounds ? bindings_.element_bounds(root, nullptr)
                                                   : SecondaryCompositorBindings::Bounds{};
    // Read the current elements, since Unity can replace roots without replacing the document.
    for (std::size_t i = 0; i < kLayerCount; ++i) {
        void* layer = ResolveHandle(slot.ui_layer_gchandles[i]);
        void* element = nullptr;
        if (layer) bindings_.field_get_value(layer, bindings_.layer_element_field, &element);
        if (!element) continue;
        const unsigned bit = 1u << i;
        result.present |= bit;
        void* panel = bindings_.visual_element_get_panel(element, nullptr);
        if (panel == expected) result.attached |= bit;
        else if (panel) result.foreign |= bit;
        if (panel == expected && viewport.width > 0 && viewport.height > 0) {
            const auto bounds = bindings_.element_bounds(element, nullptr);
            if (bounds.width > 0 && bounds.height > 0 &&
                bounds.x < viewport.x + viewport.width && viewport.x < bounds.x + bounds.width &&
                bounds.y < viewport.y + viewport.height && viewport.y < bounds.y + bounds.height)
                result.in_bounds |= bit;
        }
        if (bindings_.element_visible(element, nullptr)) result.visible |= bit;
        if (bindings_.element_child_count(element, nullptr) > 0) result.populated |= bit;
    }
    if (!bindings_.widget_element_field) result.widgets = "unavailable";
    else if (void* manager = ResolveHandle(slot.weak_widget_manager)) {
        void* element = nullptr;
        bindings_.field_get_value(manager, bindings_.widget_element_field, &element);
        void* panel = element ? bindings_.visual_element_get_panel(element, nullptr) : nullptr;
        if (!element) result.widgets = "missing_root";
        else if (!panel) result.widgets = "detached";
        else if (panel != expected) result.widgets = "foreign";
        else result.widgets = bindings_.element_visible(element, nullptr) ? "visible" : "hidden";
    } else if (slot.weak_widget_manager) result.widgets = "released";
    return result;
}

void SecondaryCompositorBootstrap::ObserveWidgetManager(std::size_t slot, void* manager) noexcept {
    if (!slot || slot >= kMaxSlots || !slots_[slot].spawned || !manager ||
        !bindings_.widget_manager_class || !bindings_.new_weak_handle ||
        bindings_.object_get_class(manager) != bindings_.widget_manager_class) return;
    auto& handle = slots_[slot].weak_widget_manager;
    if (ResolveHandle(handle) == manager) return;
    FreeHandle(handle);
    handle = bindings_.new_weak_handle(manager, false);
}

void SecondaryCompositorBootstrap::HandleUiLayersAddView(
    void* ui_layers_service,
    void* layer_obj,
    void* view_obj,
    void (*fallback)(void*, void*, void*, const void*),
    const void* method_info) {
    std::uintptr_t prev_token = CurrentContextToken();
    void* target_layer = layer_obj;
    if (resolved_ && IsCurrentThreadMain() && ui_layers_service != nullptr &&
        bindings_.ui_layers_bus_field != nullptr) {
        void* bus = nullptr;
        bindings_.field_get_value(ui_layers_service, bindings_.ui_layers_bus_field, &bus);
        if (bus != nullptr) {
            prev_token = EnterBusContext(bus);
            if (active_context_slot_ > 0u) {
                ObserveWidgetManager(active_context_slot_, view_obj);
                target_layer = RemapLayerForSlot(active_context_slot_, layer_obj);
            }
        }
    }
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(ui_layers_service, target_layer, view_obj, method_info);
    }
}

bool SecondaryCompositorBootstrap::ResolveDelegateSlotAndRemapLayer(
    void* delegate_obj,
    bool& out_is_ui_loader,
    std::size_t& out_slot) noexcept {
    out_is_ui_loader = false;
    out_slot = 0u;
    if (!resolved_ || delegate_obj == nullptr ||
        bindings_.delegate_target_field == nullptr ||
        bindings_.class_get_field_from_name == nullptr ||
        bindings_.object_get_class == nullptr ||
        bindings_.field_get_value == nullptr ||
        bindings_.view_loader_hub_field_name.empty() ||
        bindings_.view_hub_bus_field_name.empty()) {
        return false;
    }

    void* target = nullptr;
    bindings_.field_get_value(delegate_obj, bindings_.delegate_target_field, &target);
    if (target == nullptr) {
        return false;
    }
    void* target_cls = bindings_.object_get_class(target);
    if (target_cls == nullptr) {
        return false;
    }

    // Unwrap AddressableUtility.<>c__DisplayClass16_0<T> completion wrapper if present.
    if (void* cb_field = bindings_.class_get_field_from_name(target_cls, "completionHandlerCallback")) {
        void* inner_delegate = nullptr;
        bindings_.field_get_value(target, cb_field, &inner_delegate);
        if (inner_delegate != nullptr) {
            void* inner_target = nullptr;
            bindings_.field_get_value(inner_delegate, bindings_.delegate_target_field, &inner_target);
            if (inner_target != nullptr) {
                target = inner_target;
                target_cls = bindings_.object_get_class(target);
                if (target_cls == nullptr) {
                    return false;
                }
            }
        }
    }

    // Check whether target is a view-loader closure holding a UI view hub.
    void* hub_field = bindings_.class_get_field_from_name(
        target_cls, bindings_.view_loader_hub_field_name.c_str());
    if (hub_field == nullptr) {
        return false;
    }
    void* hub = nullptr;
    bindings_.field_get_value(target, hub_field, &hub);
    if (hub == nullptr) {
        return false;
    }
    void* hub_cls = bindings_.object_get_class(hub);
    if (hub_cls == nullptr) {
        return false;
    }
    void* bus_field = bindings_.class_get_field_from_name(
        hub_cls, bindings_.view_hub_bus_field_name.c_str());
    if (bus_field == nullptr) {
        return false;
    }
    void* bus = nullptr;
    bindings_.field_get_value(hub, bus_field, &bus);
    if (bus == nullptr) {
        return false;
    }

    const std::size_t slot = FindSlotByBus(bus);
    if (slot == kMaxSlots) return false;
    out_is_ui_loader = true;
    out_slot = slot;
    if (slot == 0u) {
        return true;
    }

    // Remap any primary Core.Services.UI.Common.Layer reference retained inside the view loader.
    if (!bindings_.view_loader_layer_field_name.empty() && bindings_.field_set_value_object != nullptr) {
        if (void* layer_field = bindings_.class_get_field_from_name(
                target_cls, bindings_.view_loader_layer_field_name.c_str())) {
            void* cur_layer = nullptr;
            bindings_.field_get_value(target, layer_field, &cur_layer);
            void* remapped = RemapLayerForSlot(slot, cur_layer);
            if (remapped != cur_layer) {
                bindings_.field_set_value_object(target, layer_field, remapped);
            }
        }
    }
    return true;
}

std::uintptr_t SecondaryCompositorBootstrap::EnterCartographyContext(void* view) noexcept {
    const auto owner = ServiceSlot(view, bindings_.cartography_bus_field);
    // A retired continuation can finish in the neutral context, never in another player's.
    if (owner == kMaxSlots) return EnterSlotContext(0);
    ++population_[owner].minimap_filter_resumes;
    if (owner != active_context_slot_) ++population_[owner].minimap_filter_redirects;
    return EnterSlotContext(owner);
}

const char* SecondaryCompositorBootstrap::InspectMinimap(std::size_t index, const char** state) const noexcept {
    if (state) *state = "unknown";
    if (!resolved_ || !IsCurrentThreadMain() || !index || index >= kMaxSlots) return "unavailable";
    auto& slot = slots_[index];
    if (!slot.spawned || !slot.weak_minimap) return "waiting_view";
    void* view = ResolveHandle(slot.weak_minimap);
    if (!view || ServiceSlot(view, bindings_.cartography_bus_field) != index) return "owner_missing";

    const auto& map = bindings_.minimap;
    // Display and the client lifecycle can diverge during a world load.
    if (state && map.active) {
        bool active = false;
        bindings_.field_get_value(view, map.active, &active);
        *state = active ? "active" : "inactive";
    }
    void* service = nullptr;
    bindings_.field_get_value(view, map.fight_service, &service);
    if (!service || bindings_.object_get_class(service) != map.fight_class) return "fight_service_missing";
    bool fighting = false;
    bindings_.field_get_value(service, map.in_fight, &fighting);

    void* viewport = nullptr;
    bindings_.field_get_value(view, map.viewport, &viewport);
    void* doc = ResolveHandle(slot.view.ui_document_gchandle);
    void* root = doc ? bindings_.document_get_root_element(doc, nullptr) : nullptr;
    void* panel = root ? bindings_.visual_element_get_panel(root, nullptr) : nullptr;
    if (!viewport || !panel || bindings_.visual_element_get_panel(viewport, nullptr) != panel) return "panel_mismatch";

    void* window = map.parent(viewport, nullptr);
    while (window && window != root && bindings_.object_get_class(window) != map.window_class)
        window = map.parent(window, nullptr);
    if (!window || window == root || bindings_.visual_element_get_panel(window, nullptr) != panel) return "window_missing";
    // A window can keep its own display while the client hides the surrounding HUD.
    // Visibility can be overridden on a child, unlike opacity and display.
    for (void* node = viewport; node; node = map.parent(node, nullptr)) {
        if (map.display(node, nullptr) == 1) {
            if (!fighting) return "client_hidden";
            return node == window ? "combat_hidden" : "combat_ancestor_hidden";
        }
        if (map.opacity(node, nullptr) <= 0.f) return fighting ? "combat_transparent" : "client_hidden";
        if (node == root) break;
    }
    if (!bindings_.element_visible(viewport, nullptr)) return fighting ? "combat_invisible" : "client_hidden";
    if (fighting) {
        const auto bounds = bindings_.element_bounds(viewport, nullptr);
        if (!(bounds.width > 0 && bounds.height > 0)) return "combat_unmeasured";
        const auto screen = bindings_.element_bounds(root, nullptr);
        if (bounds.x + bounds.width <= screen.x || bounds.y + bounds.height <= screen.y ||
            bounds.x >= screen.x + screen.width || bounds.y >= screen.y + screen.height) return "combat_outside";
        // Pick reports the input target only. Ignored elements can still be drawn.
        if (map.pick) {
            struct Point { float x, y; } point{bounds.x + bounds.width / 2, bounds.y + bounds.height / 2};
            void* args[] = {&point};
            void* error = nullptr;
            void* hit = bindings_.runtime_invoke(map.pick, panel, args, &error);
            if (error || !hit) return "combat_no_hit";
            for (; hit && hit != root; hit = map.parent(hit, nullptr))
                if (hit == window) return "combat_visible";
            return "combat_other_hit";
        }
        return "combat_visible";
    }
    bool loaded = false;
    bindings_.field_get_value(view, map.loaded, &loaded);
    if (!loaded) return "loading";
    void* world = nullptr;
    bindings_.field_get_value(view, map.world, &world);
    if (!world) return "world_missing";
    const auto size = bindings_.element_bounds(viewport, nullptr);
    if (!(size.width > 0 && size.height > 0 && std::isfinite(size.width) && std::isfinite(size.height)))
        return "layout_pending";
    void* tiles = nullptr;
    bindings_.field_get_value(view, map.tiles, &tiles);
    if (!tiles || !bindings_.element_child_count(tiles, nullptr)) return "empty_tiles";
    const auto bounds = bindings_.element_bounds(tiles, nullptr);
    if (!(bounds.width > 0 && bounds.height > 0)) return "tiles_unmeasured";
    if (bounds.x + bounds.width <= size.x || bounds.y + bounds.height <= size.y ||
        bounds.x >= size.x + size.width || bounds.y >= size.y + size.height) return "tiles_outside";
    return "tiles_present";
}

void SecondaryCompositorBootstrap::HandleMinimapUpdate(
    void* banner, std::int32_t area, MinimapUpdateCallback callback, const void* method_info) {
    const auto& map = bindings_.minimap;
    if (!callback || !resolved_ || !IsCurrentThreadMain() || !banner || !map.banner_view) return;
    void* view = nullptr;
    bindings_.field_get_value(banner, map.banner_view, &view);
    const auto owner = ServiceSlot(view, bindings_.cartography_bus_field);
    if (owner == kMaxSlots) return;
    const auto generation = slots_[owner].generation;
    const auto previous = EnterSlotContext(owner);
    ScopedContextGuard guard(this, previous);
    auto& counters = population_[owner];
    void* world = nullptr;
    bindings_.field_get_value(view, map.world, &world);
    const bool first = owner && !counters.first_map.observed;
    if (first) {
        auto& sample = counters.first_map;
        sample.owner_context = DecodeContextSlot(previous) == owner;
        sample.visible = owner == visible_slot_;
        sample.world_before = world != nullptr;
        sample.prior_draws = counters.minimap_draws;
        sample.prior_hud_events = slots_[owner].hud_events;
        sample.prior_character_entries = action_owners_[owner].character_entries;
        sample.observed = true;
    }

    // The area handler compares world IDs and updates position. Establish its
    // missing initial input before it runs, even if OnEnable preceded the data.
    const auto still_bound = [&] {
        if (slots_[owner].generation != generation ||
            ServiceSlot(view, bindings_.cartography_bus_field) != owner) return false;
        void* current = nullptr;
        bindings_.field_get_value(banner, map.banner_view, &current);
        return current == view;
    };
    if (owner && !world && !slots_[owner].binding_initial_world) {
        BindInitialWorld(owner, view);
        if (!still_bound()) return;
    }
    callback(banner, area, method_info);
    if (!owner || !still_bound()) return;
    ++counters.minimap_updates;
    if (first) {
        bindings_.field_get_value(view, map.world, &world);
        counters.first_map.world_after = world != nullptr;
    }
}

void SecondaryCompositorBootstrap::BindInitialWorld(std::size_t owner, void* view) {
    const auto& map = bindings_.minimap;
    const auto generation = slots_[owner].generation;
    bool loaded = false;
    bindings_.field_get_value(view, map.loaded, &loaded);
    if (!loaded) return;
    void* viewport = nullptr;
    bindings_.field_get_value(view, map.viewport, &viewport);
    if (!viewport || FindSlotByPanel(bindings_.visual_element_get_panel(viewport, nullptr)) != owner) return;
    void* fight = nullptr;
    bindings_.field_get_value(view, map.fight_service, &fight);
    if (!fight || bindings_.object_get_class(fight) != map.fight_class) return;
    bool fighting = false;
    bindings_.field_get_value(fight, map.in_fight, &fighting);
    if (fighting) return;

    // Use the same entry point as OnEnable. The client owns world selection,
    // image loading, positioning and visibility, including any later changes.
    void* args[] = {nullptr};
    void* exception = nullptr;
    // Display can synchronously publish a second area change.
    slots_[owner].binding_initial_world = true;
    bindings_.runtime_invoke(map.display_world, view, args, &exception);
    if (slots_[owner].generation != generation) return;
    slots_[owner].binding_initial_world = false;
    void* world = nullptr;
    if (exception) ++population_[owner].minimap_world_errors;
    else {
        bindings_.field_get_value(view, map.world, &world);
        if (world) ++population_[owner].minimap_world_starts;
    }
}

void SecondaryCompositorBootstrap::HandleCartographyDraw(
    void* view, bool refresh, CartographyDrawCallback callback, const void* method_info) {
    if (!callback) return;
    // Geometry callbacks can draw outside Display.MoveNext. The client skips tiles
    // when the ambient texture dictionary is empty, even for an already loaded view.
    const auto owner = ServiceSlot(view, bindings_.cartography_bus_field);
    if (owner == kMaxSlots) return;
    const bool banner = owner && bindings_.minimap.view_class &&
        bindings_.object_get_class(view) == bindings_.minimap.view_class;
    if (banner) {
        auto& handle = slots_[owner].weak_minimap;
        if (ResolveHandle(handle) != view) {
            FreeHandle(handle);
            handle = bindings_.new_weak_handle(view, false);
        }
        if (core::sessions::ShouldDeferBackgroundSurfaceRedraw(
                VisibilityRoleForSlot(owner), banner)) {
            slots_[owner].minimap_draw_deferred = true;
            slots_[owner].minimap_draw_refresh = slots_[owner].minimap_draw_refresh || refresh;
            ++population_[owner].minimap_draws_deferred;
            return;
        }
        ++population_[owner].minimap_draws;
        void* viewport = nullptr;
        bindings_.field_get_value(view, bindings_.minimap.viewport, &viewport);
        const auto bounds = viewport ? bindings_.element_bounds(viewport, nullptr)
                                     : SecondaryCompositorBindings::Bounds{};
        if (!viewport || !bindings_.visual_element_get_panel(viewport, nullptr) ||
            !(bounds.width > 0 && bounds.height > 0))
            ++population_[owner].minimap_draws_before_layout;
    }
    ++population_[owner].cartography_draws;
    if (owner != active_context_slot_) ++population_[owner].cartography_redirects;
    const auto draw_start = std::chrono::steady_clock::now();
    struct DrawTimerGuard {
        std::uint64_t& out_ns;
        std::chrono::steady_clock::time_point start;
        ~DrawTimerGuard() noexcept {
            out_ns += static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - start)
                    .count());
        }
    } draw_timer{context_switch_profile_.cartography_draw_wall_ns, draw_start};
    ScopedContextGuard guard(this, EnterSlotContext(owner));
    callback(view, refresh, method_info);
    if (banner) {
        void* tiles = nullptr;
        bindings_.field_get_value(view, bindings_.minimap.tiles, &tiles);
        if (!tiles || !bindings_.element_child_count(tiles, nullptr)) ++population_[owner].minimap_empty_draws;
    }
}

void SecondaryCompositorBootstrap::HandleHudVisibility(
    void* service, void* event, HudVisibilityCallback callback, const void* method_info) {
    if (!callback || !resolved_ || !IsCurrentThreadMain() || !service || !bindings_.ui_layers_bus_field) return;
    void* bus = nullptr;
    bindings_.field_get_value(service, bindings_.ui_layers_bus_field, &bus);
    const auto owner = FindSlotByBus(bus);
    // A late event from a closed player must never change the ambient player's layers.
    if (owner == kMaxSlots) return;
    const auto previous = EnterSlotContext(owner);
    ScopedContextGuard guard(this, previous);
    if (owner != 0) {
        ++slots_[owner].hud_events;
        if (DecodeContextSlot(previous) != owner) ++slots_[owner].hud_redirects;
    }
    callback(service, event, method_info);
}

void SecondaryCompositorBootstrap::HandleUiLayersZeroArg(
    void* ui_layers_service,
    void (*fallback)(void*, const void*),
    const void* method_info) {
    std::uintptr_t prev_token = CurrentContextToken();
    if (resolved_ && IsCurrentThreadMain() && ui_layers_service != nullptr &&
        bindings_.ui_layers_bus_field != nullptr) {
        void* bus = nullptr;
        bindings_.field_get_value(ui_layers_service, bindings_.ui_layers_bus_field, &bus);
        if (bus != nullptr) {
            prev_token = EnterBusContext(bus);
        }
    }
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(ui_layers_service, method_info);
    }
}

void* SecondaryCompositorBootstrap::HandleViewHubDefaultLayer(
    void* view_hub,
    void* (*fallback)(void*, const void*),
    const void* method_info) {
    std::uintptr_t prev_token = CurrentContextToken();
    if (resolved_ && IsCurrentThreadMain() && view_hub != nullptr &&
        bindings_.class_get_field_from_name != nullptr &&
        bindings_.object_get_class != nullptr &&
        !bindings_.view_hub_bus_field_name.empty()) {
        if (void* hub_cls = bindings_.object_get_class(view_hub)) {
            if (void* bus_field = bindings_.class_get_field_from_name(
                    hub_cls, bindings_.view_hub_bus_field_name.c_str())) {
                void* bus = nullptr;
                bindings_.field_get_value(view_hub, bus_field, &bus);
                if (bus != nullptr) {
                    prev_token = EnterBusContext(bus);
                    if (hub_cls == bindings_.widget_hub_class && bindings_.widget_manager_field) {
                        void* manager = nullptr;
                        bindings_.field_get_value(view_hub, bindings_.widget_manager_field, &manager);
                        ObserveWidgetManager(active_context_slot_, manager);
                    }
                }
            }
        }
    }
    ScopedContextGuard guard(this, prev_token);
    void* layer = fallback != nullptr ? fallback(view_hub, method_info) : nullptr;
    if (active_context_slot_ > 0u) {
        layer = RemapLayerForSlot(active_context_slot_, layer);
    }
    return layer;
}

}  // namespace single_window::adapters::sessions::dofus
