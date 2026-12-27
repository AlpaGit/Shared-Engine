#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <optional>

#include "Runtime/Bootstrap/Presentation/SessionPresentationCoordinator.h"

namespace single_window::experiments::host {

// Optional temporary Win32 diagnostic selection and close trigger (Alt+1..Alt+8 to switch,
// Ctrl+Alt+W to close the active account, Ctrl+Alt+1..8 to close a specific slot when our
// process window is foreground). Isolated from SingleWindowLiveHost so production/Ankama C#
// UI tabs or tests can inject any ISessionSelectionTrigger / ISessionCloseTrigger without Win32.
class Win32DiagnosticHotkeys final
    : public bootstrap::presentation::ISessionSelectionTrigger,
      public bootstrap::presentation::ISessionCloseTrigger {
public:
    static constexpr std::size_t kMaxSlots = 8u;
    using SlotLookupFn = std::function<std::optional<core::sessions::SessionKey>(std::size_t)>;
    using ActiveLookupFn = std::function<std::optional<core::sessions::SessionKey>()>;

    explicit Win32DiagnosticHotkeys(SlotLookupFn lookup, ActiveLookupFn active_lookup = {});

    std::optional<core::sessions::SessionKey> PollRequestedSession() override;
    std::optional<core::sessions::SessionKey> PollRequestedClose() override;

private:
    static bool IsProcessWindowForeground() noexcept;

    SlotLookupFn lookup_{};
    ActiveLookupFn active_lookup_{};
    std::array<bool, kMaxSlots> prev_switch_down_{};
    std::array<bool, kMaxSlots> prev_close_slot_down_{};
    bool prev_close_active_down_ = false;
};

}  // namespace single_window::experiments::host
