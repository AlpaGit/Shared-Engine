#include "Runtime/Bootstrap/Presentation/AccountsUiCoordinator.h"

namespace single_window::bootstrap::presentation {

AccountsUiCoordinator::AccountsUiCoordinator(
    core::sessions::SessionRegistry& registry,
    single_window::presentation::input::InputGate& input_gate,
    single_window::presentation::widgets::IUiPreferencesStore* preferences_store)
    : registry_(registry),
      input_gate_(input_gate),
      widget_(preferences_store) {
    attached_ = registry_.AttachCloseParticipant(this);
    (void)widget_.LoadPreferences();
    shortcuts_.SetPreviousBinding(widget_.PrevAccountShortcut());
    shortcuts_.SetNextBinding(widget_.NextAccountShortcut());
}

AccountsUiCoordinator::~AccountsUiCoordinator() {
    if (attached_) {
        registry_.DetachCloseParticipant(this);
        attached_ = false;
    }
}

void AccountsUiCoordinator::SyncAccounts(
    const std::vector<single_window::presentation::tabs::TabEntry>& live_entries,
    core::sessions::SessionKey confirmed_active) {
    const auto changes = tabs_.Sync(live_entries, confirmed_active);
    for (std::size_t i = 0; i < changes.retired_count; ++i) {
        RetireTab(changes.retired[i]);
    }
    if (changes.order_changed) SyncOrderShortcutsToLiveSessions();
    widget_.TickPositionPersistence();
}

void AccountsUiCoordinator::RequestSelectSession(core::sessions::SessionKey key) noexcept {
    if (!key.IsValid() || !registry_.IsReady(key) || !tabs_.IsSwitchable(key)) {
        return;
    }
    accounts_.QueueSelect(key);
}

void AccountsUiCoordinator::RequestCloseSession(core::sessions::SessionKey key) noexcept {
    if (!key.IsValid() || !registry_.IsReady(key) || !tabs_.Contains(key)) {
        return;
    }
    accounts_.QueueClose(key);
}

bool AccountsUiCoordinator::HandleWheelScroll(int wheel_delta) noexcept {
    const auto next = tabs_.StepWheel(wheel_delta, tabs_.ConfirmedActive());
    if (!next.has_value() || !registry_.IsReady(*next)) {
        return false;
    }
    accounts_.QueueSelect(*next);
    return true;
}

bool AccountsUiCoordinator::HandleShortcutPillClick(
    core::sessions::SessionKey key,
    std::uint64_t now_ms, bool double_click) noexcept {
    if (!key.IsValid() || !tabs_.Contains(key) || !registry_.IsReady(key)) {
        return false;
    }
    const bool reset = shortcuts_.OnShortcutPillClicked(key, now_ms, double_click);
    if (reset) {
        PersistLiveOrderShortcut(key, {});
    }
    return reset;
}

bool AccountsUiCoordinator::HandlePrevShortcutPillClick(std::uint64_t now_ms, bool double_click) noexcept {
    const bool reset = shortcuts_.OnPreviousPillClicked(now_ms, double_click);
    if (reset) {
        widget_.SetPrevAccountShortcut({});
    }
    return reset;
}

bool AccountsUiCoordinator::HandleNextShortcutPillClick(std::uint64_t now_ms, bool double_click) noexcept {
    const bool reset = shortcuts_.OnNextPillClicked(now_ms, double_click);
    if (reset) {
        widget_.SetNextAccountShortcut({});
    }
    return reset;
}

single_window::presentation::input::ShortcutKeyDecision
AccountsUiCoordinator::HandleKeyDown(
    const single_window::presentation::widgets::ShortcutChord& pressed) noexcept {
    const bool ui_open = widget_.IsPopoverOpen() || accounts_.IsMenuOpen();
    const auto decision = shortcuts_.OnKeyDown(
        pressed, input_gate_, ui_open, accounts_.IsCoveredByClientModal());

    using single_window::presentation::input::ShortcutCaptureTarget;
    using single_window::presentation::input::ShortcutKeyOutcome;
    switch (decision.outcome) {
        case ShortcutKeyOutcome::CaptureAssigned:
        case ShortcutKeyOutcome::CaptureCleared:
            if (decision.capture_target == ShortcutCaptureTarget::Session) {
                PersistLiveOrderShortcut(decision.target, decision.assigned_chord);
            } else if (decision.capture_target == ShortcutCaptureTarget::PreviousAccount) {
                widget_.SetPrevAccountShortcut(decision.assigned_chord);
            } else if (decision.capture_target == ShortcutCaptureTarget::NextAccount) {
                widget_.SetNextAccountShortcut(decision.assigned_chord);
            }
            break;
        case ShortcutKeyOutcome::SelectTriggered:
            RequestSelectSession(decision.target);
            break;
        case ShortcutKeyOutcome::StepPrevious:
            (void)HandleWheelScroll(-1);
            break;
        case ShortcutKeyOutcome::StepNext:
            (void)HandleWheelScroll(1);
            break;
        case ShortcutKeyOutcome::EscapeCloseUi:
            if (widget_.IsPopoverOpen()) {
                widget_.ClosePopover();
            } else if (accounts_.IsMenuOpen()) {
                accounts_.SetMenuOpen(false);
            }
            break;
        default:
            break;
    }
    return decision;
}

bool AccountsUiCoordinator::HandleCardReorder(
    core::sessions::SessionKey dragged_key,
    std::size_t target_index) noexcept {
    if (!tabs_.Reorder(dragged_key, target_index)) {
        return false;
    }
    SyncOrderShortcutsToLiveSessions();
    return true;
}

void AccountsUiCoordinator::RevokeTransientUiState() noexcept {
    accounts_.RevokeActiveInteractions();
    widget_.ClosePopover();
    shortcuts_.CancelCapture();
}

std::optional<core::sessions::SessionKey> AccountsUiCoordinator::PollRequestedSession() {
    if (!registry_.IsOnOwnerThread() || registry_.IsShuttingDown()) {
        return std::nullopt;
    }
    const auto candidate = accounts_.ConsumeSelect(tabs_);
    if (!candidate.has_value() || !registry_.IsReady(*candidate)) {
        return std::nullopt;
    }
    return candidate;
}

std::optional<core::sessions::SessionKey> AccountsUiCoordinator::PollRequestedClose() {
    if (!registry_.IsOnOwnerThread() || registry_.IsShuttingDown()) {
        return std::nullopt;
    }
    const auto candidate = accounts_.ConsumeClose(tabs_);
    if (!candidate.has_value() || !registry_.IsReady(*candidate)) {
        return std::nullopt;
    }
    return candidate;
}

void AccountsUiCoordinator::SyncOrderShortcutsToLiveSessions() {
    const auto& entries = tabs_.OrderedEntries();
    for (std::size_t i = 0; i < entries.size() &&
         i < single_window::presentation::widgets::WidgetPreferences::kMaxSavedShortcuts; ++i) {
        const auto saved = widget_.OrderShortcut(i);
        if (saved.IsSet()) {
            shortcuts_.SetBinding(entries[i].key, saved);
        } else {
            shortcuts_.ClearBinding(entries[i].key);
        }
    }
}

void AccountsUiCoordinator::PersistLiveOrderShortcut(
    core::sessions::SessionKey key,
    const single_window::presentation::widgets::ShortcutChord& chord) {
    if (const auto idx = tabs_.OrderIndexOf(key); idx.has_value()) {
        widget_.SetOrderShortcut(*idx, chord);
    }
}

void AccountsUiCoordinator::RetireTab(core::sessions::SessionKey key) noexcept {
    accounts_.OnSessionClosed(key);
    shortcuts_.OnSessionClosed(key);
}

void AccountsUiCoordinator::OnSessionClosing(core::sessions::SessionKey key) {
    const bool removed = tabs_.OnSessionClosed(key);
    RetireTab(key);
    if (removed) SyncOrderShortcutsToLiveSessions();
}

void AccountsUiCoordinator::OnHostShutdown() {
    RevokeTransientUiState();
    accounts_.SetMenuOpen(false);
    (void)widget_.SavePreferences();
}

}  // namespace single_window::bootstrap::presentation
