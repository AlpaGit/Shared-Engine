#include "Runtime/Presentation/Viewport/StartupLoadingPresenter.h"

#include <algorithm>
#include <cmath>

namespace single_window::presentation::viewport {

void StartupLoadingPresenter::Reset() noexcept {
    has_stage_ = false;
    stage_ = LoadingDisplayStage::EngineInitializing;
    stage_started_ns_ = 0u;
    progress_ = 0.04f;
}

StartupLoadingDisplayState StartupLoadingPresenter::Update(const StartupLoadingInput& input) noexcept {
    StartupLoadingDisplayState out{};
    out.show_overlay = input.is_neutral && (!input.is_verified || !input.has_confirmed_view);

    if (input.closing_last_account) {
        out.stage = LoadingDisplayStage::Closing;
        out.label_utf8 = "Fermeture...";
        out.window_title = L"Dofus \x2014 Fermeture...";
    } else {
        switch (input.phase) {
            case StartupLoadingPhase::EngineInitializing:
                out.stage = LoadingDisplayStage::EngineInitializing;
                out.label_utf8 = "Initialisation du moteur...";
                out.window_title = L"Dofus \x2014 Initialisation du moteur...";
                break;
            case StartupLoadingPhase::AccountsLoading:
                out.stage = LoadingDisplayStage::AccountsLoading;
                out.label_utf8 = "Chargement des comptes...";
                out.window_title = L"Dofus \x2014 Chargement des comptes...";
                break;
            case StartupLoadingPhase::ViewAttaching:
                out.stage = LoadingDisplayStage::ViewAttaching;
                out.label_utf8 = "Ouverture de la vue...";
                out.window_title = L"Dofus \x2014 Ouverture de la vue...";
                break;
            case StartupLoadingPhase::RenderConfirmed:
                out.stage = LoadingDisplayStage::Ready;
                out.label_utf8 = "Chargement des comptes...";
                out.window_title = L"Dofus";
                break;
        }
    }

    if (!has_stage_ || out.stage != stage_) {
        has_stage_ = true;
        stage_ = out.stage;
        stage_started_ns_ = input.now_ns;
        if (out.stage == LoadingDisplayStage::Closing) {
            progress_ = 0.65f;
        } else if (out.stage == LoadingDisplayStage::EngineInitializing) {
            progress_ = 0.04f;
        }
    }

    const double stage_sec = (input.now_ns >= stage_started_ns_)
        ? static_cast<double>(input.now_ns - stage_started_ns_) / 1'000'000'000.0
        : 0.0;

    // Match Multi's SharedDofusSplash smooth exponential milestone progression.
    double target = 0.04;
    if (out.stage == LoadingDisplayStage::Closing) {
        target = input.exit_requested ? 1.0 : (0.65 + 0.30 * (1.0 - std::exp(-stage_sec / 0.8)));
    } else if (out.stage == LoadingDisplayStage::EngineInitializing) {
        target = 0.04 + 0.26 * (1.0 - std::exp(-stage_sec / 2.5));
    } else if (out.stage == LoadingDisplayStage::AccountsLoading) {
        target = 0.32 + 0.34 * (1.0 - std::exp(-stage_sec / 4.5));
    } else {
        target = std::min(0.94, 0.70 + 0.18 * (1.0 - std::exp(-stage_sec / 3.0)));
    }

    if (target > static_cast<double>(progress_)) {
        const double step = std::max(0.002, (target - static_cast<double>(progress_)) * 0.14);
        progress_ = static_cast<float>(std::min(target, static_cast<double>(progress_) + step));
    }
    out.progress = (out.stage == LoadingDisplayStage::Closing && input.exit_requested)
        ? 1.0f
        : std::clamp(progress_, 0.0f, 1.0f);
    if (!out.show_overlay) {
        out.window_title = L"Dofus";
    }
    return out;
}

}  // namespace single_window::presentation::viewport
