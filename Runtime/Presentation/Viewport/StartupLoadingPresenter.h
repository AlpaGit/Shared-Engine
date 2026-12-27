#pragma once

#include <cstdint>

#include "Runtime/Presentation/Viewport/StartupLoadingState.h"

namespace single_window::presentation::viewport {

enum class LoadingDisplayStage : std::uint8_t {
    EngineInitializing = 0,
    AccountsLoading = 1,
    ViewAttaching = 2,
    Ready = 3,
    Closing = 4,
};

struct StartupLoadingInput {
    StartupLoadingPhase phase = StartupLoadingPhase::EngineInitializing;
    bool is_neutral = false;
    bool is_verified = false;
    bool has_confirmed_view = false;
    bool closing_last_account = false;
    bool exit_requested = false;
    std::uint64_t now_ns = 0u;
};

struct StartupLoadingDisplayState {
    bool show_overlay = false;
    LoadingDisplayStage stage = LoadingDisplayStage::EngineInitializing;
    const char* label_utf8 = "Initialisation du moteur...";
    const wchar_t* window_title = L"Dofus";
    float progress = 0.04f;
};

// Pure portable presenter computing indicative loading/shutdown copy and smooth
// milestone progress. The bar is purely indicative; StartupLoadingTracker remains
// the sole authority confirming that a session camera has actually rendered.
class StartupLoadingPresenter final {
public:
    StartupLoadingDisplayState Update(const StartupLoadingInput& input) noexcept;
    void Reset() noexcept;

    float CurrentProgress() const noexcept { return progress_; }
    LoadingDisplayStage CurrentStage() const noexcept { return stage_; }

private:
    bool has_stage_ = false;
    LoadingDisplayStage stage_ = LoadingDisplayStage::EngineInitializing;
    std::uint64_t stage_started_ns_ = 0u;
    float progress_ = 0.04f;
};

}  // namespace single_window::presentation::viewport
