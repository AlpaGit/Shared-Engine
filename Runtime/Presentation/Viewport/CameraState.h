#pragma once

#include <cmath>
#include <cstdint>

namespace single_window::presentation::viewport {

// Explicit per-session camera and panel presentation state saved on detach and restored
// before input re-enable. Uses opaque handles; never relies on implicit global Camera.main.
struct CameraState {
    std::uint64_t camera_handle = 0;
    std::uint64_t panel_handle = 0;
    std::uint64_t map_revision = 0;
    float zoom = 1.0f;
    float pan_x = 0.0f;
    float pan_y = 0.0f;
    float ortho_size = 5.4f;

    bool IsValid() const noexcept {
        return camera_handle != 0u && panel_handle != 0u &&
            std::isfinite(zoom) && zoom > 0.0f &&
            std::isfinite(pan_x) && std::isfinite(pan_y) &&
            std::isfinite(ortho_size) && ortho_size > 0.0f;
    }

    bool operator==(const CameraState& other) const noexcept {
        return camera_handle == other.camera_handle &&
            panel_handle == other.panel_handle &&
            map_revision == other.map_revision &&
            zoom == other.zoom &&
            pan_x == other.pan_x &&
            pan_y == other.pan_y &&
            ortho_size == other.ortho_size;
    }

    bool operator!=(const CameraState& other) const noexcept { return !(*this == other); }
};

}  // namespace single_window::presentation::viewport
