#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace single_window::adapters::sessions::dofus::secondary_compositor {

inline constexpr std::size_t kStateMachineOwnerKindSlots = 17u;
inline constexpr std::size_t kMaxMismatchSites = 16u;

struct UiAttachment {
    unsigned present = 0;
    unsigned attached = 0;
    unsigned foreign = 0;
    unsigned visible = 0;
    std::uint64_t hud_events = 0;
    std::uint64_t hud_redirects = 0;
    unsigned in_bounds = 0;
    bool blocked = false;
    unsigned populated = 0;
    const char* minimap_state = "unknown";
    const char* minimap = "unobserved";
    const char* widgets = "unobserved";
};

struct OptionsStats {
    std::uint64_t neutral_saves_skipped = 0;
    std::uint64_t container_saves_isolated = 0;
    std::uint64_t global_option_syncs = 0;
    std::uint64_t global_option_sync_unchanged = 0;
    std::uint64_t global_option_sync_failures = 0;
    std::uint64_t global_option_sync_divergences = 0;
    std::uint64_t options_tab_restored = 0;
    std::uint64_t shutdown_saves = 0;
    std::uint64_t backups_deferred_while_active = 0;
};

struct FirstMapUpdate {
    bool observed = false;
    bool owner_context = false;
    bool visible = false;
    bool world_before = false;
    bool world_after = false;
    std::uint64_t prior_draws = 0;
    std::uint64_t prior_hud_events = 0;
    std::uint64_t prior_character_entries = 0;
};

struct PopulationSnapshot {
    FirstMapUpdate first_map{};
    std::uint64_t resolved = 0;
    std::uint64_t unresolved = 0;
    std::uint64_t preview_inline_errors = 0;
    std::uint64_t preview_inline_runs = 0;
    std::uint64_t minimap_filter_resumes = 0;
    std::uint64_t minimap_filter_redirects = 0;
    std::uint64_t transition_calls = 0;
    std::uint64_t transition_redirects = 0;
    std::uint64_t transition_roots_verified = 0;
    std::uint64_t minimap_updates = 0;
    std::uint64_t minimap_world_starts = 0;
    std::uint64_t minimap_world_errors = 0;
    std::uint64_t minimap_draws = 0;
    std::uint64_t minimap_draws_before_layout = 0;
    std::uint64_t minimap_empty_draws = 0;
    std::uint64_t minimap_draws_deferred = 0;
    std::uint64_t minimap_draws_replayed = 0;
    std::uint64_t cartography_draws = 0;
    std::uint64_t cartography_redirects = 0;
    std::uint64_t cell_updates = 0;
    std::uint64_t cell_removals = 0;
    std::uint64_t cell_unresolved = 0;
    std::uint64_t looks_recovered = 0;
    std::uint64_t entities_deferred = 0;
    std::uint64_t entities_replayed = 0;
};

struct AssetRetentionStats {
    std::uint64_t cleanups_guarded = 0;
    std::uint64_t live_assets_protected = 0;
    std::uint64_t excess_duplicates_released = 0;
    std::uint64_t deferred_assets_released = 0;
};

struct InteractionSnapshot {
    bool manager_bound = false;
    bool blocker_registered = false;
    std::uint64_t cursor_updates_skipped = 0;
    std::uint64_t character_entries = 0;
};

struct ContextSwitchProfileStats {
    std::uint64_t dedicated_statics_wall_ns = 0;
    std::uint64_t static_isolation_wall_ns = 0;
    std::uint64_t set_active_scene_wall_ns = 0;
    std::uint64_t active_scene_syncs = 0;
    std::uint64_t unitask_resolve_wall_ns = 0;
    std::uint64_t unitask_track_wall_ns = 0;
    std::uint64_t unitask_untrack_wall_ns = 0;
    std::uint64_t unitask_max_tracked = 0;
    std::uint64_t unitask_prunes = 0;
    std::uint64_t delegate_track_wall_ns = 0;
    std::uint64_t delegate_resolve_wall_ns = 0;
    std::uint64_t delegate_max_tracked = 0;
    std::uint64_t delegate_prunes = 0;
    std::uint64_t tween_max_tracked = 0;
    std::uint64_t tween_prunes = 0;
    std::uint64_t panel_cache_hits = 0;
    std::uint64_t panel_cache_misses = 0;
    std::uint64_t ui_root_cache_hits = 0;
    std::uint64_t ui_root_cache_misses = 0;
    std::uint64_t factory_root_scans_skipped = 0;
    std::uint64_t entity_layer_scans_skipped = 0;
    std::uint64_t character_entry_wall_ns = 0;
    std::uint64_t cartography_draw_wall_ns = 0;
    std::uint64_t skin_apply_wall_ns = 0;
    std::uint64_t skins_deferred = 0;
    std::uint64_t skins_drained = 0;
    std::uint64_t skins_coalesced = 0;
    std::uint64_t skins_flushed = 0;
    std::uint64_t max_deferred_skin_wait_ns = 0;
    std::uint64_t overdue_skins_forced = 0;
    std::uint64_t lru_o1_hits = 0;
    std::uint64_t lru_o1_misses = 0;
    std::uint64_t retired_context_restores = 0;
};

struct RenderArbiterStats {
    std::uint64_t map_pass_changes = 0;
    std::uint64_t map_pass_lookups = 0;
    std::uint64_t map_pass_unavailable = 0;
    std::uint64_t world_passes_suppressed = 0;
    std::uint64_t world_passes_replayed = 0;
    std::uint64_t pipeline_reinit_suppressed = 0;
    std::uint64_t post_process_volumes_synced = 0;
    std::uint64_t map_environment_observed = 0;
    std::uint64_t map_environment_suppressed = 0;
    std::uint64_t map_environment_restored = 0;
    std::uint64_t map_environment_replayed = 0;
    std::uint64_t map_environment_shared_skips = 0;
    std::uint64_t map_environment_properties_replayed = 0;
    std::uint64_t map_environment_failed = 0;
    std::uint64_t map_sync_time_observed = 0;
    std::uint64_t map_sync_time_suppressed = 0;
    std::uint64_t map_sync_time_replayed = 0;
    std::uint64_t map_sync_time_neutral = 0;
    std::uint64_t target_frame_rate_suppressed = 0;
    std::uint64_t target_frame_rate_restored = 0;
    std::uint64_t visible_slot_sync_errors = 0;
    std::uint32_t last_visible_slot_error_mask = 0;
};

struct MismatchSiteStat {
    const char* class_name = nullptr;
    std::uint64_t count = 0;
};

struct AsyncCallbackStats {
    std::uint64_t split_invokes = 0;
    std::uint64_t stale_callbacks = 0;
    std::uint64_t completion_drain_failures = 0;
    std::uint64_t reentrant_drain_limit_exceeded = 0;
    std::uint64_t tween_callbacks_routed = 0;
    std::uint64_t tween_stale_callbacks = 0;
    std::uint64_t unitask_runs_routed = 0;
    std::uint64_t unitask_stale_runs = 0;
    std::uint64_t unitask_stale_cleaned = 0;
    std::uint64_t sm_context_mismatches = 0;
    std::array<std::uint64_t, kStateMachineOwnerKindSlots> sm_mismatch_by_kind{};
    std::array<MismatchSiteStat, kMaxMismatchSites> sm_mismatch_sites{};
    std::size_t sm_mismatch_site_count = 0u;
};

struct InputRoutingStats {
    std::uint64_t listeners_routed = 0;
    std::uint64_t listeners_context_switches = 0;
    std::uint64_t listeners_unmatched = 0;
    std::uint64_t asset_shared_conflicts = 0;
};

struct ReloginStats {
    std::uint64_t wait_starts = 0;
    std::uint64_t grace_clamps = 0;
    std::uint64_t timeouts = 0;
    std::uint64_t auth_promoted = 0;
    std::uint64_t empty_auth_outside_wait = 0;
    std::uint64_t console_resets_skipped = 0;
};

}  // namespace single_window::adapters::sessions::dofus::secondary_compositor
