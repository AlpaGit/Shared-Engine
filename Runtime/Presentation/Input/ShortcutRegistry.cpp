#include "Runtime/Presentation/Input/ShortcutRegistry.h"

namespace single_window::presentation::input {

void ShortcutRegistry::ClearConflictingSessionBindings(
    const widgets::ShortcutChord& chord,
    core::sessions::SessionKey exempt_key) noexcept {
    if (!chord.IsSet()) {
        return;
    }
    for (auto it = bindings_.begin(); it != bindings_.end();) {
        if (it->first != exempt_key && it->second == chord) {
            it = bindings_.erase(it);
        } else {
            ++it;
        }
    }
}

bool ShortcutRegistry::OnPillClicked(
    ShortcutCaptureTarget kind, core::sessions::SessionKey key,
    std::uint64_t now_ms, bool double_click) noexcept {
    if (kind == ShortcutCaptureTarget::Session && !key.IsValid()) return false;
    const bool repeated = capture_target_ == kind && capturing_key_ == key &&
        last_pill_click_ms_ && now_ms >= *last_pill_click_ms_ &&
        now_ms - *last_pill_click_ms_ <= kDoubleClickResetWindowMs;
    if (double_click || repeated) {
        CancelCapture();
        ClearTarget(kind, key);
        return true;
    }
    StartCapture(kind, key);
    last_pill_click_ms_ = now_ms;
    return false;
}

bool ShortcutRegistry::OnShortcutPillClicked(
    core::sessions::SessionKey key, std::uint64_t now_ms, bool double_click) noexcept {
    return OnPillClicked(ShortcutCaptureTarget::Session, key, now_ms, double_click);
}

bool ShortcutRegistry::OnPreviousPillClicked(std::uint64_t now_ms, bool double_click) noexcept {
    return OnPillClicked(ShortcutCaptureTarget::PreviousAccount, {}, now_ms, double_click);
}

bool ShortcutRegistry::OnNextPillClicked(std::uint64_t now_ms, bool double_click) noexcept {
    return OnPillClicked(ShortcutCaptureTarget::NextAccount, {}, now_ms, double_click);
}

void ShortcutRegistry::ClearTarget(ShortcutCaptureTarget kind, core::sessions::SessionKey key) noexcept {
    switch (kind) {
        case ShortcutCaptureTarget::Session: ClearBinding(key); break;
        case ShortcutCaptureTarget::PreviousAccount: ClearPreviousBinding(); break;
        case ShortcutCaptureTarget::NextAccount: ClearNextBinding(); break;
        case ShortcutCaptureTarget::None: break;
    }
}

void ShortcutRegistry::StartCapture(ShortcutCaptureTarget kind, core::sessions::SessionKey key) noexcept {
    capture_target_ = kind;
    capturing_key_ = key;
    last_pill_click_ms_.reset();
    ++revision_;
}

bool ShortcutRegistry::BeginCapture(core::sessions::SessionKey target) noexcept {
    if (!target.IsValid()) return false;
    StartCapture(ShortcutCaptureTarget::Session, target);
    return true;
}

void ShortcutRegistry::BeginCapturePrevious() noexcept {
    StartCapture(ShortcutCaptureTarget::PreviousAccount, {});
}

void ShortcutRegistry::BeginCaptureNext() noexcept {
    StartCapture(ShortcutCaptureTarget::NextAccount, {});
}

void ShortcutRegistry::CancelCapture() noexcept {
    if (!IsCapturing()) return;
    capture_target_ = ShortcutCaptureTarget::None;
    capturing_key_ = {};
    last_pill_click_ms_.reset();
    ++revision_;
}

void ShortcutRegistry::SetBinding(
    core::sessions::SessionKey target,
    const widgets::ShortcutChord& chord) {
    if (!target.IsValid()) {
        return;
    }
    if (!chord.IsSet()) {
        ClearBinding(target);
        return;
    }
    ClearConflictingSessionBindings(chord, target);
    if (prev_binding_ == chord) prev_binding_ = {};
    if (next_binding_ == chord) next_binding_ = {};
    bindings_[target] = chord;
    ++revision_;
}

void ShortcutRegistry::ClearBinding(core::sessions::SessionKey target) noexcept {
    auto it = bindings_.find(target);
    if (it != bindings_.end()) {
        bindings_.erase(it);
        ++revision_;
    }
}

widgets::ShortcutChord ShortcutRegistry::BindingOf(core::sessions::SessionKey target) const noexcept {
    auto it = bindings_.find(target);
    return it != bindings_.end() ? it->second : widgets::ShortcutChord{};
}

void ShortcutRegistry::SetPreviousBinding(const widgets::ShortcutChord& chord) noexcept {
    if (!chord.IsSet()) {
        ClearPreviousBinding();
        return;
    }
    ClearConflictingSessionBindings(chord);
    if (next_binding_ == chord) next_binding_ = {};
    prev_binding_ = chord;
    ++revision_;
}

void ShortcutRegistry::ClearPreviousBinding() noexcept {
    if (prev_binding_.IsSet()) {
        prev_binding_ = {};
        ++revision_;
    }
}

void ShortcutRegistry::SetNextBinding(const widgets::ShortcutChord& chord) noexcept {
    if (!chord.IsSet()) {
        ClearNextBinding();
        return;
    }
    ClearConflictingSessionBindings(chord);
    if (prev_binding_ == chord) prev_binding_ = {};
    next_binding_ = chord;
    ++revision_;
}

void ShortcutRegistry::ClearNextBinding() noexcept {
    if (next_binding_.IsSet()) {
        next_binding_ = {};
        ++revision_;
    }
}

ShortcutKeyDecision ShortcutRegistry::OnKeyDown(
    const widgets::ShortcutChord& pressed,
    const InputGate& input_gate,
    bool ui_modal_or_popover_open,
    bool covered_by_client_modal) noexcept {
    ShortcutKeyDecision out{};
    if (!pressed.IsSet()) {
        return out;
    }

    // Active shortcut capture consumes the key even if a control previously held focus,
    // except while an IME composition string is actively being composed.
    if (capture_target_ != ShortcutCaptureTarget::None) {
        if (input_gate.TextFocus().ime_composing) {
            out.outcome = ShortcutKeyOutcome::BlockedByTextInput;
            return out;
        }
        const ShortcutCaptureTarget kind = capture_target_;
        const core::sessions::SessionKey target = capturing_key_;
        CancelCapture();

        out.capture_target = kind;
        out.target = target;
        if (pressed.key_code == kKeyEscape) {
            out.outcome = ShortcutKeyOutcome::CaptureCancelled;
            return out;
        }
        if (pressed.key_code == kKeyBackspace || pressed.key_code == kKeyDelete) {
            ClearTarget(kind, target);
            out.outcome = ShortcutKeyOutcome::CaptureCleared;
            return out;
        }
        if (kind == ShortcutCaptureTarget::Session) {
            SetBinding(target, pressed);
        } else if (kind == ShortcutCaptureTarget::PreviousAccount) {
            SetPreviousBinding(pressed);
        } else if (kind == ShortcutCaptureTarget::NextAccount) {
            SetNextBinding(pressed);
        }
        out.outcome = ShortcutKeyOutcome::CaptureAssigned;
        out.assigned_chord = pressed;
        return out;
    }

    // Never intercept global shortcuts while a text input or IME composition is active.
    const auto& tf = input_gate.TextFocus();
    if (tf.focused || tf.ime_composing) {
        out.outcome = ShortcutKeyOutcome::BlockedByTextInput;
        return out;
    }

    if (pressed.key_code == kKeyEscape && ui_modal_or_popover_open && !covered_by_client_modal) {
        out.outcome = ShortcutKeyOutcome::EscapeCloseUi;
        return out;
    }

    if (prev_binding_.IsSet() && prev_binding_ == pressed) {
        out.outcome = ShortcutKeyOutcome::StepPrevious;
        return out;
    }
    if (next_binding_.IsSet() && next_binding_ == pressed) {
        out.outcome = ShortcutKeyOutcome::StepNext;
        return out;
    }

    for (const auto& [key, bound] : bindings_) {
        if (key.IsValid() && bound.IsSet() && bound == pressed) {
            out.outcome = ShortcutKeyOutcome::SelectTriggered;
            out.target = key;
            return out;
        }
    }
    return out;
}

void ShortcutRegistry::OnSessionClosed(core::sessions::SessionKey key) noexcept {
    if (!key.IsValid()) {
        return;
    }
    if (CapturingSession() == key) CancelCapture();
    ClearBinding(key);
}

}  // namespace single_window::presentation::input
