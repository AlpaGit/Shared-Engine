#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "Runtime/Core/Focus/FocusState.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Presentation/Input/GestureState.h"
#include "Runtime/Presentation/Input/TextFocus.h"

namespace single_window::presentation::input {

enum class InputDeliveryOutcome : std::uint8_t {
    RoutedToActive = 0,
    BlockedNoInteractiveOwner = 1,
    BlockedHeldControlUntilRest = 2,
    BlockedRevokedGestureTail = 3,
    BlockedStaleComposition = 4,
    BlockedReentrantMutation = 5,
    CancelledAtOriginalOwner = 6,
};

struct InputRoutingResult {
    InputDeliveryOutcome outcome = InputDeliveryOutcome::BlockedNoInteractiveOwner;
    core::sessions::SessionKey destination{};
};

struct RevocationSummary {
    core::sessions::SessionKey revoked_owner{};
    std::size_t gestures_cancelled = 0;
    std::size_t pointers_released = 0;
    std::size_t held_controls_latched = 0;
    bool hover_cleared = false;
    bool menu_closed = false;
    bool text_blurred = false;
    bool ime_cancelled = false;
    bool modifiers_cleared = false;
};

struct InputRoutingCounters {
    std::uint64_t routed_events = 0;
    std::uint64_t cancelled_on_source = 0;
    std::uint64_t blocked_no_owner = 0;
    std::uint64_t blocked_held_until_rest = 0;
    std::uint64_t blocked_revoked_tail = 0;
    std::uint64_t blocked_stale_ime = 0;
    std::uint64_t wheel_routed = 0;
    std::uint64_t wheel_dropped = 0;
};

// Optional observer callbacks used by Presentation/Tests to verify that every cancel
// and release fires on the original gesture owner and never leaks to the next session.
struct InputCancelCallbacks {
    std::function<void(core::sessions::SessionKey owner, std::uint32_t pointer_id, GestureKind kind)>
        on_gesture_cancelled{};
    std::function<void(core::sessions::SessionKey owner, std::uint32_t pointer_id)>
        on_pointer_released{};
    std::function<void(core::sessions::SessionKey owner, std::uint64_t text_field_id, std::uint64_t comp_rev)>
        on_ime_cancelled{};
    std::function<void(core::sessions::SessionKey owner)> on_menu_closed{};
    // Fires once per loss of interactive ownership, even without a tracked gesture or IME.
    std::function<void(core::sessions::SessionKey owner)> on_owner_revoked{};
};

// Presentation-layer input gate enforcing exclusive interactive routing, gesture/pointer
// revocation, physical-rest latching for held keys/controls, separate wheel handling,
// and IME/text-focus isolation across focus transfers and OS focus loss.
// Never synthesizes input events.
class InputGate final {
public:
    explicit InputGate(InputCancelCallbacks callbacks = {});

    // Synchronizes authoritative focus state from Core::FocusController.
    void ApplyFocusSnapshot(const core::focus::FocusSnapshot& snapshot);

    // Revokes all active input, gestures, pointer captures, hover, menus, modifiers,
    // text focus, and IME composition on owner immediately.
    // Must be called BEFORE disabling shared action maps so synchronous cancel callbacks
    // are attributed to owner rather than the next session.
    RevocationSummary RevokeOwnerInput(core::sessions::SessionKey owner);

    // Pointer / drag / click-hold / context-menu events.
    InputRoutingResult OnPointerDown(
        std::uint32_t pointer_id,
        std::uint32_t button_mask,
        GestureKind kind);
    InputRoutingResult OnPointerMove(std::uint32_t pointer_id, float x, float y);
    InputRoutingResult OnPointerUp(std::uint32_t pointer_id, std::uint32_t button_mask);

    // Wheel is routed separately from pointer capture/drag state.
    InputRoutingResult OnWheel(float delta_x, float delta_y);

    // Keyboard / shortcut / value-action controls.
    InputRoutingResult OnControlPressed(
        std::uint32_t control_code,
        std::uint8_t modifiers,
        bool is_repeat = false);
    InputRoutingResult OnControlValueSampled(std::uint32_t control_code, float value);
    InputRoutingResult OnControlReleased(std::uint32_t control_code, std::uint8_t modifiers);

    // Synchronous cancel callback emitted by an underlying action map while disabling.
    // Always attributed to the original revoked owner (never to the incoming target).
    InputRoutingResult OnSynchronousActionCancel(std::uint32_t control_code);

    // Text input and IME composition lifecycle.
    InputRoutingResult BeginTextFocus(std::uint64_t text_field_id);
    std::optional<std::uint64_t> BeginImeComposition(std::string_view composition_text);
    InputRoutingResult CommitImeComposition(std::uint64_t composition_revision, std::string_view committed_text);
    InputRoutingResult SubmitTextCharacter(std::uint32_t codepoint);

    bool HasActivePointerCapture() const noexcept;
    std::size_t ActiveCaptureCount() const noexcept;
    bool HasHoverState() const noexcept { return hover_owner_.IsValid(); }
    bool HasOpenMenu() const noexcept { return menu_owner_.IsValid(); }
    std::uint8_t ActiveModifiers() const noexcept { return active_modifiers_; }
    const TextFocusState& TextFocus() const noexcept { return text_focus_; }
    core::sessions::SessionKey InteractiveOwner() const noexcept {
        return interactive_allowed_ ? active_owner_ : core::sessions::SessionKey{};
    }
    const InputRoutingCounters& Counters() const noexcept { return counters_; }

private:
    bool HasInteractiveOwner() const noexcept {
        return interactive_allowed_ && active_owner_.IsValid();
    }

    InputCancelCallbacks callbacks_{};
    core::sessions::SessionKey active_owner_{};
    core::sessions::SessionKey last_revoked_owner_{};
    bool interactive_allowed_ = false;
    bool in_revocation_ = false;

    std::unordered_map<std::uint32_t, PointerCaptureRecord> pointers_{};
    std::unordered_map<std::uint32_t, HeldControlRecord> held_controls_{};
    core::sessions::SessionKey hover_owner_{};
    core::sessions::SessionKey menu_owner_{};
    std::uint8_t active_modifiers_ = 0;
    TextFocusState text_focus_{};
    std::uint64_t next_composition_revision_ = 1;
    InputRoutingCounters counters_{};
};

}  // namespace single_window::presentation::input
