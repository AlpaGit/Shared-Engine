#include "Runtime/Presentation/Input/InputGate.h"

#include <utility>

namespace single_window::presentation::input {

namespace {

struct BoolScope {
    bool& flag;
    explicit BoolScope(bool& target) noexcept : flag(target) { flag = true; }
    ~BoolScope() noexcept { flag = false; }
};

template <typename Fn, typename... Args>
void InvokeSafely(const Fn& fn, Args&&... args) noexcept {
    if (!fn) {
        return;
    }
    try {
        fn(std::forward<Args>(args)...);
    } catch (...) {
    }
}

}  // namespace

InputGate::InputGate(InputCancelCallbacks callbacks)
    : callbacks_(std::move(callbacks)) {}

void InputGate::ApplyFocusSnapshot(const core::focus::FocusSnapshot& snapshot) {
    if (in_revocation_) {
        return;
    }
    const bool owner_changed = active_owner_ != snapshot.active_session;
    const bool lost_interactivity = interactive_allowed_ && !snapshot.interactive_input_allowed;
    if ((owner_changed || lost_interactivity) && active_owner_.IsValid()) {
        RevokeOwnerInput(active_owner_);
    }
    active_owner_ = snapshot.active_session;
    interactive_allowed_ = snapshot.interactive_input_allowed && snapshot.active_session.IsValid();
}

RevocationSummary InputGate::RevokeOwnerInput(core::sessions::SessionKey owner) {
    RevocationSummary summary{};
    summary.revoked_owner = owner;
    // A transfer can revoke explicitly and then publish a new focus snapshot.
    if (in_revocation_ || !HasInteractiveOwner() || active_owner_ != owner) {
        return summary;
    }

    // Revoke interactivity first so synchronous callbacks triggered below cannot route to B.
    interactive_allowed_ = false;
    last_revoked_owner_ = owner;
    BoolScope guard(in_revocation_);
    InvokeSafely(callbacks_.on_owner_revoked, owner);

    for (auto& [pointer_id, rec] : pointers_) {
        if (rec.owner != owner || rec.revoked_awaiting_release) {
            continue;
        }
        // Even a plain press can become a drag after focus moves to another panel.
        rec.revoked_awaiting_release = rec.captured || rec.button_mask != 0;
        if (rec.captured) {
            rec.captured = false;
            ++summary.gestures_cancelled;
            ++summary.pointers_released;
            ++counters_.cancelled_on_source;
            InvokeSafely(callbacks_.on_gesture_cancelled, owner, pointer_id, rec.kind);
            InvokeSafely(callbacks_.on_pointer_released, owner, pointer_id);
        }
    }

    for (auto& [code, rec] : held_controls_) {
        if (rec.pressed_owner == owner && !rec.blocked_until_physical_release) {
            rec.blocked_until_physical_release = true;
            ++summary.held_controls_latched;
        }
    }

    if (hover_owner_ == owner) {
        hover_owner_ = {};
        summary.hover_cleared = true;
    }
    if (menu_owner_ == owner) {
        menu_owner_ = {};
        summary.menu_closed = true;
        InvokeSafely(callbacks_.on_menu_closed, owner);
    }
    if (active_modifiers_ != 0u) {
        active_modifiers_ = 0u;
        summary.modifiers_cleared = true;
    }

    if (text_focus_.owner == owner && (text_focus_.focused || text_focus_.ime_composing)) {
        if (text_focus_.ime_composing) {
            const std::uint64_t comp_rev = text_focus_.composition_revision;
            const std::uint64_t field_id = text_focus_.text_field_id;
            text_focus_.ime_composing = false;
            text_focus_.pending_ime_text.clear();
            summary.ime_cancelled = true;
            ++counters_.cancelled_on_source;
            InvokeSafely(callbacks_.on_ime_cancelled, owner, field_id, comp_rev);
        }
        text_focus_.focused = false;
        text_focus_.owner = {};
        text_focus_.text_field_id = 0;
        summary.text_blurred = true;
    }

    return summary;
}

InputRoutingResult InputGate::OnPointerDown(
    std::uint32_t pointer_id,
    std::uint32_t button_mask,
    GestureKind kind) {
    if (in_revocation_) {
        return {InputDeliveryOutcome::BlockedReentrantMutation, {}};
    }
    if (!HasInteractiveOwner()) {
        ++counters_.blocked_no_owner;
        return {InputDeliveryOutcome::BlockedNoInteractiveOwner, {}};
    }
    auto it = pointers_.find(pointer_id);
    if (it != pointers_.end() && it->second.revoked_awaiting_release) {
        // Keep accumulating any extra held buttons while revoked until physical rest.
        it->second.button_mask |= button_mask;
        ++counters_.blocked_revoked_tail;
        return {InputDeliveryOutcome::BlockedRevokedGestureTail, {}};
    }

    PointerCaptureRecord rec{};
    rec.pointer_id = pointer_id;
    rec.owner = active_owner_;
    rec.kind = kind;
    rec.button_mask = (it != pointers_.end() && it->second.owner == active_owner_)
        ? (it->second.button_mask | button_mask)
        : button_mask;
    rec.captured = (kind != GestureKind::None) || (it != pointers_.end() && it->second.captured);
    rec.revoked_awaiting_release = false;
    pointers_[pointer_id] = rec;

    hover_owner_ = active_owner_;
    if (kind == GestureKind::ContextMenu) {
        menu_owner_ = active_owner_;
    }

    ++counters_.routed_events;
    return {InputDeliveryOutcome::RoutedToActive, active_owner_};
}

InputRoutingResult InputGate::OnPointerMove(std::uint32_t pointer_id, float /*x*/, float /*y*/) {
    if (in_revocation_) {
        return {InputDeliveryOutcome::BlockedReentrantMutation, {}};
    }
    auto it = pointers_.find(pointer_id);
    if (it != pointers_.end() && it->second.revoked_awaiting_release) {
        ++counters_.blocked_revoked_tail;
        return {InputDeliveryOutcome::BlockedRevokedGestureTail, {}};
    }
    if (!HasInteractiveOwner()) {
        ++counters_.blocked_no_owner;
        return {InputDeliveryOutcome::BlockedNoInteractiveOwner, {}};
    }
    hover_owner_ = active_owner_;
    ++counters_.routed_events;
    return {InputDeliveryOutcome::RoutedToActive, active_owner_};
}

InputRoutingResult InputGate::OnPointerUp(std::uint32_t pointer_id, std::uint32_t button_mask) {
    if (in_revocation_) {
        return {InputDeliveryOutcome::BlockedReentrantMutation, {}};
    }
    auto it = pointers_.find(pointer_id);
    if (it != pointers_.end()) {
        // Supports both conventions cleanly:
        // - button_mask == 0 means all physical buttons on this pointer are now up.
        // - non-zero button_mask clears the reported button bit(s); if any other held
        //   button bit remains set, revocation/capture persists until all are released.
        if (button_mask == 0u) {
            it->second.button_mask = 0u;
        } else {
            it->second.button_mask &= ~button_mask;
        }
        const bool all_buttons_up = (it->second.button_mask == 0u);

        if (it->second.revoked_awaiting_release) {
            if (all_buttons_up) {
                pointers_.erase(it);
            }
            ++counters_.blocked_revoked_tail;
            return {InputDeliveryOutcome::BlockedRevokedGestureTail, {}};
        }
        const core::sessions::SessionKey owner = it->second.owner;
        if (all_buttons_up) {
            pointers_.erase(it);
        }
        if (!HasInteractiveOwner() || owner != active_owner_) {
            ++counters_.blocked_revoked_tail;
            return {InputDeliveryOutcome::BlockedRevokedGestureTail, {}};
        }
        ++counters_.routed_events;
        return {InputDeliveryOutcome::RoutedToActive, active_owner_};
    }

    if (!HasInteractiveOwner()) {
        ++counters_.blocked_no_owner;
        return {InputDeliveryOutcome::BlockedNoInteractiveOwner, {}};
    }
    ++counters_.routed_events;
    return {InputDeliveryOutcome::RoutedToActive, active_owner_};
}

InputRoutingResult InputGate::OnWheel(float /*delta_x*/, float /*delta_y*/) {
    if (in_revocation_) {
        ++counters_.wheel_dropped;
        return {InputDeliveryOutcome::BlockedReentrantMutation, {}};
    }
    if (!HasInteractiveOwner()) {
        ++counters_.wheel_dropped;
        ++counters_.blocked_no_owner;
        return {InputDeliveryOutcome::BlockedNoInteractiveOwner, {}};
    }
    ++counters_.wheel_routed;
    ++counters_.routed_events;
    return {InputDeliveryOutcome::RoutedToActive, active_owner_};
}

InputRoutingResult InputGate::OnControlPressed(
    std::uint32_t control_code,
    std::uint8_t modifiers,
    bool is_repeat) {
    if (in_revocation_) {
        return {InputDeliveryOutcome::BlockedReentrantMutation, {}};
    }
    auto it = held_controls_.find(control_code);
    if (it != held_controls_.end() && it->second.blocked_until_physical_release) {
        ++counters_.blocked_held_until_rest;
        return {InputDeliveryOutcome::BlockedHeldControlUntilRest, {}};
    }
    if (!HasInteractiveOwner()) {
        // Track physical press while unfocused/in-transfer as blocked until physical release
        // so holding a key before B commits never triggers actions upon B activation.
        if (!is_repeat) {
            HeldControlRecord rec{};
            rec.control_code = control_code;
            rec.pressed_owner = {};
            rec.blocked_until_physical_release = true;
            held_controls_[control_code] = rec;
        }
        ++counters_.blocked_no_owner;
        return {InputDeliveryOutcome::BlockedNoInteractiveOwner, {}};
    }

    active_modifiers_ = modifiers;
    HeldControlRecord rec{};
    rec.control_code = control_code;
    rec.pressed_owner = active_owner_;
    rec.blocked_until_physical_release = false;
    held_controls_[control_code] = rec;

    ++counters_.routed_events;
    return {InputDeliveryOutcome::RoutedToActive, active_owner_};
}

InputRoutingResult InputGate::OnControlValueSampled(std::uint32_t control_code, float /*value*/) {
    if (in_revocation_) {
        return {InputDeliveryOutcome::BlockedReentrantMutation, {}};
    }
    auto it = held_controls_.find(control_code);
    if (it != held_controls_.end() && it->second.blocked_until_physical_release) {
        ++counters_.blocked_held_until_rest;
        return {InputDeliveryOutcome::BlockedHeldControlUntilRest, {}};
    }
    if (!HasInteractiveOwner()) {
        ++counters_.blocked_no_owner;
        return {InputDeliveryOutcome::BlockedNoInteractiveOwner, {}};
    }
    ++counters_.routed_events;
    return {InputDeliveryOutcome::RoutedToActive, active_owner_};
}

InputRoutingResult InputGate::OnControlReleased(
    std::uint32_t control_code,
    std::uint8_t modifiers) {
    if (in_revocation_) {
        return {InputDeliveryOutcome::BlockedReentrantMutation, {}};
    }
    auto it = held_controls_.find(control_code);
    if (it != held_controls_.end()) {
        const bool was_blocked = it->second.blocked_until_physical_release;
        const core::sessions::SessionKey owner = it->second.pressed_owner;
        held_controls_.erase(it);
        if (was_blocked || !HasInteractiveOwner() || owner != active_owner_) {
            // Physical rest reached: clear latch without forwarding the orphan release to B.
            ++counters_.blocked_revoked_tail;
            return {InputDeliveryOutcome::BlockedRevokedGestureTail, {}};
        }
        active_modifiers_ = modifiers;
        ++counters_.routed_events;
        return {InputDeliveryOutcome::RoutedToActive, active_owner_};
    }

    if (!HasInteractiveOwner()) {
        ++counters_.blocked_no_owner;
        return {InputDeliveryOutcome::BlockedNoInteractiveOwner, {}};
    }
    active_modifiers_ = modifiers;
    ++counters_.routed_events;
    return {InputDeliveryOutcome::RoutedToActive, active_owner_};
}

InputRoutingResult InputGate::OnSynchronousActionCancel(std::uint32_t control_code) {
    core::sessions::SessionKey original_owner = last_revoked_owner_;
    auto it = held_controls_.find(control_code);
    if (it != held_controls_.end()) {
        if (it->second.pressed_owner.IsValid()) {
            original_owner = it->second.pressed_owner;
        }
        it->second.blocked_until_physical_release = true;
    }
    if (original_owner.IsValid()) {
        ++counters_.cancelled_on_source;
        return {InputDeliveryOutcome::CancelledAtOriginalOwner, original_owner};
    }
    ++counters_.blocked_no_owner;
    return {InputDeliveryOutcome::BlockedNoInteractiveOwner, {}};
}

InputRoutingResult InputGate::BeginTextFocus(std::uint64_t text_field_id) {
    if (in_revocation_) {
        return {InputDeliveryOutcome::BlockedReentrantMutation, {}};
    }
    if (!HasInteractiveOwner() || text_field_id == 0u) {
        ++counters_.blocked_no_owner;
        return {InputDeliveryOutcome::BlockedNoInteractiveOwner, {}};
    }
    text_focus_.owner = active_owner_;
    text_focus_.text_field_id = text_field_id;
    text_focus_.focused = true;
    text_focus_.ime_composing = false;
    text_focus_.pending_ime_text.clear();
    ++counters_.routed_events;
    return {InputDeliveryOutcome::RoutedToActive, active_owner_};
}

std::optional<std::uint64_t> InputGate::BeginImeComposition(std::string_view composition_text) {
    if (in_revocation_ || !HasInteractiveOwner() || !text_focus_.focused ||
        text_focus_.owner != active_owner_) {
        return std::nullopt;
    }
    text_focus_.ime_composing = true;
    text_focus_.composition_revision = next_composition_revision_++;
    text_focus_.pending_ime_text.assign(composition_text.data(), composition_text.size());
    return text_focus_.composition_revision;
}

InputRoutingResult InputGate::CommitImeComposition(
    std::uint64_t composition_revision,
    std::string_view /*committed_text*/) {
    if (in_revocation_) {
        return {InputDeliveryOutcome::BlockedReentrantMutation, {}};
    }
    if (!HasInteractiveOwner() || !text_focus_.focused || !text_focus_.ime_composing ||
        text_focus_.owner != active_owner_ ||
        text_focus_.composition_revision != composition_revision) {
        ++counters_.blocked_stale_ime;
        return {InputDeliveryOutcome::BlockedStaleComposition, {}};
    }
    text_focus_.ime_composing = false;
    text_focus_.pending_ime_text.clear();
    ++counters_.routed_events;
    return {InputDeliveryOutcome::RoutedToActive, active_owner_};
}

InputRoutingResult InputGate::SubmitTextCharacter(std::uint32_t /*codepoint*/) {
    if (in_revocation_) {
        return {InputDeliveryOutcome::BlockedReentrantMutation, {}};
    }
    if (!HasInteractiveOwner() || !text_focus_.focused || text_focus_.owner != active_owner_) {
        ++counters_.blocked_no_owner;
        return {InputDeliveryOutcome::BlockedNoInteractiveOwner, {}};
    }
    ++counters_.routed_events;
    return {InputDeliveryOutcome::RoutedToActive, active_owner_};
}

bool InputGate::HasActivePointerCapture() const noexcept {
    return ActiveCaptureCount() > 0u;
}

std::size_t InputGate::ActiveCaptureCount() const noexcept {
    std::size_t count = 0;
    for (const auto& [id, rec] : pointers_) {
        if (rec.captured) {
            ++count;
        }
    }
    return count;
}

}  // namespace single_window::presentation::input
