#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/ScopedContextGuard.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace single_window::adapters::sessions::dofus {

std::size_t SecondaryCompositorBootstrap::FindSlotByProvider(void* source, void* provider_field) const noexcept {
    if (!source || !resolved_ || !IsCurrentThreadMain()) return kMaxSlots;
    void* provider = source;
    if (provider_field) bindings_.field_get_value(source, provider_field, &provider);
    // Entity population and actor conversion share a world provider, distinct from the compositor dictionary.
    if (!provider || !bindings_.world_provider_class || !bindings_.object_get_class ||
        !bindings_.class_is_assignable_from ||
        !bindings_.class_is_assignable_from(bindings_.world_provider_class, bindings_.object_get_class(provider))) {
        return kMaxSlots;
    }
    return ServiceSlot(provider, bindings_.world_provider_bus_field);
}

std::size_t SecondaryCompositorBootstrap::FindSlotByScene(std::int32_t scene_handle) const noexcept {
    if (scene_handle == 0) {
        return 0u;
    }
    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        if (slots_[i].spawned && slots_[i].view.scene_handle == scene_handle) {
            return i;
        }
    }
    return 0u;
}

std::size_t SecondaryCompositorBootstrap::FindSlotByCameraService(void* camera_service) const noexcept {
    if (camera_service == nullptr) {
        return 0u;
    }
    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        if (slots_[i].spawned && ResolveHandle(slots_[i].camera_service_gchandle) == camera_service) {
            return i;
        }
    }
    return 0u;
}

void SecondaryCompositorBootstrap::HandlePreviewInlineStep(
    void* state_machine, ServiceCallback fallback, const void* method_info) {
    if (!fallback) return;
    if (!resolved_ || !IsCurrentThreadMain() || active_context_slot_ == 0u) {
        fallback(state_machine, method_info);
        return;
    }
    // The preview reads player-specific statics. Depth alone does not identify
    // its continuation because nested calls can schedule unrelated work.
    struct DepthGuard {
        std::size_t& depth;
        explicit DepthGuard(std::size_t& d) noexcept : depth(d) { ++depth; }
        ~DepthGuard() noexcept { --depth; }
    };
    DepthGuard guard(preview_inline_depth_);
    fallback(state_machine, method_info);
}

void SecondaryCompositorBootstrap::HandleSwitchToThreadPool(
    void* awaiter, void* continuation, ActionsCallback fallback, const void* method_info) {
    if (resolved_ && IsCurrentThreadMain() && active_context_slot_ > 0u &&
        active_context_slot_ < kMaxSlots && preview_inline_depth_ > 0u &&
        continuation != nullptr && bindings_.action_invoke_mi != nullptr &&
        bindings_.runtime_invoke != nullptr) {
        void* runner = nullptr;
        bindings_.field_get_value(continuation, bindings_.delegate_target_field, &runner);
        // The closed UniTask runner stores the exact generated state machine.
        if (runner && FindUniqueInstanceField(bindings_.object_get_class(runner), bindings_.preview_task_class)) {
            void* exc = nullptr;
            bindings_.runtime_invoke(bindings_.action_invoke_mi, continuation, nullptr, &exc);
            if (!exc) ++population_[active_context_slot_].preview_inline_runs;
            else ++population_[active_context_slot_].preview_inline_errors;
            return;  // Never run the same continuation twice.
        }
    }
    if (fallback != nullptr) {
        fallback(awaiter, continuation, method_info);
    }
}

void SecondaryCompositorBootstrap::InvalidatePanelCaches(std::size_t slot_index) noexcept {
    non_secondary_panel_cache_.Clear();
    if (slot_index < kMaxSlots) {
        slots_[slot_index].cached_ui_doc_raw = nullptr;
        slots_[slot_index].cached_ui_root_raw = nullptr;
        slots_[slot_index].cached_panel_raw = nullptr;
        return;
    }
    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        slots_[i].cached_ui_doc_raw = nullptr;
        slots_[i].cached_ui_root_raw = nullptr;
        slots_[i].cached_panel_raw = nullptr;
    }
}

std::size_t SecondaryCompositorBootstrap::FindSlotByPanel(void* panel) const noexcept {
    if (panel == nullptr || !bindings_.document_get_root_element || !bindings_.visual_element_get_panel) {
        return 0u;
    }
    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        if (slots_[i].spawned && slots_[i].cached_panel_raw == panel) {
            ++context_switch_profile_.panel_cache_hits;
            return i;
        }
    }
    if (non_secondary_panel_cache_.Contains(panel)) {
        ++context_switch_profile_.panel_cache_hits;
        return 0u;
    }
    ++context_switch_profile_.panel_cache_misses;
    bool all_secondary_panels_known = true;
    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        if (!slots_[i].spawned || slots_[i].view.ui_document_gchandle == 0u) {
            continue;
        }
        void* doc = ResolveHandle(slots_[i].view.ui_document_gchandle);
        if (doc == nullptr) {
            all_secondary_panels_known = false;
            continue;
        }
        void* root = bindings_.document_get_root_element(doc, nullptr);
        slots_[i].cached_ui_doc_raw = doc;
        slots_[i].cached_ui_root_raw = root;
        void* slot_panel = root != nullptr ? bindings_.visual_element_get_panel(root, nullptr) : nullptr;
        slots_[i].cached_panel_raw = slot_panel;
        if (slot_panel == nullptr) {
            all_secondary_panels_known = false;
        } else if (slot_panel == panel) {
            return i;
        }
    }
    if (all_secondary_panels_known) {
        non_secondary_panel_cache_.TryRemember(panel);
    }
    return 0u;
}

void* SecondaryCompositorBootstrap::LiveEntityGameObject(void* animated_entity) const noexcept {
    if (!animated_entity || !bindings_.animated_entity_object_field || !bindings_.field_get_value) return nullptr;
    void* go = nullptr;
    bindings_.field_get_value(animated_entity, bindings_.animated_entity_object_field, &go);
    if (!go || (bindings_.object_is_alive && !bindings_.object_is_alive(go, nullptr))) return nullptr;
    return go;
}

std::size_t SecondaryCompositorBootstrap::FindSlotByAnimatedEntity(void* animated_entity) const noexcept {
    if (!bindings_.game_object_get_scene) return 0u;
    void* go = LiveEntityGameObject(animated_entity);
    return go ? FindSlotByScene(bindings_.game_object_get_scene(go, nullptr)) : 0u;
}

void* SecondaryCompositorBootstrap::UnwrapGameObject(void* unity_obj) const noexcept {
    if (unity_obj == nullptr || !bindings_.object_get_class) {
        return nullptr;
    }
    if (bindings_.object_is_alive != nullptr && !bindings_.object_is_alive(unity_obj, nullptr)) {
        return nullptr;
    }
    void* cls = bindings_.object_get_class(unity_obj);
    if (cls == bindings_.game_object_class) {
        return unity_obj;
    }
    if (bindings_.component_class != nullptr && bindings_.class_is_assignable_from != nullptr &&
        bindings_.component_get_game_object != nullptr &&
        bindings_.class_is_assignable_from(bindings_.component_class, cls)) {
        void* go = bindings_.component_get_game_object(unity_obj, nullptr);
        if (go != nullptr && (!bindings_.object_is_alive || bindings_.object_is_alive(go, nullptr))) {
            return go;
        }
    }
    return nullptr;
}

void SecondaryCompositorBootstrap::ApplyLayerToSecondaryObject(
    std::size_t slot_index, void* game_object) noexcept {
    if (slot_index == 0u || slot_index >= kMaxSlots || !slots_[slot_index].spawned ||
        game_object == nullptr || !bindings_.game_object_get_layer || !bindings_.game_object_set_layer) {
        return;
    }
    const std::int32_t layer = slots_[slot_index].view.isolated_layer;
    if (layer <= 0) {
        return;
    }
    if (bindings_.object_is_alive != nullptr && !bindings_.object_is_alive(game_object, nullptr)) {
        return;
    }
    if (bindings_.game_object_get_layer(game_object, nullptr) != layer) {
        bindings_.game_object_set_layer(game_object, layer, nullptr);
    }
    if (!bindings_.get_components_in_children || !bindings_.component_get_game_object ||
        !bindings_.array_length || !bindings_.class_get_type || !bindings_.type_get_object) {
        return;
    }
    auto tag_components = [&](void* comp_cls) {
        if (comp_cls == nullptr) {
            return;
        }
        void* sys_type = bindings_.type_get_object(bindings_.class_get_type(comp_cls));
        if (sys_type == nullptr) {
            return;
        }
        void* arr = bindings_.get_components_in_children(game_object, sys_type, true, nullptr);
        if (arr == nullptr) {
            return;
        }
        const std::uint32_t n = bindings_.array_length(arr);
        const auto* items = static_cast<const std::uint8_t*>(arr) + bindings_.array_header_bytes;
        for (std::uint32_t i = 0u; i < n; ++i) {
            void* comp = nullptr;
            std::memcpy(&comp, items + i * sizeof(void*), sizeof(void*));
            if (comp == nullptr || (bindings_.object_is_alive && !bindings_.object_is_alive(comp, nullptr))) {
                continue;
            }
            void* go = bindings_.component_get_game_object(comp, nullptr);
            if (go == nullptr || (bindings_.object_is_alive && !bindings_.object_is_alive(go, nullptr))) {
                continue;
            }
            if (bindings_.game_object_get_layer(go, nullptr) != layer) {
                bindings_.game_object_set_layer(go, layer, nullptr);
            }
        }
    };
    tag_components(bindings_.renderer_class);
    tag_components(bindings_.canvas_class);
}

void SecondaryCompositorBootstrap::AttachObjectToSecondaryScene(
    std::size_t slot_index, void* unity_obj) noexcept {
    if (slot_index == 0u || slot_index >= kMaxSlots || !slots_[slot_index].spawned ||
        unity_obj == nullptr) {
        return;
    }
    void* go = UnwrapGameObject(unity_obj);
    if (go == nullptr) {
        return;
    }
    const auto& slot = slots_[slot_index];
    void* comp_go = ResolveHandle(slot.compositor_go_gchandle);
    if (go == comp_go) {
        return;
    }
    const std::int32_t target_scene = slot.view.scene_handle;
    if (target_scene != 0 && bindings_.scene_manager_move_game_object != nullptr) {
        const std::int32_t current_scene =
            bindings_.game_object_get_scene ? bindings_.game_object_get_scene(go, nullptr) : 0;
        if (current_scene != target_scene) {
            bindings_.scene_manager_move_game_object(go, target_scene, nullptr);
            ++world_roots_isolated_count_;
        }
    }
    ApplyLayerToSecondaryObject(slot_index, go);
}

void SecondaryCompositorBootstrap::AttachSecondaryEntityFactoryRoots(std::size_t slot_index) noexcept {
    if (slot_index == 0u || slot_index >= kMaxSlots || !slots_[slot_index].spawned ||
        !bindings_.field_static_get_value) {
        return;
    }
    auto& slot = slots_[slot_index];
    const std::int32_t target_scene = slot.view.scene_handle;
    const std::int32_t target_layer = slot.view.isolated_layer;
    const std::array<void*, 3> root_fields{{
        bindings_.entity_factory_root_a_field,
        bindings_.entity_factory_root_b_field,
        bindings_.entity_factory_pool_parent_field,
    }};
    for (void* field : root_fields) {
        if (field == nullptr) {
            continue;
        }
        void* obj = nullptr;
        bindings_.field_static_get_value(field, &obj);
        if (obj == nullptr) {
            continue;
        }
        void* go = UnwrapGameObject(obj);
        if (go == nullptr) {
            continue;
        }
        // Factory roots hold every entity on the map. Skip full-subtree GetComponentsInChildren
        // scans once a root is already in the slot's scene and tagged on its isolated layer;
        // individual newly built entities are layered directly in BuildSessionEntity.
        const bool already_in_scene =
            target_scene == 0 || !bindings_.game_object_get_scene ||
            bindings_.game_object_get_scene(go, nullptr) == target_scene;
        const bool already_on_layer =
            target_layer <= 0 || !bindings_.game_object_get_layer ||
            bindings_.game_object_get_layer(go, nullptr) == target_layer;
        if (already_in_scene && already_on_layer) {
            ++context_switch_profile_.factory_root_scans_skipped;
            continue;
        }
        AttachObjectToSecondaryScene(slot_index, go);
    }
}

void SecondaryCompositorBootstrap::AttachSecondaryMapRoots(
    std::size_t slot_index, void* map_renderer) noexcept {
    if (slot_index == 0u || slot_index >= kMaxSlots || !slots_[slot_index].spawned) {
        return;
    }
    if (bindings_.map_service_tiles_parent_field != nullptr && bindings_.field_static_get_value != nullptr) {
        void* tiles_parent = nullptr;
        bindings_.field_static_get_value(bindings_.map_service_tiles_parent_field, &tiles_parent);
        if (tiles_parent != nullptr) {
            AttachObjectToSecondaryScene(slot_index, tiles_parent);
        }
    }
    if (map_renderer != nullptr && bindings_.map_renderer_root_object_field != nullptr &&
        bindings_.field_get_value != nullptr) {
        void* root_go = nullptr;
        bindings_.field_get_value(map_renderer, bindings_.map_renderer_root_object_field, &root_go);
        if (root_go != nullptr) {
            AttachObjectToSecondaryScene(slot_index, root_go);
        }
    }
}

void SecondaryCompositorBootstrap::UnifyCameraServiceForSlot(
    std::size_t slot_index, void* camera_service) noexcept {
    if (slot_index == 0u || slot_index >= kMaxSlots || !slots_[slot_index].spawned ||
        camera_service == nullptr || !bindings_.camera_service_camera_field ||
        !bindings_.field_get_value || !bindings_.field_set_value_object) {
        return;
    }
    void* prefab_cam = nullptr;
    bindings_.field_get_value(camera_service, bindings_.camera_service_camera_field, &prefab_cam);
    void* slot_cam = ResolveHandle(slots_[slot_index].view.camera_gchandle);
    if (prefab_cam == nullptr || slot_cam == nullptr || prefab_cam == slot_cam) {
        return;
    }
    if (bindings_.object_is_alive != nullptr &&
        (!bindings_.object_is_alive(prefab_cam, nullptr) || !bindings_.object_is_alive(slot_cam, nullptr))) {
        return;
    }

    // Copy prefab camera transform pose via IL2CPP runtime_invoke (ABI-safe for Vector3/Quaternion).
    void* prefab_go = UnwrapGameObject(prefab_cam);
    void* slot_go = UnwrapGameObject(slot_cam);
    if (prefab_go != nullptr && slot_go != nullptr && bindings_.game_object_get_transform != nullptr &&
        bindings_.runtime_invoke != nullptr && bindings_.object_unbox != nullptr) {
        void* from_tr = bindings_.game_object_get_transform(prefab_go, nullptr);
        void* to_tr = bindings_.game_object_get_transform(slot_go, nullptr);
        auto copy_prop = [&](const void* get_mi, const void* set_mi) {
            if (!from_tr || !to_tr || !get_mi || !set_mi) return;
            void* exc = nullptr;
            void* boxed = bindings_.runtime_invoke(get_mi, from_tr, nullptr, &exc);
            if (exc != nullptr || boxed == nullptr) return;
            void* unboxed = bindings_.object_unbox(boxed);
            if (unboxed == nullptr) return;
            void* args[1]{unboxed};
            exc = nullptr;
            bindings_.runtime_invoke(set_mi, to_tr, args, &exc);
        };
        copy_prop(bindings_.transform_get_position_mi, bindings_.transform_set_position_mi);
        copy_prop(bindings_.transform_get_rotation_mi, bindings_.transform_set_rotation_mi);
    }

    if (bindings_.camera_copy_from != nullptr) {
        bindings_.camera_copy_from(slot_cam, prefab_cam, nullptr);
    }
    if (bindings_.camera_set_target_texture != nullptr) {
        bindings_.camera_set_target_texture(slot_cam, nullptr, nullptr);
    }
    if (bindings_.camera_set_culling_mask != nullptr && slots_[slot_index].view.culling_mask != 0) {
        bindings_.camera_set_culling_mask(slot_cam, slots_[slot_index].view.culling_mask, nullptr);
    }
    if (bindings_.camera_set_scene != nullptr && slots_[slot_index].view.scene_handle != 0) {
        bindings_.camera_set_scene(slot_cam, slots_[slot_index].view.scene_handle, nullptr);
    }
    if (bindings_.behaviour_set_enabled != nullptr) {
        bindings_.behaviour_set_enabled(slot_cam, visible_slot_ == slot_index, nullptr);
    }

    bindings_.field_set_value_object(camera_service, bindings_.camera_service_camera_field, slot_cam);

    if (prefab_go != nullptr && prefab_go != slot_go) {
        if (bindings_.game_object_set_active != nullptr) {
            bindings_.game_object_set_active(prefab_go, false, nullptr);
        }
        if (bindings_.object_destroy != nullptr) {
            bindings_.object_destroy(prefab_go, nullptr);
        }
    }
    ++camera_unified_count_;
}

std::size_t SecondaryCompositorBootstrap::ServiceSlot(void* service, void* field) const noexcept {
    if (!resolved_ || !IsCurrentThreadMain() || !service || !field) return kMaxSlots;
    void* bus = nullptr;
    bindings_.field_get_value(service, field, &bus);
    return FindSlotByBus(bus);
}


void SecondaryCompositorBootstrap::HandleEntityManagerInit(
    void* manager, void (*fallback)(void*, const void*), const void* method_info) {
    std::uintptr_t prev_token = CurrentContextToken();
    if (resolved_ && IsCurrentThreadMain() && manager != nullptr &&
        bindings_.entity_manager_bus_field != nullptr) {
        void* bus = nullptr;
        bindings_.field_get_value(manager, bindings_.entity_manager_bus_field, &bus);
        if (bus != nullptr) {
            prev_token = EnterBusContext(bus);
        }
    }
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(manager, method_info);
    }
    if (active_context_slot_ > 0u) {
        AttachSecondaryEntityFactoryRoots(active_context_slot_);
    }
}

bool SecondaryCompositorBootstrap::HandleEntityPopulate(
    void* population, void* entity_info,
    void (*fallback)(void*, void*, const void*), const void* method_info) {
    if (entity_populate_passthrough_) {
        entity_populate_passthrough_ = false;
        if (fallback != nullptr) {
            fallback(population, entity_info, method_info);
        }
        return fallback != nullptr;
    }
    const auto slot = FindSlotByProvider(population, bindings_.entity_population_registry_field);
    if (fallback && IsCurrentThreadMain() && !flushing_pending_populations_) {
        // Count unknown owners against the calling context, without attributing them to the host.
        if (slot < kMaxSlots) ++population_[slot].resolved;
        else ++population_[active_context_slot_].unresolved;
    }
    const auto prev_token = EnterSlotContext(slot);
    ScopedContextGuard guard(this, prev_token);
    const auto owner = CurrentContextToken();

    const auto& el = bindings_.entity_look;
    if (resolved_ && IsCurrentThreadMain() && el.ready && el.populate_mi != nullptr &&
        bindings_.runtime_invoke != nullptr && population != nullptr && entity_info != nullptr) {
        EntityPopulateAttempt attempt{entity_info, nullptr, false};
        struct AttemptGuard {
            EntityPopulateAttempt*& slot_ref;
            EntityPopulateAttempt* prev;
            AttemptGuard(EntityPopulateAttempt*& ref, EntityPopulateAttempt* curr) noexcept
                : slot_ref(ref), prev(ref) {
                slot_ref = curr;
            }
            ~AttemptGuard() noexcept { slot_ref = prev; }
        } attempt_guard(populate_in_progress_, &attempt);

        struct PassthroughResetGuard {
            bool& flag;
            explicit PassthroughResetGuard(bool& f) noexcept : flag(f) { flag = true; }
            ~PassthroughResetGuard() noexcept { flag = false; }
        };
        void* exc = nullptr;
        void* args[1]{entity_info};
        {
            PassthroughResetGuard pt_guard(entity_populate_passthrough_);
            bindings_.runtime_invoke(el.populate_mi, population, args, &exc);
        }
        if (exc != nullptr) {
            const bool is_null_ref =
                attempt.look_missing &&
                bindings_.object_get_class != nullptr &&
                el.null_ref_exception_class != nullptr &&
                bindings_.object_get_class(exc) == el.null_ref_exception_class;
            if (is_null_ref) {
                if (!flushing_pending_populations_ && slot < kMaxSlots && IsContextTokenValid(owner)) {
                    DeferEntityPopulation(slot, population, entity_info, attempt.look_source);
                }
                return false;
            }
            if (!flushing_pending_populations_ && bindings_.raise_exception != nullptr) {
                bindings_.raise_exception(exc);
            }
            return false;
        }
    } else if (fallback != nullptr) {
        fallback(population, entity_info, method_info);
    } else {
        return false;
    }

    if (!IsContextTokenValid(owner) || CurrentContextToken() != owner) return false;
    if (active_context_slot_ > 0u) {
        AttachSecondaryEntityFactoryRoots(active_context_slot_);
    }
    return true;
}

std::uint64_t SecondaryCompositorBootstrap::MonotonicMsNow() const noexcept {
    if (bindings_.monotonic_ms_clock != nullptr) {
        return bindings_.monotonic_ms_clock();
    }
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

void* SecondaryCompositorBootstrap::HandleResolveEntityLook(
    void* service, void* entity_info, ResolveEntityLookFn fallback, const void* method_info) {
    if (!resolved_ || !IsCurrentThreadMain() || !service || !entity_info) {
        return fallback ? fallback(service, entity_info, method_info) : nullptr;
    }
    const auto owner = CurrentContextToken();
    const auto still_owned = [&] { return CurrentContextToken() == owner && IsContextTokenValid(owner); };
    void* result = fallback ? fallback(service, entity_info, method_info) : nullptr;
    if (result || !still_owned()) return result;
    const auto& el = bindings_.entity_look;
    if (el.entity_id != nullptr && el.cached_look != nullptr && el.copy_look != nullptr) {
        const std::int64_t id = el.entity_id(entity_info, el.entity_id_mi);
        if (!still_owned()) return nullptr;
        void* cached = el.cached_look(service, id, el.cached_look_mi);
        if (!still_owned()) return nullptr;
        if (cached) {
            ++population_[active_context_slot_].looks_recovered;
            return el.copy_look(cached, el.copy_look_mi);
        }
    }
    if (populate_in_progress_ != nullptr && populate_in_progress_->entity_info == entity_info) {
        populate_in_progress_->look_missing = true;
        populate_in_progress_->look_source = service;
    }
    return nullptr;
}

void SecondaryCompositorBootstrap::DeferEntityPopulation(
    std::size_t slot_index,
    void* population,
    void* entity_info,
    void* look_source) noexcept {
    constexpr std::size_t kMaxPendingEntityPopulations = 2048u;
    constexpr std::uint64_t kPendingEntityPopulationTtlMs = 20'000u;
    if (!resolved_ || !IsCurrentThreadMain() || slot_index >= kMaxSlots ||
        population == nullptr || entity_info == nullptr || look_source == nullptr ||
        bindings_.entity_look.entity_id == nullptr) {
        return;
    }
    if (slot_index > 0u && !slots_[slot_index].spawned) {
        return;
    }
    const std::int64_t id = bindings_.entity_look.entity_id(entity_info, bindings_.entity_look.entity_id_mi);
    const PendingPopulationKey key{slot_index, id};
    if (pending_entity_pop_index_.find(key) != pending_entity_pop_index_.end()) {
        return;
    }
    if (pending_entity_populations_.size() >= kMaxPendingEntityPopulations) {
        return;
    }
    std::uintptr_t w_pop = AllocCallbackTrackingHandle(population);
    std::uintptr_t w_ent = AllocCallbackTrackingHandle(entity_info);
    std::uintptr_t w_look = AllocCallbackTrackingHandle(look_source);
    if (w_pop == 0u || w_ent == 0u || w_look == 0u) {
        FreeHandle(w_pop);
        FreeHandle(w_ent);
        FreeHandle(w_look);
        return;
    }
    const std::uint64_t gen = slot_index > 0u ? slots_[slot_index].generation : 0u;
    const std::uint64_t expires_ms = MonotonicMsNow() + kPendingEntityPopulationTtlMs;
    try {
        const std::size_t idx = pending_entity_populations_.size();
        pending_entity_populations_.push_back({w_pop, w_ent, w_look, id, slot_index, gen, expires_ms});
        pending_entity_pop_index_.emplace(key, idx);
        ++population_[slot_index].entities_deferred;
    } catch (...) {
        if (pending_entity_populations_.size() > pending_entity_pop_index_.size()) {
            pending_entity_populations_.pop_back();
        }
        FreeHandle(w_pop);
        FreeHandle(w_ent);
        FreeHandle(w_look);
    }
}

std::optional<std::size_t> SecondaryCompositorBootstrap::FindPendingPopulation(
    const PendingEntityPopulation& entry) const noexcept {
    // Managed callbacks can close either session, compact the vector or reuse a slot.
    const auto it = pending_entity_pop_index_.find({entry.slot, entry.entity_id});
    if (it == pending_entity_pop_index_.end() || it->second >= pending_entity_populations_.size()) {
        return std::nullopt;
    }
    const auto& current = pending_entity_populations_[it->second];
    if (current.generation != entry.generation || current.weak_entity_info != entry.weak_entity_info ||
        !IsContextTokenValid(EncodeContextToken(entry.slot, entry.generation))) {
        return std::nullopt;
    }
    return it->second;
}

void SecondaryCompositorBootstrap::RemovePendingPopulationAt(std::size_t index) noexcept {
    auto entry = pending_entity_populations_[index];
    pending_entity_pop_index_.erase({entry.slot, entry.entity_id});
    if (index + 1u != pending_entity_populations_.size()) {
        auto& moved = pending_entity_populations_[index];
        moved = pending_entity_populations_.back();
        pending_entity_pop_index_.at({moved.slot, moved.entity_id}) = index;
    }
    pending_entity_populations_.pop_back();
    FreeHandle(entry.weak_population);
    FreeHandle(entry.weak_entity_info);
    FreeHandle(entry.weak_look_source);
}

void SecondaryCompositorBootstrap::ReleasePendingEntityPopulations(std::size_t slot_index) noexcept {
    const bool all = slot_index >= kMaxSlots;
    for (std::size_t i = 0u; i < pending_entity_populations_.size();) {
        if (all || pending_entity_populations_[i].slot == slot_index) {
            RemovePendingPopulationAt(i);
        } else {
            ++i;
        }
    }
    if (pending_entity_flush_cursor_ >= pending_entity_populations_.size()) {
        pending_entity_flush_cursor_ = 0u;
    }
    if (all) next_pending_population_flush_ms_ = 0u;
}

void SecondaryCompositorBootstrap::FlushPendingEntityPopulations(
    std::uint64_t now_ms_override,
    void (*populate_override)(void*, void*, const void*),
    ResolveEntityLookFn resolve_look_override) {
    if (!resolved_ || !IsCurrentThreadMain() || flushing_pending_populations_ ||
        pending_entity_populations_.empty()) {
        return;
    }
    const std::uint64_t now_ms = now_ms_override != 0u ? now_ms_override : MonotonicMsNow();
    if (now_ms < next_pending_population_flush_ms_) {
        return;
    }
    using PopulateFn = void (*)(void*, void*, const void*);
    PopulateFn populate_fn = populate_override;
    if (populate_fn == nullptr) {
        if (void* tramp = detour_entity_populate_.Trampoline(); tramp != nullptr) {
            std::memcpy(&populate_fn, &tramp, sizeof(populate_fn));
        }
    }
    ResolveEntityLookFn resolve_look_fn = resolve_look_override;
    if (resolve_look_fn == nullptr) {
        if (void* tramp = detour_resolve_entity_look_.Trampoline(); tramp != nullptr) {
            std::memcpy(&resolve_look_fn, &tramp, sizeof(resolve_look_fn));
        }
    }
    if (populate_fn == nullptr || resolve_look_fn == nullptr) {
        return;
    }

    struct FlushGuard {
        bool& active;
        explicit FlushGuard(bool& a) noexcept : active(a) { active = true; }
        ~FlushGuard() noexcept { active = false; }
    } flush_guard(flushing_pending_populations_);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2);
    constexpr std::size_t kMaxProbesPerFlush = 32u;
    std::size_t checked = 0u;
    const std::size_t initial_count = pending_entity_populations_.size();

    while (!pending_entity_populations_.empty() &&
           checked < initial_count &&
           checked < kMaxProbesPerFlush &&
           std::chrono::steady_clock::now() < deadline) {
        if (pending_entity_flush_cursor_ >= pending_entity_populations_.size()) {
            pending_entity_flush_cursor_ = 0u;
        }
        const std::size_t idx = pending_entity_flush_cursor_;
        const auto entry = pending_entity_populations_[idx];
        ++checked;

        const bool slot_valid =
            entry.slot < kMaxSlots &&
            (entry.slot == 0u || (slots_[entry.slot].spawned && slots_[entry.slot].generation == entry.generation));
        if (!slot_valid || now_ms >= entry.expires_ms) {
            RemovePendingPopulationAt(idx);
            continue;
        }
        void* population = ResolveHandle(entry.weak_population);
        void* entity_info = ResolveHandle(entry.weak_entity_info);
        void* look_source = ResolveHandle(entry.weak_look_source);
        if (population == nullptr || entity_info == nullptr || look_source == nullptr) {
            RemovePendingPopulationAt(idx);
            continue;
        }

        bool replayed = false;
        try {
            ScopedContextGuard ctx_guard(this, EnterSlotContext(entry.slot));
            void* look = HandleResolveEntityLook(
                look_source, entity_info, resolve_look_fn, bindings_.entity_look.resolve_look_mi);
            if (look != nullptr && FindPendingPopulation(entry) &&
                FindSlotByProvider(population, bindings_.entity_population_registry_field) == entry.slot) {
                replayed = HandleEntityPopulate(
                    population, entity_info, populate_fn, bindings_.entity_look.populate_mi);
            }
        } catch (...) {
            // Keep a live request retryable until its original deadline.
        }
        const auto current = FindPendingPopulation(entry);
        if (!current) continue;
        if (replayed) {
            ++population_[entry.slot].entities_replayed;
            RemovePendingPopulationAt(*current);
        } else {
            pending_entity_flush_cursor_ = *current + 1u;
        }
    }
    next_pending_population_flush_ms_ = now_ms + 200u;
}

void SecondaryCompositorBootstrap::HandleSlotRefresh(
    void* slot_element, ServiceCallback fallback, const void* method_info) {
    if (fallback == nullptr) {
        return;
    }
    if (!resolved_ || !IsCurrentThreadMain() || slot_element == nullptr ||
        bindings_.visual_element_get_panel == nullptr) {
        fallback(slot_element, method_info);
        return;
    }
    void* panel = bindings_.visual_element_get_panel(slot_element, nullptr);
    if (panel == nullptr) {
        fallback(slot_element, method_info);
        return;
    }
    const std::size_t owner_slot = FindSlotByPanel(panel);
    if (owner_slot != active_context_slot_) {
        ++slot_refreshes_routed_count_;
    }
    ScopedContextGuard guard(this, EnterSlotContext(owner_slot));
    fallback(slot_element, method_info);
}

template <class Build>
void* SecondaryCompositorBootstrap::BuildSessionEntity(void* render_service, Build build) {
    const auto slot = ServiceSlot(render_service, bindings_.entity_render_bus_field);
    // An unknown bus may be nested inside another session's build. Never adopt its scene.
    if (slot >= kMaxSlots) return build();
    ScopedContextGuard guard(this, EnterSlotContext(slot));
    const auto owner = CurrentContextToken();
    void* entity = build();
    if (slot == 0u || !IsContextTokenValid(owner) || CurrentContextToken() != owner) return entity;
    if (entity && bindings_.animated_entity_object_field) {
        void* go = nullptr;
        bindings_.field_get_value(entity, bindings_.animated_entity_object_field, &go);
        if (go) AttachObjectToSecondaryScene(slot, go);
    }
    AttachSecondaryEntityFactoryRoots(slot);
    return entity;
}

void* SecondaryCompositorBootstrap::HandleEntityBuild(
    void* render_service, void* entity_info, void* a2, std::uint8_t a3, std::uint8_t a4,
    void* (*fallback)(void*, void*, void*, std::uint8_t, std::uint8_t, const void*),
    const void* method_info) {
    return BuildSessionEntity(render_service, [&] {
        return fallback != nullptr ? fallback(render_service, entity_info, a2, a3, a4, method_info) : nullptr;
    });
}

void* SecondaryCompositorBootstrap::HandleEntityBuildLook(
    void* render_service, std::int64_t id, void* look, void* a3,
    void* (*fallback)(void*, std::int64_t, void*, void*, const void*),
    const void* method_info) {
    return BuildSessionEntity(render_service, [&] {
        return fallback != nullptr ? fallback(render_service, id, look, a3, method_info) : nullptr;
    });
}

void SecondaryCompositorBootstrap::HandleEntityRecycle(
    void* animated_entity, void (*fallback)(void*, const void*), const void* method_info) {
    std::uintptr_t prev_token = CurrentContextToken();
    if (resolved_ && IsCurrentThreadMain() && animated_entity != nullptr) {
        const std::size_t slot = FindSlotByAnimatedEntity(animated_entity);
        prev_token = EnterSlotContext(slot);
    }
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(animated_entity, method_info);
    }
    if (active_context_slot_ > 0u) {
        AttachSecondaryEntityFactoryRoots(active_context_slot_);
    }
}

void SecondaryCompositorBootstrap::EnsureSecondaryLayer(std::size_t slot, void* game_object) noexcept {
    const auto layer = slots_[slot].view.isolated_layer;
    if (layer > 0 && bindings_.game_object_get_layer &&
        bindings_.game_object_get_layer(game_object, nullptr) == layer) {
        ++context_switch_profile_.entity_layer_scans_skipped;
        return;
    }
    ApplyLayerToSecondaryObject(slot, game_object);
}

template <class Update>
void SecondaryCompositorBootstrap::UpdateSessionEntity(void* animated_entity, Update update) {
    if (!resolved_ || !IsCurrentThreadMain() || !animated_entity) return update();
    const auto slot = FindSlotByAnimatedEntity(animated_entity);
    ScopedContextGuard guard(this, EnterSlotContext(slot));
    const auto owner = CurrentContextToken();
    update();

    // The client can recycle the object or replace its session before returning.
    if (!slot || !IsContextTokenValid(owner) || CurrentContextToken() != owner) return;
    void* go = LiveEntityGameObject(animated_entity);
    if (go && bindings_.game_object_get_scene(go, nullptr) == slots_[slot].view.scene_handle) {
        EnsureSecondaryLayer(slot, go);
    }
}

bool SecondaryCompositorBootstrap::HandleEntityVisibility(
    void* animated_entity, bool (*fallback)(void*, const void*), const void* method_info) {
    bool result = false;
    UpdateSessionEntity(animated_entity, [&] {
        if (fallback) result = fallback(animated_entity, method_info);
    });
    return result;
}

void SecondaryCompositorBootstrap::HandleEntityMove(
    void* animated_entity, std::int32_t cell_id,
    void (*fallback)(void*, std::int32_t, const void*), const void* method_info) {
    UpdateSessionEntity(animated_entity, [&] {
        if (fallback) fallback(animated_entity, cell_id, method_info);
    });
}

void SecondaryCompositorBootstrap::HandleActorConverterInit(
    void* converter_service, void (*fallback)(void*, const void*), const void* method_info) {
    const auto prev_token = EnterSlotContext(
        FindSlotByProvider(converter_service, bindings_.actor_converter_service_registry_field));
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(converter_service, method_info);
    }
}

void* SecondaryCompositorBootstrap::HandleActorConverterCreateTyped(
    void* converter_service, std::int64_t id, std::int32_t kind,
    void* (*fallback)(void*, std::int64_t, std::int32_t, const void*), const void* method_info) {
    const auto prev_token = EnterSlotContext(
        FindSlotByProvider(converter_service, bindings_.actor_converter_service_registry_field));
    ScopedContextGuard guard(this, prev_token);
    return fallback != nullptr ? fallback(converter_service, id, kind, method_info) : nullptr;
}

void SecondaryCompositorBootstrap::HandleActorConverterConvert(
    void* converter_service, void* actor,
    void (*fallback)(void*, void*, const void*), const void* method_info) {
    const auto prev_token = EnterSlotContext(
        FindSlotByProvider(converter_service, bindings_.actor_converter_service_registry_field));
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(converter_service, actor, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleActorConverterRegisterRegistry(
    void* registry, void (*fallback)(void*, const void*), const void* method_info) {
    const auto prev_token = EnterSlotContext(FindSlotByProvider(registry));
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(registry, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleWindowTitleApply(
    void* title_service, void* title_str,
    void (*fallback)(void*, void*, const void*), const void* method_info) {
    std::size_t slot = active_context_slot_;
    if (resolved_ && IsCurrentThreadMain() && title_service != nullptr &&
        bindings_.window_title_bus_field != nullptr) {
        void* bus = nullptr;
        bindings_.field_get_value(title_service, bindings_.window_title_bus_field, &bus);
        if (bus != nullptr) {
            slot = FindSlotByBus(bus);
        }
    }
    if (slot == 0u) {
        UpdatePinnedStaticHandle(primary_window_title_service_gchandle_, title_service);
        UpdatePinnedStaticHandle(primary_window_title_str_gchandle_, title_str);
    } else if (slot < kMaxSlots && slots_[slot].spawned) {
        UpdatePinnedStaticHandle(slots_[slot].window_title_service_gchandle, title_service);
        UpdatePinnedStaticHandle(slots_[slot].window_title_str_gchandle, title_str);
    }
    if (slot != visible_slot_) {
        ++window_title_suppressed_count_;
        return;
    }
    if (fallback != nullptr) {
        fallback(title_service, title_str, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleWindowFocusBringToFront(
    StaticVoidCallback fallback, const void* method_info) {
    if (resolved_ && IsCurrentThreadMain()) {
        ++window_focus_requests_count_;
        const std::size_t slot = active_context_slot_;
        const bool is_live_player_slot =
            (slot == 0u && !neutral_host_mode_) ||
            (slot > 0u && slot < kMaxSlots && slots_[slot].spawned);
        if (is_live_player_slot && slot != visible_slot_) {
            // Defer tab switch until the frame boundary in SingleWindowLiveHost so
            // switching never re-enters an in-flight EventBus or UniTask callback.
            // Teardown callbacks can still request focus after cancellation has started.
            pending_focus_request_token_ = CurrentContextToken();
            ++window_focus_switches_requested_;
            bg_ui_deferral_.NotifyCriticalAlert(slot);
        }
    }
    // Always forward to the OS bring-to-front helper so the shared game window
    // still comes to the foreground when the user is focused on another application.
    if (fallback != nullptr) {
        fallback(method_info);
    }
}

void SecondaryCompositorBootstrap::HandleMapControllerUpdate(
    void* map_controller, void (*fallback)(void*, const void*), const void* method_info) {
    std::uintptr_t prev_token = CurrentContextToken();
    if (resolved_ && IsCurrentThreadMain() && map_controller != nullptr &&
        bindings_.game_object_get_scene != nullptr) {
        if (void* go = UnwrapGameObject(map_controller)) {
            const std::size_t slot = FindSlotByScene(bindings_.game_object_get_scene(go, nullptr));
            prev_token = EnterSlotContext(slot);
        }
    }
    ScopedContextGuard guard(this, prev_token);
    if (fallback != nullptr) {
        fallback(map_controller, method_info);
    }
}

void SecondaryCompositorBootstrap::HandleCellSelection(
    void* selection, void* cells, ServiceCallback update, ActionsCallback remove, const void* info) {
    // A pooled tile may still belong to the previous scene. Resolve ownership before the draw.
    void* service = nullptr;
    if (resolved_ && IsCurrentThreadMain() && selection && bindings_.selection_renderer_field) {
        void* renderer = nullptr;
        bindings_.field_get_value(selection, bindings_.selection_renderer_field, &renderer);
        if (renderer) {
            void* type = bindings_.object_get_class(renderer);
            for (const auto& entry : bindings_.cell_renderers) {
                if (!bindings_.class_is_assignable_from(entry.type, type)) continue;
                bindings_.field_get_value(renderer, entry.cells_field, &service);
                break;
            }
        }
        if (service && !bindings_.class_is_assignable_from(bindings_.cells_class, bindings_.object_get_class(service)))
            service = nullptr;
    }
    const auto slot = ServiceSlot(service, bindings_.cells_bus_field);
    if (slot < kMaxSlots) {
        if (update) ++population_[slot].cell_updates;
        if (remove) ++population_[slot].cell_removals;
    } else if (IsCurrentThreadMain()) {
        ++population_[active_context_slot_].cell_unresolved;
    }
    const auto previous = EnterSlotContext(slot);
    ScopedContextGuard guard(this, previous);
    if (update) update(selection, info);
    if (remove) remove(selection, cells, info);
}

void SecondaryCompositorBootstrap::HandleFloorElementOnEnable(
    void* floor_element, void (*fallback)(void*, const void*), const void* method_info) {
    if (fallback != nullptr) {
        fallback(floor_element, method_info);
    }
    if (resolved_ && IsCurrentThreadMain() && floor_element != nullptr &&
        bindings_.game_object_get_scene != nullptr) {
        if (void* go = UnwrapGameObject(floor_element)) {
            const std::size_t slot = FindSlotByScene(bindings_.game_object_get_scene(go, nullptr));
            if (slot > 0u) EnsureSecondaryLayer(slot, go);
        }
    }
}

}  // namespace single_window::adapters::sessions::dofus
