"""Autonomous structural profile and symbol catalog resolver for Single Window (v2).

Resolves all 354 semantic symbol keys, `shared_options`, and `static_isolation`
purely from structural signatures on `GameAssembly.dll` + `global-metadata.dat`
(via `il2cpp_reader.py`), with zero hardcoded obfuscated identifiers.

Produces validated `Profiles/Local/<version>/profile.json` and `symbols.json`
that pass `Tools/Profiles/check_installed_client.py`.
"""
from __future__ import annotations

import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import struct
import sys
from typing import Any, Callable, Dict, List, Optional, Sequence, Set, Tuple

SCRIPT_DIR = Path(__file__).resolve().parent
SINGLE_WINDOW_ROOT = SCRIPT_DIR.parent.parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from dump_parser import ClassDef, DumpIndex, FieldDef, MethodDef, is_obfuscated_ident, parse_dump_cs  # noqa: E402
from il2cpp_reader import read_il2cpp_dump_index  # noqa: E402
from pe_utils import PeImage  # noqa: E402
import profile_validator as pv  # noqa: E402

_IDENT_RE = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
_PRIMITIVES = frozenset({
    "int", "uint", "long", "ulong", "bool", "byte", "sbyte", "char",
    "void", "short", "ushort", "float", "double", "object", "string", "decimal",
})


# ---------------------------------------------------------------------------
# 1. Unobfuscated public / Unity / .NET / Audio / UI symbol declarations
# ---------------------------------------------------------------------------

def _sym_type(ns: str, target: str) -> Dict[str, str]:
    d: Dict[str, str] = {"target": target, "kind": "type"}
    if ns:
        d["namespace"] = ns
    else:
        d["namespace"] = ""
    return d


def _sym_member(ns: str, owner: str, target: str, kind: str) -> Dict[str, str]:
    return {
        "namespace": ns,
        "owner_type": owner,
        "target": target,
        "kind": kind,
    }


def _sym_element(target: str) -> Dict[str, str]:
    return {"target": target, "kind": "element"}


PUBLIC_SYMBOLS: Dict[str, Dict[str, str]] = {
    # Lifecycle & .NET / Unity standard
    "lifecycle.compositor.base_type": _sym_type("Core.Engine.Compositor", "Compositor"),
    "lifecycle.compositor.type": _sym_type("Core.Engine.Compositor", "GameCompositor"),
    "lifecycle.compositor.update_method": _sym_member("Core.Engine.Compositor", "Compositor", "Update", "method"),
    "lifecycle.compositor.awake_method": _sym_member("Core.Engine.Compositor", "Compositor", "Awake", "method"),
    "lifecycle.compositor.quit_method": _sym_member("Core.Engine.Compositor", "GameCompositor", "OnApplicationQuit", "method"),
    "lifecycle.time.frame_count_method": _sym_member("UnityEngine", "Time", "get_frameCount", "method"),
    "lifecycle.application.quitting_add_method": _sym_member("UnityEngine", "Application", "add_quitting", "method"),
    "lifecycle.application.quitting_remove_method": _sym_member("UnityEngine", "Application", "remove_quitting", "method"),
    "lifecycle.sync_context.type": _sym_type("System.Threading", "SynchronizationContext"),
    "lifecycle.sync_context.get_current_method": _sym_member("System.Threading", "SynchronizationContext", "get_Current", "method"),
    "lifecycle.unity_sync_context.type": _sym_type("UnityEngine", "UnitySynchronizationContext"),
    "lifecycle.unity_sync_context.main_thread_id_method": _sym_member("UnityEngine", "UnitySynchronizationContext", "get_MainThreadId", "method"),
    "lifecycle.thread.type": _sym_type("System.Threading", "Thread"),
    "lifecycle.thread.get_current_method": _sym_member("System.Threading", "Thread", "get_CurrentThread", "method"),
    "lifecycle.thread.managed_id_method": _sym_member("System.Threading", "Thread", "get_ManagedThreadId", "method"),
    # Diagnostics
    "diagnostics.profiler_recorder.create_method": _sym_member("Unity.Profiling", "ProfilerRecorder", "Create", "method"),
    "diagnostics.profiler_recorder.control_method": _sym_member("Unity.Profiling", "ProfilerRecorder", "Control", "method"),
    "diagnostics.profiler_recorder.dispose_method": _sym_member("Unity.Profiling", "ProfilerRecorder", "Dispose", "method"),
    # Core .NET / DotNetty / Options / Unity / Dofus public session types
    "session.compositor.running_field": _sym_member("Core.Engine.Compositor", "Compositor", "isRunning", "field"),
    "session.channel.type": _sym_type("DotNetty.Transport.Channels", "IChannel"),
    "session.object.type": _sym_type("System", "Object"),
    "session.dictionary.type": _sym_type("System.Collections", "IDictionary"),
    "session.dictionary.get_values_method": _sym_member("System.Collections", "IDictionary", "get_Values", "method"),
    "session.collection.type": _sym_type("System.Collections", "ICollection"),
    "session.collection.get_count_method": _sym_member("System.Collections", "ICollection", "get_Count", "method"),
    "session.collection.copy_to_method": _sym_member("System.Collections", "ICollection", "CopyTo", "method"),
    "session.options.type": _sym_type("Core.Services.Player.OptionsService", "CachedDataService"),
    "session.options.bus_field": _sym_member("Core.Services.Player.OptionsService", "CachedDataService", "m_bus", "field"),
    "session.options.game_field": _sym_member("Core.Services.Player.OptionsService", "CachedDataService", "<dofusOptionsContainer>k__BackingField", "field"),
    "session.options.presets_field": _sym_member("Core.Services.Player.OptionsService", "CachedDataService", "<uiPresetOptionsContainer>k__BackingField", "field"),
    "session.options.save_all_method": _sym_member("Core.Services.Player.OptionsService", "CachedDataService", "SaveAllOptionsManager", "method"),
    "session.ui_layer.type": _sym_type("Core.Services.UI.Common", "Layer"),
    "session.map_controller.type": _sym_type("Core.Rendering.Map.GameObjects", "MapController"),
    "session.map_controller.update_method": _sym_member("Core.Rendering.Map.GameObjects", "MapController", "Update", "method"),
    "rendering.post_process.service_type": _sym_type("AleCore.Services", "PostProcessService"),
    "rendering.post_process.volume_field": _sym_member("AleCore.Services", "PostProcessService", "ppVolume", "field"),
    "rendering.post_process.update_method": _sym_member("AleCore.Services", "PostProcessService", "UpdatePostProcess", "method"),
    "session.animator2d.renderer_interface_type": _sym_type("Ankama.Animations.Rendering", "IAnimator2DRenderer"),
    "session.animator2d.customisable_renderer_type": _sym_type("Ankama.Animations.Rendering", "Animator2DCustomisableRenderer"),
    "session.input.manager.type": _sym_type("Core.Engine.Inputs", "ActionsMapsManager"),
    "session.input.manager.player_input_field": _sym_member("Core.Engine.Inputs", "ActionsMapsManager", "m_playerInput", "field"),
    "session.input.manager.block_method": _sym_member("Core.Engine.Inputs", "ActionsMapsManager", "RegisterActionMapsBlocker", "method"),
    "session.input.manager.unblock_method": _sym_member("Core.Engine.Inputs", "ActionsMapsManager", "UnregisterActionMapsBlocker", "method"),
    "session.input.action_state.type": _sym_type("UnityEngine.InputSystem", "InputActionState"),
    "session.input.action_state.dispatch_method": _sym_member("UnityEngine.InputSystem", "InputActionState", "CallActionListeners", "method"),
    "session.input.action_map.type": _sym_type("UnityEngine.InputSystem", "InputActionMap"),
    "session.input.action_map.asset_field": _sym_member("UnityEngine.InputSystem", "InputActionMap", "m_Asset", "field"),
    "session.input.player.type": _sym_type("UnityEngine.InputSystem", "PlayerInput"),
    "session.input.player.actions_field": _sym_member("UnityEngine.InputSystem", "PlayerInput", "m_Actions", "field"),
    "session.minimap.view_type": _sym_type("Core.Services.Roleplay.CartographyService", "CartographyBannerView"),
    "session.minimap.window_type": _sym_type("Core.UILogic.Components", "MagneticDragWindow"),
    "session.minimap.world_type": _sym_type("Core.DataCenter.Metadata.World", "WorldMapData"),
    "session.minimap.update_method": _sym_member("Core.UILogic.Cartography", "CartographyBannerUI", "MapViewUpdate", "method"),
    "session.floor_element.type": _sym_type("Core.Rendering.World", "FloorElement"),
    "session.floor_element.enable_method": _sym_member("Core.Rendering.World", "FloorElement", "OnEnable", "method"),
    "session.vfx_sound.type": _sym_type("Core.Characters", "VfxSoundEvents"),
    "session.vfx_sound.update_method": _sym_member("Core.Characters", "VfxSoundEvents", "Update", "method"),
    "session.fight_input.type": _sym_type("Core.Services.Fight", "InputChecker"),
    "session.fight_input.update_method": _sym_member("Core.Services.Fight", "InputChecker", "Update", "method"),
    "session.localization.type": _sym_type("Core.Localization", "LocalizedStringUtilities"),
    "session.localization.initialize_method": _sym_member("Core.Localization", "LocalizedStringUtilities", "Initialize", "method"),
    "session.data_center.type": _sym_type("Core.DataCenter", "DataCenterModule"),
    "session.data_center.load_method": _sym_member("Core.DataCenter", "DataCenterModule", "LoadData", "method"),
    "session.data_center.phase_method": _sym_member("Core.DataCenter", "DataCenterModule", "IssueLoadRequestsForPhase", "method"),
    "session.action_bar.lines_field": _sym_member("Core.UILogic.GameUICore", "UIActionBar", "s_availableLines", "field"),
    "session.stat_boost.type": _sym_type("Core.UILogic.CharacterSheet", "StatBoostUI"),
    "session.stat_boost.minimized_type": _sym_type("Core.UILogic.CharacterSheet", "StatBoostMinimizedUI"),
    "session.stat_boost.service_field": _sym_member("Core.UILogic.CharacterSheet", "StatBoost`1", "s_playedCharacterService", "field"),
    "session.trade_hub.auction_items_type": _sym_type("Core.UILogic.TradeCenter.Buy", "AuctionHouseItemsList"),
    # Audio (28 unobfuscated Ankama.AudioManagement symbols)
    "audio.event_reference.type": _sym_type("Ankama.AudioManagement", "AudioEventReference"),
    "audio.music_flags.type": _sym_type("Ankama.AudioManagement", "MusicCreationFlags"),
    "audio.music_flags.automatic_field": _sym_member("Ankama.AudioManagement", "MusicCreationFlags", "StartAutomatically", "field"),
    "audio.listener.type": _sym_type("Ankama.AudioManagement.Components", "AudioManagerListenerPositionProvider"),
    "audio.manager.type": _sym_type("Ankama.AudioManagement", "AudioManager"),
    "audio.manager.tracks_field": _sym_member("Ankama.AudioManagement", "AudioManager", "s_musicTracks", "field"),
    "audio.manager.mute_state_field": _sym_member("Ankama.AudioManagement", "AudioManager", "s_muteState", "field"),
    "audio.manager.get_status_method": _sym_member("Ankama.AudioManagement", "AudioManager", "get_status", "method"),
    "audio.manager.initialize_method": _sym_member("Ankama.AudioManagement", "AudioManager", "Initialize", "method"),
    "audio.manager.release_method": _sym_member("Ankama.AudioManagement", "AudioManager", "Release", "method"),
    "audio.manager.mute_method": _sym_member("Ankama.AudioManagement", "AudioManager", "Mute", "method"),
    "audio.manager.set_volume_method": _sym_member("Ankama.AudioManagement", "AudioManager", "SetVolume", "method"),
    "audio.manager.request_music_instance_start_method": _sym_member("Ankama.AudioManagement", "AudioManager", "RequestMusicInstanceStart", "method"),
    "audio.manager.release_music_instance_method": _sym_member("Ankama.AudioManagement", "AudioManager", "ReleaseMusicInstance", "method"),
    "audio.manager.release_all_musics_method": _sym_member("Ankama.AudioManagement", "AudioManager", "ReleaseAllMusics", "method"),
    "audio.manager.update_music_track_method": _sym_member("Ankama.AudioManagement", "AudioManager", "UpdateMusicTrack", "method"),
    "audio.manager.try_create_music_instance_method": _sym_member("Ankama.AudioManagement", "AudioManager", "TryCreateMusicInstance", "method"),
    "audio.manager.pause_method": _sym_member("Ankama.AudioManagement", "AudioManager", "Pause", "method"),
    "audio.manager.try_get_mute_method": _sym_member("Ankama.AudioManagement", "AudioManager", "TryGetMute", "method"),
    "audio.manager.try_get_volume_method": _sym_member("Ankama.AudioManagement", "AudioManager", "TryGetVolume", "method"),
    "audio.manager.get_output_device_count_method": _sym_member("Ankama.AudioManagement", "AudioManager", "get_outputDeviceCount", "method"),
    "audio.manager.get_selected_output_device_index_method": _sym_member("Ankama.AudioManagement", "AudioManager", "get_selectedOutputDeviceIndex", "method"),
    "audio.manager.release_event_instance_method": _sym_member("Ankama.AudioManagement", "AudioManager", "ReleaseEventInstance", "method"),
    "audio.manager.update_listener_position_provider_method": _sym_member("Ankama.AudioManagement", "AudioManager", "UpdateListenerPositionProvider", "method"),
    "audio.manager.get_current_listener_position_provider_method": _sym_member("Ankama.AudioManagement", "AudioManager", "get_currentListenerPositionProvider", "method"),
    "audio.manager.get_listener_position_method": _sym_member("Ankama.AudioManagement", "AudioManager", "GetListenerPosition", "method"),
    "audio.manager.try_create_event_instance_method": _sym_member("Ankama.AudioManagement", "AudioManager", "TryCreateEventInstance", "method"),
    "audio.manager.create_music_internal_method": _sym_member("Ankama.AudioManagement", "AudioManager", "TryCreateMusicInstance", "method"),
    # UI Types (30)
    "ui.dofus_label.type": _sym_type("Core.UILogic.Components", "DofusLabel"),
    "ui.magnetic_window.type": _sym_type("Core.UILogic.Components", "MagneticDragWindow"),
    "ui.resizable_window.type": _sym_type("Core.UILogic.Components", "ResizableWindow"),
    "ui.dofus_tab.type": _sym_type("Core.UILogic.Components.Figma", "DofusTab"),
    "ui.dofus_tab_group.type": _sym_type("Core.UILogic.Components.Figma", "DofusTabGroup"),
    "ui.header_widget.type": _sym_type("Core.UILogic.Components.Figma", "HeaderWidget"),
    "ui.element_dragger.type": _sym_type("Core.UILogic.Components.Manipulators", "ElementDraggerWithBounds"),
    "ui.window_figma.type": _sym_type("Core.UILogic.Components.Figma", "WindowFigma"),
    "ui.dofus_button.type": _sym_type("Core.UILogic.Components.Figma", "DofusButtonCustom"),
    "ui.dofus_toggle.type": _sym_type("Core.UILogic.Components.Figma", "DofusToggleButtonCustom"),
    "ui.shortcut_input.type": _sym_type("Core.UILogic.Components.Figma", "ShortcutInput"),
    "ui.entity_portrait.type": _sym_type("Core.UILogic.Components.Figma", "EntityPortrait"),
    "ui.animated_displayer.type": _sym_type("Core.UILogic.EntityDisplay", "AnimatedDisplayerComponent"),
    "ui.entity_look.type": _sym_type("Core.Rendering.Look", "EntityLook"),
    "ui.dofus_icon.type": _sym_type("Core.UILogic.Components.Figma", "DofusIcon"),
    "ui.dofus_switch.type": _sym_type("Core.UILogic.Components.Figma", "Switch"),
    "ui.contextual_menu_header.type": _sym_type("Core.UILogic.Components.Figma", "ContextualMenuHeader"),
    "ui.divider.type": _sym_type("Core.UILogic.Components.Figma", "Divider"),
    "ui.list_element_basic.type": _sym_type("Core.UILogic.Components.Figma", "ListElementBasic"),
    "ui.list_element_radio.type": _sym_type("Core.UILogic.Components.Figma", "ListElementRadioButton"),
    "ui.list_element_checkbox.type": _sym_type("Core.UILogic.Components.Figma", "ListElementCheckbox"),
    "ui.figma_icons.type": _sym_type("Core.UILogic.Components.Figma", "FigmaIcons"),
    "ui.tooltip_manipulator.type": _sym_type("Core.UILogic.Components.Tooltips", "TooltipManipulator"),
    "ui.addressable_entry.type": _sym_type("Ankama.AddressableUtilities.Runtime", "AddressableEntry"),
    "ui.addressable_entry_type.type": _sym_type("Ankama.AddressableUtilities.Runtime", "AddressableEntryType"),
    "ui.character_wrapper.type": _sym_type("Core.UILogic.Connection", "BasicCharacterWrapper"),
    "ui.character_header.type": _sym_type("Core.UILogic.Connection", "CharacterHeader"),
    "ui.equipment_component.type": _sym_type("Core.UILogic.Components", "EquipmentComponent"),
    "ui.breed_enum.type": _sym_type("Core.Enums", "BreedEnum"),
    "ui.breed_data.type": _sym_type("Core.DataCenter.Metadata.Breed", "BreedData"),
    # UI Fields (3)
    "ui.equipment_component.played_character_service_field": _sym_member("Core.UILogic.Components", "EquipmentComponent", "m_playedCharacterService", "field"),
    "ui.character_header.player_service_field": _sym_member("Core.UILogic.Connection", "CharacterHeader", "m_playerService", "field"),
    "ui.header_widget.right_button_field": _sym_member("Core.UILogic.Components.Figma", "HeaderWidget", "rightButton", "field"),
    # UI Methods (64)
    "ui.animated_displayer.release_method": _sym_member("Core.UILogic.EntityDisplay", "AnimatedDisplayerComponent", "Release", "method"),
    "ui.animated_displayer.set_auto_method": _sym_member("Core.UILogic.EntityDisplay", "AnimatedDisplayerComponent", "SetAuto", "method"),
    "ui.animated_displayer.set_forced_rules_method": _sym_member("Core.UILogic.EntityDisplay", "AnimatedDisplayerComponent", "SetForcedRules", "method"),
    "ui.animated_displayer.set_pause_method": _sym_member("Core.UILogic.EntityDisplay", "AnimatedDisplayerComponent", "SetPause", "method"),
    "ui.animated_displayer.setup_method": _sym_member("Core.UILogic.EntityDisplay", "AnimatedDisplayerComponent", "SetUp", "method"),
    "ui.breed_data.get_from_skin_method": _sym_member("Core.DataCenter.Metadata.Breed", "BreedData", "GetBreedFromSkin", "method"),
    "ui.contextual_menu_header.set_text_method": _sym_member("Core.UILogic.Components.Figma", "ContextualMenuHeader", "set_text", "method"),
    "ui.divider.set_style_method": _sym_member("Core.UILogic.Components.Figma", "Divider", "set_componentStyle", "method"),
    "ui.dofus_button.get_main_style_method": _sym_member("Core.UILogic.Components.Figma", "DofusButtonCustom", "get_mainStyle", "method"),
    "ui.dofus_button.get_size_method": _sym_member("Core.UILogic.Components.Figma", "DofusButtonCustom", "get_size", "method"),
    "ui.dofus_button.set_icon_method": _sym_member("Core.UILogic.Components.Figma", "DofusButtonCustom", "set_icon", "method"),
    "ui.dofus_button.set_icon_pos_method": _sym_member("Core.UILogic.Components.Figma", "DofusButtonCustom", "set_iconPosition", "method"),
    "ui.dofus_button.set_icon_type_method": _sym_member("Core.UILogic.Components.Figma", "DofusButtonCustom", "set_iconType", "method"),
    "ui.dofus_button.set_main_style_method": _sym_member("Core.UILogic.Components.Figma", "DofusButtonCustom", "set_mainStyle", "method"),
    "ui.dofus_button.set_size_method": _sym_member("Core.UILogic.Components.Figma", "DofusButtonCustom", "set_size", "method"),
    "ui.dofus_button.set_status_method": _sym_member("Core.UILogic.Components.Figma", "DofusButtonCustom", "set_status", "method"),
    "ui.dofus_button.set_text_method": _sym_member("Core.UILogic.Components.Figma", "DofusButtonCustom", "set_text", "method"),
    "ui.dofus_icon.set_color_method": _sym_member("Core.UILogic.Components.Figma", "DofusIcon", "set_color", "method"),
    "ui.dofus_icon.set_icon_method": _sym_member("Core.UILogic.Components.Figma", "DofusIcon", "set_icon", "method"),
    "ui.dofus_label.set_text_method": _sym_member("Core.UILogic.Components", "DofusLabel", "set_text", "method"),
    "ui.dofus_switch.set_size_method": _sym_member("Core.UILogic.Components.Figma", "Switch", "set_size", "method"),
    "ui.dofus_switch.set_value_no_notify_method": _sym_member("Core.UILogic.Components.Figma", "Switch", "SetValueWithoutNotify", "method"),
    "ui.dofus_tab.get_text_container_method": _sym_member("Core.UILogic.Components.Figma", "DofusTab", "get_textContainer", "method"),
    "ui.dofus_tab.set_is_on_method": _sym_member("Core.UILogic.Components.Figma", "DofusTab", "set_isOn", "method"),
    "ui.dofus_tab.set_size_method": _sym_member("Core.UILogic.Components.Figma", "DofusTab", "set_size", "method"),
    "ui.dofus_tab.set_text_method": _sym_member("Core.UILogic.Components.Figma", "DofusTab", "set_text", "method"),
    "ui.dofus_tab.set_value_no_notify_method": _sym_member("Core.UILogic.Components.Figma", "DofusTab", "SetValueWithoutNotify", "method"),
    "ui.dofus_toggle.get_main_color_method": _sym_member("Core.UILogic.Components.Figma", "DofusToggleButtonCustom", "get_mainColor", "method"),
    "ui.dofus_toggle.get_main_style_method": _sym_member("Core.UILogic.Components.Figma", "DofusToggleButtonCustom", "get_mainStyle", "method"),
    "ui.dofus_toggle.get_toggle_size_method": _sym_member("Core.UILogic.Components.Figma", "DofusToggleButtonCustom", "get_toggleSize", "method"),
    "ui.dofus_toggle.set_icon_sel_val_method": _sym_member("Core.UILogic.Components.Figma", "DofusToggleButtonCustom", "set_iconSelectedValue", "method"),
    "ui.dofus_toggle.set_icon_type_method": _sym_member("Core.UILogic.Components.Figma", "DofusToggleButtonCustom", "set_iconType", "method"),
    "ui.dofus_toggle.set_icon_val_method": _sym_member("Core.UILogic.Components.Figma", "DofusToggleButtonCustom", "set_iconValue", "method"),
    "ui.dofus_toggle.set_main_color_method": _sym_member("Core.UILogic.Components.Figma", "DofusToggleButtonCustom", "set_mainColor", "method"),
    "ui.dofus_toggle.set_main_style_method": _sym_member("Core.UILogic.Components.Figma", "DofusToggleButtonCustom", "set_mainStyle", "method"),
    "ui.dofus_toggle.set_toggle_size_method": _sym_member("Core.UILogic.Components.Figma", "DofusToggleButtonCustom", "set_toggleSize", "method"),
    "ui.dofus_toggle.set_value_no_notify_method": _sym_member("Core.UILogic.Components.Figma", "DofusToggleButtonCustom", "SetValueWithoutNotify", "method"),
    "ui.element_dragger.init_method": _sym_member("Core.UILogic.Components.Manipulators", "ElementDraggerWithBounds", "Init", "method"),
    "ui.entity_portrait.release_method": _sym_member("Core.UILogic.Components.Figma", "EntityPortrait", "Release", "method"),
    "ui.entity_portrait.set_look_method": _sym_member("Core.UILogic.Components.Figma", "EntityPortrait", "SetEntityLook", "method"),
    "ui.header_widget.set_icon_title_method": _sym_member("Core.UILogic.Components.Figma", "HeaderWidget", "set_iconTitle", "method"),
    "ui.header_widget.set_show_right_btn_method": _sym_member("Core.UILogic.Components.Figma", "HeaderWidget", "set_showRightButton", "method"),
    "ui.list_element_basic.set_icon_l_method": _sym_member("Core.UILogic.Components.Figma", "ListElementBasic", "set_iconLeft", "method"),
    "ui.list_element_checkbox.set_is_on_method": _sym_member("Core.UILogic.Components.Figma", "ListElementCheckbox", "set_isOn", "method"),
    "ui.list_element_radio.set_is_on_method": _sym_member("Core.UILogic.Components.Figma", "ListElementRadioButton", "set_isOn", "method"),
    "ui.magnetic_window.init_method": _sym_member("Core.UILogic.Components", "MagneticDragWindow", "Init", "method"),
    "ui.magnetic_window.set_allow_snap_preview_method": _sym_member("Core.UILogic.Components", "MagneticDragWindow", "set_allowSnapPreview", "method"),
    "ui.magnetic_window.set_has_background_method": _sym_member("Core.UILogic.Components", "MagneticDragWindow", "set_hasBackground", "method"),
    "ui.magnetic_window.set_has_shadow_method": _sym_member("Core.UILogic.Components", "MagneticDragWindow", "set_hasShadow", "method"),
    "ui.magnetic_window.set_is_magnetic_method": _sym_member("Core.UILogic.Components", "MagneticDragWindow", "set_isMagnetic", "method"),
    "ui.magnetic_window.set_is_magnetic_for_others_method": _sym_member("Core.UILogic.Components", "MagneticDragWindow", "set_isMagneticForOthers", "method"),
    "ui.resizable_window.get_header_widget_method": _sym_member("Core.UILogic.Components", "ResizableWindow", "get_headerWidget", "method"),
    "ui.resizable_window.set_corner_resizable_method": _sym_member("Core.UILogic.Components", "ResizableWindow", "set_cornerResizable", "method"),
    "ui.resizable_window.set_has_header_method": _sym_member("Core.UILogic.Components", "ResizableWindow", "set_hasHeader", "method"),
    "ui.resizable_window.set_header_show_close_method": _sym_member("Core.UILogic.Components", "ResizableWindow", "set_headerShowCloseButton", "method"),
    "ui.resizable_window.set_header_title_method": _sym_member("Core.UILogic.Components", "ResizableWindow", "set_headerTitle", "method"),
    "ui.resizable_window.set_horiz_resizable_method": _sym_member("Core.UILogic.Components", "ResizableWindow", "set_horizontalResizable", "method"),
    "ui.resizable_window.set_is_ui_locked_method": _sym_member("Core.UILogic.Components", "ResizableWindow", "set_isUILocked", "method"),
    "ui.resizable_window.set_vert_resizable_method": _sym_member("Core.UILogic.Components", "ResizableWindow", "set_verticalResizable", "method"),
    "ui.window_figma.get_close_button_method": _sym_member("Core.UILogic.Components.Figma", "WindowFigma", "get_closeButton", "method"),
    "ui.window_figma.set_has_shadow_method": _sym_member("Core.UILogic.Components.Figma", "WindowFigma", "set_hasShadow", "method"),
    "ui.window_figma.set_is_movable_method": _sym_member("Core.UILogic.Components.Figma", "WindowFigma", "set_isMovable", "method"),
    "ui.window_figma.set_show_close_method": _sym_member("Core.UILogic.Components.Figma", "WindowFigma", "set_showCloseButton", "method"),
    "ui.window_figma.set_title_method": _sym_member("Core.UILogic.Components.Figma", "WindowFigma", "set_title", "method"),
    # UI Elements (17 UXML selectors)
    "ui.element.party_toggle": _sym_element("tg_party"),
    "ui.element.chat_toggle": _sym_element("tg_chat"),
    "ui.element.experience_toggle": _sym_element("tg_xp"),
    "ui.element.character_preview": _sym_element("ed_main"),
    "ui.element.character_pedestal": _sym_element("socle"),
    "ui.element.character_header": _sym_element("CharacterHeader_Container"),
    "ui.element.character_name": _sym_element("lbl_name"),
    "ui.element.widget_menu": _sym_element("ctr_widgetMenu"),
    "ui.element.maximize_button": _sym_element("btn_maximize"),
    "ui.element.bug_button": _sym_element("btn_bug"),
    "ui.element.subscription_button": _sym_element("btn_abo"),
    "ui.element.menu_button": _sym_element("btn_menu"),
    "ui.element.options_button": _sym_element("btn_options"),
    "ui.element.pause_menu": _sym_element("PauseMenu"),
    "ui.element.pre_game_menu": _sym_element("preGameMainMenu"),
    "ui.element.main_menu": _sym_element("MainMenu"),
    "ui.element.modal_cover": _sym_element("txt_modalCover"),
}

SHARED_OPTION_FIELDS: Tuple[Tuple[str, str], ...] = (
    # Graphics / Display / Performance
    ("fps", "integer"),
    ("vsync", "boolean"),
    ("windowDisplayMode", "integer"),
    ("windowResolutionMode", "integer"),
    ("directXVersion", "integer"),
    ("hdrEnabled", "boolean"),
    ("antiAliasingMode", "integer"),
    ("msaaQuality", "integer"),
    ("smaaQuality", "integer"),
    ("dofusQuality", "integer"),
    ("currentTexturePack", "integer"),
    ("renderingScale", "slider"),
    ("maxEffectCount", "integer"),
    ("allowAnimShake", "boolean"),
    # Audio
    ("volumeGlobal", "slider"),
    ("volumeMenu", "slider"),
    ("volumeAmbiance", "slider"),
    ("volumeBarks", "slider"),
    ("volumeSfx", "slider"),
    ("volumeMusic", "slider"),
    ("playSoundAtTurnStart", "boolean"),
    ("playSoundOnPrivateMessage", "boolean"),
    ("playSoundOnTeamMessage", "boolean"),
    ("playSoundOnGuildMessage", "boolean"),
    ("playSoundOnAllianceMessage", "boolean"),
    ("playSoundOnPartyMessage", "boolean"),
    # UI / Theme / Scale / Snapping / Notifications / Chat
    ("currentTheme", "integer"),
    ("globalFontSize", "integer"),
    ("uiScale", "integer"),
    ("useDefaultScale", "boolean"),
    ("displayBreedPictoForWindow", "boolean"),
    ("windowTransparency", "boolean"),
    ("lockUI", "boolean"),
    ("snappingDistance", "slider"),
    ("snappingGap", "slider"),
    ("notificationsAlphaWindows", "boolean"),
    ("notificationsMode", "integer"),
    ("notificationsDisplayDuration", "integer"),
    ("channelLocked", "boolean"),
    ("displayTime", "boolean"),
    ("displayShortcut", "boolean"),
    ("displayInfoPrefix", "boolean"),
    ("chatShowDamageElementIcon", "boolean"),
    ("displaySlaveUIs", "boolean"),
    ("updateUiFromSlaves", "boolean"),
    ("mapArrowColor", "integer"),
    # World / Gameplay / Visuals
    ("swipeToSwitchMap", "boolean"),
    ("swipeHorizontalSwitch", "boolean"),
    ("swipeVerticalSwitch", "boolean"),
    ("swipeSensitivity", "slider"),
    ("allowMapEffects", "boolean"),
    ("displayAuras", "boolean"),
    ("alwaysShowAuraOnFront", "boolean"),
    ("showEveryMonsters", "boolean"),
    ("keepRideName", "boolean"),
    ("recipeShowConditionalCraft", "boolean"),
    ("recipePossibleOnlyCraft", "boolean"),
)


# ---------------------------------------------------------------------------
# 2. Fast x64 call-graph helper (for Obfuz dead-code clone & call-target checks)
# ---------------------------------------------------------------------------

class BinaryCallHelper:
    """Lightweight x64 direct-call scanner on GameAssembly.dll (no capstone needed)."""

    def __init__(self, pe: Optional[PeImage], idx: DumpIndex) -> None:
        self.pe = pe
        self._rva_sorted: List[int] = []
        self._rva_to_end: Dict[int, int] = {}
        self._callees_cache: Dict[int, Set[int]] = {}
        self._caller_counts: Optional[Counter[int]] = None
        if pe is not None:
            rvas = sorted({
                m.rva for c in idx.classes for m in c.methods if m.rva > 0
            })
            self._rva_sorted = rvas
            for i, r in enumerate(rvas):
                nxt = rvas[i + 1] if i + 1 < len(rvas) else r + 0x2000
                self._rva_to_end[r] = min(nxt, r + 0x4000)

    def callees(self, rva: int) -> Set[int]:
        if self.pe is None or rva <= 0:
            return set()
        cached = self._callees_cache.get(rva)
        if cached is not None:
            return cached
        end = self._rva_to_end.get(rva, rva + 0x1000)
        size = max(0, min(end - rva, 0x4000))
        code = self.pe.read_rva(rva, size) if size > 0 else b""
        out: Set[int] = set()
        i = 0
        limit = len(code) - 5
        while i <= limit:
            op = code[i]
            if op == 0xE8 or op == 0xE9:
                disp = struct.unpack_from("<i", code, i + 1)[0]
                target = rva + i + 5 + disp
                if target in self._rva_to_end:
                    out.add(target)
                    i += 5
                    continue
            i += 1
        self._callees_cache[rva] = out
        return out

    def count_direct_callers(self, target_rvas: Sequence[int]) -> Dict[int, int]:
        """Count direct E8/E9/JMP/CALL references to target_rvas across .text / executable sections."""
        targets = {r for r in target_rvas if r > 0}
        counts = {r: 0 for r in targets}
        if self.pe is None or not targets:
            return counts
        if self._caller_counts is None:
            # Build once on demand only if needed: scan methods around known RVAs
            self._caller_counts = Counter()
            for rva in self._rva_sorted:
                for tgt in self.callees(rva):
                    self._caller_counts[tgt] += 1
        for r in targets:
            counts[r] = self._caller_counts.get(r, 0)
        return counts


# ---------------------------------------------------------------------------
# 3. Structural helpers
# ---------------------------------------------------------------------------

def _meta_name(dump_name: str) -> str:
    """Convert dump.cs class name (e.g. `gpd<a>` or `gpd.bhie<a>`) to IL2CPP metadata short name."""
    if "." in dump_name:
        _, inner = dump_name.rsplit(".", 1)
        # Nested type inside generic outer class does NOT carry generic arity suffix in metadata.
        # Keep compiler-generated names like `<ApplySkinList>d__269` intact.
        if inner.endswith(">") and "<" in inner:
            return inner.split("<", 1)[0]
        return inner
    if dump_name.endswith(">") and "<" in dump_name and not dump_name.startswith("<"):
        base = dump_name.split("<", 1)[0]
        inner = dump_name[len(base) + 1 : -1]
        depth = 0
        arity = 1
        for ch in inner:
            if ch == "<":
                depth += 1
            elif ch == ">":
                depth -= 1
            elif ch == "," and depth == 0:
                arity += 1
        return f"{base}`{arity}"
    return dump_name


def _strip_gen(t: str) -> str:
    return t.split("<", 1)[0]


def _pick_one(items: Sequence[Any], desc: str) -> Any:
    if len(items) != 1:
        names = [getattr(x, "name", repr(x)) for x in items[:8]]
        raise RuntimeError(f"Expected unique match for {desc}, found {len(items)}: {names}")
    return items[0]


def _base_alpha_index(name: str) -> int:
    """Bijective base-26 index of lowercase obfuscated identifier (a=1..z=26, aa=27..)."""
    if not name or not name.isascii() or not name.isalpha() or not name.islower():
        return -1
    val = 0
    for ch in name:
        val = val * 26 + (ord(ch) - ord("a") + 1)
    return val


def _pick_live_method(
    cls: ClassDef,
    candidates: Sequence[MethodDef],
    calls: BinaryCallHelper,
    desc: str,
) -> MethodDef:
    """Prefer live method (non-Obfuz clone) using caller count and sequential identifier cluster."""
    if not candidates:
        raise RuntimeError(f"No candidate methods for {desc} on {cls.name}")
    if len(candidates) == 1:
        return candidates[0]
    # 1. Prefer candidates belonging to the class's dominant obfuscated name run.
    all_vals = sorted(_base_alpha_index(m.name) for m in cls.methods if _base_alpha_index(m.name) > 0)
    median_val = all_vals[len(all_vals) // 2] if all_vals else 0
    in_cluster_cands = [
        m for m in candidates
        if _base_alpha_index(m.name) > 0 and median_val > 0 and abs(_base_alpha_index(m.name) - median_val) <= 60
    ]
    if len(in_cluster_cands) == 1:
        return in_cluster_cands[0]
    pool = in_cluster_cands if in_cluster_cands else list(candidates)
    caller_map = calls.count_direct_callers([m.rva for m in pool])
    return max(
        pool,
        key=lambda m: (
            1 if caller_map.get(m.rva, 0) > 0 else 0,
            caller_map.get(m.rva, 0),
            -(m.rva if m.rva > 0 else 1 << 60),
            -_base_alpha_index(m.name) if _base_alpha_index(m.name) > 0 else -10**9,
        ),
    )


def _find_nested(idx: DumpIndex, outer_ns: str, outer_name: str, prefix: str) -> ClassDef:
    outer_base = _strip_gen(outer_name)
    matches = [
        c for c in idx.classes
        if c.namespace == outer_ns and c.name.startswith(f"{outer_base}.{prefix}")
    ]
    return _pick_one(matches, f"nested {outer_ns}.{outer_base}.{prefix}*")


def _has_nested_prefix(idx: DumpIndex, cls: ClassDef, prefix: str) -> bool:
    base = _strip_gen(cls.name)
    for c in idx.classes:
        if c.namespace == cls.namespace and c.name.startswith(f"{base}.{prefix}"):
            return True
    return False


# ---------------------------------------------------------------------------
# 4. Main structural resolver (all 354 semantic symbols)
# ---------------------------------------------------------------------------

def resolve_all_symbols(
    idx: DumpIndex,
    pe: Optional[PeImage] = None,
) -> Tuple[Dict[str, Dict[str, str]], Dict[str, str]]:
    """Resolve all 354 semantic symbols structurally.

    Returns (symbols_dict, anchor_map_obf_to_role).
    """
    calls = BinaryCallHelper(pe, idx)
    syms: Dict[str, Dict[str, str]] = {k: dict(v) for k, v in PUBLIC_SYMBOLS.items()}

    # Build fast nested-prefix index: (ns, outer_base) -> list[ClassDef]
    nested_by_outer: Dict[Tuple[str, str], List[ClassDef]] = {}
    for c in idx.classes:
        if "." in c.name:
            ob = c.name.rsplit(".", 1)[0]
            nested_by_outer.setdefault((c.namespace, ob), []).append(c)

    def nested_of(cls: ClassDef) -> List[ClassDef]:
        return nested_by_outer.get((cls.namespace, _strip_gen(cls.name)), [])

    def has_nested(cls: ClassDef, prefix: str) -> bool:
        b = _strip_gen(cls.name) + "." + prefix
        return any(n.name.startswith(b) for n in nested_of(cls))

    def find_class(ns: str, name: str) -> ClassDef:
        c = idx.by_key.get((ns, name))
        if c is None:
            raise RuntimeError(f"Public class not found: {ns}.{name}")
        return c

    def const_strings(cls: ClassDef) -> Set[str]:
        out: Set[str] = set()
        for f in cls.fields:
            if f.is_const and isinstance(f.const_value, str):
                v = f.const_value
                if len(v) >= 2 and v[0] == '"' and v[-1] == '"':
                    v = v[1:-1]
                out.add(v)
        return out

    root_classes = [c for c in idx.classes if c.namespace == "" and "." not in c.name]

    # --- Core anchors from unobfuscated classes ---
    comp_base = find_class("Core.Engine.Compositor", "Compositor")
    game_comp = find_class("Core.Engine.Compositor", "GameCompositor")
    cached_data = find_class("Core.Services.Player.OptionsService", "CachedDataService")

    bus_iface = _pick_one([f for f in cached_data.fields if f.name == "m_bus"], "CachedDataService.m_bus").type_name

    # session.compositor.bus_field & registry_field
    comp_bus_f = _pick_one([f for f in game_comp.fields if not f.is_static and f.type_name == bus_iface], "GameCompositor bus field")
    syms["session.compositor.bus_field"] = _sym_member("Core.Engine.Compositor", "GameCompositor", comp_bus_f.name, "field")

    comp_reg_f = _pick_one(
        [
            f for f in comp_base.fields
            if not f.is_static and f.type_name.startswith("Dictionary<Type, ")
            and f.type_name[len("Dictionary<Type, ") : -1] in cached_data.parents
        ],
        "Compositor registry field",
    )
    syms["session.compositor.registry_field"] = _sym_member("Core.Engine.Compositor", "Compositor", comp_reg_f.name, "field")
    base_svc_iface = comp_reg_f.type_name[len("Dictionary<Type, ") : -1]

    # session.event_bus.*
    event_bus_cls = _pick_one(
        [c for c in root_classes if bus_iface in c.parents and has_nested(c, "<PrepareProcessEnqueued>d__")],
        "session.event_bus.type",
    )
    syms["session.event_bus.type"] = _sym_type("", event_bus_cls.name)

    net_dispatch_m = _pick_one(
        [
            m for m in event_bus_cls.methods
            if not m.is_static and m.ret_type == "void" and len(m.param_types) == 4
            and m.param_types[0] == "Type" and m.param_types[1] == "IMessage"
        ],
        "session.event_bus.network_dispatch_method",
    )
    syms["session.event_bus.network_dispatch_method"] = _sym_member("", event_bus_cls.name, net_dispatch_m.name, "method")

    pq_methods = [
        m for m in event_bus_cls.methods
        if not m.is_static and m.ret_type == "void" and len(m.param_types) == 0
        and m.slot is None and is_obfuscated_ident(m.name)
        and m.name not in {".ctor", ".cctor"}
    ]
    # Keep the 4 queue-drain clones (identical size/body, non-virtual, non-interface).
    # In case there are extra helper 0-arg voids, prefer those calling Queue.Dequeue or sharing same body length.
    if len(pq_methods) > 4 and pe is not None:
        # Filter to methods calling another method or matching the largest identical-size group of 4.
        by_len: Dict[int, List[MethodDef]] = {}
        for m in pq_methods:
            end = calls._rva_to_end.get(m.rva, m.rva)
            by_len.setdefault(end - m.rva, []).append(m)
        group4 = [g for g in by_len.values() if len(g) >= 4]
        if group4:
            pq_methods = sorted(group4, key=len, reverse=True)[0][:4]
    if len(pq_methods) < 4:
        raise RuntimeError(f"Expected 4 process_queue methods on {event_bus_cls.name}, got {[m.name for m in pq_methods]}")
    pq_methods = pq_methods[:4]
    syms["session.event_bus.process_queue_method"] = _sym_member("", event_bus_cls.name, pq_methods[0].name, "method")
    syms["session.event_bus.process_queue_alt1_method"] = _sym_member("", event_bus_cls.name, pq_methods[1].name, "method")
    syms["session.event_bus.process_queue_alt2_method"] = _sym_member("", event_bus_cls.name, pq_methods[2].name, "method")
    syms["session.event_bus.process_queue_alt3_method"] = _sym_member("", event_bus_cls.name, pq_methods[3].name, "method")

    # session.connection.*
    conn_cls = _pick_one(
        [c for c in root_classes if has_nested(c, "<WaitForReloginToken>d__")],
        "session.connection.type",
    )
    syms["session.connection.type"] = _sym_type("", conn_cls.name)
    conn_bus_f = _pick_one([f for f in conn_cls.fields if not f.is_static and f.type_name == bus_iface], "connection bus field")
    syms["session.connection.bus_field"] = _sym_member("", conn_cls.name, conn_bus_f.name, "field")

    # session.network_manager.* & session.transport.*
    net_mgr_cls = _pick_one(
        [
            c for c in root_classes
            if base_svc_iface in c.parents
            and any("DisconnectionReason" in f.type_name for f in c.fields)
            and any(len([x for x in c.fields if not x.is_static and x.type_name != bus_iface]) >= 5 for _ in [0])
        ],
        "session.network_manager.type",
    )
    syms["session.network_manager.type"] = _sym_type("", net_mgr_cls.name)

    net_mgr_ifaces = set(net_mgr_cls.parents) - {base_svc_iface}
    conn_net_f = _pick_one(
        [f for f in conn_cls.fields if not f.is_static and f.type_name in net_mgr_ifaces],
        "session.connection.network_manager_field",
    )
    syms["session.connection.network_manager_field"] = _sym_member("", conn_cls.name, conn_net_f.name, "field")

    # Transport base class: common parent of the 3 transport fields on net_mgr_cls
    transport_cls = _pick_one(
        [
            c for c in root_classes
            if any(f.type_name == "IChannel" for f in c.fields)
            and has_nested(c, "<ConnectAsync>d__")
            and has_nested(c, "<DisconnectAsync>d__")
        ],
        "session.transport.type",
    )
    syms["session.transport.type"] = _sym_type("", transport_cls.name)
    transport_bus_f = _pick_one([f for f in transport_cls.fields if not f.is_static and f.type_name == bus_iface], "transport bus field")
    transport_chan_f = _pick_one([f for f in transport_cls.fields if not f.is_static and f.type_name == "IChannel"], "transport channel field")
    syms["session.transport.bus_field"] = _sym_member("", transport_cls.name, transport_bus_f.name, "field")
    syms["session.transport.channel_field"] = _sym_member("", transport_cls.name, transport_chan_f.name, "field")

    # Transport subclasses on net_mgr_cls: auth (2-arg .ctor), game (3-arg .ctor, wrapped by single-server router), interserver
    transport_fields = [
        f for f in net_mgr_cls.fields
        if not f.is_static and ("", f.type_name) in idx.by_key
        and transport_cls.name in idx.by_key[("", f.type_name)].parents
    ]
    # Game transport (gxe) has a 3-arg .ctor and is uniquely referenced by a dedicated router class
    # that references no other transport subclass (unlike interserver transport gxf).
    all_transport_types = {f.type_name for f in transport_fields}
    game_tf = [
        f for f in transport_fields
        if any(m.name == ".ctor" and len(m.param_types) == 3 for m in idx.by_key[("", f.type_name)].methods)
        and any(
            {cf.type_name for cf in rc.fields} & all_transport_types == {f.type_name}
            for rc in root_classes if rc.name != net_mgr_cls.name
        )
    ]
    game_transport_f = _pick_one(game_tf, "session.network_manager.game_transport_field")
    syms["session.network_manager.game_transport_field"] = _sym_member("", net_mgr_cls.name, game_transport_f.name, "field")

    # Transport methods: is_connected (first 0-arg bool slot) & disconnect (0-arg void interface slot starting DisconnectAsync)
    trans_bool_slot_methods = [
        m for m in transport_cls.methods
        if not m.is_static and m.ret_type == "bool" and len(m.param_types) == 0 and m.slot is not None
    ]
    trans_is_conn_m = min(trans_bool_slot_methods, key=lambda m: m.slot)
    syms["session.transport.is_connected_method"] = _sym_member("", transport_cls.name, trans_is_conn_m.name, "method")

    trans_void_slot_methods = [
        m for m in transport_cls.methods
        if not m.is_static and m.ret_type == "void" and len(m.param_types) == 0 and m.slot is not None
        and is_obfuscated_ident(m.name)
    ]
    trans_disc_m = _pick_one(trans_void_slot_methods, "session.transport.disconnect_method")
    syms["session.transport.disconnect_method"] = _sym_member("", transport_cls.name, trans_disc_m.name, "method")

    # session.options.container_save_method on OptionsContainerJson`1
    opt_container_base = _pick_one(
        [c for c in idx.classes if c.namespace == "Core.Engine.OptionJSON" and _meta_name(c.name) == "OptionsContainerJson`1"],
        "OptionsContainerJson`1",
    )
    opt_save_m = _pick_one(
        [
            m for m in opt_container_base.methods
            if not m.is_static and m.ret_type == "void" and len(m.param_types) == 0
            and m.slot is not None and is_obfuscated_ident(m.name)
        ],
        "session.options.container_save_method",
    )
    syms["session.options.container_save_method"] = _sym_member(
        "Core.Engine.OptionJSON", "OptionsContainerJson`1", opt_save_m.name, "method"
    )

    # session.collection.pool_type from ShopPage.s_articlePool
    shop_page = find_class("Core.UILogic.Web.Shop.ShopNew", "ShopPage")
    pool_f = _pick_one([f for f in shop_page.fields if f.name == "s_articlePool"], "ShopPage.s_articlePool")
    pool_base = _strip_gen(pool_f.type_name)
    pool_cls = _pick_one([c for c in root_classes if _strip_gen(c.name) == pool_base], "session.collection.pool_type")
    syms["session.collection.pool_type"] = _sym_type("", _meta_name(pool_cls.name))

    # session.launcher_service.*
    launcher_cls = _pick_one(
        [c for c in root_classes if has_nested(c, "<RequestZaapLanguage>d__") and has_nested(c, "<GetAuthenticationToken>d__")],
        "session.launcher_service.type",
    )
    syms["session.launcher_service.type"] = _sym_type("", launcher_cls.name)
    launcher_bus_f = _pick_one([f for f in launcher_cls.fields if not f.is_static and f.type_name == bus_iface], "launcher bus field")
    syms["session.launcher_service.bus_field"] = _sym_member("", launcher_cls.name, launcher_bus_f.name, "field")

    # session.ui_layers.* & session.ui_layer.*
    ui_layers_cls = _pick_one(
        [
            c for c in root_classes
            if "RootLayer" in const_strings(c)
            and sum(1 for f in c.fields if f.is_static and f.type_name == "Layer") == 10
        ],
        "session.ui_layers.type",
    )
    syms["session.ui_layers.type"] = _sym_type("", ui_layers_cls.name)
    ui_layers_bus_f = _pick_one([f for f in ui_layers_cls.fields if not f.is_static and f.type_name == bus_iface], "ui_layers bus field")
    ui_layers_list_f = _pick_one([f for f in ui_layers_cls.fields if f.is_static and f.type_name == "List<Layer>"], "ui_layers list field")
    layer_slots = sorted(
        [f for f in ui_layers_cls.fields if f.is_static and f.type_name == "Layer"],
        key=lambda f: (f.offset if f.offset >= 0 else f.index, f.index),
    )
    syms["session.ui_layers.bus_field"] = _sym_member("", ui_layers_cls.name, ui_layers_bus_f.name, "field")
    syms["session.ui_layers.list_field"] = _sym_member("", ui_layers_cls.name, ui_layers_list_f.name, "field")
    for i, lf in enumerate(layer_slots):
        syms[f"session.ui_layers.layer_{i}_field"] = _sym_member("", ui_layers_cls.name, lf.name, "field")

    add_view_m = _pick_one(
        [
            m for m in ui_layers_cls.methods
            if not m.is_static and m.ret_type == "void" and len(m.param_types) == 2
            and m.param_types[0] == "Layer"
        ],
        "session.ui_layers.add_view_method",
    )
    syms["session.ui_layers.add_view_method"] = _sym_member("", ui_layers_cls.name, add_view_m.name, "method")

    # ui_layers init / clear / hud_visibility:
    # init_layers_method calls GameObject.FindWithTag; clear_layers_method is the other live 0-arg void;
    # hud_visibility_method is the live 1-arg void.
    go_cls = find_class("UnityEngine", "GameObject")
    find_tag_rvas = {m.rva for m in go_cls.methods if m.name == "FindWithTag" and m.rva > 0}
    zero_void_ui = [
        m for m in ui_layers_cls.methods
        if not m.is_static and m.ret_type == "void" and len(m.param_types) == 0
        and m.slot is None and is_obfuscated_ident(m.name)
    ]
    init_cands = [m for m in zero_void_ui if calls.callees(m.rva) & find_tag_rvas] if pe else []
    if len(init_cands) == 1:
        init_layers_m = init_cands[0]
    else:
        # Earliest sequential method in the main cluster before clear_layers
        init_layers_m = sorted(zero_void_ui, key=lambda m: m.index)[0]
    clear_cands = [m for m in zero_void_ui if m.name != init_layers_m.name]
    clear_layers_m = _pick_live_method(ui_layers_cls, clear_cands, calls, "session.ui_layers.clear_layers_method")

    one_void_ui = [
        m for m in ui_layers_cls.methods
        if not m.is_static and m.ret_type == "void" and len(m.param_types) == 1
        and m.param_types[0] != "VisualElement"
        and m.slot is None and is_obfuscated_ident(m.name)
    ]
    hud_vis_m = _pick_live_method(ui_layers_cls, one_void_ui, calls, "session.ui_layers.hud_visibility_method")
    syms["session.ui_layers.init_layers_method"] = _sym_member("", ui_layers_cls.name, init_layers_m.name, "method")
    syms["session.ui_layers.clear_layers_method"] = _sym_member("", ui_layers_cls.name, clear_layers_m.name, "method")
    syms["session.ui_layers.hud_visibility_method"] = _sym_member("", ui_layers_cls.name, hud_vis_m.name, "method")

    ui_layer_cls = find_class("Core.Services.UI.Common", "Layer")
    layer_order_f = _pick_one([f for f in ui_layer_cls.fields if not f.is_static and f.type_name == "int"], "Layer order field")
    layer_name_f = _pick_one([f for f in ui_layer_cls.fields if not f.is_static and f.type_name == "string"], "Layer name field")
    syms["session.ui_layer.order_field"] = _sym_member("Core.Services.UI.Common", "Layer", layer_order_f.name, "field")
    syms["session.ui_layer.name_field"] = _sym_member("Core.Services.UI.Common", "Layer", layer_name_f.name, "field")

    # session.ui_tracker.*
    ui_tracker_cls = _pick_one(
        [
            c for c in root_classes
            if "BonusEffect" in const_strings(c) and "MalusEffect" in const_strings(c)
            and any(f.is_static and f.type_name == "UIDocument" for f in c.fields)
        ],
        "session.ui_tracker.type",
    )
    syms["session.ui_tracker.type"] = _sym_type("", ui_tracker_cls.name)
    doc_f = _pick_one([f for f in ui_tracker_cls.fields if f.is_static and f.type_name == "UIDocument"], "ui_tracker document field")
    ve_static_fields = sorted(
        [f for f in ui_tracker_cls.fields if f.is_static and not f.is_readonly and f.type_name == "VisualElement"],
        key=lambda f: (f.offset if f.offset >= 0 else f.index, f.index),
    )
    if len(ve_static_fields) != 2:
        raise RuntimeError(f"Expected 2 mutable static VisualElement fields on {ui_tracker_cls.name}, got {len(ve_static_fields)}")
    active_ve_f, root_ve_f = ve_static_fields[0], ve_static_fields[1]
    syms["session.ui_tracker.document_field"] = _sym_member("", ui_tracker_cls.name, doc_f.name, "field")
    syms["session.ui_tracker.root_field"] = _sym_member("", ui_tracker_cls.name, root_ve_f.name, "field")
    syms["session.ui_tracker.active_element_field"] = _sym_member("", ui_tracker_cls.name, active_ve_f.name, "field")

    # session.view_hub.* & session.view_loader.*
    view_hub_cls = _pick_one(
        [
            c for c in root_classes
            if "<" in c.name and has_nested(c, "<SetUiAccordingToPresetAfterFrame>d__")
        ],
        "session.view_hub.base_type",
    )
    view_hub_meta = _meta_name(view_hub_cls.name)
    syms["session.view_hub.base_type"] = _sym_type("", view_hub_meta)
    vh_bus_f = _pick_one([f for f in view_hub_cls.fields if not f.is_static and f.type_name == bus_iface], "view_hub bus field")
    vh_def_layer_m = _pick_one(
        [m for m in view_hub_cls.methods if not m.is_static and m.ret_type == "Layer" and len(m.param_types) == 0],
        "view_hub default_layer_method",
    )
    syms["session.view_hub.bus_field"] = _sym_member("", view_hub_meta, vh_bus_f.name, "field")
    syms["session.view_hub.default_layer_method"] = _sym_member("", view_hub_meta, vh_def_layer_m.name, "method")

    vl_closure_cls = _pick_one(
        [
            n for n in nested_of(view_hub_cls)
            if any(f.type_name == "Layer" for f in n.fields)
            and any(_strip_gen(f.type_name) == _strip_gen(view_hub_cls.name) for f in n.fields)
            and any(f.type_name == "CancellationTokenSource" for f in n.fields)
        ],
        "session.view_loader.closure_type",
    )
    vl_meta = _meta_name(vl_closure_cls.name)
    vl_hub_f = _pick_one([f for f in vl_closure_cls.fields if _strip_gen(f.type_name) == _strip_gen(view_hub_cls.name)], "view_loader hub field")
    vl_layer_f = _pick_one([f for f in vl_closure_cls.fields if f.type_name == "Layer"], "view_loader layer field")
    syms["session.view_loader.closure_type"] = _sym_type("", vl_meta)
    syms["session.view_loader.hub_field"] = _sym_member("", vl_meta, vl_hub_f.name, "field")
    syms["session.view_loader.layer_field"] = _sym_member("", vl_meta, vl_layer_f.name, "field")

    # session.trade_hub.type
    trade_hub_cls = _pick_one(
        [
            c for c in root_classes
            if any(_strip_gen(p) == _strip_gen(view_hub_cls.name) for p in c.parents)
            and any(f.is_static and f.type_name == "List<AuctionHouseItemsList>" for f in c.fields)
        ],
        "session.trade_hub.type",
    )
    syms["session.trade_hub.type"] = _sym_type("", trade_hub_cls.name)

    # session.map_service.*, session.map_renderer.*, session.camera_service.*
    map_svc_cls = _pick_one(
        [
            c for c in root_classes
            if "mapLock" in const_strings(c) and has_nested(c, "<LoadMap>d__") and has_nested(c, "<PreLoadMap>d__")
        ],
        "session.map_service.type",
    )
    syms["session.map_service.type"] = _sym_type("", map_svc_cls.name)
    map_svc_bus_fields = sorted(
        [f for f in map_svc_cls.fields if not f.is_static and f.type_name == bus_iface],
        key=lambda f: (f.offset if f.offset >= 0 else f.index, f.index),
    )
    syms["session.map_service.bus_field"] = _sym_member("", map_svc_cls.name, map_svc_bus_fields[0].name, "field")
    tiles_parent_f = _pick_one([f for f in map_svc_cls.fields if f.is_static and f.type_name == "GameObject"], "map_service tiles_parent_field")
    syms["session.map_service.tiles_parent_field"] = _sym_member("", map_svc_cls.name, tiles_parent_f.name, "field")
    cells_f = _pick_one([f for f in map_svc_cls.fields if not f.is_static and f.type_name == "IInteractiveCellService"], "map_service cells_field")
    syms["session.map_service.cells_field"] = _sym_member("", map_svc_cls.name, cells_f.name, "field")

    map_rend_cls = _pick_one(
        [
            c for c in root_classes
            if "MainWindNoise" in const_strings(c) and "SwingNoise" in const_strings(c)
        ],
        "session.map_renderer.type",
    )
    syms["session.map_renderer.type"] = _sym_type("", map_rend_cls.name)
    map_svc_rend_f = _pick_one([f for f in map_svc_cls.fields if not f.is_static and f.type_name == map_rend_cls.name], "map_service renderer_field")
    syms["session.map_service.renderer_field"] = _sym_member("", map_svc_cls.name, map_svc_rend_f.name, "field")

    load_cam_m = _pick_one(
        [m for m in map_rend_cls.methods if not m.is_static and m.ret_type == "UniTask" and m.param_types == ("Camera",)],
        "map_renderer load_camera_method",
    )
    syms["session.map_renderer.load_camera_method"] = _sym_member("", map_rend_cls.name, load_cam_m.name, "method")

    pp_svc_cls = find_class("AleCore.Services", "PostProcessService")
    pp_upd_rvas = {m.rva for m in pp_svc_cls.methods if m.name == "UpdatePostProcess" and m.rva > 0}
    mr_zero_void = [
        m for m in map_rend_cls.methods
        if not m.is_static and m.ret_type == "void" and len(m.param_types) == 0 and is_obfuscated_ident(m.name)
    ]
    env_cands = [m for m in mr_zero_void if calls.callees(m.rva) & pp_upd_rvas] if pe else mr_zero_void
    apply_env_m = _pick_live_method(map_rend_cls, env_cands or mr_zero_void, calls, "map_renderer apply_environment_method")
    syms["session.map_renderer.apply_environment_method"] = _sym_member("", map_rend_cls.name, apply_env_m.name, "method")

    mr_root_f = _pick_one([f for f in map_rend_cls.fields if not f.is_static and f.type_name == "GameObject"], "map_renderer root_object_field")
    syms["session.map_renderer.root_object_field"] = _sym_member("", map_rend_cls.name, mr_root_f.name, "field")

    cam_svc_cls = _pick_one(
        [c for c in root_classes if has_nested(c, "<CreateCamera>d__") and any(not f.is_static and f.type_name == "Camera" for f in c.fields)],
        "session.camera_service.type",
    )
    syms["session.camera_service.type"] = _sym_type("", cam_svc_cls.name)
    cam_svc_f = _pick_one([f for f in cam_svc_cls.fields if not f.is_static and f.type_name == "Camera"], "camera_service camera_field")
    syms["session.camera_service.camera_field"] = _sym_member("", cam_svc_cls.name, cam_svc_f.name, "field")

    # session.map_transition.* & rendering.features / pipeline
    cam_ifaces = set(cam_svc_cls.parents) - {base_svc_iface}
    map_trans_cls = _pick_one(
        [c for c in root_classes if any(not f.is_static and f.type_name == "MapTransition" for f in c.fields)],
        "map_transition owner class",
    )
    mt_cam_f = _pick_one([f for f in map_trans_cls.fields if not f.is_static and f.type_name in cam_ifaces], "map_transition camera_field")
    mt_view_f = _pick_one([f for f in map_trans_cls.fields if not f.is_static and f.type_name == "MapTransition"], "map_transition view_field")
    syms["session.map_transition.camera_field"] = _sym_member("", map_trans_cls.name, mt_cam_f.name, "field")
    syms["session.map_transition.view_field"] = _sym_member("", map_trans_cls.name, mt_view_f.name, "field")

    mt_prep_m = _pick_one(
        [m for m in map_trans_cls.methods if not m.is_static and m.ret_type == "void" and len(m.param_types) == 0 and m.slot is not None and is_obfuscated_ident(m.name)],
        "map_transition prepare_method",
    )
    mt_tween_methods = sorted(
        [m for m in map_trans_cls.methods if not m.is_static and m.ret_type == "void" and m.param_types == ("TweenCallback",) and m.slot is not None],
        key=lambda m: m.slot,
    )
    if len(mt_tween_methods) < 2:
        raise RuntimeError(f"Expected >=2 TweenCallback slot methods on {map_trans_cls.name}")
    syms["session.map_transition.prepare_method"] = _sym_member("", map_trans_cls.name, mt_prep_m.name, "method")
    syms["session.map_transition.start_method"] = _sym_member("", map_trans_cls.name, mt_tween_methods[0].name, "method")
    syms["session.map_transition.completion_method"] = _sym_member("", map_trans_cls.name, mt_tween_methods[1].name, "method")

    # Render features static helper class (gky) + nested enum (gkx)
    rf_cls = _pick_one(
        [
            c for c in root_classes
            if has_nested(c, "<ReinitRenderPipelineAsset>d__")
            and any(f.is_static and f.type_name == "UniversalRenderPipelineAsset" for f in c.fields)
        ],
        "render features static class",
    )
    rf_dict_f = _pick_one(
        [f for f in rf_cls.fields if f.is_static and f.type_name.startswith("Dictionary<") and "ScriptableRendererFeature>" in f.type_name],
        "session.map_transition.features_field",
    )
    syms["session.map_transition.features_field"] = _sym_member("", rf_cls.name, rf_dict_f.name, "field")
    rf_enum_full = rf_dict_f.type_name[len("Dictionary<") : rf_dict_f.type_name.index(",")]
    rf_enum_cls = _pick_one([c for c in nested_of(rf_cls) if c.name == rf_enum_full or _meta_name(c.name) == rf_enum_full.split(".")[-1]], "render feature key enum")
    rf_enum_meta = _meta_name(rf_enum_cls.name)
    rf_key_f = _pick_one([f for f in rf_enum_cls.fields if f.is_const and str(f.const_value) == "2"], "session.map_transition.feature_key_field (value=2)")
    syms["session.map_transition.feature_key_field"] = _sym_member("", rf_enum_meta, rf_key_f.name, "field")

    # rendering.features.set_world_passes_method vs rendering.pipeline.reinit_method on rf_cls
    gs_cls = find_class("UnityEngine.Rendering", "GraphicsSettings")
    gs_def_rp_rvas = {m.rva for m in gs_cls.methods if m.name == "get_defaultRenderPipeline" and m.rva > 0}
    reinit_sm = _pick_one([n for n in nested_of(rf_cls) if "<ReinitRenderPipelineAsset>d__" in n.name], "ReinitRenderPipelineAsset SM")
    reinit_starters = {
        m.rva for m in rf_cls.methods
        if m.is_static and m.ret_type == "UniTask" and len(m.param_types) == 0 and m.rva > 0
    }
    rf_bool_methods = [
        m for m in rf_cls.methods
        if m.is_static and m.ret_type == "void" and m.param_types == ("bool",) and is_obfuscated_ident(m.name)
    ]
    reinit_cands = [m for m in rf_bool_methods if calls.callees(m.rva) & (gs_def_rp_rvas | reinit_starters)] if pe else []
    reinit_m = _pick_one(reinit_cands, "rendering.pipeline.reinit_method") if reinit_cands else rf_bool_methods[-1]
    world_pass_cands = [m for m in rf_bool_methods if m.name != reinit_m.name]
    set_world_m = _pick_live_method(rf_cls, world_pass_cands, calls, "rendering.features.set_world_passes_method")
    syms["rendering.features.set_world_passes_method"] = _sym_member("", rf_cls.name, set_world_m.name, "method")
    syms["rendering.pipeline.reinit_method"] = _sym_member("", rf_cls.name, reinit_m.name, "method")

    # --- Entities, WorldProvider, ActorConverter ---
    ent_pop_cls = _pick_one(
        [c for c in root_classes if has_nested(c, "<PreloadAndShowActors>d__") and has_nested(c, "<PreloadActorDefinitions>d__")],
        "session.entity_population.type",
    )
    syms["session.entity_population.type"] = _sym_type("", ent_pop_cls.name)
    ent_pop_m = _pick_one(
        [m for m in ent_pop_cls.methods if not m.is_static and m.ret_type == "void" and m.param_types == ("EntityInfo",)],
        "session.entity_population.populate_method",
    )
    syms["session.entity_population.populate_method"] = _sym_member("", ent_pop_cls.name, ent_pop_m.name, "method")

    # Actor converter service (evw): small gox service with 2 fields, 1 void(T) + 1 T(long, enum) + 1 0-arg void
    # and shares WorldProvider interface with ent_pop_cls
    ent_pop_field_types = {f.type_name for f in ent_pop_cls.fields if not f.is_static}
    ac_svc_cls = _pick_one(
        [
            c for c in root_classes
            if base_svc_iface in c.parents and len(c.fields) == 2
            and len([f for f in c.fields if f.type_name in ent_pop_field_types]) == 2
            and any(not m.is_static and len(m.param_types) == 2 and m.param_types[0] == "long" for m in c.methods)
        ],
        "session.actor_converter.service_type",
    )
    syms["session.actor_converter.service_type"] = _sym_type("", ac_svc_cls.name)

    # Actor converter static registry (gwo): static class with 1 static field whose type is one of ac_svc_cls's 2 fields
    ac_field_types = {f.type_name for f in ac_svc_cls.fields}
    ac_init_m = _pick_one([m for m in ac_svc_cls.methods if not m.is_static and m.ret_type == "void" and len(m.param_types) == 0 and m.name != ".ctor"], "actor_converter init_method")
    ac_reg_cls = _pick_one(
        [
            c for c in root_classes
            if len(c.fields) == 1 and c.fields[0].is_static and c.fields[0].type_name in ac_field_types
            and any(m.is_static and m.ret_type == "void" and m.param_types == (c.fields[0].type_name,) for m in c.methods)
            and any(m.is_static and m.ret_type == "string" and m.param_types == ("EntityInfo",) for m in c.methods)
        ],
        "session.actor_converter.registry_type",
    )
    world_prov_iface = ac_reg_cls.fields[0].type_name
    syms["session.actor_converter.registry_type"] = _sym_type("", ac_reg_cls.name)
    syms["session.actor_converter.registry_field"] = _sym_member("", ac_reg_cls.name, ac_reg_cls.fields[0].name, "field")
    ac_reg_setters = [
        m for m in ac_reg_cls.methods
        if m.is_static and m.ret_type == "void" and m.param_types == (world_prov_iface,) and is_obfuscated_ident(m.name)
    ]
    ac_reg_set_m = _pick_live_method(ac_reg_cls, ac_reg_setters, calls, "session.actor_converter.register_registry_method")
    syms["session.actor_converter.register_registry_method"] = _sym_member("", ac_reg_cls.name, ac_reg_set_m.name, "method")

    ac_svc_reg_f = _pick_one([f for f in ac_svc_cls.fields if f.type_name == world_prov_iface], "actor_converter service_registry_field")
    ac_create_m = _pick_one([m for m in ac_svc_cls.methods if not m.is_static and len(m.param_types) == 2 and m.param_types[0] == "long"], "actor_converter create_typed_method")
    ac_conv_m = _pick_one([m for m in ac_svc_cls.methods if not m.is_static and m.ret_type == "void" and m.param_types == (ac_create_m.ret_type,)], "actor_converter convert_method")
    syms["session.actor_converter.service_registry_field"] = _sym_member("", ac_svc_cls.name, ac_svc_reg_f.name, "field")
    syms["session.actor_converter.init_method"] = _sym_member("", ac_svc_cls.name, ac_init_m.name, "method")
    syms["session.actor_converter.create_typed_method"] = _sym_member("", ac_svc_cls.name, ac_create_m.name, "method")
    syms["session.actor_converter.convert_method"] = _sym_member("", ac_svc_cls.name, ac_conv_m.name, "method")

    ent_pop_reg_f = _pick_one([f for f in ent_pop_cls.fields if not f.is_static and f.type_name == world_prov_iface], "entity_population registry_field")
    syms["session.entity_population.registry_field"] = _sym_member("", ent_pop_cls.name, ent_pop_reg_f.name, "field")

    world_prov_cls = _pick_one(
        [c for c in root_classes if world_prov_iface in c.parents and base_svc_iface in c.parents],
        "session.world_provider.type",
    )
    syms["session.world_provider.type"] = _sym_type("", world_prov_cls.name)
    wp_bus_f = _pick_one([f for f in world_prov_cls.fields if not f.is_static and f.type_name == bus_iface], "world_provider bus_field")
    syms["session.world_provider.bus_field"] = _sym_member("", world_prov_cls.name, wp_bus_f.name, "field")

    # entity_manager (euq)
    ent_mgr_cls = _pick_one(
        [
            c for c in root_classes
            if "IEnumerable<AnimatedEntity>" in c.parents
            and any(f.type_name == "Dictionary<long, AnimatedEntity>" for f in c.fields)
            and any(f.type_name == "List<AnimatedEntity>[]" for f in c.fields)
            and any(not f.is_static and f.type_name == bus_iface for f in c.fields)
        ],
        "session.entity_manager.type",
    )
    syms["session.entity_manager.type"] = _sym_type("", ent_mgr_cls.name)
    em_bus_f = _pick_one([f for f in ent_mgr_cls.fields if not f.is_static and f.type_name == bus_iface], "entity_manager bus_field")
    em_init_cands = [
        m for m in ent_mgr_cls.methods
        if not m.is_static and m.ret_type == "void" and len(m.param_types) == 0
        and m.slot is None and is_obfuscated_ident(m.name)
    ]
    em_init_m = _pick_live_method(ent_mgr_cls, em_init_cands, calls, "session.entity_manager.init_method")
    syms["session.entity_manager.bus_field"] = _sym_member("", ent_mgr_cls.name, em_bus_f.name, "field")
    syms["session.entity_manager.init_method"] = _sym_member("", ent_mgr_cls.name, em_init_m.name, "method")

    # entity_render (eya)
    ent_rend_cands = [
        c for c in root_classes
        if any(not m.is_static and m.ret_type == "AnimatedEntity" and len(m.param_types) == 4 and m.param_types[0] == "EntityInfo" for m in c.methods)
        and any(not m.is_static and m.ret_type == "AnimatedEntity" and len(m.param_types) == 3 and m.param_types[0] == "long" and m.param_types[1] == "EntityLook" for m in c.methods)
    ]
    ent_rend_names = {c.name for c in ent_rend_cands}
    ent_rend_cls = _pick_one(
        [c for c in ent_rend_cands if not (set(c.parents) & ent_rend_names)],
        "session.entity_render.type",
    )
    syms["session.entity_render.type"] = _sym_type("", ent_rend_cls.name)
    er_bus_f = _pick_one([f for f in ent_rend_cls.fields if not f.is_static and f.type_name == bus_iface], "entity_render bus_field")
    er_build_ent_m = _pick_one([m for m in ent_rend_cls.methods if not m.is_static and m.ret_type == "AnimatedEntity" and len(m.param_types) == 4 and m.param_types[0] == "EntityInfo"], "build_entity_method")
    er_build_look_m = _pick_one([m for m in ent_rend_cls.methods if not m.is_static and m.ret_type == "AnimatedEntity" and len(m.param_types) == 3 and m.param_types[0] == "long" and m.param_types[1] == "EntityLook"], "build_look_method")
    syms["session.entity_render.bus_field"] = _sym_member("", ent_rend_cls.name, er_bus_f.name, "field")
    syms["session.entity_render.build_entity_method"] = _sym_member("", ent_rend_cls.name, er_build_ent_m.name, "method")
    syms["session.entity_render.build_look_method"] = _sym_member("", ent_rend_cls.name, er_build_look_m.name, "method")

    # entity_factory (xn)
    ent_fac_cls = _pick_one(
        [
            c for c in root_classes
            if {"character", "projectile", "mark", "preview", "follower"}.issubset(const_strings(c))
            and any(f.is_static and f.type_name == "Queue<AnimatedEntity>" for f in c.fields)
        ],
        "session.entity_factory.type",
    )
    syms["session.entity_factory.type"] = _sym_type("", ent_fac_cls.name)
    tf_cls = find_class("UnityEngine", "Transform")
    set_parent_rvas = {m.rva for m in tf_cls.methods if m.name == "SetParent" or m.name == "set_parent"}
    ef_recycle_cands = [
        m for m in ent_fac_cls.methods
        if m.is_static and m.ret_type == "void" and m.param_types == ("AnimatedEntity",) and is_obfuscated_ident(m.name)
    ]
    if pe and len(ef_recycle_cands) > 1:
        with_sp = [m for m in ef_recycle_cands if calls.callees(m.rva) & set_parent_rvas]
        if with_sp:
            ef_recycle_cands = with_sp
    ef_recycle_m = _pick_live_method(ent_fac_cls, ef_recycle_cands, calls, "session.entity_factory.recycle_method")
    ef_go_fields = sorted(
        [f for f in ent_fac_cls.fields if f.is_static and f.type_name == "GameObject"],
        key=lambda f: (f.offset if f.offset >= 0 else f.index, f.index),
    )
    ef_pool_f = _pick_one([f for f in ent_fac_cls.fields if f.is_static and f.type_name == "Transform"], "entity_factory pool_parent_field")
    syms["session.entity_factory.recycle_method"] = _sym_member("", ent_fac_cls.name, ef_recycle_m.name, "method")
    syms["session.entity_factory.root_a_field"] = _sym_member("", ent_fac_cls.name, ef_go_fields[0].name, "field")
    syms["session.entity_factory.root_b_field"] = _sym_member("", ent_fac_cls.name, ef_go_fields[1].name, "field")
    syms["session.entity_factory.pool_parent_field"] = _sym_member("", ent_fac_cls.name, ef_pool_f.name, "field")

    # entity_visibility (yj) & entity_move (xu)
    animated_cls = find_class("CoreAnimated", "Animated")
    animated_rvas = {m.rva for m in animated_cls.methods if m.rva > 0}
    ent_vis_cls = _pick_one(
        [
            c for c in root_classes
            if all(f.is_static for f in c.fields)
            and any(f.type_name == world_prov_iface for f in c.fields)
            and any(m.is_static and m.ret_type == "BreedEnum" and m.param_types == ("long",) for m in c.methods)
            and any(m.is_static and m.ret_type == "bool" and m.param_types == ("AnimatedEntity",) for m in c.methods)
        ],
        "session.entity_visibility.type",
    )
    ent_vis_cands = [
        m for m in ent_vis_cls.methods
        if m.is_static and m.ret_type == "bool" and m.param_types == ("AnimatedEntity",)
        and is_obfuscated_ident(m.name)
    ]
    ent_vis_anim = [m for m in ent_vis_cands if calls.callees(m.rva) & animated_rvas] if pe else ent_vis_cands
    ent_vis_m = _pick_live_method(ent_vis_cls, ent_vis_anim or ent_vis_cands, calls, "session.entity_visibility.check_method")
    syms["session.entity_visibility.type"] = _sym_type("", ent_vis_cls.name)
    syms["session.entity_visibility.check_method"] = _sym_member("", ent_vis_cls.name, ent_vis_m.name, "method")

    ent_move_cls = _pick_one(
        [
            c for c in root_classes
            if all(f.is_static for f in c.fields)
            and any(f.type_name == world_prov_iface for f in c.fields)
            and any(m.is_static and m.ret_type == "void" and m.param_types == ("AnimatedEntity", "int") for m in c.methods)
        ],
        "session.entity_move.type",
    )
    ent_move_cands = [
        m for m in ent_move_cls.methods
        if m.is_static and m.ret_type == "void" and m.param_types == ("AnimatedEntity", "int")
        and is_obfuscated_ident(m.name)
    ]
    ent_move_m = _pick_live_method(ent_move_cls, ent_move_cands, calls, "session.entity_move.move_method")
    syms["session.entity_move.type"] = _sym_type("", ent_move_cls.name)
    syms["session.entity_move.move_method"] = _sym_member("", ent_move_cls.name, ent_move_m.name, "method")

    # animated_entity, animator2d, animated_asset_cache, entity_look_service, entity_look, entity_info
    anim_go_f = _pick_one([f for f in animated_cls.fields if not f.is_static and f.type_name == "GameObject"], "Animated GameObject field")
    syms["session.animated_entity.object_field"] = _sym_member("CoreAnimated", "Animated", anim_go_f.name, "field")
    sound_sm = _find_nested(idx, "CoreAnimated", "Animated", "<DoTriggerAnimationSoundEvent>d__")
    skin_sm = _find_nested(idx, "CoreAnimated", "Animated", "<ApplySkinList>d__")
    syms["session.animated_entity.sound_state_machine_type"] = _sym_type("", _meta_name(sound_sm.name))
    syms["session.animated_entity.apply_skin_list_sm_type"] = _sym_type("", _meta_name(skin_sm.name))

    # apply_skins_method: 0-arg void method on Animated immediately preceding UniTask<ValueTuple<int, SkinAsset>>(short, int)
    # and calling EntityLook / Animator2D methods.
    anim_zero_void = [
        m for m in animated_cls.methods
        if not m.is_static and m.ret_type == "void" and len(m.param_types) == 0 and is_obfuscated_ident(m.name)
    ]
    load_skin_m = _pick_one(
        [m for m in animated_cls.methods if not m.is_static and m.param_types == ("short", "int") and "SkinAsset" in m.ret_type],
        "Animated LoadSkin helper",
    )
    load_skin_idx = _base_alpha_index(load_skin_m.name)
    apply_cands = [
        m for m in anim_zero_void
        if _base_alpha_index(m.name) == load_skin_idx - 1
    ]
    if len(apply_cands) != 1:
        el_rvas = {m.rva for m in find_class("Core.Rendering.Look", "EntityLook").methods if m.rva > 0}
        a2d_rvas = {m.rva for m in find_class("Ankama.Animations", "Animator2D").methods if m.rva > 0}
        apply_cands = [
            m for m in anim_zero_void
            if (calls.callees(m.rva) & el_rvas) and (calls.callees(m.rva) & a2d_rvas)
        ]
    apply_skins_m = _pick_live_method(animated_cls, apply_cands, calls, "session.animated_entity.apply_skins_method")
    syms["session.animated_entity.apply_skins_method"] = _sym_member("CoreAnimated", "Animated", apply_skins_m.name, "method")

    animator2d_cls = find_class("Ankama.Animations", "Animator2D")
    add_skin_cands = [
        m for m in animator2d_cls.methods
        if not m.is_static and m.ret_type == "void" and m.param_types == ("SkinAsset",) and is_obfuscated_ident(m.name)
    ]
    # Public AddSkin is the first method (precedes private helper AddSkinInternal by 1 in index/name)
    add_skin_m = min(add_skin_cands, key=lambda m: m.index)
    syms["session.animator2d.add_skin_method"] = _sym_member("Ankama.Animations", "Animator2D", add_skin_m.name, "method")

    # animated_asset_cache (hcw)
    aac_cls = _pick_one(
        [
            c for c in root_classes
            if any(m.name == "LoadDefinitionFromMappedBone" for m in c.methods)
            and any(m.name == "LoadAndApplyDefinitionAsync" for m in c.methods)
        ],
        "session.animated_asset_cache.type",
    )
    syms["session.animated_asset_cache.type"] = _sym_type("", aac_cls.name)
    aac_clean_defs_m = _pick_one(
        [m for m in aac_cls.methods if m.is_static and m.ret_type == "List<int>" and len(m.param_types) == 0],
        "animated_asset_cache clean_definitions_method",
    )
    uobj_cls = find_class("UnityEngine", "Object")
    uobj_neq_rvas = {m.rva for m in uobj_cls.methods if m.name == "op_Inequality" and m.rva > 0}
    aac_clean_skins_cands = [
        m for m in aac_cls.methods
        if m.is_static and m.ret_type == "void" and len(m.param_types) == 0 and is_obfuscated_ident(m.name)
    ]
    aac_clean_skins_uobj = [m for m in aac_clean_skins_cands if calls.callees(m.rva) & uobj_neq_rvas] if pe else []
    aac_clean_skins_m = _pick_live_method(aac_cls, aac_clean_skins_uobj or aac_clean_skins_cands, calls, "animated_asset_cache clean_skins_method")
    syms["session.animated_asset_cache.clean_definitions_method"] = _sym_member("", aac_cls.name, aac_clean_defs_m.name, "method")
    syms["session.animated_asset_cache.clean_skins_method"] = _sym_member("", aac_cls.name, aac_clean_skins_m.name, "method")

    # entity_look, entity_look_service, entity_info
    el_cls = find_class("Core.Rendering.Look", "EntityLook")
    el_copy_cands = [
        m for m in el_cls.methods
        if not m.is_static and m.ret_type == "EntityLook" and len(m.param_types) == 0 and is_obfuscated_ident(m.name)
    ]
    el_copy_m = _pick_live_method(el_cls, el_copy_cands, calls, "session.entity_look.copy_method")
    syms["session.entity_look.copy_method"] = _sym_member("Core.Rendering.Look", "EntityLook", el_copy_m.name, "method")

    els_cls = _pick_one(
        [
            c for c in root_classes
            if base_svc_iface in c.parents
            and any(s.startswith("bone_") for s in const_strings(c))
            and any(not m.is_static and m.ret_type == "EntityLook" and m.param_types == ("EntityInfo",) for m in c.methods)
        ],
        "session.entity_look_service.type",
    )
    syms["session.entity_look_service.type"] = _sym_type("", els_cls.name)
    els_resolve_m = _pick_one(
        [m for m in els_cls.methods if not m.is_static and m.ret_type == "EntityLook" and m.param_types == ("EntityInfo",)],
        "entity_look_service resolve_look_method",
    )
    els_by_long = [
        m for m in els_cls.methods
        if not m.is_static and m.ret_type == "EntityLook" and m.param_types == ("long",) and m.slot is not None
    ]
    # cached_look_method returns the cached EntityLook WITHOUT calling el_copy_m
    non_copy = [m for m in els_by_long if el_copy_m.rva not in calls.callees(m.rva)] if pe else []
    els_cached_m = _pick_one(non_copy, "entity_look_service cached_look_method") if len(non_copy) == 1 else min(els_by_long, key=lambda m: m.slot)
    syms["session.entity_look_service.resolve_look_method"] = _sym_member("", els_cls.name, els_resolve_m.name, "method")
    syms["session.entity_look_service.cached_look_method"] = _sym_member("", els_cls.name, els_cached_m.name, "method")

    ei_cls = find_class("Core.Services.Entities.EntityInformationServices", "EntityInfo")
    ei_id_m = _pick_one(
        [m for m in ei_cls.methods if not m.is_static and m.ret_type == "long" and len(m.param_types) == 0],
        "session.entity_info.id_method",
    )
    syms["session.entity_info.id_method"] = _sym_member("Core.Services.Entities.EntityInformationServices", "EntityInfo", ei_id_m.name, "method")

    # window_title (eyf) & window_focus (gvw)
    wt_cls = _pick_one([c for c in root_classes if has_nested(c, "<ReApplyIconLatter>d__")], "session.window_title.type")
    syms["session.window_title.type"] = _sym_type("", wt_cls.name)
    wt_bus_f = _pick_one([f for f in wt_cls.fields if not f.is_static and f.type_name == bus_iface], "window_title bus_field")
    wt_apply_m = _pick_one(
        [m for m in wt_cls.methods if not m.is_static and m.ret_type == "void" and m.param_types == ("string",) and m.slot is not None],
        "window_title apply_method",
    )
    syms["session.window_title.bus_field"] = _sym_member("", wt_cls.name, wt_bus_f.name, "field")
    syms["session.window_title.apply_method"] = _sym_member("", wt_cls.name, wt_apply_m.name, "method")

    wf_cls = _pick_one(
        [
            c for c in root_classes
            if {"FlashWindowEx", "SetForegroundWindow", "ShowWindow", "SetWindowText"}.issubset({m.name for m in c.methods})
        ],
        "window_focus P/Invoke class",
    )
    show_win_rvas = {m.rva for m in wf_cls.methods if m.name == "ShowWindow" and m.rva > 0}
    wf_zero_void = [
        m for m in wf_cls.methods
        if m.is_static and m.ret_type == "void" and len(m.param_types) == 0 and is_obfuscated_ident(m.name)
    ]
    wf_sw_cands = [m for m in wf_zero_void if calls.callees(m.rva) & show_win_rvas] if pe else wf_zero_void
    wf_bring_m = _pick_live_method(wf_cls, wf_sw_cands or wf_zero_void, calls, "session.window_focus.bring_to_front_method")
    syms["session.window_focus.bring_to_front_method"] = _sym_member("", wf_cls.name, wf_bring_m.name, "method")

    # input (eqr), cursor (yt), selection (wb), cells (eoy), preview_engine (eco)
    inp_cls = _pick_one(
        [
            c for c in root_classes
            if any(f.type_name == "ActionsMapsManager" for f in c.fields)
            and any(f.type_name == "PlayerInput" for f in c.fields)
        ],
        "session.input.type",
    )
    syms["session.input.type"] = _sym_type("", inp_cls.name)
    inp_bus_f = _pick_one([f for f in inp_cls.fields if not f.is_static and f.type_name == bus_iface], "input bus_field")
    inp_mgr_f = _pick_one([f for f in inp_cls.fields if not f.is_static and f.type_name == "ActionsMapsManager"], "input manager_field")
    inp_assign_cands = [
        m for m in inp_cls.methods
        if not m.is_static and m.ret_type == "void" and m.param_types == ("InputActionAsset",) and is_obfuscated_ident(m.name)
    ]
    inp_assign_m = _pick_live_method(inp_cls, inp_assign_cands, calls, "session.input.assign_method")
    syms["session.input.bus_field"] = _sym_member("", inp_cls.name, inp_bus_f.name, "field")
    syms["session.input.manager_field"] = _sym_member("", inp_cls.name, inp_mgr_f.name, "field")
    syms["session.input.assign_method"] = _sym_member("", inp_cls.name, inp_assign_m.name, "method")

    cur_cls = _pick_one(
        [
            c for c in root_classes
            if base_svc_iface in c.parents
            and any(f.type_name == "CursorLayerEnum[]" for f in c.fields)
            and any(not f.is_static and f.type_name == bus_iface for f in c.fields)
            and any(m.name == "Add" for m in c.methods)
            and any(m.name == "Remove" for m in c.methods)
        ],
        "session.cursor.type",
    )
    syms["session.cursor.type"] = _sym_type("", cur_cls.name)
    cur_bus_f = _pick_one([f for f in cur_cls.fields if not f.is_static and f.type_name == bus_iface], "cursor bus_field")
    cur_slot_void = sorted(
        [m for m in cur_cls.methods if not m.is_static and m.ret_type == "void" and len(m.param_types) == 0 and m.slot is not None and is_obfuscated_ident(m.name)],
        key=lambda m: m.slot,
    )
    # Per-frame cursor update calls UnityEngine.Screen.get_safeArea / DofusCursor.EnableLayers
    uscreen_cls = find_class("UnityEngine", "Screen")
    safe_area_rvas = {m.rva for m in uscreen_cls.methods if m.name == "get_safeArea" and m.rva > 0}
    cur_upd_cands = [m for m in cur_slot_void if calls.callees(m.rva) & safe_area_rvas] if pe else []
    cur_upd_m = _pick_one(cur_upd_cands, "cursor update_method") if len(cur_upd_cands) == 1 else cur_slot_void[0]
    syms["session.cursor.bus_field"] = _sym_member("", cur_cls.name, cur_bus_f.name, "field")
    syms["session.cursor.update_method"] = _sym_member("", cur_cls.name, cur_upd_m.name, "method")

    sel_cls = _pick_one(
        [
            c for c in root_classes
            if any(f.type_name == "Dictionary<int, UniqueCellSelection>" for f in c.fields)
            and any(m.name == "Update" for m in c.methods)
        ],
        "selection owner class",
    )
    sel_rend_f = sorted([f for f in sel_cls.fields if not f.is_static], key=lambda f: (f.offset if f.offset >= 0 else f.index, f.index))[0]
    zone_rend_iface = sel_rend_f.type_name
    syms["session.selection.renderer_field"] = _sym_member("", sel_cls.name, sel_rend_f.name, "field")

    cells_cls = _pick_one(
        [c for c in root_classes if "IInteractiveCellService" in c.parents],
        "cells service class",
    )
    cells_bus_f = _pick_one([f for f in cells_cls.fields if not f.is_static and f.type_name == bus_iface], "cells bus_field")
    syms["session.cells.bus_field"] = _sym_member("", cells_cls.name, cells_bus_f.name, "field")

    prev_eng_cls = _pick_one(
        [
            c for c in root_classes
            if has_nested(c, "<PreviewContext>d__")
            and any(
                any("SwitchToThreadPoolAwaitable.Awaiter" in f.type_name for f in n.fields)
                for n in nested_of(c) if "<PreviewContext>d__" in n.name
            )
        ],
        "session.preview_engine.type",
    )
    syms["session.preview_engine.type"] = _sym_type("", prev_eng_cls.name)

    # cartography_view (fhy) & minimap
    cbv_cls = find_class("Core.Services.Roleplay.CartographyService", "CartographyBannerView")
    carto_base_name = cbv_cls.parents[0]
    carto_cls = _pick_one([c for c in root_classes if c.name == carto_base_name], "cartography_view base class")
    carto_bus_f = _pick_one([f for f in carto_cls.fields if not f.is_static and f.type_name == bus_iface], "cartography_view bus_field")
    carto_tex_f = _pick_one([f for f in carto_cls.fields if f.is_static and f.type_name == "Dictionary<int, List<Texture2D>>"], "cartography_view textures_field")
    carto_draw_cands = [
        m for m in carto_cls.methods
        if not m.is_static and m.ret_type == "void" and m.param_types == ("bool",) and is_obfuscated_ident(m.name)
    ]
    ve_cls = find_class("UnityEngine.UIElements", "VisualElement")
    ve_clear_rvas = {m.rva for m in ve_cls.methods if m.name == "Clear" and len(m.param_types) == 0 and m.rva > 0}
    carto_draw_ve = [m for m in carto_draw_cands if calls.callees(m.rva) & ve_clear_rvas] if pe else []
    carto_draw_m = _pick_live_method(carto_cls, carto_draw_ve or carto_draw_cands, calls, "cartography_view draw_method")
    carto_disp_m = _pick_one(
        [m for m in carto_cls.methods if not m.is_static and m.ret_type == "void" and m.param_types == ("Action",) and m.slot is not None],
        "cartography_view display_method",
    )
    syms["session.cartography_view.bus_field"] = _sym_member("", carto_cls.name, carto_bus_f.name, "field")
    syms["session.cartography_view.textures_field"] = _sym_member("", carto_cls.name, carto_tex_f.name, "field")
    syms["session.cartography_view.draw_method"] = _sym_member("", carto_cls.name, carto_draw_m.name, "method")
    syms["session.cartography_view.display_method"] = _sym_member("", carto_cls.name, carto_disp_m.name, "method")

    carto_ve_fields = sorted(
        [f for f in carto_cls.fields if not f.is_static and f.type_name == "VisualElement"],
        key=lambda f: (f.offset if f.offset >= 0 else f.index, f.index),
    )
    # Order on fhy: [0]=root, [1]=drag, [2]=tiles, [3]=viewport
    if len(carto_ve_fields) < 4:
        raise RuntimeError(f"Expected >=4 VisualElement fields on {carto_cls.name}, got {len(carto_ve_fields)}")
    syms["session.minimap.tiles_field"] = _sym_member("", carto_cls.name, carto_ve_fields[2].name, "field")
    syms["session.minimap.viewport_field"] = _sym_member("", carto_cls.name, carto_ve_fields[3].name, "field")

    # active_field: backing bool field right after WorldMapData field
    wmd_f = _pick_one([f for f in carto_cls.fields if not f.is_static and f.type_name == "WorldMapData"], "WorldMapData field on carto_cls")
    carto_bool_fields = sorted(
        [f for f in carto_cls.fields if not f.is_static and f.type_name == "bool"],
        key=lambda f: (f.offset if f.offset >= 0 else f.index, f.index),
    )
    active_f = _pick_one(
        [f for f in carto_bool_fields if "k__BackingField" in f.name and f.index == wmd_f.index + 1],
        "session.minimap.active_field",
    )
    # loaded_field: non-backing public bool field on carto_cls immediately followed by an int field
    non_backing_bools = [f for f in carto_bool_fields if "k__BackingField" not in f.name]
    loaded_cands = [
        f for f in non_backing_bools
        if f.index + 2 < len(carto_cls.fields)
        and carto_cls.fields[f.index + 1].type_name == "int"
        and carto_cls.fields[f.index + 2].is_const
        and carto_cls.fields[f.index + 2].type_name == "string"
    ]
    loaded_f = _pick_one(loaded_cands, "session.minimap.loaded_field") if loaded_cands else non_backing_bools[-1]
    syms["session.minimap.active_field"] = _sym_member("", carto_cls.name, active_f.name, "field")
    syms["session.minimap.loaded_field"] = _sym_member("", carto_cls.name, loaded_f.name, "field")

    # fight_service_field on carto_cls: matches the fightService param of CartographyBannerView..ctor
    cbv_ctor = _pick_one([m for m in cbv_cls.methods if m.name == ".ctor"], "CartographyBannerView..ctor")
    # Identify the param type whose concrete implementation has a single private bool field (in_fight) and is a field on carto_cls
    carto_field_by_type = {f.type_name: f for f in carto_cls.fields if not f.is_static}
    fight_svc_candidates = []
    eq_cls = find_class("Core.UILogic.Components", "EquipmentComponent")
    played_char_iface = _pick_one([f for f in eq_cls.fields if f.name == "m_playedCharacterService"], "EquipmentComponent.m_playedCharacterService").type_name
    for ptype in cbv_ctor.param_types:
        if ptype in (bus_iface, played_char_iface) or ptype not in carto_field_by_type:
            continue
        impls = [c for c in root_classes if ptype in c.parents and base_svc_iface in c.parents]
        if len(impls) == 1:
            impl = impls[0]
            bools = [f for f in impl.fields if not f.is_static and f.type_name == "bool" and "k__BackingField" not in f.name]
            # FightService holds a WorldProvider field, a unique non-backing bool (inFight), and multiple 0-arg bool getters.
            if (
                len(bools) == 1
                and any(f.type_name == world_prov_iface for f in impl.fields)
                and sum(1 for m in impl.methods if not m.is_static and m.ret_type == "bool" and len(m.param_types) == 0 and m.slot is not None) >= 2
            ):
                fight_svc_candidates.append((carto_field_by_type[ptype], impl, bools[0]))
    fs_field, fs_impl, in_fight_f = _pick_one(fight_svc_candidates, "session.minimap.fight_service_field / in_fight_field")
    syms["session.minimap.fight_service_field"] = _sym_member("", carto_cls.name, fs_field.name, "field")
    syms["session.minimap.in_fight_field"] = _sym_member("", fs_impl.name, in_fight_f.name, "field")

    # relogin_auth_screen_event_type (bcw)
    relogin_sm = _find_nested(idx, "", conn_cls.name, "<WaitForReloginToken>d__")
    relogin_movenext = _pick_one([m for m in relogin_sm.methods if m.name == "MoveNext"], "WaitForReloginToken.MoveNext")
    relogin_callees = calls.callees(relogin_movenext.rva) if pe else set()
    # Event class inheriting <EventBase><bool, bool> whose .ctor(bool, bool) is called by WaitForReloginToken.MoveNext
    relogin_event_cands = []
    for c in root_classes:
        if any(p.endswith("<bool, bool>") for p in c.parents):
            ctors = [m for m in c.methods if m.name == ".ctor" and m.param_types == ("bool", "bool")]
            if ctors and (not pe or any(m.rva in relogin_callees for m in ctors)):
                relogin_event_cands.append(c)
    relogin_ev_cls = _pick_one(relogin_event_cands, "session.relogin.auth_screen_event_type")
    syms["session.relogin.auth_screen_event_type"] = _sym_type("", relogin_ev_cls.name)

    # console_service (eoe)
    console_cls = _pick_one(
        [
            c for c in root_classes
            if base_svc_iface in c.parents
            and any(f.type_name == "QuantumConsole" for f in c.fields)
            and any(m.name == "Reset" and len(m.param_types) == 0 for m in c.methods)
        ],
        "session.console_service.type",
    )
    syms["session.console_service.type"] = _sym_type("", console_cls.name)

    # audio_master (eyr)
    am_cls = _pick_one(
        [c for c in root_classes if has_nested(c, "<InitializeSnapshotMaster>d__") and has_nested(c, "<WaitAudioInit>d__")],
        "session.audio_master.type",
    )
    syms["session.audio_master.type"] = _sym_type("", am_cls.name)
    am_start_cands = [
        m for m in am_cls.methods
        if not m.is_static and m.ret_type == "void" and len(m.param_types) == 0
        and m.slot is None and is_obfuscated_ident(m.name)
    ]
    am_start_m = _pick_live_method(am_cls, am_start_cands, calls, "session.audio_master.start_method")
    am_master_f = _pick_one(
        [f for f in am_cls.fields if not f.is_static and f.type_name == "bool" and "k__BackingField" in f.name],
        "session.audio_master.is_master_field",
    )
    syms["session.audio_master.start_method"] = _sym_member("", am_cls.name, am_start_m.name, "method")
    syms["session.audio_master.is_master_field"] = _sym_member("", am_cls.name, am_master_f.name, "field")

    # Build structural anchor map (obfuscated name -> semantic role) for static_isolation matching
    base_svc_cls_cands = [p for p in map_svc_cls.parents if ("", p) in idx.by_key and idx.by_key[("", p)].kind == "class"]
    base_view_cls_cands = [p for p in view_hub_cls.parents if ("", p) in idx.by_key and idx.by_key[("", p)].kind == "class"]
    pop_ctx_iface = next((f.type_name for f in ac_svc_cls.fields if f.type_name != world_prov_iface), "")
    anchors: Dict[str, str] = {
        bus_iface: "EVENT_BUS_IFACE",
        world_prov_iface: "WORLD_PROVIDER_IFACE",
        base_svc_iface: "BASE_SERVICE_IFACE",
        zone_rend_iface: "ZONE_RENDERER_IFACE",
    }
    if base_svc_cls_cands:
        anchors[base_svc_cls_cands[0]] = "BASE_SERVICE_CLASS"
    if base_view_cls_cands:
        anchors[base_view_cls_cands[0]] = "BASE_VIEW_CLASS"
    if pop_ctx_iface:
        anchors[pop_ctx_iface] = "POP_CTX_IFACE"
    # Find RESETTABLE_IFACE / DISPOSABLE_IFACE (common interfaces on console_cls & ent_look_service)
    common_svc_ifaces = (set(console_cls.parents) & set(els_cls.parents)) - {base_svc_iface}
    for ci in sorted(common_svc_ifaces):
        anchors[ci] = "DISPOSABLE_IFACE"
    reset_ifaces = (set(cur_cls.parents) & set(wt_cls.parents)) - {base_svc_iface} - set(anchors)
    for ri in sorted(reset_ifaces):
        anchors[ri] = "RESETTABLE_IFACE"
    # ENTITY_INFOS_IFACE: return type of 0-arg method on pop_ctx_iface holding EntityInfo
    if pop_ctx_iface and ("", pop_ctx_iface) in idx.by_key:
        for m in idx.by_key[("", pop_ctx_iface)].methods:
            if len(m.param_types) == 0 and ("", m.ret_type) in idx.by_key:
                rc = idx.by_key[("", m.ret_type)]
                if any(rm.ret_type == "EntityInfo" for rm in rc.methods):
                    anchors[rc.name] = "ENTITY_INFOS_IFACE"
                    break

    return syms, anchors


# ---------------------------------------------------------------------------
# 5. shared_options & static_isolation builders
# ---------------------------------------------------------------------------

def build_shared_options(idx: DumpIndex) -> Dict[str, Any]:
    doc_cls = idx.by_key.get(("Core.Engine.Options.OptionsContainers", "DofusOptionsContainer"))
    if doc_cls is None:
        raise RuntimeError("DofusOptionsContainer not found in metadata")
    present_fields = {f.name for f in doc_cls.fields if not f.is_static}
    entries = []
    for fname, kind in SHARED_OPTION_FIELDS:
        if fname in present_fields:
            entries.append({"field": fname, "kind": kind})
    if not any(e["field"] == "fps" for e in entries):
        raise RuntimeError("Required shared option field 'fps' not found on DofusOptionsContainer")
    return {
        "container_namespace": "Core.Engine.Options.OptionsContainers",
        "container_type": "DofusOptionsContainer",
        "container_base_namespace": "Core.Engine.OptionJSON",
        "container_base_type": "OptionsContainerJson`1",
        "slider_value_namespace": "Core.UILogic.Config",
        "slider_value_type": "SliderValue",
        "slider_mute_field": "isMute",
        "slider_value_field": "value",
        "option_base_namespace": "Core.Engine.OptionJSON",
        "option_base_type": "OptionJson`1",
        "option_value_field": "m_value",
        "option_scope_field": "<dataStoreBinding>k__BackingField",
        "option_is_loaded_method": "IsLoaded",
        "option_set_method": "set_property",
        "service_load_all_method": "LoadAllOptionsManager",
        "service_account_loaded_method": "OnSuccessfullyIdentified",
        "service_character_entry_method": "OnCharacterEntersGame",
        "service_game_stopped_method": "OnGameStopped",
        "service_subscribe_after_load_method": "SubscribeToChangesAfterLoad",
        "entries": entries,
    }


def _norm_type(t: str, obf_set: Set[str], self_name: str, anchors: Dict[str, str]) -> str:
    def repl(m: re.Match[str]) -> str:
        tok = m.group(0)
        if tok == self_name:
            return "$SELF"
        if tok in anchors:
            return f"${anchors[tok]}"
        if tok in obf_set or (is_obfuscated_ident(tok) and tok not in _PRIMITIVES):
            return "$OBF"
        return tok
    return _IDENT_RE.sub(repl, t)


def _extract_class_sig(cls: ClassDef, obf_set: Set[str], anchors: Dict[str, str]) -> Dict[str, Any]:
    pub_methods = sorted({
        m.name for m in cls.methods
        if not is_obfuscated_ident(m.name)
        and m.name not in {".ctor", ".cctor", "ToString", "Equals", "GetHashCode", "Finalize", "Dispose"}
    })
    fields = []
    for f in cls.fields:
        flags = ("S" if f.is_static else "I") + ("R" if f.is_readonly else "") + ("C" if f.is_const else "")
        nt = _norm_type(f.type_name, obf_set, cls.name, anchors)
        cval = f.const_value if f.is_const and isinstance(f.const_value, (int, str)) else None
        fields.append([flags, nt, cval])
    method_sigs: Counter[str] = Counter()
    for m in cls.methods:
        if m.name in {".ctor", ".cctor"}:
            continue
        ret = _norm_type(m.ret_type, obf_set, cls.name, anchors)
        params = tuple(_norm_type(p, obf_set, cls.name, anchors) for p in m.param_types)
        mname = m.name if not is_obfuscated_ident(m.name) else ""
        method_sigs[f"{'S' if m.is_static else 'I'}|{mname}|{ret}|({','.join(params)})"] += 1
    parents = [_norm_type(p, obf_set, cls.name, anchors) for p in cls.parents]
    return {
        "kind": cls.kind,
        "parents": parents,
        "fields": fields,
        "pub_methods": pub_methods,
        "method_sigs": sorted([k, v] for k, v in method_sigs.items()),
        "n_fields": len(cls.fields),
        "n_methods": len(cls.methods),
    }


def _score_sig(ref: Dict[str, Any], cand: Dict[str, Any]) -> float:
    if ref["kind"] != cand["kind"]:
        return -1e9
    s = 0.0
    if ref["parents"] == cand["parents"]:
        s += 15.0
    rf = Counter(tuple(x) for x in ref["fields"])
    cf = Counter(tuple(x) for x in cand["fields"])
    inter_f = sum((rf & cf).values())
    union_f = sum((rf | cf).values()) or 1
    s += 40.0 * (inter_f / union_f)
    if ref["fields"] == cand["fields"]:
        s += 15.0
    rp = set(ref["pub_methods"])
    cp = set(cand["pub_methods"])
    if rp or cp:
        s += 25.0 * (len(rp & cp) / (len(rp | cp) or 1))
    rm = Counter(dict(ref["method_sigs"]))
    cm = Counter(dict(cand["method_sigs"]))
    inter_m = sum((rm & cm).values())
    union_m = sum((rm | cm).values()) or 1
    s += 60.0 * (inter_m / union_m)
    s -= 0.1 * abs(ref["n_fields"] - cand["n_fields"])
    s -= 0.05 * abs(ref["n_methods"] - cand["n_methods"])
    return s


def resolve_static_isolation(
    idx: DumpIndex,
    anchors: Dict[str, str],
    recipe_path: Path,
    excluded_classes: Set[Tuple[str, str]],
) -> List[Dict[str, Any]]:
    recipe = json.loads(recipe_path.read_text(encoding="utf-8"))
    result: List[Dict[str, Any]] = []
    seen: Set[Tuple[str, str]] = set()

    for pub in recipe["public"]:
        pair = (pub["namespace"], pub["name"])
        if pair in idx.by_key and pair not in seen and pair not in excluded_classes:
            result.append(dict(pub))
            seen.add(pair)

    obf_set = {
        c.name for c in idx.classes
        if c.namespace == "" and is_obfuscated_ident(c.name.split(".")[0].split("<")[0])
    }
    candidates = [
        c for c in idx.classes
        if c.namespace == "" and "." not in c.name and "<" not in c.name
        and is_obfuscated_ident(c.name)
        and ("", c.name) not in excluded_classes
        and any(f.is_static and not f.is_const for f in c.fields)
    ]
    cand_sigs = [(c.name, _extract_class_sig(c, obf_set, anchors)) for c in candidates]

    # Greedy best-first assignment so every recipe slot gets a unique class.
    scored_pairs: List[Tuple[float, int, str, str]] = []
    for ridx, entry in enumerate(recipe["obfuscated"]):
        for cname, csig in cand_sigs:
            sc = _score_sig(entry["sig"], csig)
            if sc >= 70.0:
                scored_pairs.append((sc, ridx, cname, entry["mode"]))
    scored_pairs.sort(key=lambda t: t[0], reverse=True)

    matched_recipe: Set[int] = set()
    matched_cls: Set[str] = set()
    obf_out: Dict[int, Dict[str, Any]] = {}
    for sc, ridx, cname, mode in scored_pairs:
        if ridx in matched_recipe or cname in matched_cls or ("", cname) in seen:
            continue
        matched_recipe.add(ridx)
        matched_cls.add(cname)
        seen.add(("", cname))
        obf_out[ridx] = {"namespace": "", "name": cname, "mode": mode}

    for ridx in sorted(obf_out):
        result.append(obf_out[ridx])
    return result


# ---------------------------------------------------------------------------
# 6. Automatic static-leak scanner (finds new mutable per-session statics)
# ---------------------------------------------------------------------------

def collect_dedicated_handled_classes(symbols_map: Dict[str, Dict[str, Any]]) -> Set[Tuple[str, str]]:
    """Collect classes already isolated via dedicated hooks/fields in SecondaryCompositor."""
    handled: Set[Tuple[str, str]] = set()
    for entry in symbols_map.values():
        ns = entry.get("namespace", "")
        owner = entry.get("owner_type", "")
        target = entry.get("target", "")
        kind = entry.get("kind", "")
        if owner:
            handled.add((ns, owner))
        elif kind == "type" and target:
            handled.add((ns, target))
    return handled


def scan_untracked_mutable_statics(
    idx: DumpIndex,
    anchors: Dict[str, str],
    tracked: Set[Tuple[str, str]],
    dedicated: Optional[Set[Tuple[str, str]]] = None,
) -> List[Dict[str, Any]]:
    """Report Dofus classes holding untracked mutable static references to per-session service interfaces."""
    session_ifaces = {
        obf for obf, role in anchors.items()
        if role in {"EVENT_BUS_IFACE", "WORLD_PROVIDER_IFACE", "POP_CTX_IFACE", "ENTITY_INFOS_IFACE"}
    }
    excluded = set(tracked) | (set(dedicated) if dedicated else set())
    findings: List[Dict[str, Any]] = []
    for c in idx.classes:
        if "." in c.name or "<" in c.name:
            continue
        if c.namespace and not c.namespace.startswith(("Core.", "AleCore.")):
            continue
        if (c.namespace, c.name) in excluded:
            continue
        suspect_fields = [
            {"name": f.name, "type": f.type_name, "role": anchors.get(f.type_name, "UNKNOWN")}
            for f in c.fields
            if f.is_static and not f.is_const and not f.is_readonly and f.type_name in session_ifaces
        ]
        if suspect_fields:
            findings.append({
                "namespace": c.namespace,
                "name": c.name,
                "fields": suspect_fields,
            })
    findings.sort(key=lambda item: (item["namespace"], item["name"]))
    return findings


# ---------------------------------------------------------------------------
# 7. CLI entry point
# ---------------------------------------------------------------------------

def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="Structurally resolve a Dofus 3 v2 compatibility profile.")
    parser.add_argument("--client-root", type=Path, default=None, help="Installed Dofus 3 root (auto-detected if omitted).")
    parser.add_argument("--profiles-root", type=Path, default=SINGLE_WINDOW_ROOT / "Profiles" / "Local")
    parser.add_argument("--recipe", type=Path, default=SCRIPT_DIR / "static_isolation_recipe.json")
    parser.add_argument("--client-version", default="", help="Override client version string.")
    parser.add_argument("--provenance", default="local-structural-auto")
    parser.add_argument("--catalog-revision", default="auto-v1")
    parser.add_argument("--scan-statics", action="store_true", help="Report untracked classes holding mutable static session-service references.")
    parser.add_argument("--scan-statics-json", type=Path, default=None, help="Write static-leak scan findings to a JSON report file.")
    parser.add_argument("--include-scanned-leaks", action="store_true", help="Automatically add scanned untracked mutable session-service classes to static_isolation in swap_only mode.")
    parser.add_argument("--fail-on-static-leaks", action="store_true", help="Exit with code 2 when untracked mutable per-session static classes are detected.")
    args = parser.parse_args(argv)

    client_root = args.client_root.resolve() if args.client_root else pv.resolve_installed_client_root()
    meta = pv.read_installed_client_metadata(client_root)
    client_version = args.client_version or meta["client_version"] or "0.0.0.0"

    assembly_path = client_root / "GameAssembly.dll"
    metadata_path = client_root / "Dofus_Data/il2cpp_data/Metadata/global-metadata.dat"
    pe = PeImage(assembly_path)
    idx = read_il2cpp_dump_index(assembly_path, metadata_path, pe=pe)

    symbols_map, anchors = resolve_all_symbols(idx, pe=pe)
    missing_schema = sorted(set(pv.SEMANTIC_SYMBOL_SPECS) - set(symbols_map))
    if missing_schema:
        print(f"FAIL: Resolver did not produce {len(missing_schema)} schema key(s): {missing_schema}", file=sys.stderr)
        return 1

    shared_options = build_shared_options(idx)
    trade_hub_pair = ("", symbols_map["session.trade_hub.type"]["target"])
    static_isolation = resolve_static_isolation(idx, anchors, args.recipe, excluded_classes={trade_hub_pair})

    dedicated = collect_dedicated_handled_classes(symbols_map)
    tracked = {(e["namespace"], e["name"]) for e in static_isolation}
    leaks = scan_untracked_mutable_statics(idx, anchors, tracked, dedicated=dedicated)

    if args.include_scanned_leaks and leaks:
        for item in leaks:
            static_isolation.append({
                "namespace": item["namespace"],
                "name": item["name"],
                "mode": "swap_only",
            })
        tracked = {(e["namespace"], e["name"]) for e in static_isolation}
        leaks = scan_untracked_mutable_statics(idx, anchors, tracked, dedicated=dedicated)

    out_dir = args.profiles_root / client_version
    out_dir.mkdir(parents=True, exist_ok=True)
    symbols_doc = {
        "schema_version": 1,
        "client_version": client_version,
        "provenance": args.provenance,
        "catalog_revision": args.catalog_revision,
        "metadata_sha256": meta["metadata_sha256"],
        "symbols": dict(sorted(symbols_map.items())),
        "static_isolation": static_isolation,
        "shared_options": shared_options,
    }
    symbols_bytes = (json.dumps(symbols_doc, indent=2, ensure_ascii=False) + "\n").encode("utf-8")
    symbols_sha256 = hashlib.sha256(symbols_bytes).hexdigest()

    profile_doc = {
        "schema_version": 1,
        "client_version": client_version,
        "engine_version": meta["engine_version"],
        "assembly_sha256": meta["assembly_sha256"],
        "metadata_sha256": meta["metadata_sha256"],
        "unity_player_sha256": meta["unity_player_sha256"],
        "provenance": args.provenance,
        "catalog_revision": args.catalog_revision,
        "symbols_file": "symbols.json",
        "symbols_sha256": symbols_sha256,
        "capabilities": {
            "mandatory": list(pv.ALLOWED_MANDATORY_CAPABILITIES),
            "optional_counters": list(pv.OPTIONAL_COUNTER_CAPABILITIES),
        },
        "verification": {
            "static_only": True,
            "runtime_playability_verified": False,
        },
    }
    profile_bytes = (json.dumps(profile_doc, indent=2, ensure_ascii=False) + "\n").encode("utf-8")

    (out_dir / "symbols.json").write_bytes(symbols_bytes)
    (out_dir / "profile.json").write_bytes(profile_bytes)

    # Strict validation using the official validator
    observed = pv.ObservedClient(
        client_version=client_version,
        engine_version=meta["engine_version"],
        assembly_sha256=meta["assembly_sha256"],
        metadata_sha256=meta["metadata_sha256"],
        unity_player_sha256=meta["unity_player_sha256"],
        provenance=args.provenance,
    )
    bundle = pv.discover_and_validate_profile(args.profiles_root, observed)
    present, missing = pv.verify_symbols_in_metadata_binary(metadata_path, bundle.symbols)
    print(f"Resolved {len(symbols_map)}/354 semantic symbols, {len(static_isolation)} static_isolation classes, {len(shared_options['entries'])} shared_options.")
    print(f"Metadata check: {len(present)}/{len(present) + len(missing)} present, {len(missing)} missing.")
    if missing:
        print(f"FAIL: Missing in global-metadata.dat: {missing}", file=sys.stderr)
        return 1
    print(f"Wrote validated profile to {out_dir}")

    if args.scan_statics or args.scan_statics_json or args.fail_on_static_leaks:
        print(f"Static leak scan: {len(leaks)} untracked mutable class(es) with static session-service references.")
        for item in leaks[:20]:
            label = f"{item['namespace']}.{item['name']}" if item["namespace"] else item["name"]
            print(f"  - {label}: {item['fields']}")
        if args.scan_statics_json:
            args.scan_statics_json.parent.mkdir(parents=True, exist_ok=True)
            report = {
                "client_version": client_version,
                "tracked_count": len(static_isolation),
                "dedicated_count": len(dedicated),
                "untracked_mutable_count": len(leaks),
                "findings": leaks,
            }
            args.scan_statics_json.write_text(
                json.dumps(report, indent=2, ensure_ascii=False) + "\n",
                encoding="utf-8",
            )
            print(f"Wrote static-leak report to {args.scan_statics_json}")
        if args.fail_on_static_leaks and leaks:
            return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
