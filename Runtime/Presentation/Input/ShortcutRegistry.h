#pragma once

#include <cstdint>
#include <optional>
#include <unordered_map>

#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Presentation/Input/InputGate.h"
#include "Runtime/Presentation/Widgets/AccountsWidgetModel.h"

namespace single_window::presentation::input {

enum class ShortcutCaptureTarget : std::uint8_t {
    None = 0,
    Session = 1,
    PreviousAccount = 2,
    NextAccount = 3,
};

enum class ShortcutKeyOutcome : std::uint8_t {
    PassThrough = 0,
    BlockedByTextInput = 1,
    CaptureCancelled = 2,
    CaptureCleared = 3,
    CaptureAssigned = 4,
    SelectTriggered = 5,
    EscapeCloseUi = 6,
    StepPrevious = 7,
    StepNext = 8,
};

struct ShortcutKeyDecision {
    ShortcutKeyOutcome outcome = ShortcutKeyOutcome::PassThrough;
    ShortcutCaptureTarget capture_target = ShortcutCaptureTarget::None;
    core::sessions::SessionKey target{};
    widgets::ShortcutChord assigned_chord{};
};

// Portable key-code constants (matching standard virtual-key codes without including Win32).
inline constexpr std::uint32_t kKeyEscape = 0x1Bu;
inline constexpr std::uint32_t kKeyBackspace = 0x08u;
inline constexpr std::uint32_t kKeyDelete = 0x2Eu;

// Portable shortcut registry keyed strictly by full SessionKey plus host-level
// previous/next account stepping bindings.
// Integrates with InputGate so typing in a text field or active IME composition
// never steals keys, and session closure or focus revocation immediately cancels capture.
class ShortcutRegistry final {
public:
    static constexpr std::uint64_t kDoubleClickResetWindowMs = 450u;

    // Handles a click on a session's shortcut pill.
    // A rapid second click on the same SessionKey resets its shortcut immediately
    // and cancels capture instead of keeping the key listener armed.
    bool OnShortcutPillClicked(core::sessions::SessionKey target, std::uint64_t now_ms,
                               bool double_click = false) noexcept;
    bool OnPreviousPillClicked(std::uint64_t now_ms, bool double_click = false) noexcept;
    bool OnNextPillClicked(std::uint64_t now_ms, bool double_click = false) noexcept;

    bool BeginCapture(core::sessions::SessionKey target) noexcept;
    void BeginCapturePrevious() noexcept;
    void BeginCaptureNext() noexcept;
    void CancelCapture() noexcept;

    ShortcutCaptureTarget CaptureTarget() const noexcept { return capture_target_; }
    core::sessions::SessionKey CapturingSession() const noexcept {
        return capture_target_ == ShortcutCaptureTarget::Session ? capturing_key_ : core::sessions::SessionKey{};
    }
    bool IsCapturingPrevious() const noexcept { return capture_target_ == ShortcutCaptureTarget::PreviousAccount; }
    bool IsCapturingNext() const noexcept { return capture_target_ == ShortcutCaptureTarget::NextAccount; }
    bool IsCapturing() const noexcept { return capture_target_ != ShortcutCaptureTarget::None; }

    // Assigns (or clears when !chord.IsSet()) a binding, clearing any conflict across
    // all sessions as well as previous/next account bindings.
    void SetBinding(core::sessions::SessionKey target, const widgets::ShortcutChord& chord);
    void ClearBinding(core::sessions::SessionKey target) noexcept;
    widgets::ShortcutChord BindingOf(core::sessions::SessionKey target) const noexcept;

    void SetPreviousBinding(const widgets::ShortcutChord& chord) noexcept;
    void ClearPreviousBinding() noexcept;
    widgets::ShortcutChord PreviousBinding() const noexcept { return prev_binding_; }

    void SetNextBinding(const widgets::ShortcutChord& chord) noexcept;
    void ClearNextBinding() noexcept;
    widgets::ShortcutChord NextBinding() const noexcept { return next_binding_; }

    // Processes a non-modifier, non-repeat key press with full InputGate awareness.
    ShortcutKeyDecision OnKeyDown(
        const widgets::ShortcutChord& pressed,
        const InputGate& input_gate,
        bool ui_modal_or_popover_open,
        bool covered_by_client_modal) noexcept;

    // Immediately revokes capture and removes bindings for a closed session generation.
    void OnSessionClosed(core::sessions::SessionKey key) noexcept;

    std::uint64_t Revision() const noexcept { return revision_; }

private:
    bool OnPillClicked(ShortcutCaptureTarget kind, core::sessions::SessionKey key,
                       std::uint64_t now_ms, bool double_click) noexcept;
    void StartCapture(ShortcutCaptureTarget kind, core::sessions::SessionKey key) noexcept;
    void ClearTarget(ShortcutCaptureTarget kind, core::sessions::SessionKey key) noexcept;
    void ClearConflictingSessionBindings(
        const widgets::ShortcutChord& chord,
        core::sessions::SessionKey exempt_key = {}) noexcept;

    std::unordered_map<core::sessions::SessionKey, widgets::ShortcutChord, core::sessions::SessionKeyHash>
        bindings_{};
    widgets::ShortcutChord prev_binding_{};
    widgets::ShortcutChord next_binding_{};
    ShortcutCaptureTarget capture_target_ = ShortcutCaptureTarget::None;
    core::sessions::SessionKey capturing_key_{};
    std::optional<std::uint64_t> last_pill_click_ms_{};
    std::uint64_t revision_ = 0u;
};

}  // namespace single_window::presentation::input
