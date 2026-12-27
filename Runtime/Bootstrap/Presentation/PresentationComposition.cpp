#include "Runtime/Bootstrap/Presentation/PresentationComposition.h"

#include <utility>

namespace single_window::bootstrap::presentation {

single_window::presentation::input::InputCancelCallbacks
PresentationComposition::ChainInputCancellations(
    single_window::presentation::input::InputCancelCallbacks user_cbs) noexcept {
    auto notify_host = std::move(user_cbs.on_owner_revoked);
    user_cbs.on_owner_revoked = [this, cb = std::move(notify_host)](core::sessions::SessionKey owner) {
        accounts_ui_.RevokeTransientUiState();
        if (cb) cb(owner);
    };
    return user_cbs;
}

PresentationComposition::PresentationComposition(
    core::sessions::SessionRegistry& registry,
    ISessionViewProjector& projector,
    core::audio::IAudioBackend* audio_backend,
    single_window::presentation::input::InputCancelCallbacks cancellations,
    single_window::presentation::widgets::IUiPreferencesStore* preferences_store)
    : registry_(registry),
      worlds_(registry),
      audio_(registry, audio_backend),
      input_(ChainInputCancellations(std::move(cancellations))),
      accounts_ui_(registry, input_, preferences_store),
      coordinator_(registry, worlds_, input_, viewport_, &audio_, &projector) {}

bool PresentationComposition::RegisterView(
    core::sessions::SessionKey key,
    const single_window::presentation::viewport::CameraState& camera) {
    if (!registry_.IsOnOwnerThread() || !registry_.IsReady(key)) {
        return false;
    }
    // A delayed camera update must carry the revision observed when it was captured.
    // Zero is reserved for views outside a map, such as character selection.
    const auto map = worlds_.MapOf(key);
    const auto expected = map ? map->revision.map_revision : 0u;
    return camera.map_revision == expected && viewport_.RegisterSessionView(key, camera);
}

}  // namespace single_window::bootstrap::presentation
