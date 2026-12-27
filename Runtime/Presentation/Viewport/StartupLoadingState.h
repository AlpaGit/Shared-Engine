#pragma once

#include <cstdint>

#include "Runtime/Core/Sessions/SessionKey.h"

namespace single_window::presentation::viewport {

enum class StartupLoadingPhase : std::uint8_t {
    EngineInitializing = 0,
    AccountsLoading = 1,
    ViewAttaching = 2,
    RenderConfirmed = 3,
};

inline constexpr const char* StartupLoadingPhaseName(StartupLoadingPhase phase) noexcept {
    switch (phase) {
        case StartupLoadingPhase::EngineInitializing: return "engine_initializing";
        case StartupLoadingPhase::AccountsLoading: return "accounts_loading";
        case StartupLoadingPhase::ViewAttaching: return "view_attaching";
        case StartupLoadingPhase::RenderConfirmed: return "render_confirmed";
    }
    return "unknown";
}

// Tracks neutral startup progression from engine boot to the first confirmed rendered frame.
// Additional account launches are deferred while checking the first attached view.
class StartupLoadingTracker final {
public:
    StartupLoadingPhase Phase() const noexcept { return phase_; }
    core::sessions::SessionKey PendingSession() const noexcept { return pending_; }
    bool IsVerified() const noexcept { return verified_; }
    bool IsRenderConfirmedByPipeline() const noexcept { return render_confirmed_by_pipeline_; }

    void MarkEngineReady() noexcept {
        engine_ready_ = true;
        if (phase_ == StartupLoadingPhase::EngineInitializing) {
            phase_ = StartupLoadingPhase::AccountsLoading;
        }
    }

    bool CanAdmit(bool has_live_view) const noexcept {
        return verified_ || !has_live_view;
    }

    void OnSessionClosed(core::sessions::SessionKey key) noexcept {
        if (pending_ == key) {
            pending_ = {};
            if (!verified_) {
                phase_ = engine_ready_
                    ? StartupLoadingPhase::AccountsLoading
                    : StartupLoadingPhase::EngineInitializing;
            }
        }
    }

    void OnIsolationInvalidated() noexcept {
        pending_ = {};
        if (!verified_) {
            phase_ = engine_ready_
                ? StartupLoadingPhase::AccountsLoading
                : StartupLoadingPhase::EngineInitializing;
        }
    }

    // Returns true on the single transition that completes startup verification.
    // When require_render_confirmation is true, visibility across frames is necessary
    // but insufficient until the render pipeline confirms rendering the bound camera.
    bool Observe(
        core::sessions::SessionKey key,
        std::uint64_t frame,
        bool visible,
        bool camera_rendered,
        bool require_render_confirmation) noexcept {
        if (verified_) {
            return false;
        }
        if (!key.IsValid() || !visible) {
            pending_ = {};
            phase_ = engine_ready_
                ? StartupLoadingPhase::AccountsLoading
                : StartupLoadingPhase::EngineInitializing;
            return false;
        }
        phase_ = StartupLoadingPhase::ViewAttaching;
        if (pending_ != key) {
            pending_ = key;
            attached_frame_ = frame;
            return false;
        }
        if (frame == attached_frame_) {
            return false;
        }
        if (require_render_confirmation && !camera_rendered) {
            return false;
        }
        verified_ = true;
        render_confirmed_by_pipeline_ = camera_rendered;
        phase_ = StartupLoadingPhase::RenderConfirmed;
        pending_ = {};
        return true;
    }

    void Reset() noexcept {
        phase_ = StartupLoadingPhase::EngineInitializing;
        pending_ = {};
        attached_frame_ = 0u;
        engine_ready_ = false;
        verified_ = false;
        render_confirmed_by_pipeline_ = false;
    }

private:
    StartupLoadingPhase phase_ = StartupLoadingPhase::EngineInitializing;
    core::sessions::SessionKey pending_{};
    std::uint64_t attached_frame_ = 0u;
    bool engine_ready_ = false;
    bool verified_ = false;
    bool render_confirmed_by_pipeline_ = false;
};

}  // namespace single_window::presentation::viewport
