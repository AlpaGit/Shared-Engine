#include "Experiments/SingleWindowHost/SingleWindowLiveHost.h"
#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositor/ScopedContextGuard.h"

#include <string>
#include <utility>
#include <vector>

namespace single_window::experiments::host {

namespace {

void UpdateLayout(presentation::viewport::ViewAttachment& viewport,
                  const adapters::presentation::unity::ExplicitUnityView& view) {
    viewport.UpdateHostLayout(static_cast<std::uint32_t>(view.pixel_width),
                              static_cast<std::uint32_t>(view.pixel_height), 1.0f, false, 0u);
}

}  // namespace

bool SingleWindowLiveHost::PublishAccount(std::size_t index) {
    const auto* registry = Registry();
    if (!registry || !registry->IsOnOwnerThread() || index >= kMaxSlots ||
        !host_lifetime_ || !presentation_ || !event_source_ || !world_reader_ || !sequence_reader_) {
        return false;
    }
    const std::uint64_t source_id = AccountNumber(index);
    auto& slot = slots_[index];
    if (!source_id || source_id >= kMaxSlots ||
        slot.session_key.IsValid() || !ViewAt(index).HasExplicitHandles()) return false;

    core::diagnostics::SessionEndpointOpenRequest request{};
    request.owner = core::sessions::OwnerTag{source_id};
    request.handles.event_bus_handle = slot.identity.event_bus_handle;
    request.handles.mutable_registry_handle = slot.identity.mutable_registry_handle;
    const auto opened = host_lifetime_->OpenSession(request, 0u);
    if (!opened.Published()) {
        LogLine("session=open_rejected slot=" + std::to_string(source_id) + " detail=" + opened.detail);
        return false;
    }

    // Closing this key unwinds all acquired bindings through the registry's
    // close participants, including when a later source belongs to another account.
    const auto reject = [&](const char* reason) {
        (void)host_lifetime_->CloseSession(opened.key, 0u);
        LogLine(std::string("session=") + reason + " slot=" + std::to_string(source_id));
        return false;
    };

    const auto subscription = event_source_->SubscribeProducer(
        adapters::events::dofus::ProducerHandle{source_id}, opened.key, kCloseEventSource);
    if (!subscription) return reject("producer_register_rejected");
    const auto world = world_reader_->BindWorldSource(
        adapters::worlds::dofus::WorldSourceId{source_id}, opened.key);
    if (!world) return reject("world_register_rejected");
    const auto sequencer = sequence_reader_->BindSequencer(
        adapters::worlds::dofus::SequencerSourceId{source_id}, opened.key);
    if (!sequencer) return reject("sequencer_register_rejected");
    if (!RegisterView(opened.key, ViewAt(index))) return reject("view_register_rejected");

    slot.session_key = opened.key;
    slot.next_close_sequence = 1u;
    slot.close_subscription = *subscription;
    slot.world_binding = *world;
    slot.sequencer_binding = *sequencer;
    if (owned_audio_backend_) {
        owned_audio_backend_->BindSessionSlot(index, slot.session_key);
    }
    return true;
}

void SingleWindowLiveHost::CloseAccount(std::size_t index) {
    auto& slot = slots_[index];
    if (!slot.session_key.IsValid()) return;
    const core::sessions::SessionKey closing_key = slot.session_key;
    if (event_source_ && slot.close_subscription.IsValid()) {
        (void)event_source_->RevokeSubscription(slot.close_subscription);
    }
    if (world_reader_ && slot.world_binding.IsValid()) {
        (void)world_reader_->RevokeWorldSourceBinding(slot.world_binding);
    }
    if (sequence_reader_ && slot.sequencer_binding.IsValid()) {
        (void)sequence_reader_->RevokeSequencerBinding(slot.sequencer_binding);
    }
    slot.close_subscription = {};
    slot.world_binding = {};
    slot.sequencer_binding = {};
    // Keep the key and view available to synchronous focus and visibility callbacks.
    if (host_lifetime_) {
        (void)host_lifetime_->CloseSession(closing_key, 0u);
    } else if (auto* registry = Registry()) {
        registry->Close(closing_key);
    }
    if (host_composition_ && host_composition_->FrameCoordinator().FocusedSession() == closing_key) {
        host_composition_->FrameCoordinator().SetFocusedSession(std::nullopt);
    }
    if (accounts_ui_adapter_) {
        accounts_ui_adapter_->OnSessionClosed(closing_key, 0u);
    }
    if (owned_audio_backend_) {
        owned_audio_backend_->UnbindSessionSlot(index);
    }
    startup_loading_.OnSessionClosed(closing_key);
    if (suspended_view_ == closing_key) suspended_view_.reset();
    slot.session_key = {};
    slot.phase = SlotPhase::Empty;
}

void SingleWindowLiveHost::CapturePrimarySession(void* compositor_instance, std::uint64_t now_ns) {
    if (host_.Ready() || !projection_backend_ || !projection_backend_->IsResolved() ||
        !session_backend_ || !session_backend_->IsResolved()) {
        return;
    }
    const auto discovery = session_backend_->DiscoverCompositorSessionWithStatus(compositor_instance);
    if (last_startup_status_ != discovery.status) {
        last_startup_status_ = discovery.status;
        LogLine(std::string("host=startup discovery=") +
                adapters::sessions::dofus::SessionDiscoveryStatusName(discovery.status) +
                " pass=" + std::to_string(pass_counter_));
    }
    const auto& discovered = discovery.objects;
    if (!discovered.has_value()) {
        return;
    }
    auto captured = projection_backend_->CapturePrimaryViewOnce();
    if (!captured.has_value()) {
        return;
    }

    host_.surface = std::move(*captured);
    host_.identity = {reinterpret_cast<std::uintptr_t>(discovered->compositor),
                      reinterpret_cast<std::uintptr_t>(discovered->event_bus),
                      reinterpret_cast<std::uintptr_t>(discovered->registry)};
    UpdateLayout(presentation_->Viewport(), host_.surface);
    if (!PublishAccount(0)) {
        projection_backend_->ReleaseCapturedPrimaryView(host_.surface);
        host_ = {};
        return;
    }
    slots_[0].phase = SlotPhase::TechnicalViewStaged;

    const auto sw = presentation_->Coordinator().SwitchToSession(slots_[0].session_key, now_ns);
    if (!sw.succeeded || !presentation_->Coordinator().IsPresentationConfirmed()) {
        CloseAccount(0);
        host_.identity = {};
        projection_backend_->ReleaseCapturedPrimaryView(host_.surface);
        slots_[0] = {};
        LogLine("primary_session=focus_commit_failed detail=" + sw.detail);
        return;
    }

    session_backend_->RecordDiscoveredSession(*discovered);
    if (secondary_bootstrap_) {
        secondary_bootstrap_->RegisterPrimaryCompositor(
            compositor_instance, host_.surface.camera_component_gchandle);
    }
    slots_[0].phase = SlotPhase::SessionObserved;
    startup_loading_.MarkEngineReady();
    LogLine("primary_session=captured_and_published width=" + std::to_string(host_.surface.pixel_width) +
            " height=" + std::to_string(host_.surface.pixel_height) +
            " zero_rt=" + (host_.surface.zero_render_texture ? "1" : "0"));
}

void SingleWindowLiveHost::ShutdownAccountsUi(std::uint64_t now_ns) noexcept {
    if (accounts_ui_adapter_) {
        if (accounts_ui_mounted_slot_ != 0u && secondary_bootstrap_) {
            adapters::sessions::dofus::ScopedContextGuard ctx(
                secondary_bootstrap_.get(),
                secondary_bootstrap_->EnterSlotContext(accounts_ui_mounted_slot_));
            accounts_ui_adapter_->Shutdown(now_ns);
        } else {
            accounts_ui_adapter_->Shutdown(now_ns);
        }
        accounts_ui_adapter_.reset();
    }
    accounts_ui_mounted_slot_ = 0u;
    accounts_ui_init_attempted_ = false;
    account_tabs_.clear();
}

std::size_t SingleWindowLiveHost::SyncAccountTabs() {
    auto& ui = presentation_->AccountsUi();
    const auto active_key = presentation_->Viewport().AttachedSession();
    const std::size_t first_idx = IsNeutral() ? 1u : 0u;
    // A close request retires the tab before physical disconnect completes.
    account_tabs_.reserve(kMaxSlots);
    std::size_t count = 0;
    std::size_t active_slot_idx = kMaxSlots;
    for (std::size_t i = first_idx; i < kMaxSlots; ++i) {
        const auto& sl = slots_[i];
        if (!sl.session_key.IsValid() || sl.close_requested ||
            sl.phase == SlotPhase::Empty || sl.phase == SlotPhase::Disconnecting ||
            sl.phase == SlotPhase::DisconnectFailed) {
            continue;
        }
        const bool switchable = core::sessions::IsSlotSwitchable(
            ToCoreSlotPhase(sl.phase), sl.close_requested, sl.session_key, *Registry());
        if (count == account_tabs_.size()) account_tabs_.emplace_back();
        auto& entry = account_tabs_[count++];
        if (entry.key != sl.session_key) {
            entry.key = sl.session_key;
            entry.label = "Compte " + std::to_string(AccountNumber(i));
        }
        entry.active = (sl.session_key == active_key);
        entry.switchable = switchable;
        entry.status = (sl.phase == SlotPhase::ZaapLinking ||
                        sl.phase == SlotPhase::TechnicalViewStaged ||
                        sl.phase == SlotPhase::CompositorBooting)
            ? presentation::tabs::TabStatus::Opening
            : presentation::tabs::TabStatus::InGame;
        if (entry.active) {
            active_slot_idx = i;
        }
    }
    account_tabs_.resize(count);
    ui.SyncAccounts(account_tabs_, active_key);
    return active_slot_idx;
}

void SingleWindowLiveHost::TickAccountsUi(const core::diagnostics::FrameObservationInput& input) {
    if (!host_.Ready() || !startup_loading_.IsVerified() || game_assembly_module_ == nullptr ||
        host_.surface.panel_settings_gchandle == 0u || !presentation_ || !Registry()) {
        return;
    }
    if (!accounts_ui_init_attempted_) {
        accounts_ui_init_attempted_ = true;
        if (accounts_ui_targets_.CoreComplete()) {
            auto adapter = std::make_unique<adapters::presentation::dofus::DofusAccountsUiAdapter>();
            shared_assets::loading::SharedAssetHost* shared_assets =
                host_composition_ ? host_composition_->Assets() : nullptr;
            if (adapter->Initialize(game_assembly_module_, accounts_ui_targets_,
                                    shared_assets, &portrait_asset_provider_)) {
                accounts_ui_adapter_ = std::move(adapter);
                LogLine("accounts_ui=initialized");
            } else {
                LogLine("accounts_ui=init_failed");
            }
        }
    }
    if (!accounts_ui_adapter_) {
        return;
    }

    const auto active_slot_idx = SyncAccountTabs();
    const auto focus_snap = presentation_->Coordinator().Focus().Snapshot();
    const auto interactive_owner = presentation_->Input().InteractiveOwner();
    const bool mounted_view_still_visible =
        active_slot_idx != kMaxSlots &&
        active_slot_idx == accounts_ui_mounted_slot_ &&
        projection_backend_ != nullptr &&
        projection_backend_->HasVisibleTargets(ViewAt(active_slot_idx));
    // Visual mounting tracks the confirmed visible session even while the OS window is
    // unfocused (e.g. launching behind Ankama Launcher); interactive input remains gated
    // strictly on InputGate::InteractiveOwner().
    const bool view_ready =
        active_slot_idx != kMaxSlots &&
        focus_snap.phase == core::focus::FocusTransferPhase::Idle &&
        focus_snap.active_session.IsValid() &&
        slots_[active_slot_idx].session_key == focus_snap.active_session &&
        projection_backend_ != nullptr &&
        projection_backend_->HasVisibleTargets(ViewAt(active_slot_idx));
    if (!view_ready) {
        if (!mounted_view_still_visible) {
            accounts_ui_adapter_->InvalidateMountedLayout();
        }
        accounts_ui_adapter_->RevokeTransientInput();
        return;
    }
    const bool input_allowed =
        interactive_owner.IsValid() && interactive_owner == focus_snap.active_session;
    if (!input_allowed) {
        accounts_ui_adapter_->RevokeTransientInput();
    }

    auto& ui = presentation_->AccountsUi();
    const std::size_t first_idx = IsNeutral() ? 1u : 0u;
    // Visual order can differ from slot order after a drag.
    adapters::presentation::dofus::DofusUiFrameInput frame{};
    frame.width_px = host_.surface.pixel_width;
    frame.height_px = host_.surface.pixel_height;
    frame.active_session = focus_snap.active_session;
    frame.active_event_bus = (active_slot_idx == 0u) ? host_.identity.event_bus_handle
                                                     : slots_[active_slot_idx].identity.event_bus_handle;
    frame.active_compositor = (active_slot_idx == 0u) ? host_.identity.compositor_handle
                                                      : slots_[active_slot_idx].identity.compositor_handle;
    frame.active_registry = (active_slot_idx == 0u) ? host_.identity.mutable_registry_handle
                                                    : slots_[active_slot_idx].identity.mutable_registry_handle;
    frame.now_ns = input.timestamp_ns;
    frame.now_ms = input.timestamp_ns / 1'000'000ull;

    const auto& prefs = ui.Widget().Preferences();
    frame.widget_visible = prefs.widget_visible;
    frame.widget_orientation = (prefs.orientation == presentation::widgets::WidgetOrientation::Vertical)
        ? adapters::presentation::dofus::DofusWidgetOrientation::Vertical
        : adapters::presentation::dofus::DofusWidgetOrientation::Horizontal;
    frame.widget_density = (prefs.density == presentation::widgets::WidgetDensity::Compact)
        ? adapters::presentation::dofus::DofusWidgetDensity::Compact
        : adapters::presentation::dofus::DofusWidgetDensity::Full;
    frame.widget_show_shortcuts = prefs.show_shortcuts;
    frame.has_saved_widget_pos = prefs.has_saved_position;
    frame.saved_widget_left = prefs.left_px;
    frame.saved_widget_top = prefs.top_px;
    frame.popover_open = ui.Widget().IsPopoverOpen();
    frame.menu_open = ui.Accounts().IsMenuOpen();
    frame.capturing_shortcut_key = ui.Shortcuts().CapturingSession();
    frame.capturing_prev_shortcut = ui.Shortcuts().IsCapturingPrevious();
    frame.capturing_next_shortcut = ui.Shortcuts().IsCapturingNext();
    const auto prev_sc = ui.Shortcuts().PreviousBinding();
    const auto next_sc = ui.Shortcuts().NextBinding();
    frame.prev_shortcut = {prev_sc.key_code, prev_sc.ctrl, prev_sc.alt, prev_sc.shift};
    frame.next_shortcut = {next_sc.key_code, next_sc.ctrl, next_sc.alt, next_sc.shift};
    frame.text_input_active = presentation_->Input().TextFocus().focused ||
                              presentation_->Input().TextFocus().ime_composing;

    const auto& ordered = ui.Tabs().OrderedEntries();
    for (const auto& tab : ordered) {
        if (frame.slot_count >= frame.slots.size()) break;
        std::size_t slot_idx = kMaxSlots;
        for (std::size_t i = first_idx; i < kMaxSlots; ++i) {
            if (slots_[i].session_key == tab.key) {
                slot_idx = i;
                break;
            }
        }
        if (slot_idx >= kMaxSlots) continue;
        auto& dst = frame.slots[frame.slot_count++];
        dst.key = tab.key;
        dst.order_number = tab.order_number;
        dst.active = tab.active;
        dst.switchable = tab.switchable;
        dst.loading = (tab.status == presentation::tabs::TabStatus::Opening);
        dst.ui_doc_gchandle = ViewAt(slot_idx).ui_document_gchandle;
        dst.compositor = (slot_idx == 0u) ? host_.identity.compositor_handle
                                          : slots_[slot_idx].identity.compositor_handle;
        dst.registry = (slot_idx == 0u) ? host_.identity.mutable_registry_handle
                                        : slots_[slot_idx].identity.mutable_registry_handle;
        const auto sc = ui.Shortcuts().BindingOf(tab.key);
        dst.shortcut = {sc.key_code, sc.ctrl, sc.alt, sc.shift};
        dst.fallback_label = tab.label;
    }

    // Detach inside the outgoing slot's static context before mounting the incoming document.
    if (accounts_ui_mounted_slot_ != 0u && accounts_ui_mounted_slot_ != active_slot_idx) {
        if (secondary_bootstrap_) {
            adapters::sessions::dofus::ScopedContextGuard prev_ctx(
                secondary_bootstrap_.get(),
                secondary_bootstrap_->EnterSlotContext(accounts_ui_mounted_slot_));
            accounts_ui_adapter_->DetachFromActiveDocument();
        } else {
            accounts_ui_adapter_->DetachFromActiveDocument();
        }
    }

    // Rendering and input sampling must both see the active slot's static context.
    adapters::presentation::dofus::DofusUiFrameEvents ev{};
    if (secondary_bootstrap_) {
        adapters::sessions::dofus::ScopedContextGuard active_ctx(
            secondary_bootstrap_.get(),
            secondary_bootstrap_->EnterSlotContext(active_slot_idx));
        ev = accounts_ui_adapter_->Tick(frame);
    } else {
        ev = accounts_ui_adapter_->Tick(frame);
    }
    accounts_ui_mounted_slot_ = active_slot_idx;

    // The coordinator validates session keys again before applying a command.
    ui.Accounts().SetCoveredByClientModal(ev.modal_covering_menu);
    if (ev.has_widget_position) {
        ui.Widget().ObserveWidgetPosition(ev.widget_left_px, ev.widget_top_px);
    }
    if (!input_allowed) {
        return;
    }
    if (ev.toggle_menu) {
        ui.Accounts().ToggleMenuOpen();
        ui.Shortcuts().CancelCapture();
    }
    if (ev.close_menu) {
        ui.Accounts().SetMenuOpen(false);
        ui.Shortcuts().CancelCapture();
    }
    if (ev.toggle_widget) {
        ui.Widget().ToggleWidgetVisible();
    }
    if (ev.close_popover) {
        ui.Widget().ClosePopover();
    } else if (ev.toggle_popover) {
        ui.Widget().TogglePopover();
    }
    if (ev.set_orient_horizontal) {
        ui.Widget().SetOrientation(presentation::widgets::WidgetOrientation::Horizontal);
    }
    if (ev.set_orient_vertical) {
        ui.Widget().SetOrientation(presentation::widgets::WidgetOrientation::Vertical);
    }
    if (ev.set_density_full) {
        ui.Widget().SetDensity(presentation::widgets::WidgetDensity::Full);
    }
    if (ev.set_density_compact) {
        ui.Widget().SetDensity(presentation::widgets::WidgetDensity::Compact);
    }
    if (ev.toggle_show_shortcuts) {
        ui.Widget().ToggleShowShortcuts();
    }
    if (ev.open_menu_from_popover) {
        ui.Widget().ClosePopover();
        ui.Accounts().SetMenuOpen(true);
    }
    if (ev.hide_widget_from_popover) {
        ui.Widget().SetWidgetVisible(false);
    }
    if (ev.has_reorder && ev.reorder_key.IsValid()) {
        (void)ui.HandleCardReorder(ev.reorder_key, ev.reorder_target_index);
    }
    if (ev.shortcut_pill_click_key.IsValid()) {
        (void)ui.HandleShortcutPillClick(ev.shortcut_pill_click_key, frame.now_ms, ev.shortcut_pill_double_click);
    }
    if (ev.prev_shortcut_pill_clicked) {
        (void)ui.HandlePrevShortcutPillClick(frame.now_ms, ev.prev_shortcut_pill_double_click);
    }
    if (ev.next_shortcut_pill_clicked) {
        (void)ui.HandleNextShortcutPillClick(frame.now_ms, ev.next_shortcut_pill_double_click);
    }
    if (ev.has_key_down) {
        presentation::widgets::ShortcutChord chord{
            ev.key_down.key_code, ev.key_down.ctrl, ev.key_down.alt, ev.key_down.shift};
        (void)ui.HandleKeyDown(chord);
    }
    if (ev.wheel_delta != 0) {
        (void)ui.HandleWheelScroll(ev.wheel_delta);
    }
    if (ev.select_key.IsValid()) {
        ui.RequestSelectSession(ev.select_key);
    }
    if (ev.close_key.IsValid()) {
        ui.RequestCloseSession(ev.close_key);
    }
}

}  // namespace single_window::experiments::host
