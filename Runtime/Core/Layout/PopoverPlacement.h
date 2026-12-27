#pragma once

namespace single_window::core::layout {

struct UiRect {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
};

struct PopoverPlacement {
    float left_px = 0.0f;
    float top_px = 0.0f;
};

// Inputs share panel coordinates. Only the result is relative to the mounting parent.
PopoverPlacement ComputePopoverPlacement(
    const UiRect& anchor, const UiRect& parent, const UiRect& viewport,
    float width, float height, float gap = 8.0f, float margin = 8.0f) noexcept;

}  // namespace single_window::core::layout
