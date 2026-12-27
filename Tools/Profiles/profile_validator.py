"""Strict validator for Single Window versioned compatibility profiles and symbol catalogs.

Uses only the Python standard library. Rejects duplicate JSON keys, malformed schemas,
tampered symbol catalogs, ambiguous multi-profile matches, and missing mandatory
capabilities without fallback or automatic merging.
"""

from __future__ import annotations

from dataclasses import dataclass
import hashlib
import json
import math
import os
from pathlib import Path
import re
import stat
import struct
from typing import Any, Dict, List, Sequence, Set, Tuple

SUPPORTED_SCHEMA_VERSION = 1
MAX_PROFILE_FILE_BYTES = 4 * 1024 * 1024
MAX_RELEASE_FILE_BYTES = 256 * 1024
MAX_JSON_DEPTH = 32

VERSION_RE = re.compile(r"^[0-9]+\.[0-9]+\.[0-9]+(?:\.[0-9]+)?$")
ENGINE_VERSION_RE = re.compile(r"^[0-9]+\.[0-9]+\.[0-9]+[A-Za-z0-9._-]*$")
SHA256_RE = re.compile(r"^[a-f0-9]{64}$")
SAFE_JSON_FILENAME_RE = re.compile(r"^[A-Za-z0-9._-]+\.json$")

MANDATORY_CAPABILITIES = (
    "MainThreadIdentity",
    "StableFrameBoundary",
    "HostShutdownHook",
    "SessionFactory",
    "SessionTeardown",
    "ExclusiveOwnerBinding",
)

ALLOWED_MANDATORY_CAPABILITIES = MANDATORY_CAPABILITIES + (
    "SessionObservation",
    "SecondaryCompositorIsolation",
)

OPTIONAL_COUNTER_CAPABILITIES = (
    "ProfilerRecorderCounters",
    "PresentMonDisplay",
    "GpuMemoryCounters",
    "ProcessMemoryCounters",
)

# Canonical mapping matching Runtime/Adapters/Compatibility/Dofus/SemanticSymbolKey.h.
SEMANTIC_SYMBOL_SPECS: Dict[str, Tuple[str, str, bool]] = {
    "lifecycle.compositor.type": ("type", "StableFrameBoundary", False),
    "lifecycle.compositor.base_type": ("type", "StableFrameBoundary", False),
    "lifecycle.compositor.update_method": ("method", "StableFrameBoundary", False),
    "lifecycle.compositor.quit_method": ("method", "HostShutdownHook", False),
    "lifecycle.time.frame_count_method": ("method", "StableFrameBoundary", False),
    "lifecycle.application.quitting_add_method": ("method", "HostShutdownHook", False),
    "lifecycle.application.quitting_remove_method": ("method", "HostShutdownHook", False),
    "lifecycle.sync_context.type": ("type", "MainThreadIdentity", False),
    "lifecycle.sync_context.get_current_method": ("method", "MainThreadIdentity", False),
    "lifecycle.unity_sync_context.type": ("type", "MainThreadIdentity", False),
    "lifecycle.unity_sync_context.main_thread_id_method": ("method", "MainThreadIdentity", False),
    "lifecycle.thread.type": ("type", "MainThreadIdentity", False),
    "lifecycle.thread.get_current_method": ("method", "MainThreadIdentity", False),
    "lifecycle.thread.managed_id_method": ("method", "MainThreadIdentity", False),
    "session.compositor.bus_field": ("field", "ExclusiveOwnerBinding", False),
    "session.compositor.registry_field": ("field", "ExclusiveOwnerBinding", False),
    "session.compositor.running_field": ("field", "SessionFactory", False),
    "session.transport.type": ("type", "SessionFactory", False),
    "session.transport.bus_field": ("field", "SessionFactory", False),
    "session.transport.channel_field": ("field", "SessionFactory", False),
    "session.transport.is_connected_method": ("method", "SessionFactory", False),
    "session.transport.disconnect_method": ("method", "SessionTeardown", False),
    "session.channel.type": ("type", "SessionFactory", False),
    "session.event_bus.type": ("type", "SessionFactory", False),
    "session.connection.type": ("type", "SessionFactory", False),
    "session.connection.bus_field": ("field", "ExclusiveOwnerBinding", False),
    "session.connection.network_manager_field": ("field", "SessionFactory", False),
    "session.network_manager.type": ("type", "SessionFactory", False),
    "session.network_manager.game_transport_field": ("field", "SessionFactory", False),
    "session.object.type": ("type", "SessionFactory", False),
    "session.dictionary.type": ("type", "SessionFactory", False),
    "session.dictionary.get_values_method": ("method", "SessionFactory", False),
    "session.collection.type": ("type", "SessionFactory", False),
    "session.collection.get_count_method": ("method", "SessionFactory", False),
    "session.collection.copy_to_method": ("method", "SessionFactory", False),
    "session.options.type": ("type", "ExclusiveOwnerBinding", False),
    "session.options.bus_field": ("field", "SessionFactory", False),
    "session.options.game_field": ("field", "SessionFactory", False),
    "session.options.presets_field": ("field", "SessionFactory", False),
    "session.options.save_all_method": ("method", "SessionTeardown", False),
    "session.options.container_save_method": ("method", "SecondaryCompositorIsolation", False),
    "diagnostics.profiler_recorder.create_method": ("method", "ProfilerRecorderCounters", True),
    "diagnostics.profiler_recorder.control_method": ("method", "ProfilerRecorderCounters", True),
    "diagnostics.profiler_recorder.dispose_method": ("method", "ProfilerRecorderCounters", True),
    "lifecycle.compositor.awake_method": ("method", "SecondaryCompositorIsolation", False),
    "session.launcher_service.type": ("type", "SecondaryCompositorIsolation", False),
    "session.launcher_service.bus_field": ("field", "SecondaryCompositorIsolation", False),
    "session.event_bus.network_dispatch_method": ("method", "SecondaryCompositorIsolation", False),
    "session.event_bus.process_queue_method": ("method", "SecondaryCompositorIsolation", False),
    "session.event_bus.process_queue_alt1_method": ("method", "SecondaryCompositorIsolation", False),
    "session.event_bus.process_queue_alt2_method": ("method", "SecondaryCompositorIsolation", False),
    "session.event_bus.process_queue_alt3_method": ("method", "SecondaryCompositorIsolation", False),
    "session.ui_layers.type": ("type", "SecondaryCompositorIsolation", False),
    "session.ui_layers.list_field": ("field", "SecondaryCompositorIsolation", False),
    "session.ui_layers.layer_0_field": ("field", "SecondaryCompositorIsolation", False),
    "session.ui_layers.layer_1_field": ("field", "SecondaryCompositorIsolation", False),
    "session.ui_layers.layer_2_field": ("field", "SecondaryCompositorIsolation", False),
    "session.ui_layers.layer_3_field": ("field", "SecondaryCompositorIsolation", False),
    "session.ui_layers.layer_4_field": ("field", "SecondaryCompositorIsolation", False),
    "session.ui_layers.layer_5_field": ("field", "SecondaryCompositorIsolation", False),
    "session.ui_layers.layer_6_field": ("field", "SecondaryCompositorIsolation", False),
    "session.ui_layers.layer_7_field": ("field", "SecondaryCompositorIsolation", False),
    "session.ui_layers.layer_8_field": ("field", "SecondaryCompositorIsolation", False),
    "session.ui_layers.layer_9_field": ("field", "SecondaryCompositorIsolation", False),
    "session.ui_layer.type": ("type", "SecondaryCompositorIsolation", False),
    "session.ui_layer.order_field": ("field", "SecondaryCompositorIsolation", False),
    "session.ui_layer.name_field": ("field", "SecondaryCompositorIsolation", False),
    "session.ui_tracker.type": ("type", "SecondaryCompositorIsolation", False),
    "session.ui_tracker.document_field": ("field", "SecondaryCompositorIsolation", False),
    "session.ui_tracker.root_field": ("field", "SecondaryCompositorIsolation", False),
    "session.ui_layers.bus_field": ("field", "SecondaryCompositorIsolation", False),
    "session.ui_layers.add_view_method": ("method", "SecondaryCompositorIsolation", False),
    "session.ui_layers.init_layers_method": ("method", "SecondaryCompositorIsolation", False),
    "session.ui_layers.hud_visibility_method": ("method", "SecondaryCompositorIsolation", False),
    "session.ui_layers.clear_layers_method": ("method", "SecondaryCompositorIsolation", False),
    "session.view_hub.base_type": ("type", "SecondaryCompositorIsolation", False),
    "session.view_hub.bus_field": ("field", "SecondaryCompositorIsolation", False),
    "session.view_hub.default_layer_method": ("method", "SecondaryCompositorIsolation", False),
    "session.view_loader.closure_type": ("type", "SecondaryCompositorIsolation", False),
    "session.view_loader.hub_field": ("field", "SecondaryCompositorIsolation", False),
    "session.view_loader.layer_field": ("field", "SecondaryCompositorIsolation", False),
    "session.map_service.type": ("type", "SecondaryCompositorIsolation", False),
    "session.map_service.bus_field": ("field", "SecondaryCompositorIsolation", False),
    "session.map_service.renderer_field": ("field", "SecondaryCompositorIsolation", False),
    "session.map_renderer.type": ("type", "SecondaryCompositorIsolation", False),
    "session.ui_tracker.active_element_field": ("field", "SecondaryCompositorIsolation", False),
    "session.actor_converter.registry_type": ("type", "SecondaryCompositorIsolation", False),
    "session.actor_converter.registry_field": ("field", "SecondaryCompositorIsolation", False),
    "session.action_bar.lines_field": ("field", "SecondaryCompositorIsolation", False),
    "session.stat_boost.type": ("type", "SecondaryCompositorIsolation", False),
    "session.stat_boost.minimized_type": ("type", "SecondaryCompositorIsolation", False),
    "session.stat_boost.service_field": ("field", "SecondaryCompositorIsolation", False),
    "session.collection.pool_type": ("type", "SecondaryCompositorIsolation", False),
    "session.trade_hub.type": ("type", "SecondaryCompositorIsolation", False),
    "session.trade_hub.auction_items_type": ("type", "SecondaryCompositorIsolation", False),
    "session.camera_service.type": ("type", "SecondaryCompositorIsolation", False),
    "session.camera_service.camera_field": ("field", "SecondaryCompositorIsolation", False),
    "session.map_service.tiles_parent_field": ("field", "SecondaryCompositorIsolation", False),
    "session.map_renderer.load_camera_method": ("method", "SecondaryCompositorIsolation", False),
    "session.map_renderer.apply_environment_method": ("method", "SecondaryCompositorIsolation", False),
    "session.map_renderer.root_object_field": ("field", "SecondaryCompositorIsolation", False),
    "session.entity_manager.type": ("type", "SecondaryCompositorIsolation", False),
    "session.entity_manager.bus_field": ("field", "SecondaryCompositorIsolation", False),
    "session.entity_manager.init_method": ("method", "SecondaryCompositorIsolation", False),
    "session.entity_population.type": ("type", "SecondaryCompositorIsolation", False),
    "session.entity_population.registry_field": ("field", "SecondaryCompositorIsolation", False),
    "session.entity_population.populate_method": ("method", "SecondaryCompositorIsolation", False),
    "session.entity_render.type": ("type", "SecondaryCompositorIsolation", False),
    "session.entity_render.bus_field": ("field", "SecondaryCompositorIsolation", False),
    "session.entity_render.build_entity_method": ("method", "SecondaryCompositorIsolation", False),
    "session.entity_render.build_look_method": ("method", "SecondaryCompositorIsolation", False),
    "session.entity_factory.type": ("type", "SecondaryCompositorIsolation", False),
    "session.entity_factory.recycle_method": ("method", "SecondaryCompositorIsolation", False),
    "session.entity_factory.root_a_field": ("field", "SecondaryCompositorIsolation", False),
    "session.entity_factory.root_b_field": ("field", "SecondaryCompositorIsolation", False),
    "session.entity_factory.pool_parent_field": ("field", "SecondaryCompositorIsolation", False),
    "session.entity_visibility.type": ("type", "SecondaryCompositorIsolation", False),
    "session.entity_visibility.check_method": ("method", "SecondaryCompositorIsolation", False),
    "session.entity_move.type": ("type", "SecondaryCompositorIsolation", False),
    "session.entity_move.move_method": ("method", "SecondaryCompositorIsolation", False),
    "session.animated_entity.object_field": ("field", "SecondaryCompositorIsolation", False),
    "session.actor_converter.service_type": ("type", "SecondaryCompositorIsolation", False),
    "session.actor_converter.service_registry_field": ("field", "SecondaryCompositorIsolation", False),
    "session.actor_converter.init_method": ("method", "SecondaryCompositorIsolation", False),
    "session.actor_converter.create_typed_method": ("method", "SecondaryCompositorIsolation", False),
    "session.actor_converter.convert_method": ("method", "SecondaryCompositorIsolation", False),
    "session.actor_converter.register_registry_method": ("method", "SecondaryCompositorIsolation", False),
    "session.window_title.type": ("type", "SecondaryCompositorIsolation", False),
    "session.window_title.bus_field": ("field", "SecondaryCompositorIsolation", False),
    "session.window_title.apply_method": ("method", "SecondaryCompositorIsolation", False),
    "session.window_focus.bring_to_front_method": ("method", "SecondaryCompositorIsolation", False),
    "session.world_provider.type": ("type", "SecondaryCompositorIsolation", False),
    "session.input.type": ("type", "SecondaryCompositorIsolation", False),
    "session.world_provider.bus_field": ("field", "SecondaryCompositorIsolation", False),
    "session.input.bus_field": ("field", "SecondaryCompositorIsolation", False),
    "session.input.manager_field": ("field", "SecondaryCompositorIsolation", False),
    "session.selection.renderer_field": ("field", "SecondaryCompositorIsolation", False),
    "session.cells.bus_field": ("field", "SecondaryCompositorIsolation", False),
    "session.map_service.cells_field": ("field", "SecondaryCompositorIsolation", False),
    "session.preview_engine.type": ("type", "SecondaryCompositorIsolation", False),
    "session.cartography_view.bus_field": ("field", "SecondaryCompositorIsolation", False),
    "session.cartography_view.textures_field": ("field", "SecondaryCompositorIsolation", False),
    "session.cartography_view.draw_method": ("method", "SecondaryCompositorIsolation", False),
    "session.minimap.world_type": ("type", "SecondaryCompositorIsolation", False),
    "session.map_transition.prepare_method": ("method", "SecondaryCompositorIsolation", False),
    "session.map_transition.start_method": ("method", "SecondaryCompositorIsolation", False),
    "session.map_transition.completion_method": ("method", "SecondaryCompositorIsolation", False),
    "session.minimap.update_method": ("method", "SecondaryCompositorIsolation", False),
    "session.cartography_view.display_method": ("method", "SecondaryCompositorIsolation", False),
    "session.map_transition.camera_field": ("field", "SecondaryCompositorIsolation", False),
    "session.map_transition.view_field": ("field", "SecondaryCompositorIsolation", False),
    "session.minimap.active_field": ("field", "SecondaryCompositorIsolation", False),
    "session.map_transition.features_field": ("field", "SecondaryCompositorIsolation", False),
    "session.map_transition.feature_key_field": ("field", "SecondaryCompositorIsolation", False),
    "rendering.features.set_world_passes_method": ("method", "SecondaryCompositorIsolation", False),
    "rendering.pipeline.reinit_method": ("method", "SecondaryCompositorIsolation", False),
    "rendering.post_process.service_type": ("type", "SecondaryCompositorIsolation", False),
    "rendering.post_process.volume_field": ("field", "SecondaryCompositorIsolation", False),
    "rendering.post_process.update_method": ("method", "SecondaryCompositorIsolation", False),
    "session.relogin.auth_screen_event_type": ("type", "SecondaryCompositorIsolation", False),
    "session.console_service.type": ("type", "SecondaryCompositorIsolation", False),
    "session.audio_master.type": ("type", "SecondaryCompositorIsolation", False),
    "session.audio_master.start_method": ("method", "SecondaryCompositorIsolation", False),
    "session.audio_master.is_master_field": ("field", "SecondaryCompositorIsolation", False),
    "session.input.manager.type": ("type", "SecondaryCompositorIsolation", False),
    "session.input.manager.player_input_field": ("field", "SecondaryCompositorIsolation", False),
    "session.input.manager.block_method": ("method", "SecondaryCompositorIsolation", False),
    "session.input.manager.unblock_method": ("method", "SecondaryCompositorIsolation", False),
    "session.input.action_state.type": ("type", "SecondaryCompositorIsolation", False),
    "session.input.action_state.dispatch_method": ("method", "SecondaryCompositorIsolation", False),
    "session.input.action_map.type": ("type", "SecondaryCompositorIsolation", False),
    "session.input.action_map.asset_field": ("field", "SecondaryCompositorIsolation", False),
    "session.input.player.type": ("type", "SecondaryCompositorIsolation", False),
    "session.input.player.actions_field": ("field", "SecondaryCompositorIsolation", False),
    "session.map_controller.type": ("type", "SecondaryCompositorIsolation", False),
    "session.map_controller.update_method": ("method", "SecondaryCompositorIsolation", False),
    "session.floor_element.type": ("type", "SecondaryCompositorIsolation", False),
    "session.floor_element.enable_method": ("method", "SecondaryCompositorIsolation", False),
    "session.vfx_sound.type": ("type", "SecondaryCompositorIsolation", False),
    "session.vfx_sound.update_method": ("method", "SecondaryCompositorIsolation", False),
    "session.fight_input.type": ("type", "SecondaryCompositorIsolation", False),
    "session.fight_input.update_method": ("method", "SecondaryCompositorIsolation", False),
    "session.localization.type": ("type", "SecondaryCompositorIsolation", False),
    "session.localization.initialize_method": ("method", "SecondaryCompositorIsolation", False),
    "session.data_center.type": ("type", "SecondaryCompositorIsolation", False),
    "session.data_center.load_method": ("method", "SecondaryCompositorIsolation", False),
    "session.data_center.phase_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.event_reference.type": ("type", "SecondaryCompositorIsolation", False),
    "audio.music_flags.type": ("type", "SecondaryCompositorIsolation", False),
    "audio.music_flags.automatic_field": ("field", "SecondaryCompositorIsolation", False),
    "audio.listener.type": ("type", "SecondaryCompositorIsolation", False),
    "audio.manager.type": ("type", "SecondaryCompositorIsolation", False),
    "audio.manager.tracks_field": ("field", "SecondaryCompositorIsolation", False),
    "audio.manager.mute_state_field": ("field", "SecondaryCompositorIsolation", False),
    "audio.manager.get_status_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.initialize_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.release_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.mute_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.set_volume_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.request_music_instance_start_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.release_music_instance_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.release_all_musics_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.update_music_track_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.try_create_music_instance_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.pause_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.try_get_mute_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.try_get_volume_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.get_output_device_count_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.get_selected_output_device_index_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.release_event_instance_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.update_listener_position_provider_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.get_current_listener_position_provider_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.get_listener_position_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.try_create_event_instance_method": ("method", "SecondaryCompositorIsolation", False),
    "audio.manager.create_music_internal_method": ("method", "SecondaryCompositorIsolation", False),
    "session.animated_entity.sound_state_machine_type": ("type", "SecondaryCompositorIsolation", False),
    "session.minimap.tiles_field": ("field", "SecondaryCompositorIsolation", False),
    "session.minimap.in_fight_field": ("field", "SecondaryCompositorIsolation", False),
    "session.minimap.fight_service_field": ("field", "SecondaryCompositorIsolation", False),
    "session.minimap.loaded_field": ("field", "SecondaryCompositorIsolation", False),
    "session.minimap.viewport_field": ("field", "SecondaryCompositorIsolation", False),
    "session.minimap.window_type": ("type", "SecondaryCompositorIsolation", False),
    "session.minimap.view_type": ("type", "SecondaryCompositorIsolation", False),
    "session.input.assign_method": ("method", "SecondaryCompositorIsolation", False),
    "session.cursor.type": ("type", "SecondaryCompositorIsolation", False),
    "session.cursor.bus_field": ("field", "SecondaryCompositorIsolation", False),
    "session.cursor.update_method": ("method", "SecondaryCompositorIsolation", False),
    "session.animated_entity.apply_skins_method": ("method", "SecondaryCompositorIsolation", False),
    "session.animated_entity.apply_skin_list_sm_type": ("type", "SecondaryCompositorIsolation", False),
    "session.animator2d.add_skin_method": ("method", "SecondaryCompositorIsolation", False),
    "session.animator2d.renderer_interface_type": ("type", "SecondaryCompositorIsolation", False),
    "session.animator2d.customisable_renderer_type": ("type", "SecondaryCompositorIsolation", False),
    "session.animated_asset_cache.type": ("type", "SecondaryCompositorIsolation", False),
    "session.animated_asset_cache.clean_definitions_method": ("method", "SecondaryCompositorIsolation", False),
    "session.animated_asset_cache.clean_skins_method": ("method", "SecondaryCompositorIsolation", False),
    "session.entity_look_service.type": ("type", "SecondaryCompositorIsolation", False),
    "session.entity_look_service.resolve_look_method": ("method", "SecondaryCompositorIsolation", False),
    "session.entity_look_service.cached_look_method": ("method", "SecondaryCompositorIsolation", False),
    "session.entity_look.copy_method": ("method", "SecondaryCompositorIsolation", False),
    "session.entity_info.id_method": ("method", "SecondaryCompositorIsolation", False),
    "ui.dofus_label.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.magnetic_window.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.resizable_window.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.dofus_tab.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.dofus_tab_group.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.header_widget.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.element_dragger.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.window_figma.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.dofus_button.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.dofus_toggle.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.shortcut_input.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.entity_portrait.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.animated_displayer.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.entity_look.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.dofus_icon.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.dofus_switch.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.contextual_menu_header.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.divider.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.list_element_basic.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.list_element_radio.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.list_element_checkbox.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.figma_icons.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.tooltip_manipulator.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.addressable_entry.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.addressable_entry_type.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.character_wrapper.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.character_header.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.equipment_component.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.breed_enum.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.breed_data.type": ("type", "SecondaryCompositorIsolation", False),
    "ui.equipment_component.played_character_service_field": ("field", "SecondaryCompositorIsolation", False),
    "ui.character_header.player_service_field": ("field", "SecondaryCompositorIsolation", False),
    "ui.header_widget.right_button_field": ("field", "SecondaryCompositorIsolation", False),
}

# UI selectors name nodes in a document. They are never metadata declarations.
UI_ELEMENTS = (
    "ui.element.party_toggle",
    "ui.element.chat_toggle",
    "ui.element.experience_toggle",
    "ui.element.character_preview",
    "ui.element.character_pedestal",
    "ui.element.character_header",
    "ui.element.character_name",
    "ui.element.widget_menu",
    "ui.element.maximize_button",
    "ui.element.bug_button",
    "ui.element.subscription_button",
    "ui.element.menu_button",
    "ui.element.options_button",
    "ui.element.pause_menu",
    "ui.element.pre_game_menu",
    "ui.element.main_menu",
    "ui.element.modal_cover",
)
UI_METHOD_ARITIES = {
    "ui.animated_displayer.release_method": 0,
    "ui.animated_displayer.set_auto_method": 1,
    "ui.animated_displayer.set_forced_rules_method": 2,
    "ui.animated_displayer.set_pause_method": 1,
    "ui.animated_displayer.setup_method": 6,
    "ui.breed_data.get_from_skin_method": 1,
    "ui.contextual_menu_header.set_text_method": 1,
    "ui.divider.set_style_method": 1,
    "ui.dofus_button.get_main_style_method": 0,
    "ui.dofus_button.get_size_method": 0,
    "ui.dofus_button.set_icon_method": 1,
    "ui.dofus_button.set_icon_pos_method": 1,
    "ui.dofus_button.set_icon_type_method": 1,
    "ui.dofus_button.set_main_style_method": 1,
    "ui.dofus_button.set_size_method": 1,
    "ui.dofus_button.set_status_method": 1,
    "ui.dofus_button.set_text_method": 1,
    "ui.dofus_icon.set_color_method": 1,
    "ui.dofus_icon.set_icon_method": 1,
    "ui.dofus_label.set_text_method": 1,
    "ui.dofus_switch.set_size_method": 1,
    "ui.dofus_switch.set_value_no_notify_method": 1,
    "ui.dofus_tab.get_text_container_method": 0,
    "ui.dofus_tab.set_is_on_method": 1,
    "ui.dofus_tab.set_size_method": 1,
    "ui.dofus_tab.set_text_method": 1,
    "ui.dofus_tab.set_value_no_notify_method": 1,
    "ui.dofus_toggle.get_main_color_method": 0,
    "ui.dofus_toggle.get_main_style_method": 0,
    "ui.dofus_toggle.get_toggle_size_method": 0,
    "ui.dofus_toggle.set_icon_sel_val_method": 1,
    "ui.dofus_toggle.set_icon_type_method": 1,
    "ui.dofus_toggle.set_icon_val_method": 1,
    "ui.dofus_toggle.set_main_color_method": 1,
    "ui.dofus_toggle.set_main_style_method": 1,
    "ui.dofus_toggle.set_toggle_size_method": 1,
    "ui.dofus_toggle.set_value_no_notify_method": 1,
    "ui.element_dragger.init_method": 2,
    "ui.entity_portrait.release_method": 0,
    "ui.entity_portrait.set_look_method": 5,
    "ui.header_widget.set_icon_title_method": 1,
    "ui.header_widget.set_show_right_btn_method": 1,
    "ui.list_element_basic.set_icon_l_method": 1,
    "ui.list_element_checkbox.set_is_on_method": 1,
    "ui.list_element_radio.set_is_on_method": 1,
    "ui.magnetic_window.init_method": 1,
    "ui.magnetic_window.set_allow_snap_preview_method": 1,
    "ui.magnetic_window.set_has_background_method": 1,
    "ui.magnetic_window.set_has_shadow_method": 1,
    "ui.magnetic_window.set_is_magnetic_method": 1,
    "ui.magnetic_window.set_is_magnetic_for_others_method": 1,
    "ui.resizable_window.get_header_widget_method": 0,
    "ui.resizable_window.set_corner_resizable_method": 1,
    "ui.resizable_window.set_has_header_method": 1,
    "ui.resizable_window.set_header_show_close_method": 1,
    "ui.resizable_window.set_header_title_method": 1,
    "ui.resizable_window.set_horiz_resizable_method": 1,
    "ui.resizable_window.set_is_ui_locked_method": 1,
    "ui.resizable_window.set_vert_resizable_method": 1,
    "ui.window_figma.get_close_button_method": 0,
    "ui.window_figma.set_has_shadow_method": 1,
    "ui.window_figma.set_is_movable_method": 1,
    "ui.window_figma.set_show_close_method": 1,
    "ui.window_figma.set_title_method": 1,
}
SEMANTIC_SYMBOL_SPECS.update({key: ("element", "SecondaryCompositorIsolation", False) for key in UI_ELEMENTS})
SEMANTIC_SYMBOL_SPECS.update({key: ("method", "SecondaryCompositorIsolation", False) for key in UI_METHOD_ARITIES})

PROFILE_REQUIRED_KEYS = {
    "schema_version",
    "client_version",
    "engine_version",
    "assembly_sha256",
    "metadata_sha256",
    "provenance",
    "catalog_revision",
    "symbols_file",
    "symbols_sha256",
    "capabilities",
    "verification",
}
PROFILE_ALLOWED_KEYS = PROFILE_REQUIRED_KEYS | {"unity_player_sha256"}

SYMBOLS_REQUIRED_KEYS = {
    "schema_version",
    "client_version",
    "provenance",
    "catalog_revision",
    "metadata_sha256",
    "symbols",
}
SYMBOLS_ALLOWED_KEYS = SYMBOLS_REQUIRED_KEYS | {"static_isolation", "shared_options"}

SYMBOL_ENTRY_ALLOWED_KEYS = {"target", "kind", "namespace", "owner_type"}
STATIC_ISOLATION_REQUIRED_KEYS = {"namespace", "name", "mode"}
STATIC_ISOLATION_ALLOWED_KEYS = STATIC_ISOLATION_REQUIRED_KEYS | {"exclude_fields"}
STATIC_ISOLATION_MODES = {"mutable", "mutable_and_readonly_collections"}
SHARED_OPTIONS_REQUIRED_KEYS = {
    "container_namespace",
    "container_type",
    "container_base_namespace",
    "container_base_type",
    "slider_value_namespace",
    "slider_value_type",
    "slider_mute_field",
    "slider_value_field",
    "option_base_namespace",
    "option_base_type",
    "option_value_field",
    "option_scope_field",
    "option_is_loaded_method",
    "option_set_method",
    "service_load_all_method",
    "service_account_loaded_method",
    "service_character_entry_method",
    "service_game_stopped_method",
    "service_subscribe_after_load_method",
    "entries",
}
SHARED_OPTION_KINDS = {"boolean", "integer", "slider"}


class ProfileValidationError(ValueError):
    """Structured validation error carrying a stable machine-readable reason code."""

    def __init__(self, code: str, message: str) -> None:
        super().__init__(f"[{code}] {message}")
        self.code = code
        self.message = message


@dataclass(frozen=True)
class ObservedClient:
    client_version: str
    engine_version: str
    assembly_sha256: str
    metadata_sha256: str
    unity_player_sha256: str = ""
    provenance: str = ""
    catalog_revision: str = ""


@dataclass(frozen=True)
class ValidatedProfileBundle:
    profile_path: Path
    symbols_path: Path
    profile_sha256: str
    profile: Dict[str, Any]
    symbols: Dict[str, Any]
    effective_mandatory: Tuple[str, ...]
    effective_optional: Tuple[str, ...]
    unavailable_optional: Tuple[str, ...]
    runtime_playability_verified: bool = False


def compute_bytes_sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def compute_file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def check_local_entry(path: Path, *, directory: bool = False) -> bool:
    """Return False for a missing entry. Refuse redirects, shared files and special devices."""
    try:
        info = path.lstat()
    except FileNotFoundError:
        return False
    attributes = getattr(info, "st_file_attributes", 0)
    if stat.S_ISLNK(info.st_mode) or attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT:
        raise ProfileValidationError("UNSAFE_PATH", f"Redirected entry: {path.name}")
    if directory:
        valid = stat.S_ISDIR(info.st_mode)
    else:
        valid = stat.S_ISREG(info.st_mode) and info.st_nlink == 1
    if not valid:
        raise ProfileValidationError("UNSAFE_PATH", f"Unexpected file type or link count: {path.name}")
    return True


def read_bounded_json_bytes(path: Path, limit: int = MAX_PROFILE_FILE_BYTES) -> bytes:
    with path.open("rb") as stream:
        raw = stream.read(limit + 1)
    if len(raw) > limit:
        raise ProfileValidationError("JSON_TOO_LARGE", f"{path.name} exceeds {limit} bytes.")
    return raw


def parse_json_strict(raw_text: str | bytes, source_label: str) -> Any:
    """Apply the same nesting budget to every document, independent of Python's recursion limit."""

    def reject_duplicate_keys(pairs: List[Tuple[str, Any]]) -> Dict[str, Any]:
        obj: Dict[str, Any] = {}
        for key, value in pairs:
            if key in obj:
                raise ProfileValidationError(
                    "DUPLICATE_JSON_KEY",
                    f"{source_label}: duplicate JSON key.",
                )
            obj[key] = value
        return obj

    def reject_constant(_: str) -> None:
        raise ValueError("Non-finite number")

    def finite_float(token: str) -> float:
        value = float(token)
        if not math.isfinite(value):
            raise ValueError("Floating point value out of range")
        return value

    try:
        if isinstance(raw_text, bytes):
            raw_text = raw_text.decode("utf-8")
        # Skip escaped characters before counting delimiters outside strings.
        depth = 0
        quoted = False
        for token in re.finditer(r'\\.|"|[{}\[\]]', raw_text):
            char = token[0]
            if char == '"':
                quoted = not quoted
            elif not quoted and char in ("{", "["):
                depth += 1
                if depth > MAX_JSON_DEPTH:
                    raise ValueError("JSON nesting limit exceeded")
            elif not quoted and char in ("}", "]"):
                depth -= 1
        return json.loads(raw_text, object_pairs_hook=reject_duplicate_keys,
                          parse_constant=reject_constant, parse_float=finite_float)
    except ProfileValidationError:
        raise
    except (ValueError, RecursionError) as exc:
        raise ProfileValidationError("INVALID_JSON", f"{source_label}: invalid UTF-8 or JSON.") from exc


def read_local_json_object(path: Path) -> Dict[str, Any]:
    if not check_local_entry(path):
        raise FileNotFoundError(path.name)
    document = parse_json_strict(read_bounded_json_bytes(path), path.name)
    if not isinstance(document, dict):
        raise ProfileValidationError("INVALID_JSON", f"{path.name}: expected a JSON object.")
    return document


def validate_schemas_directory(schemas_dir: Path) -> None:
    """Checks that versioned JSON schema files exist and parse without duplicate keys."""
    for name in ("profile.schema.json", "symbols.schema.json"):
        path = schemas_dir / name
        if not path.is_file():
            raise ProfileValidationError("SCHEMA_MISSING", f"Missing schema file: {path}")
        parsed = read_local_json_object(path)
        if parsed.get("type") != "object":
            raise ProfileValidationError("SCHEMA_INVALID", f"Invalid JSON schema root in {name}")


def _require_non_empty_str(obj: Dict[str, Any], key: str, label: str) -> str:
    val = obj.get(key)
    if not isinstance(val, str) or not val:
        raise ProfileValidationError("INVALID_PROFILE_FIELD", f"{label}: '{key}' must be a non-empty string.")
    return val


def _read_profile_header(profile_path: Path) -> Tuple[Dict[str, Any], str]:
    if not check_local_entry(profile_path):
        raise ProfileValidationError("PROFILE_MISSING", f"Missing profile.json: {profile_path}")
    raw = read_bounded_json_bytes(profile_path)
    data = parse_json_strict(raw, profile_path.name)
    if not isinstance(data, dict):
        raise ProfileValidationError("INVALID_PROFILE_FIELD", "profile.json root must be an object.")

    unknown = set(data.keys()) - PROFILE_ALLOWED_KEYS
    if unknown:
        raise ProfileValidationError(
            "INVALID_PROFILE_FIELD",
            f"profile.json contains unexpected key(s): {sorted(unknown)}",
        )
    missing = PROFILE_REQUIRED_KEYS - set(data.keys())
    if missing:
        raise ProfileValidationError(
            "INVALID_PROFILE_FIELD",
            f"profile.json missing required key(s): {sorted(missing)}",
        )

    schema_ver = data["schema_version"]
    if type(schema_ver) is not int or schema_ver != SUPPORTED_SCHEMA_VERSION:
        raise ProfileValidationError(
            "UNSUPPORTED_SCHEMA_VERSION",
            f"Unsupported profile schema_version: {schema_ver!r}",
        )

    client_version = _require_non_empty_str(data, "client_version", "profile.json")
    if not VERSION_RE.fullmatch(client_version):
        raise ProfileValidationError("INVALID_PROFILE_FIELD", f"Invalid client_version: {client_version!r}")

    engine_version = _require_non_empty_str(data, "engine_version", "profile.json")
    if not ENGINE_VERSION_RE.fullmatch(engine_version):
        raise ProfileValidationError("INVALID_PROFILE_FIELD", f"Invalid engine_version: {engine_version!r}")

    for hash_key in ("assembly_sha256", "metadata_sha256", "symbols_sha256"):
        digest = _require_non_empty_str(data, hash_key, "profile.json")
        if not SHA256_RE.fullmatch(digest):
            raise ProfileValidationError("INVALID_PROFILE_FIELD", f"Invalid lowercase SHA-256 in '{hash_key}'.")

    if "unity_player_sha256" in data:
        player_digest = _require_non_empty_str(data, "unity_player_sha256", "profile.json")
        if not SHA256_RE.fullmatch(player_digest):
            raise ProfileValidationError("INVALID_PROFILE_FIELD", "Invalid lowercase SHA-256 in 'unity_player_sha256'.")

    for key in ("provenance", "catalog_revision"):
        label = _require_non_empty_str(data, key, "profile.json")
        if re.search(r"[\x00-\x1f\x7f\ud800-\udfff]", label):
            raise ProfileValidationError("INVALID_PROFILE_FIELD", f"Invalid character in {key}.")

    symbols_file = _require_non_empty_str(data, "symbols_file", "profile.json")
    if ".." in symbols_file or not SAFE_JSON_FILENAME_RE.fullmatch(symbols_file):
        raise ProfileValidationError("INVALID_PROFILE_FIELD", f"Unsafe symbols_file: {symbols_file!r}")

    caps = data["capabilities"]
    if not isinstance(caps, dict) or set(caps.keys()) != {"mandatory", "optional_counters"}:
        raise ProfileValidationError("INVALID_PROFILE_FIELD", "capabilities must contain only mandatory and optional_counters.")
    for list_key, allowed_set in (
        ("mandatory", set(ALLOWED_MANDATORY_CAPABILITIES)),
        ("optional_counters", set(OPTIONAL_COUNTER_CAPABILITIES)),
    ):
        items = caps[list_key]
        if not isinstance(items, list) or any(not isinstance(x, str) for x in items):
            raise ProfileValidationError("INVALID_PROFILE_FIELD", f"capabilities.{list_key} must be an array of strings.")
        if len(set(items)) != len(items):
            raise ProfileValidationError("INVALID_PROFILE_FIELD", f"capabilities.{list_key} contains duplicate entries.")
        invalid_caps = set(items) - allowed_set
        if invalid_caps:
            raise ProfileValidationError(
                "INVALID_PROFILE_FIELD",
                f"capabilities.{list_key} contains unknown entries: {sorted(invalid_caps)}",
            )

    verification = data["verification"]
    if not isinstance(verification, dict) or set(verification.keys()) != {"static_only", "runtime_playability_verified"}:
        raise ProfileValidationError("INVALID_PROFILE_FIELD", "verification must contain only static_only and runtime_playability_verified.")
    if not isinstance(verification["static_only"], bool) or not isinstance(verification["runtime_playability_verified"], bool):
        raise ProfileValidationError("INVALID_PROFILE_FIELD", "verification fields must be booleans.")
    if verification["runtime_playability_verified"]:
        raise ProfileValidationError(
            "RUNTIME_PLAYABILITY_CLAIM_REJECTED",
            "Static profile JSON must never claim runtime_playability_verified=true.",
        )

    return data, compute_bytes_sha256(raw)


def validate_profile_header(profile_path: Path) -> Dict[str, Any]:
    return _read_profile_header(profile_path)[0]


def validate_symbols_catalog(
    symbols_path: Path,
    profile: Dict[str, Any],
) -> Dict[str, Any]:
    if not check_local_entry(symbols_path):
        raise ProfileValidationError("CATALOG_MISSING", f"Missing symbols catalog: {symbols_path}")

    raw_bytes = read_bounded_json_bytes(symbols_path)
    actual_sha = compute_bytes_sha256(raw_bytes)
    if actual_sha != profile["symbols_sha256"]:
        raise ProfileValidationError(
            "CATALOG_HASH_MISMATCH",
            f"symbols.json SHA-256 ({actual_sha}) does not match profile symbols_sha256 ({profile['symbols_sha256']}).",
        )

    data = parse_json_strict(raw_bytes, symbols_path.name)
    if not isinstance(data, dict):
        raise ProfileValidationError("INVALID_SYMBOL_CATALOG", "symbols.json root must be an object.")
    keys = set(data.keys())
    unknown_keys = keys - SYMBOLS_ALLOWED_KEYS
    missing_keys = SYMBOLS_REQUIRED_KEYS - keys
    if unknown_keys or missing_keys:
        raise ProfileValidationError(
            "INVALID_SYMBOL_CATALOG",
            f"symbols.json keys mismatch: missing={sorted(missing_keys)} unknown={sorted(unknown_keys)}.",
        )

    schema_ver = data["schema_version"]
    if type(schema_ver) is not int or schema_ver != SUPPORTED_SCHEMA_VERSION:
        raise ProfileValidationError("UNSUPPORTED_SCHEMA_VERSION", f"Unsupported symbols schema_version: {schema_ver!r}")

    for field in ("client_version", "provenance", "catalog_revision", "metadata_sha256"):
        if data[field] != profile[field]:
            raise ProfileValidationError(
                "CATALOG_METADATA_MISMATCH",
                f"symbols.json '{field}' does not match profile.json.",
            )

    symbols = data["symbols"]
    if not isinstance(symbols, dict):
        raise ProfileValidationError("INVALID_SYMBOL_CATALOG", "symbols.json 'symbols' must be an object.")

    for sem_key, entry in symbols.items():
        if sem_key not in SEMANTIC_SYMBOL_SPECS:
            raise ProfileValidationError("INVALID_SYMBOL_CATALOG", f"Unknown semantic key: '{sem_key}'.")
        if not isinstance(entry, dict):
            raise ProfileValidationError("INVALID_SYMBOL_CATALOG", f"Symbol entry '{sem_key}' must be an object.")
        unknown_entry_keys = set(entry.keys()) - SYMBOL_ENTRY_ALLOWED_KEYS
        if unknown_entry_keys:
            raise ProfileValidationError(
                "INVALID_SYMBOL_CATALOG",
                f"Symbol entry '{sem_key}' has unknown field(s): {sorted(unknown_entry_keys)}.",
            )
        target = entry.get("target")
        kind = entry.get("kind")
        expected_kind, _, _ = SEMANTIC_SYMBOL_SPECS[sem_key]
        if not isinstance(target, str) or not target:
            raise ProfileValidationError("INVALID_SYMBOL_CATALOG", f"Symbol entry '{sem_key}' requires non-empty target.")
        if kind != expected_kind:
            raise ProfileValidationError(
                "INVALID_SYMBOL_CATALOG",
                f"Symbol entry '{sem_key}' kind is {kind!r}, expected {expected_kind!r}.",
            )
        for opt_field in ("namespace", "owner_type"):
            if opt_field in entry and not isinstance(entry[opt_field], str):
                raise ProfileValidationError(
                    "INVALID_SYMBOL_CATALOG",
                    f"Symbol entry '{sem_key}' field '{opt_field}' must be a string.",
                )

    for key, entry in symbols.items():
        if not key.startswith("ui.") or entry["kind"] not in ("method", "field"):
            continue
        owner = symbols.get(key.rsplit(".", 1)[0] + ".type", {})
        if (entry.get("owner_type") != owner.get("target") or not entry.get("owner_type")
                or entry.get("namespace", "") != owner.get("namespace", "")):
            raise ProfileValidationError("INVALID_SYMBOL_CATALOG", f"Unexpected declaring type for '{key}'.")
    for key in UI_ELEMENTS:
        if key in symbols and (set(symbols[key]) != {"target", "kind"}
                              or not re.fullmatch(r"[a-zA-Z0-9_.-]+", symbols[key]["target"])):
            raise ProfileValidationError("INVALID_SYMBOL_CATALOG", f"Invalid document selector for '{key}'.")

    if "SecondaryCompositorIsolation" in profile["capabilities"]["mandatory"]:
        if not data.get("static_isolation"):
            raise ProfileValidationError("INVALID_SYMBOL_CATALOG", "Secondary isolation requires a non-empty table.")
        if not data.get("shared_options"):
            raise ProfileValidationError(
                "INVALID_SYMBOL_CATALOG",
                "Secondary isolation requires a non-empty shared_options section.",
            )
    if "static_isolation" in data:
        static_iso = data["static_isolation"]
        if not isinstance(static_iso, list):
            raise ProfileValidationError("INVALID_SYMBOL_CATALOG", "symbols.json 'static_isolation' must be an array.")
        seen_iso: Set[Tuple[str, str]] = set()
        for idx, entry in enumerate(static_iso):
            if (
                not isinstance(entry, dict)
                or not STATIC_ISOLATION_REQUIRED_KEYS.issubset(entry.keys())
                or not set(entry.keys()).issubset(STATIC_ISOLATION_ALLOWED_KEYS)
            ):
                raise ProfileValidationError(
                    "INVALID_SYMBOL_CATALOG",
                    f"static_isolation[{idx}] must contain {sorted(STATIC_ISOLATION_REQUIRED_KEYS)} "
                    f"and optional {sorted(STATIC_ISOLATION_ALLOWED_KEYS - STATIC_ISOLATION_REQUIRED_KEYS)}.",
                )
            ns = entry["namespace"]
            name = entry["name"]
            mode = entry["mode"]
            if not isinstance(ns, str) or not isinstance(name, str) or not name:
                raise ProfileValidationError(
                    "INVALID_SYMBOL_CATALOG",
                    f"static_isolation[{idx}] requires string namespace and non-empty string name.",
                )
            if not isinstance(mode, str) or mode not in STATIC_ISOLATION_MODES:
                raise ProfileValidationError(
                    "INVALID_SYMBOL_CATALOG",
                    f"static_isolation[{idx}] has invalid mode {mode!r}.",
                )
            if "exclude_fields" in entry:
                excl = entry["exclude_fields"]
                if not isinstance(excl, list) or any(not isinstance(f, str) or not f for f in excl):
                    raise ProfileValidationError(
                        "INVALID_SYMBOL_CATALOG",
                        f"static_isolation[{idx}].exclude_fields must be an array of non-empty strings.",
                    )
                if len(set(excl)) != len(excl):
                    raise ProfileValidationError(
                        "INVALID_SYMBOL_CATALOG",
                        f"static_isolation[{idx}].exclude_fields contains duplicate field names.",
                    )
            pair = (ns, name)
            if pair in seen_iso:
                raise ProfileValidationError(
                    "INVALID_SYMBOL_CATALOG",
                    f"static_isolation contains duplicate class '{ns}.{name}'.",
                )
            seen_iso.add(pair)

    if "shared_options" in data:
        so = data["shared_options"]
        if not isinstance(so, dict) or set(so.keys()) != SHARED_OPTIONS_REQUIRED_KEYS:
            raise ProfileValidationError(
                "INVALID_SYMBOL_CATALOG",
                "symbols.json 'shared_options' must contain exact required keys.",
            )
        for ns_key in (
            "container_namespace",
            "container_base_namespace",
            "slider_value_namespace",
            "option_base_namespace",
        ):
            if not isinstance(so[ns_key], str):
                raise ProfileValidationError(
                    "INVALID_SYMBOL_CATALOG",
                    f"shared_options.{ns_key} must be a string.",
                )
        for req_key in (
            "container_type",
            "container_base_type",
            "slider_value_type",
            "slider_mute_field",
            "slider_value_field",
            "option_base_type",
            "option_value_field",
            "option_scope_field",
            "option_is_loaded_method",
            "option_set_method",
            "service_load_all_method",
            "service_account_loaded_method",
            "service_character_entry_method",
            "service_game_stopped_method",
            "service_subscribe_after_load_method",
        ):
            if not isinstance(so[req_key], str) or not so[req_key]:
                raise ProfileValidationError(
                    "INVALID_SYMBOL_CATALOG",
                    f"shared_options.{req_key} must be a non-empty string.",
                )
        entries = so["entries"]
        if not isinstance(entries, list) or len(entries) == 0:
            raise ProfileValidationError(
                "INVALID_SYMBOL_CATALOG",
                "shared_options.entries must be a non-empty array.",
            )
        seen_opt_fields: Set[str] = set()
        for idx, entry in enumerate(entries):
            if not isinstance(entry, dict) or set(entry.keys()) != {"field", "kind"}:
                raise ProfileValidationError(
                    "INVALID_SYMBOL_CATALOG",
                    f"shared_options.entries[{idx}] must contain only 'field' and 'kind'.",
                )
            field_name = entry["field"]
            kind_name = entry["kind"]
            if not isinstance(field_name, str) or not field_name:
                raise ProfileValidationError(
                    "INVALID_SYMBOL_CATALOG",
                    f"shared_options.entries[{idx}].field must be a non-empty string.",
                )
            if not isinstance(kind_name, str) or kind_name not in SHARED_OPTION_KINDS:
                raise ProfileValidationError(
                    "INVALID_SYMBOL_CATALOG",
                    f"shared_options.entries[{idx}].kind is invalid: {kind_name!r}.",
                )
            if field_name in seen_opt_fields:
                raise ProfileValidationError(
                    "INVALID_SYMBOL_CATALOG",
                    f"shared_options.entries contains duplicate field '{field_name}'.",
                )
            seen_opt_fields.add(field_name)

    return data


def _compute_effective_capabilities(
    profile: Dict[str, Any],
    symbols_doc: Dict[str, Any],
) -> Tuple[Tuple[str, ...], Tuple[str, ...], Tuple[str, ...]]:
    present_keys = set(symbols_doc["symbols"].keys())
    effective_mandatory: Set[str] = set(profile["capabilities"]["mandatory"])
    effective_optional: Set[str] = set(profile["capabilities"]["optional_counters"])

    for sem_key, (_, cap_name, _) in SEMANTIC_SYMBOL_SPECS.items():
        if sem_key not in present_keys:
            effective_mandatory.discard(cap_name)
            effective_optional.discard(cap_name)

    if not {"session.event_bus.type", "session.connection.type"} <= present_keys:
        effective_mandatory.discard("SessionTeardown")
    if not {
        "lifecycle.compositor.type",
        "session.compositor.bus_field",
        "session.compositor.registry_field",
    } <= present_keys:
        effective_mandatory.discard("SessionObservation")

    unavailable_optional = tuple(
        c for c in OPTIONAL_COUNTER_CAPABILITIES if c not in effective_optional
    )
    return (
        tuple(c for c in ALLOWED_MANDATORY_CAPABILITIES if c in effective_mandatory),
        tuple(c for c in OPTIONAL_COUNTER_CAPABILITIES if c in effective_optional),
        unavailable_optional,
    )


def discover_and_validate_profile(
    profiles_root: Path,
    observed: ObservedClient,
    required_mandatory: Sequence[str] = MANDATORY_CAPABILITIES,
) -> ValidatedProfileBundle:
    """Discovers and validates a unique matching profile without fallback or merging."""
    if not observed.client_version or not observed.engine_version or not observed.assembly_sha256 or not observed.metadata_sha256:
        raise ProfileValidationError("MISSING_REQUIRED_OBSERVATION", "Observed fingerprint has missing required fields.")
    if not SHA256_RE.fullmatch(observed.assembly_sha256) or not SHA256_RE.fullmatch(observed.metadata_sha256):
        raise ProfileValidationError("MISSING_REQUIRED_OBSERVATION", "Observed binary SHA-256 values must be 64 lowercase hex chars.")
    if not check_local_entry(profiles_root, directory=True):
        raise ProfileValidationError("PROFILE_DIR_NOT_FOUND", f"Profiles root does not exist: {profiles_root}")

    candidates: List[Path] = []
    direct = profiles_root / "profile.json"
    if check_local_entry(direct):
        candidates.append(direct)
    for child in sorted(profiles_root.iterdir()):
        if child.is_dir() and check_local_entry(child, directory=True):
            cand = child / "profile.json"
            if check_local_entry(cand):
                candidates.append(cand)

    if not candidates:
        raise ProfileValidationError("PROFILE_MISSING", f"No profile.json found under {profiles_root}")

    parsed_headers = [(p, *_read_profile_header(p)) for p in candidates]
    if not observed.provenance:
        matches = sum(
            h["assembly_sha256"] == observed.assembly_sha256
            and h["metadata_sha256"] == observed.metadata_sha256
            and (not observed.unity_player_sha256 or "unity_player_sha256" not in h
                 or h["unity_player_sha256"] == observed.unity_player_sha256)
            for _, h, _ in parsed_headers
        )
        if matches > 1:
            raise ProfileValidationError("AMBIGUOUS_PROFILE", "Multiple profiles match the installed binaries.")
    version_matches = [item for item in parsed_headers if item[1]["client_version"] == observed.client_version]
    if not version_matches:
        raise ProfileValidationError(
            "UNKNOWN_CLIENT_VERSION",
            f"No profile matches observed client_version '{observed.client_version}'.",
        )

    if observed.provenance:
        selected = [item for item in version_matches if item[1]["provenance"] == observed.provenance]
        if not selected:
            raise ProfileValidationError(
                "PROVENANCE_MISMATCH",
                f"No profile matches provenance '{observed.provenance}' for version '{observed.client_version}'.",
            )
    else:
        selected = version_matches

    if len(selected) > 1:
        raise ProfileValidationError(
            "AMBIGUOUS_PROFILE",
            "Multiple profiles match without unique provenance selection; refusing merge or fallback.",
        )

    profile_path, profile, profile_sha256 = selected[0]
    if observed.assembly_sha256 != profile["assembly_sha256"]:
        raise ProfileValidationError("ASSEMBLY_HASH_MISMATCH", "GameAssembly.dll SHA-256 mismatch.")
    if observed.metadata_sha256 != profile["metadata_sha256"]:
        raise ProfileValidationError("METADATA_HASH_MISMATCH", "global-metadata.dat SHA-256 mismatch.")
    if observed.engine_version != profile["engine_version"]:
        raise ProfileValidationError("ENGINE_VERSION_MISMATCH", "Unity engine version mismatch.")
    if observed.unity_player_sha256 and "unity_player_sha256" in profile:
        if observed.unity_player_sha256 != profile["unity_player_sha256"]:
            raise ProfileValidationError("PLAYER_HASH_MISMATCH", "UnityPlayer.dll SHA-256 mismatch.")
    if observed.catalog_revision and observed.catalog_revision != profile["catalog_revision"]:
        raise ProfileValidationError("REVISION_MISMATCH", "Catalog revision mismatch.")

    symbols_path = profile_path.parent / profile["symbols_file"]
    symbols_doc = validate_symbols_catalog(symbols_path, profile)

    eff_mandatory, eff_optional, unavail_optional = _compute_effective_capabilities(profile, symbols_doc)
    expected = set(required_mandatory) | set(profile["capabilities"]["mandatory"])
    missing_mandatory = sorted(expected.difference(eff_mandatory))
    if missing_mandatory:
        raise ProfileValidationError(
            "MISSING_MANDATORY_CAPABILITY",
            f"Missing mandatory capabilities or required symbols: {missing_mandatory}",
        )

    return ValidatedProfileBundle(
        profile_path=profile_path,
        symbols_path=symbols_path,
        profile_sha256=profile_sha256,
        profile=profile,
        symbols=symbols_doc,
        effective_mandatory=eff_mandatory,
        effective_optional=eff_optional,
        unavailable_optional=unavail_optional,
        runtime_playability_verified=False,
    )


def _read_release(path: Path) -> Dict[str, Any]:
    data = parse_json_strict(read_bounded_json_bytes(path, MAX_RELEASE_FILE_BYTES), "release.json")
    if not isinstance(data, dict):
        raise ProfileValidationError("INVALID_JSON", "release.json root must be an object.")
    return data


def resolve_installed_client_root() -> Path:
    """Resolves the installed Dofus 3 root read-only without hardcoded user paths."""
    env_override = os.environ.get("DOFUS_CLIENT_ROOT")
    if env_override:
        candidate = Path(env_override)
        if not candidate.is_dir():
            raise FileNotFoundError("DOFUS_CLIENT_ROOT does not identify an existing directory.")
        return candidate

    appdata = os.environ.get("APPDATA")
    if appdata:
        release_json = Path(appdata) / "zaap/repositories/production/dofus/dofus3/release.json"
        if release_json.is_file():
            try:
                data = _read_release(release_json)
                loc = data.get("location")
                if isinstance(loc, str) and loc and Path(loc).is_dir():
                    return Path(loc)
            except (OSError, ValueError):
                pass

    local_appdata = os.environ.get("LOCALAPPDATA")
    if local_appdata:
        candidate = Path(local_appdata) / "Ankama/Dofus-dofus3"
        if candidate.is_dir():
            return candidate

    raise FileNotFoundError("Installed Dofus 3 client directory not found.")


def _read_engine_version_from_globalgamemanagers(data_dir: Path) -> str:
    ggm = data_dir / "globalgamemanagers"
    if not ggm.is_file():
        return ""
    try:
        with ggm.open("rb") as stream:
            hdr = stream.read(128)
    except OSError:
        return ""
    if len(hdr) < 32:
        return ""
    fmt_ver = struct.unpack_from(">I", hdr, 8)[0]
    ver_off = 48 if fmt_ver >= 22 else 20
    if ver_off >= len(hdr):
        return ""
    end = hdr.find(b"\x00", ver_off)
    raw = hdr[ver_off:] if end == -1 else hdr[ver_off:end]
    try:
        ver = raw.decode("ascii")
    except UnicodeDecodeError:
        return ""
    return ver if ENGINE_VERSION_RE.fullmatch(ver) else ""


def _read_windows_product_version(binary_path: Path) -> str:
    """Reads PE ProductVersion via Win32 version.dll without spawning any subprocess/shell."""
    if os.name != "nt":
        return ""
    import ctypes
    from ctypes import wintypes

    try:
        version_dll = ctypes.WinDLL("version", use_last_error=True)
    except OSError:
        return ""
    version_dll.GetFileVersionInfoSizeW.argtypes = [wintypes.LPCWSTR, ctypes.POINTER(wintypes.DWORD)]
    version_dll.GetFileVersionInfoSizeW.restype = wintypes.DWORD
    version_dll.GetFileVersionInfoW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID]
    version_dll.GetFileVersionInfoW.restype = wintypes.BOOL
    version_dll.VerQueryValueW.argtypes = [
        wintypes.LPCVOID, wintypes.LPCWSTR, ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(wintypes.UINT),
    ]
    version_dll.VerQueryValueW.restype = wintypes.BOOL

    path_str = str(binary_path)
    dummy = wintypes.DWORD(0)
    info_size = version_dll.GetFileVersionInfoSizeW(path_str, ctypes.byref(dummy))
    if not info_size or info_size > 1024 * 1024:
        return ""
    buf = ctypes.create_string_buffer(info_size)
    if not version_dll.GetFileVersionInfoW(path_str, 0, info_size, buf):
        return ""

    translations: List[Tuple[int, int]] = []
    trans_ptr = ctypes.c_void_p()
    trans_len = wintypes.UINT(0)
    if version_dll.VerQueryValueW(buf, r"\VarFileInfo\Translation", ctypes.byref(trans_ptr), ctypes.byref(trans_len)):
        if trans_ptr.value and trans_len.value >= 4:
            raw_trans = ctypes.string_at(trans_ptr.value, trans_len.value)
            for off in range(0, len(raw_trans) - 3, 4):
                lang, codepage = struct.unpack_from("<HH", raw_trans, off)
                translations.append((lang, codepage))
    translations.append((0x0409, 0x04B0))
    translations.append((0x0409, 0x04E4))

    for lang, codepage in translations:
        sub_block = f"\\StringFileInfo\\{lang:04x}{codepage:04x}\\ProductVersion"
        val_ptr = ctypes.c_void_p()
        val_len = wintypes.UINT(0)
        if version_dll.VerQueryValueW(buf, sub_block, ctypes.byref(val_ptr), ctypes.byref(val_len)):
            if val_ptr.value and val_len.value > 0:
                raw_ver = ctypes.wstring_at(val_ptr.value, val_len.value).rstrip("\x00").strip()
                if raw_ver:
                    return raw_ver
    return ""


def read_installed_client_metadata(client_root: Path) -> Dict[str, str]:
    """Reads version and SHA-256 hashes of the installed client strictly read-only."""
    assembly_path = client_root / "GameAssembly.dll"
    player_path = client_root / "UnityPlayer.dll"
    data_dirs = [
        d for d in sorted(client_root.iterdir())
        if d.is_dir() and d.name.endswith("_Data")
        and (d / "il2cpp_data/Metadata/global-metadata.dat").is_file()
    ] if client_root.is_dir() else []
    if len(data_dirs) != 1:
        raise FileNotFoundError(f"Unique *_Data/il2cpp_data/Metadata/global-metadata.dat missing under {client_root}")
    data_dir = data_dirs[0]
    metadata_path = data_dir / "il2cpp_data/Metadata/global-metadata.dat"
    for req in (assembly_path, metadata_path, player_path):
        if not req.is_file():
            raise FileNotFoundError(f"Required client file missing: {req}")

    client_version = ""
    local_release = client_root / "release.json"
    if local_release.is_file():
        try:
            rel = _read_release(local_release)
            ver = rel.get("version")
            if isinstance(ver, str):
                candidate_ver = ver.rsplit("_", 1)[-1]
                if VERSION_RE.fullmatch(candidate_ver):
                    client_version = candidate_ver
        except (OSError, ValueError):
            pass

    if not client_version:
        appdata = os.environ.get("APPDATA")
        if appdata:
            release_json = Path(appdata) / "zaap/repositories/production/dofus/dofus3/release.json"
            if release_json.is_file():
                try:
                    rel = _read_release(release_json)
                    loc = rel.get("location")
                    if isinstance(loc, str) and loc and Path(loc).resolve() == client_root.resolve():
                        ver = rel.get("version")
                        if isinstance(ver, str):
                            candidate_ver = ver.rsplit("_", 1)[-1]
                            if VERSION_RE.fullmatch(candidate_ver):
                                client_version = candidate_ver
                except (OSError, ValueError):
                    pass

    engine_version = _read_engine_version_from_globalgamemanagers(data_dir)
    if not engine_version and os.name == "nt":
        raw_ver = _read_windows_product_version(player_path)
        if raw_ver:
            # ProductVersion may look like "6000.3.16f1.3186193"; keep canonical "6000.3.16f1"
            match = re.match(r"^([0-9]+\.[0-9]+\.[0-9]+[a-z][0-9]+)", raw_ver)
            engine_version = match.group(1) if match else raw_ver

    return {
        "client_version": client_version,
        "engine_version": engine_version,
        "assembly_sha256": compute_file_sha256(assembly_path),
        "metadata_sha256": compute_file_sha256(metadata_path),
        "unity_player_sha256": compute_file_sha256(player_path),
    }


def verify_symbols_in_metadata_binary(
    metadata_path: Path,
    symbols_doc: Dict[str, Any],
) -> Tuple[List[str], List[str]]:
    """Verify unique declarations and known overload selectors, not live availability."""
    raw = metadata_path.read_bytes()
    # IL2CPP v39 metadata table layout. Only inspect members of catalog types;
    # never infer an owner from the string heap.
    if len(raw) < 380 or struct.unpack_from("<II", raw) != (0xFAB11BAF, 39):
        raise ProfileValidationError("INVALID_METADATA", "Expected an IL2CPP v39 metadata header.")

    def section(number: int, stride: int = 0) -> Tuple[int, int]:
        start, size, count = struct.unpack_from("<III", raw, 8 + number * 12)
        if start < 380 or start + size > len(raw) or (stride and count * stride != size):
            raise ProfileValidationError("INVALID_METADATA", f"Invalid metadata section {number}.")
        return start, count if stride else size

    strings, size = section(2)
    methods = section(5, 32)
    fields = section(11, 12)
    types, type_count = section(19, 82)

    def name(at: int) -> bytes:
        index = struct.unpack_from("<I", raw, at)[0]
        end = raw.find(b"\0", strings + index, strings + size)
        if index >= size or end < 0:
            raise ProfileValidationError("INVALID_METADATA", "Invalid metadata name.")
        return raw[strings + index:end]

    def owner_key(entry: Dict[str, str]) -> Tuple[bytes, bytes]:
        owner = entry["target"] if entry["kind"] == "type" else entry.get("owner_type", "")
        return entry.get("namespace", "").encode(), owner.encode()

    owners: Dict[Tuple[bytes, bytes], List[int]] = {
        owner_key(entry): [] for key, entry in symbols_doc["symbols"].items() if key not in UI_ELEMENTS
    }
    # Mirror the overload selectors in the audio adapter. Other methods must
    # still be unique by owner and name alone.
    reference = symbols_doc["symbols"].get("audio.event_reference.type")
    overloads = {
        "audio.manager.try_get_volume_method": (3, ()),
        "audio.manager.get_listener_position_method": (3, ()),
        "audio.manager.create_music_internal_method": (5, ()),
        "audio.manager.try_create_event_instance_method": (2, ((b"System", b"String"),)),
        "audio.manager.try_create_music_instance_method": (
            4, ((b"System", b"Int32"), owner_key(reference) if reference else (b"", b"")),
        ),
    }
    for selector in overloads.keys() & symbols_doc["symbols"].keys():
        for param_type in overloads[selector][1]:
            owners.setdefault(param_type, [])
    for iso_entry in symbols_doc.get("static_isolation", []):
        owners[(iso_entry["namespace"].encode(), iso_entry["name"].encode())] = []
    if "shared_options" in symbols_doc:
        so = symbols_doc["shared_options"]
        owners[(so["container_namespace"].encode(), so["container_type"].encode())] = []
        owners[(so["container_base_namespace"].encode(), so["container_base_type"].encode())] = []
        owners[(so["slider_value_namespace"].encode(), so["slider_value_type"].encode())] = []
        owners[(so["option_base_namespace"].encode(), so["option_base_type"].encode())] = []
    for index in range(type_count):
        at = types + index * 82
        key = (name(at + 4), name(at))
        if key in owners:
            owners[key].append(index)

    def matches_overload(semantic_key: str, member: int) -> bool:
        if semantic_key in UI_METHOD_ARITIES:
            return struct.unpack_from("<H", raw, member + 30)[0] == UI_METHOD_ARITIES[semantic_key]
        if semantic_key not in overloads:
            return True
        arity, prefix = overloads[semantic_key]
        if struct.unpack_from("<H", raw, member + 30)[0] != arity:
            return False
        parameters, limit = section(10, 12)
        first = struct.unpack_from("<i", raw, member + 14)[0]
        if first < 0 or first + arity > limit:
            raise ProfileValidationError("INVALID_METADATA", "Invalid method parameter range.")
        for index, param_type in enumerate(prefix):
            candidates = owners[param_type]
            if not param_type[1] or len(candidates) != 1:
                return False
            expected = struct.unpack_from("<I", raw, types + candidates[0] * 82 + 8)[0]
            actual = struct.unpack_from("<I", raw, parameters + (first + index) * 12 + 8)[0]
            if expected != actual:
                return False
        return True

    def declared(entry: Dict[str, str], semantic_key: str = "") -> bool:
        kind = entry["kind"]
        key = owner_key(entry)
        candidates = owners[key]
        if not key[1] or len(candidates) != 1:
            return False
        if kind == "type":
            return True
        at = types + candidates[0] * 82
        if kind == "method":
            (table, limit), stride, first_at, count_at = methods, 32, 30, 58
        else:
            (table, limit), stride, first_at, count_at = fields, 12, 26, 62
        first = struct.unpack_from("<i", raw, at + first_at)[0]
        count = struct.unpack_from("<H", raw, at + count_at)[0]
        if count and (first < 0 or first + count > limit):
            raise ProfileValidationError("INVALID_METADATA", "Invalid member range.")
        target = entry["target"].encode()
        matches = 0
        for i in range(first, first + count):
            member = table + i * stride
            if kind == "method" and struct.unpack_from("<H", raw, member + 4)[0] != candidates[0]:
                raise ProfileValidationError("INVALID_METADATA", "Method owner differs from its type.")
            if name(member) == target and (kind != "method" or matches_overload(semantic_key, member)):
                matches += 1
        return matches == 1

    present: List[str] = []
    missing: List[str] = []
    for sem_key, entry in sorted(symbols_doc["symbols"].items()):
        if sem_key in UI_ELEMENTS:
            continue
        if declared(entry, sem_key):
            present.append(sem_key)
        else:
            missing.append(sem_key)
    for iso_entry in symbols_doc.get("static_isolation", []):
        key = (iso_entry["namespace"].encode(), iso_entry["name"].encode())
        label = (
            f"static_isolation:{iso_entry['namespace']}.{iso_entry['name']}"
            if iso_entry["namespace"]
            else f"static_isolation:{iso_entry['name']}"
        )
        if len(owners[key]) == 1:
            present.append(label)
            for excl_field in iso_entry.get("exclude_fields", []):
                excl_entry = {
                    "kind": "field",
                    "namespace": iso_entry["namespace"],
                    "owner_type": iso_entry["name"],
                    "target": excl_field,
                }
                excl_label = f"{label}.{excl_field}"
                if declared(excl_entry):
                    present.append(excl_label)
                else:
                    missing.append(excl_label)
        else:
            missing.append(label)
    if "shared_options" in symbols_doc:
        so = symbols_doc["shared_options"]
        so_checks = [
            ("shared_options:slider_value.mute", {
                "kind": "field",
                "namespace": so["slider_value_namespace"],
                "owner_type": so["slider_value_type"],
                "target": so["slider_mute_field"],
            }),
            ("shared_options:slider_value.value", {
                "kind": "field",
                "namespace": so["slider_value_namespace"],
                "owner_type": so["slider_value_type"],
                "target": so["slider_value_field"],
            }),
            ("shared_options:option_base.value", {
                "kind": "field",
                "namespace": so["option_base_namespace"],
                "owner_type": so["option_base_type"],
                "target": so["option_value_field"],
            }),
            ("shared_options:option_base.scope", {
                "kind": "field",
                "namespace": so["option_base_namespace"],
                "owner_type": so["option_base_type"],
                "target": so["option_scope_field"],
            }),
            ("shared_options:container_base.type", {
                "kind": "type",
                "namespace": so["container_base_namespace"],
                "target": so["container_base_type"],
            }),
            ("shared_options:option_base.is_loaded", {
                "kind": "method",
                "namespace": so["option_base_namespace"],
                "owner_type": so["option_base_type"],
                "target": so["option_is_loaded_method"],
            }),
            ("shared_options:option_base.set", {
                "kind": "method",
                "namespace": so["option_base_namespace"],
                "owner_type": so["option_base_type"],
                "target": so["option_set_method"],
            }),
        ]
        opts_sym = symbols_doc["symbols"].get("session.options.type")
        if opts_sym:
            for svc_label, svc_key in (
                ("shared_options:service.load_all", "service_load_all_method"),
                ("shared_options:service.account_loaded", "service_account_loaded_method"),
                ("shared_options:service.character_entry", "service_character_entry_method"),
                ("shared_options:service.game_stopped", "service_game_stopped_method"),
                ("shared_options:service.subscribe_after_load", "service_subscribe_after_load_method"),
            ):
                so_checks.append((svc_label, {
                    "kind": "method",
                    "namespace": opts_sym.get("namespace", ""),
                    "owner_type": opts_sym["target"],
                    "target": so[svc_key],
                }))
        for entry in so["entries"]:
            so_checks.append((f"shared_options:entry.{entry['field']}", {
                "kind": "field",
                "namespace": so["container_namespace"],
                "owner_type": so["container_type"],
                "target": entry["field"],
            }))
        for check_label, check_entry in so_checks:
            if declared(check_entry):
                present.append(check_label)
            else:
                missing.append(check_label)
    return present, missing


OPTIONAL_PUBLIC_SYMBOL_CHECKS: Dict[str, Dict[str, str]] = {
    "public.application.get_target_frame_rate": {
        "kind": "method",
        "namespace": "UnityEngine",
        "owner_type": "Application",
        "target": "get_targetFrameRate",
    },
    "public.application.set_target_frame_rate": {
        "kind": "method",
        "namespace": "UnityEngine",
        "owner_type": "Application",
        "target": "set_targetFrameRate",
    },
    "public.slot.refresh_handler_field": {
        "kind": "field",
        "namespace": "Core.UILogic.Components.Slots",
        "owner_type": "Slot",
        "target": "s_refreshHandler",
    },
    "public.slot.refresh_method": {
        "kind": "method",
        "namespace": "Core.UILogic.Components.Slots",
        "owner_type": "Slot",
        "target": "Refresh",
    },
    "public.localization.integer_cache_field": {
        "kind": "field",
        "namespace": "Core.Localization.Utils",
        "owner_type": "LocalizationAccessor",
        "target": "m_integerKeyCache",
    },
    "public.localization.string_cache_field": {
        "kind": "field",
        "namespace": "Core.Localization.Utils",
        "owner_type": "LocalizationAccessor",
        "target": "m_stringKeyCache",
    },
}


def verify_optional_public_symbols_in_metadata_binary(
    metadata_path: Path,
) -> Tuple[List[str], List[str]]:
    """Non-blocking static check of optional public APIs bound directly by adapters."""
    return verify_symbols_in_metadata_binary(
        metadata_path, {"symbols": OPTIONAL_PUBLIC_SYMBOL_CHECKS}
    )
