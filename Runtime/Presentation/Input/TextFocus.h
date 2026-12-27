#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "Runtime/Core/Sessions/SessionKey.h"

namespace single_window::presentation::input {

// Tracks text field focus and active IME composition state for at most one owner.
struct TextFocusState {
    core::sessions::SessionKey owner{};
    std::uint64_t text_field_id = 0;
    bool focused = false;
    bool ime_composing = false;
    std::uint64_t composition_revision = 0;
    std::string pending_ime_text{};
};

}  // namespace single_window::presentation::input
