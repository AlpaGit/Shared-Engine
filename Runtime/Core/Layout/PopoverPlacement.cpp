#include "Runtime/Core/Layout/PopoverPlacement.h"

#include <algorithm>
#include <cmath>

namespace single_window::core::layout {

PopoverPlacement ComputePopoverPlacement(
    const UiRect& anchor, const UiRect& parent, const UiRect& viewport,
    float width, float height, float gap, float margin) noexcept {
    const auto usable = [](const UiRect& rect) {
        return std::isfinite(rect.x) && std::isfinite(rect.y) &&
               std::isfinite(rect.width) && std::isfinite(rect.height) &&
               rect.width > 0.f && rect.height > 0.f;
    };
    // During initial layout the panel may not have a measured size yet.
    const UiRect& bounds = usable(viewport) ? viewport : parent;
    if (!usable(bounds) || !usable(anchor) || !std::isfinite(parent.x) || !std::isfinite(parent.y) ||
        !std::isfinite(width) || !std::isfinite(height) || width <= 0.f || height <= 0.f) return {};

    const float left = bounds.x + margin;
    const float top = bounds.y + margin;
    const float right = bounds.x + bounds.width - width - margin;
    const float bottom = bounds.y + bounds.height - height - margin;
    float x = anchor.x + anchor.width + gap;
    float y = anchor.y;
    if (x > right) {
        x = anchor.x - width - gap;
        if (x < left) {
            x = anchor.x;
            y = anchor.y + anchor.height + gap;
            if (y > bottom) y = anchor.y - height - gap;
        }
    }
    return {std::clamp(x, left, std::max(left, right)) - parent.x,
            std::clamp(y, top, std::max(top, bottom)) - parent.y};
}

}  // namespace single_window::core::layout
