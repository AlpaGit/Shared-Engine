#pragma once

#include <cmath>
#include <cstdint>

namespace single_window::presentation::viewport {

struct ViewportRect {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::int32_t width = 0;
    std::int32_t height = 0;

    bool IsValid() const noexcept {
        return width > 0 && height > 0;
    }
};

// Host window geometry, DPI scaling, tab strip reservation, narrow-screen flag, and
// maximization state validated before committing a focus transition.
struct LayoutState {
    std::uint64_t layout_revision = 0;
    std::uint32_t window_width_px = 0;
    std::uint32_t window_height_px = 0;
    std::uint32_t tab_strip_height_px = 36;
    float dpi_scale = 1.0f;
    bool maximized = false;
    bool narrow_screen = false;
    ViewportRect world_rect{};

    static LayoutState Compute(
        std::uint64_t revision,
        std::uint32_t width_px,
        std::uint32_t height_px,
        float dpi_scale,
        bool maximized,
        std::uint32_t tab_strip_height_px = 36) noexcept {
        LayoutState out{};
        out.layout_revision = revision;
        out.window_width_px = width_px;
        out.window_height_px = height_px;
        out.tab_strip_height_px = tab_strip_height_px;
        out.dpi_scale = dpi_scale;
        out.maximized = maximized;
        if (std::isfinite(dpi_scale) && dpi_scale > 0.0f) {
            const float logical_w = static_cast<float>(width_px) / dpi_scale;
            out.narrow_screen = logical_w < 1024.0f;
        }
        const std::uint32_t scaled_tab_h =
            (std::isfinite(dpi_scale) && dpi_scale > 0.0f)
                ? static_cast<std::uint32_t>(std::lround(static_cast<double>(tab_strip_height_px) * dpi_scale))
                : tab_strip_height_px;
        if (width_px > 0u && height_px > scaled_tab_h) {
            out.world_rect.x = 0;
            out.world_rect.y = static_cast<std::int32_t>(scaled_tab_h);
            out.world_rect.width = static_cast<std::int32_t>(width_px);
            out.world_rect.height = static_cast<std::int32_t>(height_px - scaled_tab_h);
        }
        return out;
    }

    bool IsValid() const noexcept {
        return layout_revision != 0u &&
            window_width_px > 0u &&
            window_height_px > 0u &&
            std::isfinite(dpi_scale) && dpi_scale > 0.0f &&
            world_rect.IsValid();
    }
};

}  // namespace single_window::presentation::viewport
