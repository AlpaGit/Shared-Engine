#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>

#include "Runtime/Core/Audio/AudioPolicy.h"
#include "Runtime/Core/Focus/FocusState.h"
#include "Runtime/Core/Focus/FocusTransfer.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"
#include "Runtime/Core/Worlds/WorldState.h"
#include "Runtime/Presentation/Input/InputGate.h"
#include "Runtime/Presentation/Viewport/ViewAttachment.h"

namespace single_window::bootstrap::presentation {

// Provider-agnostic projection sink implemented by Unity (or C# host) to explicitly
// show or hide a session's Camera and UI panel on the single main window.
class ISessionViewProjector {
public:
    virtual ~ISessionViewProjector() = default;
    // Must explicitly act on the owned session's view (including the primary session)
    // and return true only when the requested visibility state is confirmed.
    virtual bool SetSessionViewVisible(core::sessions::SessionKey key, bool visible) = 0;
};

// Provider-agnostic session selection trigger (UI tabs, diagnostic hotkeys, or tests).
class ISessionSelectionTrigger {
public:
    virtual ~ISessionSelectionTrigger() = default;
    virtual std::optional<core::sessions::SessionKey> PollRequestedSession() = 0;
};

// Provider-agnostic session close trigger (UI tab close button, diagnostic hotkeys, or tests).
class ISessionCloseTrigger {
public:
    virtual ~ISessionCloseTrigger() = default;
    virtual std::optional<core::sessions::SessionKey> PollRequestedClose() = 0;
};

struct SwitchSessionResult {
    bool succeeded = false;
    core::focus::TransferId transfer_id{};
    core::focus::FocusRejectionReason reject_reason = core::focus::FocusRejectionReason::None;
    core::sessions::SessionKey active_session{};
    std::string detail{};
    // A view can be selected before any game map or audio service is available.
    std::optional<std::uint64_t> map_revision{};
    std::optional<core::audio::AudioActionStatus> audio_status{};
};

// Portable single-window orchestration assembling SessionRegistry, WorldRegistry,
// FocusController, InputGate, ViewAttachment, optional AudioArbiter, and an explicit
// ISessionViewProjector without any OS, Win32, Unity, or Dofus dependency.
class SessionPresentationCoordinator final : private core::sessions::ISessionCloseParticipant {
public:
    SessionPresentationCoordinator(
        core::sessions::SessionRegistry& registry,
        core::worlds::WorldRegistry& worlds,
        single_window::presentation::input::InputGate& input_gate,
        single_window::presentation::viewport::ViewAttachment& viewport,
        core::audio::AudioArbiter* audio_arbiter = nullptr,
        ISessionViewProjector* projector = nullptr,
        core::focus::FocusControllerConfig focus_config = {});
    ~SessionPresentationCoordinator() override;

    SessionPresentationCoordinator(const SessionPresentationCoordinator&) = delete;
    SessionPresentationCoordinator& operator=(const SessionPresentationCoordinator&) = delete;

    // A failed projection triggers rollback. Audio is reconciled after the view
    // commits and its failure is reported separately without revoking focus.
    SwitchSessionResult SwitchToSession(core::sessions::SessionKey target, std::uint64_t now_ns);

    // A provider can lose exclusivity after a successful transfer. A delayed
    // observation may only revoke the exact generation it was made against.
    bool InvalidateProjection(core::sessions::SessionKey owner);

    // Polls an abstract selection trigger and forwards any request through SwitchToSession.
    std::optional<SwitchSessionResult> PollSelectionTrigger(
        ISessionSelectionTrigger& trigger,
        std::uint64_t now_ns);

    core::focus::FocusStepResult SetOsFocusState(
        core::focus::OsFocusState new_state,
        std::uint64_t now_ns);

    core::focus::FocusSnapshot Snapshot() const noexcept;
    bool IsPresentationConfirmed() const noexcept { return presentation_confirmed_; }
    const core::focus::FocusController& Focus() const noexcept { return *focus_; }

private:
    void OnSessionClosing(core::sessions::SessionKey key) override;
    void OnHostShutdown() override {}
    bool HasPendingWork(core::sessions::SessionKey) const noexcept override { return false; }
    bool HasAnyPendingWork() const noexcept override { return false; }
    void OnRegistryDestroyed(core::sessions::SessionRegistry*) noexcept override { attached_ = false; }

    std::uint64_t CurrentWorldRevision(core::sessions::SessionKey key) const noexcept;
    bool SafeSetViewVisible(core::sessions::SessionKey key, bool visible) noexcept;
    bool HideViewAndTrack(core::sessions::SessionKey key) noexcept;
    bool RetryClearForeignUnhiddenViews(core::sessions::SessionKey allowed_target) noexcept;
    bool HasForeignUnhiddenViews(core::sessions::SessionKey allowed_target) const noexcept;
    // Unified validated restoration/recovery path enforcing exclusivity, layout,
    // camera/panel validity, current world map_revision, and projector confirmation.
    bool RestoreAndConfirmPresentation(
        core::sessions::SessionKey key,
        core::focus::FocusRejectionReason* out_reason = nullptr) noexcept;
    void PublishGuardedSnapshot(const core::focus::FocusSnapshot& raw);
    core::focus::FocusSnapshot ApplyPresentationGuard(const core::focus::FocusSnapshot& raw) const noexcept;

    core::sessions::SessionRegistry& registry_;
    bool attached_ = false;
    core::worlds::WorldRegistry& worlds_;
    single_window::presentation::input::InputGate& input_gate_;
    single_window::presentation::viewport::ViewAttachment& viewport_;
    core::audio::AudioArbiter* audio_arbiter_ = nullptr;
    core::audio::AudioActionStatus last_audio_status_ = core::audio::AudioActionStatus::UnavailableBackend;
    ISessionViewProjector* projector_ = nullptr;
    std::unique_ptr<core::focus::FocusController> focus_{};
    bool last_detach_projection_ok_ = false;
    bool presentation_confirmed_ = false;
    std::unordered_set<core::sessions::SessionKey, core::sessions::SessionKeyHash> unhidden_views_{};
};

}  // namespace single_window::bootstrap::presentation
