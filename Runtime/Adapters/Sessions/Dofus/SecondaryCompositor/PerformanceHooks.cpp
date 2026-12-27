#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/ScopedContextGuard.h"

#include <chrono>
#include <cstring>

namespace single_window::adapters::sessions::dofus {

namespace {

constexpr std::int32_t kRenderingMethodCustomisable = 1;

template <typename T>
T ReadRawField(const void* obj, std::size_t offset) noexcept {
    T val{};
    std::memcpy(&val, static_cast<const std::uint8_t*>(obj) + offset, sizeof(T));
    return val;
}

template <typename T>
void WriteRawField(void* obj, std::size_t offset, T val) noexcept {
    std::memcpy(static_cast<std::uint8_t*>(obj) + offset, &val, sizeof(T));
}

std::uint64_t SteadyNowNs() noexcept {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

}  // namespace

std::uint64_t SecondaryCompositorBootstrap::NowDeferredSkinClockNs() const noexcept {
    return deferred_skin_clock_fn_ != nullptr ? deferred_skin_clock_fn_() : SteadyNowNs();
}

void* SecondaryCompositorBootstrap::ResolveRootGameObject(void* game_object) const noexcept {
    if (game_object == nullptr) {
        return nullptr;
    }
    if (!bindings_.game_object_get_transform || !bindings_.transform_get_root ||
        !bindings_.component_get_game_object) {
        return game_object;
    }
    void* tr = bindings_.game_object_get_transform(game_object, nullptr);
    if (tr == nullptr || (bindings_.object_is_alive && !bindings_.object_is_alive(tr, nullptr))) {
        return game_object;
    }
    void* root_tr = bindings_.transform_get_root(tr, nullptr);
    if (root_tr == nullptr || (bindings_.object_is_alive && !bindings_.object_is_alive(root_tr, nullptr))) {
        return game_object;
    }
    void* root_go = bindings_.component_get_game_object(root_tr, nullptr);
    if (root_go == nullptr || (bindings_.object_is_alive && !bindings_.object_is_alive(root_go, nullptr))) {
        return game_object;
    }
    return root_go;
}

bool SecondaryCompositorBootstrap::IsSharedAnimatedPoolRoot(void* root_go) const noexcept {
    // Shared global AnimatedPool roots are created with HideFlags.DontSave (0x34), while
    // per-session map roots (EntityFactory, interactive map elements, WorldMap) use 0.
    // Fail closed when hideFlags cannot be inspected so no map root is ever detached.
    constexpr std::int32_t kUnityHideFlagsDontSave = 0x34;
    if (root_go == nullptr || bindings_.object_get_hide_flags == nullptr) {
        return false;
    }
    return (bindings_.object_get_hide_flags(root_go, nullptr) & kUnityHideFlagsDontSave) ==
           kUnityHideFlagsDontSave;
}

void SecondaryCompositorBootstrap::RestoreSharedPoolObjectVisuals(void* game_object) noexcept {
    if (game_object == nullptr ||
        (bindings_.object_is_alive && !bindings_.object_is_alive(game_object, nullptr))) {
        return;
    }
    if (bindings_.game_object_get_layer != nullptr && bindings_.game_object_set_layer != nullptr &&
        bindings_.game_object_get_layer(game_object, nullptr) != 0) {
        bindings_.game_object_set_layer(game_object, 0, nullptr);
    }
    if (!bindings_.renderer_class || !bindings_.get_components_in_children ||
        !bindings_.array_length || !bindings_.class_get_type || !bindings_.type_get_object) {
        return;
    }
    const void* rtype = bindings_.class_get_type(bindings_.renderer_class);
    void* sys_type = rtype ? bindings_.type_get_object(rtype) : nullptr;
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
        if (bindings_.component_get_game_object != nullptr &&
            bindings_.game_object_get_layer != nullptr && bindings_.game_object_set_layer != nullptr) {
            void* owner_go = bindings_.component_get_game_object(comp, nullptr);
            if (owner_go != nullptr &&
                (!bindings_.object_is_alive || bindings_.object_is_alive(owner_go, nullptr)) &&
                bindings_.game_object_get_layer(owner_go, nullptr) != 0) {
                bindings_.game_object_set_layer(owner_go, 0, nullptr);
            }
        }
        if (bindings_.renderer_set_enabled != nullptr &&
            (!bindings_.renderer_get_enabled || !bindings_.renderer_get_enabled(comp, nullptr))) {
            bindings_.renderer_set_enabled(comp, true, nullptr);
        }
    }
}

void SecondaryCompositorBootstrap::DetachSharedAnimatedPoolToDontDestroyOnLoad(
    void* pool_root) noexcept {
    if (!resolved_ || !IsCurrentThreadMain() || !IsSharedAnimatedPoolRoot(pool_root) ||
        bindings_.object_dont_destroy_on_load == nullptr ||
        bindings_.game_object_get_scene == nullptr) {
        return;
    }
    const std::int32_t cur_scene = bindings_.game_object_get_scene(pool_root, nullptr);
    const bool in_session_scene =
        FindSlotByScene(cur_scene) > 0u ||
        (primary_scene_handle_ != 0 && cur_scene == primary_scene_handle_);
    if (!in_session_scene) {
        return;
    }
    // Move the shared pool root once into DontDestroyOnLoad so no session scene hides,
    // re-layers, or unloads UI Animated displayers (including mount riders).
    bindings_.object_dont_destroy_on_load(pool_root, nullptr);
    ++world_roots_isolated_count_;
    RestoreSharedPoolObjectVisuals(pool_root);
}

void SecondaryCompositorBootstrap::ReleaseDeferredSkins(std::size_t slot_index) noexcept {
    if (slot_index == 0u || slot_index >= kMaxSlots) {
        return;
    }
    auto& slot = slots_[slot_index];
    slot.pending_skin_keys.clear();
    std::deque<SlotState::PendingSkinEntry> pending;
    pending.swap(slot.pending_skins);
    for (auto& entry : pending) {
        FreeHandle(entry.weak_handle);
    }
}

bool SecondaryCompositorBootstrap::EnqueueDeferredSkin(
    std::size_t slot_index, void* animated) noexcept {
    if (slot_index == 0u || slot_index >= kMaxSlots || animated == nullptr ||
        !slots_[slot_index].spawned) {
        return false;
    }
    auto& slot = slots_[slot_index];
    if (slot.pending_skin_keys.find(animated) != slot.pending_skin_keys.end()) {
        return true;
    }
    if (slot.pending_skins.size() >= core::sessions::kMaxDeferredAppearancesPerSession) {
        return false;
    }
    const std::uintptr_t weak = AllocCallbackTrackingHandle(animated);
    if (weak == 0u) {
        return false;
    }
    try {
        slot.pending_skin_keys.emplace(animated, weak);
        slot.pending_skins.push_back({weak, animated, slot.generation, NowDeferredSkinClockNs()});
        return true;
    } catch (...) {
        slot.pending_skin_keys.erase(animated);
        std::uintptr_t tmp = weak;
        FreeHandle(tmp);
        return false;
    }
}

void SecondaryCompositorBootstrap::FlushCoalescedSetCustomisation(void* animator) {
    const auto& sk = bindings_.skin;
    if (animator == nullptr || !sk.coalesce_ready || sk.set_customisation == nullptr) {
        return;
    }
    if (bindings_.object_is_alive != nullptr && !bindings_.object_is_alive(animator, nullptr)) {
        return;
    }
    void* renderer = ReadRawField<void*>(animator, sk.off_renderer);
    if (renderer == nullptr || bindings_.object_get_class == nullptr ||
        bindings_.object_get_class(renderer) != sk.customisable_renderer_class) {
        return;
    }
    void* customisation_slots = ReadRawField<void*>(animator, sk.off_customisation_slots);
    void* intended_empty = ReadRawField<void*>(animator, sk.off_intended_empty);
    void* rule_empty = ReadRawField<void*>(animator, sk.off_rule_empty);
    const bool has_modified = ReadRawField<std::uint8_t>(animator, sk.off_has_modified_skin_ids) != 0u;
    void* modified_ids = has_modified ? ReadRawField<void*>(animator, sk.off_modified_skin_ids) : nullptr;
    sk.set_customisation(
        renderer, customisation_slots, intended_empty, rule_empty, modified_ids, sk.set_customisation_mi);
    ++context_switch_profile_.skins_flushed;
}

void SecondaryCompositorBootstrap::HandleApplyAnimatedSkins(
    void* animated, ServiceCallback fallback, const void* method_info) {
    if (fallback == nullptr) {
        return;
    }
    if (!resolved_ || !IsCurrentThreadMain() || animated == nullptr) {
        fallback(animated, method_info);
        return;
    }
    const std::uint64_t t0 = SteadyNowNs();
    struct SkinTimerGuard {
        std::uint64_t& out_ns;
        std::uint64_t start_ns;
        ~SkinTimerGuard() noexcept {
            const std::uint64_t now = SteadyNowNs();
            if (now > start_ns) out_ns += (now - start_ns);
        }
    } timer_guard{context_switch_profile_.skin_apply_wall_ns, t0};

    if (bindings_.skin.deferral_ready && !draining_deferred_skins_) {
        const bool is_bare_animated =
            bindings_.skin.animated_class != nullptr &&
            bindings_.object_get_class != nullptr &&
            bindings_.object_get_class(animated) == bindings_.skin.animated_class;
        void* go = nullptr;
        if (is_bare_animated && bindings_.animated_entity_object_field && bindings_.field_get_value) {
            bindings_.field_get_value(animated, bindings_.animated_entity_object_field, &go);
            if (go != nullptr && bindings_.object_is_alive && !bindings_.object_is_alive(go, nullptr)) {
                go = nullptr;
            }
        }
        void* root_go = go != nullptr ? ResolveRootGameObject(go) : nullptr;
        const bool in_shared_pool =
            is_bare_animated && root_go != nullptr && root_go != go &&
            IsSharedAnimatedPoolRoot(root_go);

        if (in_shared_pool) {
            DetachSharedAnimatedPoolToDontDestroyOnLoad(root_go);
            if (active_context_slot_ == visible_slot_) {
                RestoreSharedPoolObjectVisuals(go);
                fallback(animated, method_info);
                return;
            }
            if (active_context_slot_ > 0u) {
                ApplyLayerToSecondaryObject(active_context_slot_, go);
            }
            if (core::sessions::ShouldDeferBackgroundAppearanceBuild(
                    VisibilityRoleForSlot(active_context_slot_)) &&
                EnqueueDeferredSkin(active_context_slot_, animated)) {
                ++context_switch_profile_.skins_deferred;
                return;
            }
            fallback(animated, method_info);
            return;
        }

        const std::size_t slot = FindSlotByAnimatedEntity(animated);
        if (slot == visible_slot_) {
            fallback(animated, method_info);
            return;
        }
        if (core::sessions::ShouldDeferBackgroundAppearanceBuild(VisibilityRoleForSlot(slot)) &&
            EnqueueDeferredSkin(slot, animated)) {
            ++context_switch_profile_.skins_deferred;
            return;
        }
    }
    fallback(animated, method_info);
}

void SecondaryCompositorBootstrap::HandleApplySkinListMoveNext(
    void* state_machine, ServiceCallback fallback, const void* method_info) {
    if (fallback == nullptr) {
        return;
    }
    if (!resolved_ || !IsCurrentThreadMain() || !bindings_.skin.coalesce_ready) {
        fallback(state_machine, method_info);
        return;
    }
    skin_coalesce_state_.Enter();
    struct CoalesceExitGuard {
        SecondaryCompositorBootstrap* self = nullptr;
        ~CoalesceExitGuard() {
            if (const std::uintptr_t pending = self->skin_coalesce_state_.Exit(); pending != 0u) {
                try {
                    self->FlushCoalescedSetCustomisation(reinterpret_cast<void*>(pending));
                } catch (...) {
                }
            }
        }
    } exit_guard{this};
    fallback(state_machine, method_info);
}

void SecondaryCompositorBootstrap::HandleAnimator2DAddSkin(
    void* animator, void* skin_asset, ActionsCallback fallback, const void* method_info) {
    if (fallback == nullptr) {
        return;
    }
    const auto& sk = bindings_.skin;
    if (!resolved_ || !IsCurrentThreadMain() || !sk.coalesce_ready ||
        skin_coalesce_state_.depth == 0u || animator == nullptr) {
        fallback(animator, skin_asset, method_info);
        return;
    }
    const std::int32_t rendering_method = ReadRawField<std::int32_t>(animator, sk.off_rendering_method);
    void* renderer = ReadRawField<void*>(animator, sk.off_renderer);
    if (rendering_method != kRenderingMethodCustomisable || renderer == nullptr ||
        bindings_.object_get_class == nullptr ||
        bindings_.object_get_class(renderer) != sk.customisable_renderer_class) {
        fallback(animator, skin_asset, method_info);
        return;
    }
    if (const std::uintptr_t previous = skin_coalesce_state_.RecordSuppressed(
            reinterpret_cast<std::uintptr_t>(animator)); previous != 0u) {
        FlushCoalescedSetCustomisation(reinterpret_cast<void*>(previous));
    }
    // Temporarily clear Animator2D's renderer reference so AddSkin skips its synchronous
    // SetCustomisation rebuild; RAII guarantees restoration even if AddSkin throws.
    WriteRawField<void*>(animator, sk.off_renderer, nullptr);
    struct RendererRestoreGuard {
        void* anim = nullptr;
        std::size_t off = 0u;
        void* saved = nullptr;
        ~RendererRestoreGuard() noexcept {
            WriteRawField<void*>(anim, off, saved);
        }
    } restore_guard{animator, sk.off_renderer, renderer};
    ++context_switch_profile_.skins_coalesced;
    fallback(animator, skin_asset, method_info);
}

std::size_t SecondaryCompositorBootstrap::DrainSlotDeferredSkins(
    std::size_t slot_index,
    std::uint64_t phase_start_ns,
    std::size_t background_processed_this_frame,
    ServiceCallback apply_fn) {
    if (slot_index == 0u || slot_index >= kMaxSlots || !slots_[slot_index].spawned || apply_fn == nullptr) {
        return 0u;
    }
    auto& slot = slots_[slot_index];
    if (slot.pending_skins.empty()) {
        return 0u;
    }
    const std::uint64_t expected_gen = slot.generation;
    const std::uint64_t slot_start_ns = NowDeferredSkinClockNs();
    std::size_t processed = 0u;

    while (!slot.pending_skins.empty()) {
        const std::uint64_t now_ns = NowDeferredSkinClockNs();
        const std::uint64_t slot_elapsed_us = now_ns > slot_start_ns ? (now_ns - slot_start_ns) / 1000u : 0u;
        const std::uint64_t phase_elapsed_us = now_ns > phase_start_ns ? (now_ns - phase_start_ns) / 1000u : 0u;
        const std::uint64_t oldest_enqueued_ns = slot.pending_skins.front().enqueued_at_ns;
        const std::uint64_t oldest_wait_ns =
            (oldest_enqueued_ns > 0u && now_ns > oldest_enqueued_ns) ? (now_ns - oldest_enqueued_ns) : 0u;
        const std::uint64_t oldest_wait_us = oldest_wait_ns / 1000u;
        const bool is_foreground = (slot_index == visible_slot_);
        if (!core::sessions::CanContinueAppearanceDrain(
                is_foreground,
                processed,
                slot_elapsed_us,
                phase_elapsed_us,
                oldest_wait_us,
                background_processed_this_frame + processed)) {
            break;
        }
        const bool forced_overdue =
            !is_foreground &&
            phase_elapsed_us >= core::sessions::kBackgroundAppearanceDrainBudgetUs &&
            oldest_wait_us >= core::sessions::kBackgroundAppearanceMaxWaitUs;

        auto entry = slot.pending_skins.front();
        slot.pending_skins.pop_front();
        if (auto it = slot.pending_skin_keys.find(entry.raw_key);
            it != slot.pending_skin_keys.end() && it->second == entry.weak_handle) {
            slot.pending_skin_keys.erase(it);
        }
        void* animated = ResolveHandle(entry.weak_handle);
        FreeHandle(entry.weak_handle);
        ++processed;

        if (animated == nullptr || entry.generation != expected_gen) {
            continue;
        }
        if (bindings_.skin.animated_animator_field != nullptr && bindings_.field_get_value != nullptr) {
            void* anim = nullptr;
            bindings_.field_get_value(animated, bindings_.skin.animated_animator_field, &anim);
            if (anim == nullptr || (bindings_.object_is_alive && !bindings_.object_is_alive(anim, nullptr))) {
                continue;
            }
        }
        if (bindings_.skin.animated_look_field != nullptr && bindings_.field_get_value != nullptr) {
            void* look = nullptr;
            bindings_.field_get_value(animated, bindings_.skin.animated_look_field, &look);
            if (look == nullptr) {
                continue;
            }
        }
        void* anim_go = nullptr;
        if (bindings_.animated_entity_object_field != nullptr && bindings_.field_get_value != nullptr) {
            bindings_.field_get_value(animated, bindings_.animated_entity_object_field, &anim_go);
            if (anim_go != nullptr && bindings_.object_is_alive && !bindings_.object_is_alive(anim_go, nullptr)) {
                anim_go = nullptr;
            }
        }
        const bool in_shared_pool =
            anim_go != nullptr && IsSharedAnimatedPoolRoot(ResolveRootGameObject(anim_go));
        std::size_t target_slot = FindSlotByAnimatedEntity(animated);
        if (target_slot != slot_index) {
            if (in_shared_pool) {
                target_slot = visible_slot_;
            } else if (target_slot != visible_slot_) {
                continue;
            }
        }

        if (oldest_wait_ns > context_switch_profile_.max_deferred_skin_wait_ns) {
            context_switch_profile_.max_deferred_skin_wait_ns = oldest_wait_ns;
        }
        if (forced_overdue) {
            ++context_switch_profile_.overdue_skins_forced;
        }

        const std::uint64_t t0 = NowDeferredSkinClockNs();
        try {
            ScopedContextGuard ctx_guard(this, EnterSlotContext(target_slot));
            if (in_shared_pool) {
                RestoreSharedPoolObjectVisuals(anim_go);
            }
            struct DrainGuard {
                bool& flag;
                bool prev;
                explicit DrainGuard(bool& f) noexcept : flag(f), prev(f) { flag = true; }
                ~DrainGuard() noexcept { flag = prev; }
            } drain_guard(draining_deferred_skins_);
            apply_fn(animated, nullptr);
            ++context_switch_profile_.skins_drained;
        } catch (...) {
        }
        const std::uint64_t t1 = NowDeferredSkinClockNs();
        if (t1 > t0) {
            context_switch_profile_.skin_apply_wall_ns += (t1 - t0);
        }
        if (!slots_[slot_index].spawned || slots_[slot_index].generation != expected_gen) {
            break;
        }
    }
    return processed;
}

void SecondaryCompositorBootstrap::DrainDeferredSkins(ServiceCallback apply_skins_override) {
    if (!resolved_ || !IsCurrentThreadMain() || !bindings_.skin.deferral_ready) {
        return;
    }
    ServiceCallback apply_fn = apply_skins_override;
    if (apply_fn == nullptr) {
        void* tramp = detour_apply_animated_skins_.Trampoline();
        if (tramp == nullptr) {
            return;
        }
        std::memcpy(&apply_fn, &tramp, sizeof(apply_fn));
    }

    const std::uint64_t fg_start_ns = NowDeferredSkinClockNs();
    // Prioritize the currently visible slot so switching tabs catches up promptly.
    if (visible_slot_ > 0u && visible_slot_ < kMaxSlots &&
        slots_[visible_slot_].spawned && !slots_[visible_slot_].pending_skins.empty()) {
        DrainSlotDeferredSkins(visible_slot_, fg_start_ns, 0u, apply_fn);
    }

    // Start the background trickle budget AFTER foreground finishes so sustained foreground
    // work cannot starve hidden sessions. Round-robin cursor advances fairly across all 7
    // hidden accounts, with an overdue wait-age guarantee defined in Core.
    const std::uint64_t bg_start_ns = NowDeferredSkinClockNs();
    std::size_t bg_processed_this_frame = 0u;
    constexpr std::size_t kSecondaryCount = kMaxSlots - 1u;
    const std::size_t start = (skin_drain_cursor_ >= 1u && skin_drain_cursor_ < kMaxSlots)
        ? skin_drain_cursor_
        : 1u;
    for (std::size_t offset = 0u; offset < kSecondaryCount; ++offset) {
        const std::size_t s = 1u + ((start - 1u + offset) % kSecondaryCount);
        if (s == visible_slot_ || !slots_[s].spawned || slots_[s].pending_skins.empty()) {
            continue;
        }
        const std::uint64_t now_ns = NowDeferredSkinClockNs();
        const std::uint64_t bg_elapsed_us = now_ns > bg_start_ns ? (now_ns - bg_start_ns) / 1000u : 0u;
        const std::uint64_t oldest_enqueued_ns = slots_[s].pending_skins.front().enqueued_at_ns;
        const std::uint64_t oldest_wait_us =
            (oldest_enqueued_ns > 0u && now_ns > oldest_enqueued_ns)
                ? (now_ns - oldest_enqueued_ns) / 1000u
                : 0u;
        if (!core::sessions::CanStartBackgroundAppearanceDrain(
                bg_elapsed_us, oldest_wait_us, bg_processed_this_frame)) {
            if (bg_processed_this_frame > 0u) {
                break;
            }
            continue;
        }
        const std::size_t drained =
            DrainSlotDeferredSkins(s, bg_start_ns, bg_processed_this_frame, apply_fn);
        if (drained > 0u) {
            bg_processed_this_frame += drained;
            skin_drain_cursor_ = 1u + ((s - 1u + 1u) % kSecondaryCount);
        }
    }
}

template <class Key>
bool SecondaryCompositorBootstrap::TryGetCachedValue(
    const SecondaryCompositorBindings::LruCacheBinding& lru, void* cache, Key key, void** out_value,
    bool (*fallback)(void*, Key, void**, const void*), const void* method_info) {
    // Shared generic methods can also receive caches with unrelated layouts.
    if (!resolved_ || !lru.ready || !cache || !out_value || !lru.cache_class ||
        !lru.m_cache_field || !lru.dict_try_get_fn || (!lru.item_is_valuetype && !lru.item_value_field) ||
        !bindings_.object_get_class || bindings_.object_get_class(cache) != lru.cache_class ||
        !bindings_.field_get_value) {
        return fallback && fallback(cache, key, out_value, method_info);
    }
    void* dict = nullptr;
    bindings_.field_get_value(cache, lru.m_cache_field, &dict);
    decltype(fallback) dict_try_get = nullptr;
    std::memcpy(&dict_try_get, &lru.dict_try_get_fn, sizeof(dict_try_get));
    void* node = nullptr;
    if (!dict || !dict_try_get(dict, key, &node, lru.dict_try_get_mi) || !node) {
        *out_value = nullptr;
        ++context_switch_profile_.lru_o1_misses;
        return false;
    }
    void* val = nullptr;
    if (lru.item_is_valuetype) {
        val = ReadRawField<void*>(node, lru.node_item_offset + lru.item_value_offset);
    } else {
        void* item_obj = ReadRawField<void*>(node, lru.node_item_offset);
        if (item_obj != nullptr) {
            bindings_.field_get_value(item_obj, lru.item_value_field, &val);
        }
    }
    *out_value = val;
    ++context_switch_profile_.lru_o1_hits;
    return true;
}

bool SecondaryCompositorBootstrap::HandleLruIntTryGetValue(
    void* cache, std::int32_t key, void** out_value, LruIntTryGetFn fallback, const void* method_info) {
    return TryGetCachedValue(bindings_.lru_int, cache, key, out_value, fallback, method_info);
}

bool SecondaryCompositorBootstrap::HandleLruStrTryGetValue(
    void* cache, void* key, void** out_value, LruStrTryGetFn fallback, const void* method_info) {
    return TryGetCachedValue(bindings_.lru_str, cache, key, out_value, fallback, method_info);
}

}  // namespace single_window::adapters::sessions::dofus
