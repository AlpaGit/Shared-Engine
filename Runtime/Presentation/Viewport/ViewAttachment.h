#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>

#include "Runtime/Core/Focus/FocusState.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Presentation/Viewport/CameraState.h"
#include "Runtime/Presentation/Viewport/LayoutState.h"

namespace single_window::presentation::viewport {

enum class AttachmentMode : std::uint8_t {
    Detached = 0,
    NeutralLoading = 1,
    AttachedSession = 2,
};

struct PanelBindingState {
    std::uint64_t panel_handle = 0;
    std::uint64_t camera_handle = 0;
    bool visible = false;
    bool interactive = false;
    bool attached_to_viewport = false;
};

struct ViewportApplyResult {
    bool geometry_valid = false;
    std::uint64_t applied_layout_revision = 0;
    CameraState applied_camera{};
};

// Manages explicit camera, panel, zoom, and layout attachment for the single host window.
// Invariants:
// - At most one session panel is visible or interactive at any instant (zero hidden
//   interactive panels).
// - Detaching A saves A's CameraState and transitions to NeutralLoading so A's stale image
//   is never shown under B's tab identity.
// - DPI, narrow-screen, and maximization changes invalidate any in-flight preparation until
//   re-validated against the latest LayoutState before commit.
class ViewAttachment final {
public:
    ViewAttachment() = default;

    // Only a change to the host geometry advances the layout revision.
    LayoutState UpdateHostLayout(
        std::uint32_t width_px,
        std::uint32_t height_px,
        float dpi_scale,
        bool maximized,
        std::uint32_t tab_strip_height_px = 36);

    // Registers or updates a session's explicit camera/panel state.
    bool RegisterSessionView(core::sessions::SessionKey key, const CameraState& state);

    // Removes a closed session's view state cleanly (detaching if currently active).
    void UnregisterSessionView(core::sessions::SessionKey key);

    // Saves current session's camera state, marks its panel non-visible & non-interactive,
    // and enters NeutralLoading so no stale image can be misattributed to the next session.
    bool DetachActiveView(bool enter_neutral_loading = true);

    // Applies target session's saved camera/panel/zoom to the current LayoutState for an
    // in-flight transfer. Returns geometry_valid=false if layout or camera state is invalid.
    ViewportApplyResult PrepareTargetView(
        core::focus::TransferId transfer_id,
        core::sessions::SessionKey target,
        std::uint64_t expected_map_revision);

    // Cancels a superseded or failed preparation without touching any other session.
    void CancelPreparation(core::focus::TransferId transfer_id);

    // Commits a prepared target view only if transfer_id matches AND layout_revision has not
    // drifted since PrepareTargetView (e.g. from a mid-transfer DPI or resize change).
    bool CommitPreparedView(
        core::focus::TransferId transfer_id,
        core::sessions::SessionKey target);

    // Restores a previously valid session directly (used on transfer failure fallback and
    // presentation recovery), enforcing the exact same layout, camera, panel, and map_revision
    // validation as PrepareTargetView.
    bool RestoreSessionView(
        core::sessions::SessionKey key,
        std::uint64_t expected_map_revision = 0);

    AttachmentMode Mode() const noexcept { return mode_; }
    core::sessions::SessionKey AttachedSession() const noexcept { return attached_session_; }
    const LayoutState& CurrentLayout() const noexcept { return layout_; }
    std::optional<CameraState> SavedCameraOf(core::sessions::SessionKey key) const noexcept;
    std::optional<PanelBindingState> PanelStateOf(core::sessions::SessionKey key) const noexcept;
    std::size_t VisiblePanelCount() const noexcept;
    std::size_t InteractivePanelCount() const noexcept;
    std::size_t HiddenInteractivePanelCount() const noexcept;

private:
    struct PendingPreparation {
        core::focus::TransferId transfer_id{};
        core::sessions::SessionKey target{};
        std::uint64_t validated_layout_revision = 0;
        CameraState camera{};
    };

    const CameraState* ValidateSessionViewForLayout(
        core::sessions::SessionKey key,
        std::uint64_t expected_map_revision) const noexcept;

    std::uint64_t next_layout_revision_ = 1;
    LayoutState layout_{};
    AttachmentMode mode_ = AttachmentMode::Detached;
    core::sessions::SessionKey attached_session_{};
    std::optional<PendingPreparation> pending_{};

    std::unordered_map<core::sessions::SessionKey, CameraState, core::sessions::SessionKeyHash>
        saved_cameras_{};
    std::unordered_map<core::sessions::SessionKey, PanelBindingState, core::sessions::SessionKeyHash>
        panels_{};
};

}  // namespace single_window::presentation::viewport
