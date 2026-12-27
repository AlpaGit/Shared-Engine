#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <unordered_map>
#include <vector>

#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/BindingsTable.h"
#include "Runtime/Adapters/Sessions/Dofus/SessionMethodDetour.h"

namespace single_window::adapters::sessions::dofus::secondary_compositor {

inline constexpr std::size_t kLayerCount = 10u;

enum class StateMachineOwnerKind : std::uint8_t {
    None = 0,
    Compositor = 1,
    EventBus = 3,
    ViewHub = 4,
    MapService = 5,
    MapRenderer = 6,
    CameraService = 7,
    PreviewInline = 12,
    MinimapFilter = 16,
};

struct StaticRefDescriptor {
    void* field = nullptr;
    void* type_class = nullptr;
    void** direct_ref_addr = nullptr;
    bool alloc_for_secondary = false;
    bool seed_action_bar_lines = false;
    bool is_readonly_ref_array = false;
    bool array_empty_at_capture = false;
};

struct StaticValDescriptor {
    void* field = nullptr;
    std::uint8_t* direct_val_addr = nullptr;
    std::uint8_t byte_size = 0u;
    std::array<std::uint8_t, 8> default_bytes{};
};

struct StateMachineHookSlot {
    StateMachineOwnerKind owner_kind = StateMachineOwnerKind::None;
    void* owner_class = nullptr;
    void* this_field = nullptr;
    void* context_field = nullptr;
    bool is_valuetype = false;
    bool tracks_map_load_operation = false;
    std::size_t unboxed_this_offset = 0u;
    void* target_fn = nullptr;
    SessionMethodDetour detour{};
};

struct TrackedMapLoadOperation {
    std::uintptr_t weak_closure = 0u;
    std::uint64_t generation = 0u;
};

struct OptionEntry {
    std::uintptr_t address = 0u;
    SecondaryCompositorBindings::OptionField field{};
};

struct TrackedDelegateCallback {
    std::uintptr_t weak_list = 0u;
    std::uintptr_t weak_action = 0u;
    std::size_t owner_slot = 0u;
    std::uint64_t owner_generation = 0u;
};

struct TrackedTweenOwner {
    std::uintptr_t weak_tween = 0u;
    std::size_t owner_slot = 0u;
    std::uint64_t owner_generation = 0u;
};

struct TrackedUniTaskRunner {
    std::uintptr_t weak_runner = 0u;
    std::size_t owner_slot = 0u;
    std::uint64_t owner_generation = 0u;
};

// Strong GCHandle paired with its cached raw managed pointer (IL2CPP Boehm GC is non-moving),
// avoiding per-switch il2cpp_gchandle_get_target FFI calls on unchanged static references.
struct PinnedStaticRef {
    std::uintptr_t gchandle = 0u;
    void* raw_ptr = nullptr;
};

struct ResolvedCallbackOwner {
    std::size_t slot = 0u;
    std::uint64_t generation = 0u;
    bool stale_generation = false;
    bool tracked = false;
};

struct ActionOwner {
    std::uintptr_t manager = 0u;
    bool blocked = false;
    std::uint64_t cursor_updates_skipped = 0u;
    std::uint64_t character_entries = 0u;
};

struct EntityPopulateAttempt {
    void* entity_info = nullptr;
    void* look_source = nullptr;
    bool look_missing = false;
};

struct PendingEntityPopulation {
    std::uintptr_t weak_population = 0u;
    std::uintptr_t weak_entity_info = 0u;
    std::uintptr_t weak_look_source = 0u;
    std::int64_t entity_id = 0;
    std::size_t slot = 0u;
    std::uint64_t generation = 0u;
    std::uint64_t expires_ms = 0u;
};

struct PendingPopulationKey {
    std::size_t slot = 0u;
    std::int64_t entity_id = 0;
    bool operator==(const PendingPopulationKey& other) const noexcept {
        return slot == other.slot && entity_id == other.entity_id;
    }
};

struct PendingPopulationKeyHash {
    std::size_t operator()(const PendingPopulationKey& key) const noexcept {
        const std::uint64_t a = static_cast<std::uint64_t>(key.slot) * 0x9E3779B97F4A7C15ULL;
        const std::uint64_t b = static_cast<std::uint64_t>(key.entity_id) * 0xBF58476D1CE4E5B9ULL;
        return static_cast<std::size_t>(a ^ (b + (a << 6u) + (a >> 2u)));
    }
};

struct SlotState {
    bool spawned = false;
    std::uint64_t generation = 0u;
    bool compositor_running = false;
    bool quit_intercepted = false;
    std::uintptr_t compositor_go_gchandle = 0u;
    std::uintptr_t compositor_gchandle = 0u;
    std::uintptr_t event_bus_gchandle = 0u;
    std::uintptr_t camera_service_gchandle = 0u;
    std::uintptr_t window_title_service_gchandle = 0u;
    std::uintptr_t window_title_str_gchandle = 0u;
    SecondarySlotViewBinding view{};

    // Per-slot isolated static state snapshots (saved/restored across context switches).
    std::uint64_t hud_events = 0;
    std::uint64_t hud_redirects = 0;
    bool binding_initial_world = false;
    std::uintptr_t weak_minimap = 0;
    bool minimap_draw_deferred = false;
    bool minimap_draw_refresh = false;
    struct PendingSkinEntry {
        std::uintptr_t weak_handle = 0u;
        void* raw_key = nullptr;
        std::uint64_t generation = 0u;
        std::uint64_t enqueued_at_ns = 0u;
    };
    std::deque<PendingSkinEntry> pending_skins{};
    std::unordered_map<void*, std::uintptr_t> pending_skin_keys{};
    std::uintptr_t weak_widget_manager = 0;
    std::uintptr_t weak_options_service = 0;
    std::array<std::uintptr_t, 2> weak_option_containers{};
    std::vector<OptionEntry> options{};
    std::array<std::uint8_t, 3> option_loaded_flags{};
    std::uintptr_t ui_tracker_doc_gchandle = 0u;
    std::uintptr_t ui_tracker_root_gchandle = 0u;
    mutable void* cached_ui_doc_raw = nullptr;
    mutable void* cached_ui_root_raw = nullptr;
    mutable void* cached_panel_raw = nullptr;
    std::uintptr_t ui_layers_list_gchandle = 0u;
    std::array<std::uintptr_t, kLayerCount> ui_layer_gchandles{};
    bool layers_cloned = false;
    std::uintptr_t map_renderer_gchandle = 0u;
    std::uintptr_t shader_freq_manager_gchandle = 0u;
    bool static_isolation_prepared = false;
    std::vector<PinnedStaticRef> static_ref_slots{};
    std::vector<std::array<std::uint8_t, 8>> static_val_slots{};
};

}  // namespace single_window::adapters::sessions::dofus::secondary_compositor
