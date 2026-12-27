#pragma once

#include "Runtime/Bootstrap/Presentation/AccountsUiCoordinator.h"
#include "Runtime/Bootstrap/Presentation/SessionPresentationCoordinator.h"

namespace single_window::bootstrap::presentation {

// The registry and external providers outlive this assembly. Destruction runs in
// reverse order so focus callbacks detach before their targets disappear.
class PresentationComposition final {
public:
    PresentationComposition(
        core::sessions::SessionRegistry& registry,
        ISessionViewProjector& projector,
        core::audio::IAudioBackend* audio_backend = nullptr,
        single_window::presentation::input::InputCancelCallbacks cancellations = {},
        single_window::presentation::widgets::IUiPreferencesStore* preferences_store = nullptr);

    PresentationComposition(const PresentationComposition&) = delete;
    PresentationComposition& operator=(const PresentationComposition&) = delete;

    bool RegisterView(
        core::sessions::SessionKey key,
        const single_window::presentation::viewport::CameraState& camera);

    core::worlds::WorldRegistry& Worlds() noexcept { return worlds_; }
    core::audio::AudioArbiter& Audio() noexcept { return audio_; }
    single_window::presentation::input::InputGate& Input() noexcept { return input_; }
    single_window::presentation::viewport::ViewAttachment& Viewport() noexcept { return viewport_; }
    AccountsUiCoordinator& AccountsUi() noexcept { return accounts_ui_; }
    const AccountsUiCoordinator& AccountsUi() const noexcept { return accounts_ui_; }
    SessionPresentationCoordinator& Coordinator() noexcept { return coordinator_; }

private:
    single_window::presentation::input::InputCancelCallbacks ChainInputCancellations(
        single_window::presentation::input::InputCancelCallbacks user_cbs) noexcept;

    core::sessions::SessionRegistry& registry_;
    core::worlds::WorldRegistry worlds_;
    core::audio::AudioArbiter audio_;
    single_window::presentation::input::InputGate input_;
    single_window::presentation::viewport::ViewAttachment viewport_;
    AccountsUiCoordinator accounts_ui_;
    SessionPresentationCoordinator coordinator_;
};

}  // namespace single_window::bootstrap::presentation
