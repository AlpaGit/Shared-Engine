#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"

#include <chrono>
#include <cstring>

namespace single_window::adapters::sessions::dofus {

void SecondaryCompositorBootstrap::UpdatePinnedStaticHandle(
    std::uintptr_t& handle, void* current_obj) noexcept {
    void* existing = ResolveHandle(handle);
    if (existing == current_obj) {
        return;
    }
    FreeHandle(handle);
    if (current_obj != nullptr && bindings_.gchandle_new != nullptr) {
        handle = bindings_.gchandle_new(current_obj, false);
    }
}

void SecondaryCompositorBootstrap::UpdatePinnedStaticRef(
    PinnedStaticRef& ref, void* current_obj) noexcept {
    if (ref.raw_ptr == current_obj) {
        return;
    }
    FreeHandle(ref.gchandle);
    ref.raw_ptr = nullptr;
    if (current_obj != nullptr && bindings_.gchandle_new != nullptr) {
        ref.gchandle = bindings_.gchandle_new(current_obj, false);
        if (ref.gchandle != 0u) {
            ref.raw_ptr = current_obj;
        }
    }
}

bool SecondaryCompositorBootstrap::EnsurePrimaryStaticsCaptured() noexcept {
    if (!resolved_ || active_context_slot_ != 0u) {
        return primary_statics_captured_;
    }
    auto capture_primary_layers_if_missing = [&]() {
        if (primary_layers_list_gchandle_ != 0u || bindings_.ui_layers_list_static_field == nullptr) {
            return;
        }
        void* list_obj = nullptr;
        bindings_.field_static_get_value(bindings_.ui_layers_list_static_field, &list_obj);
        if (list_obj == nullptr) {
            return;
        }
        primary_layers_list_gchandle_ = bindings_.gchandle_new(list_obj, false);
        for (std::size_t i = 0u; i < kLayerCount; ++i) {
            void* layer_obj = nullptr;
            if (bindings_.ui_layers_slot_static_fields[i] != nullptr) {
                bindings_.field_static_get_value(bindings_.ui_layers_slot_static_fields[i], &layer_obj);
            }
            if (layer_obj != nullptr) {
                primary_layer_gchandles_[i] = bindings_.gchandle_new(layer_obj, false);
            }
        }
    };
    if (primary_statics_captured_) {
        capture_primary_layers_if_missing();
        return true;
    }
    void* primary_link = nullptr;
    bindings_.field_static_get_value(bindings_.launcher_primary_link_static_field, &primary_link);
    if (primary_link != nullptr) {
        primary_zaap_link_gchandle_ = bindings_.gchandle_new(primary_link, false);
    }
    for (std::size_t i = 0u; i < 3u; ++i) {
        bindings_.field_static_get_value(bindings_.options_loaded_static_fields[i], &primary_option_flags_[i]);
    }
    if (bindings_.ui_tracker_document_static_field != nullptr) {
        bindings_.field_static_get_value(bindings_.ui_tracker_document_static_field, &primary_tracker_doc_raw_);
    }
    if (bindings_.ui_tracker_root_static_field != nullptr) {
        bindings_.field_static_get_value(bindings_.ui_tracker_root_static_field, &primary_tracker_root_raw_);
    }
    capture_primary_layers_if_missing();
    if (primary_scene_handle_ == 0 && bindings_.scene_manager_get_active_scene != nullptr) {
        primary_scene_handle_ = bindings_.scene_manager_get_active_scene(nullptr);
        last_native_active_scene_ = primary_scene_handle_;
    }
    EnsurePrimaryStaticIsolationCaptured();
    primary_statics_captured_ = true;
    return true;
}

void SecondaryCompositorBootstrap::SwitchStaticContext(
    std::size_t from_slot, std::size_t to_slot) noexcept {
    if (from_slot == to_slot || from_slot >= kMaxSlots || to_slot >= kMaxSlots) {
        return;
    }

    // Sample timing 1-in-64 switches to avoid three steady_clock::now() calls on every
    // hot-path UniTask/callback context transition while keeping aggregate wall-ns accurate.
    const bool sample_timing = (context_switch_count_ & 63u) == 0u;
    const auto start = sample_timing ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    if (from_slot == 0u) {
        void* cur_link = nullptr;
        bindings_.field_static_get_value(bindings_.launcher_primary_link_static_field, &cur_link);
        if (cur_link != nullptr && cur_link != ResolveHandle(primary_zaap_link_gchandle_)) {
            FreeHandle(primary_zaap_link_gchandle_);
            primary_zaap_link_gchandle_ = bindings_.gchandle_new(cur_link, false);
        }
        for (std::size_t i = 0u; i < 3u; ++i) {
            bindings_.field_static_get_value(bindings_.options_loaded_static_fields[i], &primary_option_flags_[i]);
        }
        if (bindings_.ui_tracker_document_static_field != nullptr) {
            bindings_.field_static_get_value(bindings_.ui_tracker_document_static_field, &primary_tracker_doc_raw_);
        }
        if (bindings_.ui_tracker_root_static_field != nullptr) {
            bindings_.field_static_get_value(bindings_.ui_tracker_root_static_field, &primary_tracker_root_raw_);
        }
        if (primary_layers_list_gchandle_ == 0u && bindings_.ui_layers_list_static_field != nullptr) {
            void* list_obj = nullptr;
            bindings_.field_static_get_value(bindings_.ui_layers_list_static_field, &list_obj);
            if (list_obj != nullptr) {
                primary_layers_list_gchandle_ = bindings_.gchandle_new(list_obj, false);
                for (std::size_t i = 0u; i < kLayerCount; ++i) {
                    void* layer_obj = nullptr;
                    if (bindings_.ui_layers_slot_static_fields[i] != nullptr) {
                        bindings_.field_static_get_value(bindings_.ui_layers_slot_static_fields[i], &layer_obj);
                    }
                    if (layer_obj != nullptr) {
                        primary_layer_gchandles_[i] = bindings_.gchandle_new(layer_obj, false);
                    }
                }
            }
        }
        if (primary_scene_handle_ == 0 && bindings_.scene_manager_get_active_scene != nullptr) {
            primary_scene_handle_ = bindings_.scene_manager_get_active_scene(nullptr);
            last_native_active_scene_ = primary_scene_handle_;
        }
    } else {
        auto& out_slot = slots_[from_slot];
        for (std::size_t i = 0u; i < 3u; ++i) {
            bindings_.field_static_get_value(bindings_.options_loaded_static_fields[i], &out_slot.option_loaded_flags[i]);
        }
    }

    if (to_slot == 0u) {
        void* primary_link = ResolveHandle(primary_zaap_link_gchandle_);
        bindings_.field_static_set_value(bindings_.launcher_primary_link_static_field, primary_link);
        for (std::size_t i = 0u; i < 3u; ++i) {
            bindings_.field_static_set_value(bindings_.options_loaded_static_fields[i], &primary_option_flags_[i]);
        }
        if (bindings_.ui_tracker_document_static_field != nullptr) {
            bindings_.field_static_set_value(bindings_.ui_tracker_document_static_field, primary_tracker_doc_raw_);
        }
        if (bindings_.ui_tracker_root_static_field != nullptr) {
            bindings_.field_static_set_value(bindings_.ui_tracker_root_static_field, primary_tracker_root_raw_);
        }
        if (primary_layers_list_gchandle_ != 0u && bindings_.ui_layers_list_static_field != nullptr) {
            void* list_obj = ResolveHandle(primary_layers_list_gchandle_);
            bindings_.field_static_set_value(bindings_.ui_layers_list_static_field, list_obj);
            for (std::size_t i = 0u; i < kLayerCount; ++i) {
                void* layer_obj = ResolveHandle(primary_layer_gchandles_[i]);
                if (bindings_.ui_layers_slot_static_fields[i] != nullptr) {
                    bindings_.field_static_set_value(bindings_.ui_layers_slot_static_fields[i], layer_obj);
                }
            }
        }
    } else {
        auto& in_slot = slots_[to_slot];
        // Always write secondary ZaapLink (even null) so Account N can never fall back to Account 1's link.
        void* sec_link = ResolveHandle(in_slot.view.zaap_link_gchandle);
        bindings_.field_static_set_value(bindings_.launcher_primary_link_static_field, sec_link);
        for (std::size_t i = 0u; i < 3u; ++i) {
            bindings_.field_static_set_value(bindings_.options_loaded_static_fields[i], &in_slot.option_loaded_flags[i]);
        }
        void* sec_doc = ResolveHandle(in_slot.view.ui_document_gchandle);
        void* sec_root = nullptr;
        if (sec_doc != nullptr) {
            if (in_slot.cached_ui_doc_raw == sec_doc && in_slot.cached_ui_root_raw != nullptr) {
                sec_root = in_slot.cached_ui_root_raw;
                ++context_switch_profile_.ui_root_cache_hits;
            } else if (bindings_.document_get_root_element != nullptr &&
                       (!bindings_.object_is_alive || bindings_.object_is_alive(sec_doc, nullptr))) {
                sec_root = bindings_.document_get_root_element(sec_doc, nullptr);
                in_slot.cached_ui_doc_raw = sec_doc;
                in_slot.cached_ui_root_raw = sec_root;
                in_slot.cached_panel_raw = nullptr;
                ++context_switch_profile_.ui_root_cache_misses;
            }
        }
        if (bindings_.ui_tracker_document_static_field != nullptr) {
            bindings_.field_static_set_value(bindings_.ui_tracker_document_static_field, sec_doc);
        }
        if (bindings_.ui_tracker_root_static_field != nullptr) {
            bindings_.field_static_set_value(bindings_.ui_tracker_root_static_field, sec_root);
        }
        if (in_slot.layers_cloned && bindings_.ui_layers_list_static_field != nullptr) {
            void* sec_list = ResolveHandle(in_slot.ui_layers_list_gchandle);
            bindings_.field_static_set_value(bindings_.ui_layers_list_static_field, sec_list);
            for (std::size_t i = 0u; i < kLayerCount; ++i) {
                void* sec_layer = ResolveHandle(in_slot.ui_layer_gchandles[i]);
                if (bindings_.ui_layers_slot_static_fields[i] != nullptr) {
                    bindings_.field_static_set_value(bindings_.ui_layers_slot_static_fields[i], sec_layer);
                }
            }
        }
    }
    const auto after_dedicated =
        sample_timing ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    SwitchSlotStaticIsolation(from_slot, to_slot);
    const auto end =
        sample_timing ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    // Publish the target context without calling SceneManager.SetActiveScene on every switch;
    // native active-scene activation is deferred lazily until root GameObject creation.
    active_context_slot_ = to_slot;
    const std::uint64_t sample_weight = context_switch_count_ >= 64u ? 64u : 1u;
    ++context_switch_count_;
    if (sample_timing) {
        context_switch_profile_.dedicated_statics_wall_ns += sample_weight * static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(after_dedicated - start).count());
        context_switch_profile_.static_isolation_wall_ns += sample_weight * static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(end - after_dedicated).count());
        context_switch_wall_ns_ += sample_weight * static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count());
    }
}

void SecondaryCompositorBootstrap::SyncNativeActiveSceneForCurrentContext() noexcept {
    if (!resolved_ || !IsCurrentThreadMain() || !bindings_.scene_manager_set_active_scene) {
        return;
    }
    const std::int32_t target_scene =
        active_context_slot_ == 0u ? primary_scene_handle_ : slots_[active_context_slot_].view.scene_handle;
    if (target_scene == 0 || target_scene == last_native_active_scene_) {
        return;
    }
    const auto start = std::chrono::steady_clock::now();
    if (bindings_.scene_manager_set_active_scene(target_scene, nullptr)) {
        last_native_active_scene_ = target_scene;
    }
    const auto end = std::chrono::steady_clock::now();
    context_switch_profile_.set_active_scene_wall_ns += static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count());
    ++context_switch_profile_.active_scene_syncs;
}

std::size_t SecondaryCompositorBootstrap::FindSlotByCompositor(void* compositor_instance) const noexcept {
    if (!compositor_instance) return kMaxSlots;
    if (ResolveHandle(primary_compositor_gchandle_) == compositor_instance) return 0u;
    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        if (slots_[i].spawned && ResolveHandle(slots_[i].compositor_gchandle) == compositor_instance) return i;
    }
    return kMaxSlots;
}

std::size_t SecondaryCompositorBootstrap::FindSlotByBus(void* bus) const noexcept {
    if (!bus) return kMaxSlots;
    if (ResolveHandle(primary_bus_gchandle_) == bus) return 0u;
    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        const auto& slot = slots_[i];
        if (!slot.spawned) continue;
        if (ResolveHandle(slot.event_bus_gchandle) == bus) return i;
        // Awake can invoke services before the compositor publishes its bus handle.
        if (!slot.event_bus_gchandle && i == active_context_slot_) {
            if (void* compositor = ResolveHandle(slot.compositor_gchandle)) {
                void* pending = nullptr;
                bindings_.field_get_value(compositor, bindings_.compositor_bus_field, &pending);
                if (pending == bus) return i;
            }
        }
    }
    return kMaxSlots;
}

std::size_t SecondaryCompositorBootstrap::FindSlotByMapRenderer(void* map_renderer_instance) const noexcept {
    if (map_renderer_instance == nullptr) {
        return 0u;
    }
    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        if (slots_[i].spawned && ResolveHandle(slots_[i].map_renderer_gchandle) == map_renderer_instance) {
            return i;
        }
    }
    return 0u;
}

void SecondaryCompositorBootstrap::TryCaptureSlotMapRenderer(
    std::size_t slot_index, void* map_renderer_instance) noexcept {
    if (map_renderer_instance == nullptr) {
        return;
    }
    if (slot_index == 0u) {
        UpdatePinnedStaticHandle(primary_map_renderer_gchandle_, map_renderer_instance);
        return;
    }
    if (slot_index >= kMaxSlots || !slots_[slot_index].spawned) {
        return;
    }
    void* primary_mr = ResolveHandle(primary_map_renderer_gchandle_);
    if (primary_mr != nullptr && map_renderer_instance == primary_mr) {
        return;
    }
    UpdatePinnedStaticHandle(slots_[slot_index].map_renderer_gchandle, map_renderer_instance);
}

void SecondaryCompositorBootstrap::TryCaptureSlotBus(
    std::size_t slot_index, void* compositor_instance) noexcept {
    if (slot_index == 0u || slot_index >= kMaxSlots || compositor_instance == nullptr) {
        return;
    }
    auto& slot = slots_[slot_index];
    if (!slot.spawned) {
        return;
    }
    if (slot.event_bus_gchandle == 0u) {
        void* bus = nullptr;
        bindings_.field_get_value(compositor_instance, bindings_.compositor_bus_field, &bus);
        void* primary_bus = ResolveHandle(primary_bus_gchandle_);
        if (bus != nullptr && (primary_bus == nullptr || bus != primary_bus)) {
            slot.event_bus_gchandle = bindings_.gchandle_new(bus, false);
        }
    }
}

namespace {

constexpr std::uintptr_t kContextSlotMask = 0x0Fu;
constexpr std::uintptr_t kContextEncodedBit = 0x10u;
constexpr unsigned kContextGenerationShift = 5u;

}  // namespace

std::uintptr_t SecondaryCompositorBootstrap::EncodeContextToken(
    std::size_t slot, std::uint64_t generation) noexcept {
    // Low 4 bits store slot (0..kMaxSlots-1), bit 4 tags generation-bearing tokens,
    // and upper bits store the owner generation so retired/reused slots are never restored.
    return (static_cast<std::uintptr_t>(generation) << kContextGenerationShift) |
           kContextEncodedBit |
           (static_cast<std::uintptr_t>(slot) & kContextSlotMask);
}

std::size_t SecondaryCompositorBootstrap::DecodeContextSlot(std::uintptr_t token) noexcept {
    if ((token & kContextEncodedBit) != 0u) {
        return static_cast<std::size_t>(token & kContextSlotMask);
    }
    return static_cast<std::size_t>(token);
}

std::uintptr_t SecondaryCompositorBootstrap::CurrentContextToken() const noexcept {
    const std::size_t slot = active_context_slot_;
    const std::uint64_t gen = (slot > 0u && slot < kMaxSlots && slots_[slot].spawned)
        ? slots_[slot].generation
        : 0u;
    return EncodeContextToken(slot, gen);
}

bool SecondaryCompositorBootstrap::IsContextTokenValid(std::uintptr_t token) const noexcept {
    const std::size_t slot = DecodeContextSlot(token);
    if (slot >= kMaxSlots) {
        return false;
    }
    if (slot == 0u) {
        return true;
    }
    if (!slots_[slot].spawned) {
        return false;
    }
    if ((token & kContextEncodedBit) == 0u) {
        // Untyped raw secondary slot indices lack generation proof and are never trusted.
        return false;
    }
    const std::uint64_t expected_gen = static_cast<std::uint64_t>(token >> kContextGenerationShift);
    return expected_gen != 0u && slots_[slot].generation == expected_gen;
}

std::uintptr_t SecondaryCompositorBootstrap::EnterCompositorContext(void* compositor_instance) noexcept {
    if (!resolved_ || !IsCurrentThreadMain()) {
        return CurrentContextToken();
    }
    return EnterSlotContext(FindSlotByCompositor(compositor_instance));
}

std::uintptr_t SecondaryCompositorBootstrap::EnterBusContext(void* event_bus_instance) noexcept {
    if (!resolved_ || !IsCurrentThreadMain()) {
        return CurrentContextToken();
    }
    return EnterSlotContext(FindSlotByBus(event_bus_instance));
}

std::uintptr_t SecondaryCompositorBootstrap::EnterBusOwnerContext(void* owner, void* bus_field) noexcept {
    if (!resolved_ || !IsCurrentThreadMain() || !owner || !bus_field) {
        return CurrentContextToken();
    }
    void* bus = nullptr;
    bindings_.field_get_value(owner, bus_field, &bus);
    return bus ? EnterBusContext(bus) : CurrentContextToken();
}

void SecondaryCompositorBootstrap::LeaveContext(std::uintptr_t token) noexcept {
    if (!resolved_ || !IsCurrentThreadMain()) {
        return;
    }
    if (!IsContextTokenValid(token)) {
        // Previous owner was destroyed or replaced by a new generation: never stay stuck in
        // the inner slot and never reactivate a reused slot; restore neutral host context.
        ++context_switch_profile_.retired_context_restores;
        if (active_context_slot_ != 0u) {
            SwitchStaticContext(active_context_slot_, 0u);
        }
        return;
    }
    const std::size_t restore_slot = DecodeContextSlot(token);
    if (restore_slot != active_context_slot_) {
        SwitchStaticContext(active_context_slot_, restore_slot);
    }
}

std::uintptr_t SecondaryCompositorBootstrap::EnterSlotContext(std::size_t target_slot) noexcept {
    if (!resolved_ || !IsCurrentThreadMain()) {
        return CurrentContextToken();
    }
    const std::uintptr_t prev_token = CurrentContextToken();
    if (target_slot >= kMaxSlots || (target_slot > 0u && !slots_[target_slot].spawned)) {
        return prev_token;
    }
    if (target_slot != active_context_slot_) {
        EnsurePrimaryStaticsCaptured();
        SwitchStaticContext(active_context_slot_, target_slot);
    }
    return prev_token;
}

}  // namespace single_window::adapters::sessions::dofus
