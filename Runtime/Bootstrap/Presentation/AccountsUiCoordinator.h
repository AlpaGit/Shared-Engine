#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "Runtime/Bootstrap/Presentation/SessionPresentationCoordinator.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionLifetime.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"
#include "Runtime/Presentation/Accounts/AccountManagerModel.h"
#include "Runtime/Presentation/Input/InputGate.h"
#include "Runtime/Presentation/Input/ShortcutRegistry.h"
#include "Runtime/Presentation/Tabs/TabStrip.h"
#include "Runtime/Presentation/Widgets/AccountsWidgetModel.h"

namespace single_window::bootstrap::presentation {

// Portable Bootstrap coordinator uniting TabStrip, AccountManagerModel,
// AccountsWidgetModel, ShortcutRegistry, InputGate revocation, and SessionRegistry
// retirement. Implements ISessionSelectionTrigger and ISessionCloseTrigger so all
// UI selections and closures flow through the single SessionKey-validated host paths.
// Zero OS, Win32, Unity, IL2CPP, or Dofus dependencies — directly reusable with C# views.
class AccountsUiCoordinator final
    : public ISessionSelectionTrigger,
      public ISessionCloseTrigger,
      private core::sessions::ISessionCloseParticipant {
public:
    AccountsUiCoordinator(
        core::sessions::SessionRegistry& registry,
        single_window::presentation::input::InputGate& input_gate,
        single_window::presentation::widgets::IUiPreferencesStore* preferences_store = nullptr);
    ~AccountsUiCoordinator() override;

    AccountsUiCoordinator(const AccountsUiCoordinator&) = delete;
    AccountsUiCoordinator& operator=(const AccountsUiCoordinator&) = delete;

    void SyncAccounts(
        const std::vector<single_window::presentation::tabs::TabEntry>& live_entries,
        core::sessions::SessionKey confirmed_active);

    // User interaction entry points (all keyed strictly by full SessionKey).
    void RequestSelectSession(core::sessions::SessionKey key) noexcept;
    void RequestCloseSession(core::sessions::SessionKey key) noexcept;
    bool HandleWheelScroll(int wheel_delta) noexcept;
    bool HandleShortcutPillClick(core::sessions::SessionKey key, std::uint64_t now_ms,
                                 bool double_click = false) noexcept;
    bool HandlePrevShortcutPillClick(std::uint64_t now_ms, bool double_click = false) noexcept;
    bool HandleNextShortcutPillClick(std::uint64_t now_ms, bool double_click = false) noexcept;
    single_window::presentation::input::ShortcutKeyDecision HandleKeyDown(
        const single_window::presentation::widgets::ShortcutChord& pressed) noexcept;
    bool HandleCardReorder(core::sessions::SessionKey dragged_key, std::size_t target_index) noexcept;

    // Revokes transient interactive UI gestures (drag, hover, popover, shortcut capture).
    void RevokeTransientUiState() noexcept;

    // ISessionSelectionTrigger / ISessionCloseTrigger (re-verifies SessionRegistry readiness).
    std::optional<core::sessions::SessionKey> PollRequestedSession() override;
    std::optional<core::sessions::SessionKey> PollRequestedClose() override;

    single_window::presentation::tabs::TabStrip& Tabs() noexcept { return tabs_; }
    const single_window::presentation::tabs::TabStrip& Tabs() const noexcept { return tabs_; }

    single_window::presentation::accounts::AccountManagerModel& Accounts() noexcept { return accounts_; }
    const single_window::presentation::accounts::AccountManagerModel& Accounts() const noexcept { return accounts_; }

    single_window::presentation::widgets::AccountsWidgetModel& Widget() noexcept { return widget_; }
    const single_window::presentation::widgets::AccountsWidgetModel& Widget() const noexcept { return widget_; }

    single_window::presentation::input::ShortcutRegistry& Shortcuts() noexcept { return shortcuts_; }
    const single_window::presentation::input::ShortcutRegistry& Shortcuts() const noexcept { return shortcuts_; }

private:
    void RetireTab(core::sessions::SessionKey key) noexcept;
    void SyncOrderShortcutsToLiveSessions();
    void PersistLiveOrderShortcut(core::sessions::SessionKey key,
                                  const single_window::presentation::widgets::ShortcutChord& chord);

    // ISessionCloseParticipant
    void OnSessionClosing(core::sessions::SessionKey key) override;
    void OnHostShutdown() override;
    bool HasPendingWork(core::sessions::SessionKey) const noexcept override { return false; }
    bool HasAnyPendingWork() const noexcept override { return false; }
    void OnRegistryDestroyed(core::sessions::SessionRegistry*) noexcept override { attached_ = false; }

    core::sessions::SessionRegistry& registry_;
    single_window::presentation::input::InputGate& input_gate_;
    bool attached_ = false;
    single_window::presentation::tabs::TabStrip tabs_{};
    single_window::presentation::accounts::AccountManagerModel accounts_{};
    single_window::presentation::widgets::AccountsWidgetModel widget_;
    single_window::presentation::input::ShortcutRegistry shortcuts_{};
};

}  // namespace single_window::bootstrap::presentation
