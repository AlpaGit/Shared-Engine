#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "Runtime/Core/Sessions/SessionKey.h"

namespace single_window::adapters::presentation::dofus {

struct UiTypeTarget {
    std::string symbol_namespace{};
    std::string type_name{};

    bool Present() const noexcept { return !type_name.empty(); }
};

struct UiElementNames {
    std::string party_toggle{};
    std::string chat_toggle{};
    std::string experience_toggle{};
    std::string character_preview{};
    std::string character_pedestal{};
    std::string character_header{};
    std::string character_name{};
    std::string widget_menu{};
    std::string maximize_button{};
    std::string bug_button{};
    std::string subscription_button{};
    std::string menu_button{};
    std::string options_button{};
    std::string pause_menu{};
    std::string pre_game_menu{};
    std::string main_menu{};
    std::string modal_cover{};
};

struct UiMethodNames {
    std::string adc_release{};
    std::string adc_set_auto{};
    std::string adc_set_forced_rules{};
    std::string adc_set_pause{};
    std::string adc_setup{};
    std::string breed_from_skin{};
    std::string ctx_header_set_text{};
    std::string ctx_divider_set_style{};
    std::string btn_get_main_style{};
    std::string btn_get_size{};
    std::string btn_set_icon{};
    std::string btn_set_icon_pos{};
    std::string btn_set_icon_type{};
    std::string btn_set_main_style{};
    std::string btn_set_size{};
    std::string btn_set_status{};
    std::string btn_set_text{};
    std::string icon_set_color{};
    std::string icon_set_icon{};
    std::string dofus_label_set_text{};
    std::string sw_set_size{};
    std::string sw_set_value_no_notify{};
    std::string tab_get_text_container{};
    std::string tab_set_is_on{};
    std::string tab_set_size{};
    std::string tab_set_text{};
    std::string tab_set_value_no_notify{};
    std::string tog_get_main_color{};
    std::string tog_get_main_style{};
    std::string tog_get_toggle_size{};
    std::string tog_set_icon_sel_val{};
    std::string tog_set_icon_type{};
    std::string tog_set_icon_val{};
    std::string tog_set_main_color{};
    std::string tog_set_main_style{};
    std::string tog_set_toggle_size{};
    std::string tog_set_value_no_notify{};
    std::string dragger_init{};
    std::string ep_release{};
    std::string ep_set_look{};
    std::string hw_set_icon_title{};
    std::string hw_set_show_right_btn{};
    std::string list_basic_set_icon_l{};
    std::string list_check_set_is_on{};
    std::string list_radio_set_is_on{};
    std::string mag_init{};
    std::string mag_set_allow_snap_preview{};
    std::string mag_set_has_background{};
    std::string mag_set_has_shadow{};
    std::string mag_set_is_magnetic{};
    std::string mag_set_is_magnetic_for_others{};
    std::string rw_get_header_widget{};
    std::string rw_set_corner_resizable{};
    std::string rw_set_has_header{};
    std::string rw_set_header_show_close{};
    std::string rw_set_header_title{};
    std::string rw_set_horiz_resizable{};
    std::string rw_set_is_ui_locked{};
    std::string rw_set_vert_resizable{};
    std::string wf_get_close_button{};
    std::string wf_set_has_shadow{};
    std::string wf_set_is_movable{};
    std::string wf_set_show_close{};
    std::string wf_set_title{};
};

// Bootstrap projects validated targets once. The presentation adapter never reads a catalog.
struct DofusAccountsUiTargets {
    UiElementNames elements{};
    UiMethodNames methods{};
    std::string played_character_service_field{};
    std::string player_service_field{};
    std::string right_button_field{};
    UiTypeTarget dofus_label{};
    UiTypeTarget magnetic_window{};
    UiTypeTarget resizable_window{};
    UiTypeTarget dofus_tab{};
    UiTypeTarget dofus_tab_group{};
    UiTypeTarget header_widget{};
    UiTypeTarget element_dragger{};
    UiTypeTarget window_figma{};
    UiTypeTarget dofus_button{};
    UiTypeTarget dofus_toggle{};
    UiTypeTarget shortcut_input{};
    UiTypeTarget entity_portrait{};
    UiTypeTarget animated_displayer{};
    UiTypeTarget entity_look{};
    UiTypeTarget dofus_icon{};
    UiTypeTarget dofus_switch{};
    UiTypeTarget contextual_menu_header{};
    UiTypeTarget divider{};
    UiTypeTarget list_element_basic{};
    UiTypeTarget list_element_radio{};
    UiTypeTarget list_element_checkbox{};
    UiTypeTarget figma_icons{};
    UiTypeTarget tooltip_manipulator{};
    UiTypeTarget addressable_entry{};
    UiTypeTarget addressable_entry_type{};
    UiTypeTarget character_wrapper{};
    UiTypeTarget character_header{};
    UiTypeTarget equipment_component{};
    UiTypeTarget breed_enum{};
    UiTypeTarget breed_data{};
    UiTypeTarget fight_service{};
    std::string fight_service_in_fight_field{};

    bool CoreComplete() const noexcept {
        return magnetic_window.Present() &&
               resizable_window.Present() &&
               dofus_tab.Present();
    }
};

struct UiShortcutBindingView {
    std::uint32_t key_code = 0u;
    bool ctrl = false;
    bool alt = false;
    bool shift = false;

    bool IsSet() const noexcept { return key_code != 0u; }
};

struct DofusUiSlotInput {
    core::sessions::SessionKey key{};
    std::uint32_t order_number = 1u;
    bool active = false;
    bool switchable = false;
    bool loading = false;
    std::uintptr_t ui_doc_gchandle = 0u;
    std::uintptr_t compositor = 0u;
    std::uintptr_t registry = 0u;
    UiShortcutBindingView shortcut{};
    std::string fallback_label{};
};

enum class DofusWidgetOrientation : std::uint8_t {
    Horizontal = 0,
    Vertical = 1,
};

enum class DofusWidgetDensity : std::uint8_t {
    Full = 0,
    Compact = 1,
};

struct DofusUiFrameInput {
    std::int32_t width_px = 0;
    std::int32_t height_px = 0;
    core::sessions::SessionKey active_session{};
    std::uintptr_t active_event_bus = 0u;
    std::uintptr_t active_compositor = 0u;
    std::uintptr_t active_registry = 0u;
    std::uint64_t now_ns = 0u;
    std::uint64_t now_ms = 0u;

    bool widget_visible = true;
    DofusWidgetOrientation widget_orientation = DofusWidgetOrientation::Horizontal;
    DofusWidgetDensity widget_density = DofusWidgetDensity::Full;
    bool widget_show_shortcuts = true;
    bool has_saved_widget_pos = false;
    float saved_widget_left = 12.0f;
    float saved_widget_top = 86.0f;
    bool popover_open = false;
    bool menu_open = false;
    core::sessions::SessionKey capturing_shortcut_key{};
    bool capturing_prev_shortcut = false;
    bool capturing_next_shortcut = false;
    UiShortcutBindingView prev_shortcut{};
    UiShortcutBindingView next_shortcut{};
    bool text_input_active = false;

    std::size_t slot_count = 0u;
    std::array<DofusUiSlotInput, 8u> slots{};

    std::uintptr_t ActiveDocument() const noexcept {
        if (!active_session.IsValid() || slot_count > slots.size()) return 0u;
        std::uintptr_t document = 0u;
        for (std::size_t i = 0; i < slot_count; ++i) {
            const auto& slot = slots[i];
            if (slot.active != (slot.key == active_session)) return 0u;
            if (slot.active) {
                if (document || !slot.ui_doc_gchandle) return 0u;
                document = slot.ui_doc_gchandle;
            }
        }
        for (std::size_t i = 0; i < slot_count; ++i) {
            if (!slots[i].active && slots[i].ui_doc_gchandle == document) return 0u;
        }
        return document;
    }
};

struct DofusUiFrameEvents {
    core::sessions::SessionKey select_key{};
    core::sessions::SessionKey close_key{};
    core::sessions::SessionKey shortcut_pill_click_key{};
    bool shortcut_pill_double_click = false;
    bool prev_shortcut_pill_clicked = false;
    bool prev_shortcut_pill_double_click = false;
    bool next_shortcut_pill_clicked = false;
    bool next_shortcut_pill_double_click = false;
    bool has_key_down = false;
    UiShortcutBindingView key_down{};

    bool has_reorder = false;
    core::sessions::SessionKey reorder_key{};
    std::size_t reorder_target_index = 0u;

    int wheel_delta = 0;
    bool toggle_menu = false;
    bool close_menu = false;
    bool toggle_widget = false;
    bool toggle_popover = false;
    bool close_popover = false;
    bool set_orient_horizontal = false;
    bool set_orient_vertical = false;
    bool set_density_full = false;
    bool set_density_compact = false;
    bool toggle_show_shortcuts = false;
    bool open_menu_from_popover = false;
    bool hide_widget_from_popover = false;

    bool modal_covering_menu = false;
    bool has_widget_position = false;
    float widget_left_px = 0.0f;
    float widget_top_px = 0.0f;

};

}  // namespace single_window::adapters::presentation::dofus
