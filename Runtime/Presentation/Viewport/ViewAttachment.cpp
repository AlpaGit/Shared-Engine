#include "Runtime/Presentation/Viewport/ViewAttachment.h"

namespace single_window::presentation::viewport {

LayoutState ViewAttachment::UpdateHostLayout(
    std::uint32_t width_px,
    std::uint32_t height_px,
    float dpi_scale,
    bool maximized,
    std::uint32_t tab_strip_height_px) {
    // Repeated samples of the same geometry must not invalidate an in-flight transfer.
    if (layout_.layout_revision != 0 && layout_.window_width_px == width_px &&
        layout_.window_height_px == height_px && layout_.dpi_scale == dpi_scale &&
        layout_.maximized == maximized && layout_.tab_strip_height_px == tab_strip_height_px) {
        return layout_;
    }
    layout_ = LayoutState::Compute(
        next_layout_revision_++,
        width_px,
        height_px,
        dpi_scale,
        maximized,
        tab_strip_height_px);
    return layout_;
}

bool ViewAttachment::RegisterSessionView(core::sessions::SessionKey key, const CameraState& state) {
    if (!key.IsValid() || !state.IsValid()) {
        return false;
    }
    // Any change to camera, panel, map revision, zoom, or pan invalidates an in-flight
    // preparation for this session so stale geometry/camera state can never be committed.
    if (pending_.has_value() && pending_->target == key && pending_->camera != state) {
        pending_.reset();
    }
    saved_cameras_[key] = state;
    auto& panel = panels_[key];
    panel.panel_handle = state.panel_handle;
    panel.camera_handle = state.camera_handle;
    if (attached_session_ != key) {
        panel.visible = false;
        panel.interactive = false;
        panel.attached_to_viewport = false;
    }
    return true;
}

void ViewAttachment::UnregisterSessionView(core::sessions::SessionKey key) {
    if (pending_.has_value() && pending_->target == key) {
        pending_.reset();
    }
    if (attached_session_ == key) {
        attached_session_ = {};
        mode_ = AttachmentMode::Detached;
    }
    saved_cameras_.erase(key);
    panels_.erase(key);
}

bool ViewAttachment::DetachActiveView(bool enter_neutral_loading) {
    if (attached_session_.IsValid()) {
        auto pit = panels_.find(attached_session_);
        if (pit != panels_.end()) {
            pit->second.visible = false;
            pit->second.interactive = false;
            pit->second.attached_to_viewport = false;
        }
        attached_session_ = {};
    }
    mode_ = enter_neutral_loading ? AttachmentMode::NeutralLoading : AttachmentMode::Detached;
    return true;
}

const CameraState* ViewAttachment::ValidateSessionViewForLayout(
    core::sessions::SessionKey key,
    std::uint64_t expected_map_revision) const noexcept {
    if (!key.IsValid() || !layout_.IsValid()) {
        return nullptr;
    }
    const auto cit = saved_cameras_.find(key);
    const auto pit = panels_.find(key);
    if (cit == saved_cameras_.end() || !cit->second.IsValid() || pit == panels_.end()) {
        return nullptr;
    }
    if (pit->second.camera_handle != cit->second.camera_handle ||
        pit->second.panel_handle != cit->second.panel_handle) {
        return nullptr;
    }
    if (expected_map_revision != 0u && cit->second.map_revision != expected_map_revision) {
        return nullptr;
    }
    return &cit->second;
}

ViewportApplyResult ViewAttachment::PrepareTargetView(
    core::focus::TransferId transfer_id,
    core::sessions::SessionKey target,
    std::uint64_t expected_map_revision) {
    ViewportApplyResult out{};
    if (!transfer_id.IsValid()) {
        return out;
    }
    const CameraState* cam = ValidateSessionViewForLayout(target, expected_map_revision);
    if (cam == nullptr) {
        return out;
    }

    PendingPreparation prep{};
    prep.transfer_id = transfer_id;
    prep.target = target;
    prep.validated_layout_revision = layout_.layout_revision;
    prep.camera = *cam;
    pending_ = prep;

    out.geometry_valid = true;
    out.applied_layout_revision = layout_.layout_revision;
    out.applied_camera = *cam;
    return out;
}

void ViewAttachment::CancelPreparation(core::focus::TransferId transfer_id) {
    if (pending_.has_value() && pending_->transfer_id == transfer_id) {
        pending_.reset();
    }
}

bool ViewAttachment::CommitPreparedView(
    core::focus::TransferId transfer_id,
    core::sessions::SessionKey target) {
    if (!pending_.has_value() || pending_->transfer_id != transfer_id || pending_->target != target) {
        return false;
    }
    // Reject if DPI, resize, or maximization changed the layout after PrepareTargetView.
    if (!layout_.IsValid() || pending_->validated_layout_revision != layout_.layout_revision) {
        return false;
    }
    const auto cit = saved_cameras_.find(target);
    const auto pit = panels_.find(target);
    if (cit == saved_cameras_.end() || cit->second != pending_->camera || pit == panels_.end() ||
        pit->second.panel_handle != pending_->camera.panel_handle ||
        pit->second.camera_handle != pending_->camera.camera_handle) {
        pending_.reset();
        return false;
    }

    // Guarantee at most one visible & interactive panel across the entire host.
    for (auto& [k, panel] : panels_) {
        panel.visible = false;
        panel.interactive = false;
        panel.attached_to_viewport = false;
    }

    pit->second.visible = true;
    pit->second.interactive = true;
    pit->second.attached_to_viewport = true;
    attached_session_ = target;
    mode_ = AttachmentMode::AttachedSession;
    pending_.reset();
    return true;
}

bool ViewAttachment::RestoreSessionView(
    core::sessions::SessionKey key,
    std::uint64_t expected_map_revision) {
    if (ValidateSessionViewForLayout(key, expected_map_revision) == nullptr) {
        return false;
    }
    auto pit = panels_.find(key);
    for (auto& [k, panel] : panels_) {
        panel.visible = false;
        panel.interactive = false;
        panel.attached_to_viewport = false;
    }
    pit->second.visible = true;
    pit->second.interactive = true;
    pit->second.attached_to_viewport = true;
    attached_session_ = key;
    mode_ = AttachmentMode::AttachedSession;
    pending_.reset();
    return true;
}

std::optional<CameraState> ViewAttachment::SavedCameraOf(core::sessions::SessionKey key) const noexcept {
    const auto it = saved_cameras_.find(key);
    return it == saved_cameras_.end() ? std::nullopt : std::optional<CameraState>(it->second);
}

std::optional<PanelBindingState> ViewAttachment::PanelStateOf(
    core::sessions::SessionKey key) const noexcept {
    const auto it = panels_.find(key);
    return it == panels_.end() ? std::nullopt : std::optional<PanelBindingState>(it->second);
}

std::size_t ViewAttachment::VisiblePanelCount() const noexcept {
    std::size_t count = 0;
    for (const auto& [k, panel] : panels_) {
        if (panel.visible) {
            ++count;
        }
    }
    return count;
}

std::size_t ViewAttachment::InteractivePanelCount() const noexcept {
    std::size_t count = 0;
    for (const auto& [k, panel] : panels_) {
        if (panel.interactive) {
            ++count;
        }
    }
    return count;
}

std::size_t ViewAttachment::HiddenInteractivePanelCount() const noexcept {
    std::size_t count = 0;
    for (const auto& [k, panel] : panels_) {
        if (!panel.visible && panel.interactive) {
            ++count;
        }
    }
    return count;
}

}  // namespace single_window::presentation::viewport
