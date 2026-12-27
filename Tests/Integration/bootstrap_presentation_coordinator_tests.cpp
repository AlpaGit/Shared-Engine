#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <thread>
#include <unordered_map>
#include <vector>

#include "Runtime/Bootstrap/Host/HostComposition.h"
#include "Runtime/Bootstrap/Presentation/PresentationComposition.h"
#include "Runtime/Presentation/Viewport/SceneSweepSchedule.h"

namespace {

using namespace single_window::bootstrap::presentation;
using namespace single_window::core::audio;
using namespace single_window::core::focus;
using namespace single_window::core::sessions;
using namespace single_window::core::worlds;
using namespace single_window::presentation::input;
using namespace single_window::presentation::viewport;

#define REQUIRE(cond)                                                                             \
    do {                                                                                          \
        if (!(cond)) {                                                                            \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n";          \
            std::exit(1);                                                                         \
        }                                                                                         \
    } while (0)

struct FakeAudioBackend final : IAudioBackend {
    std::uint64_t next_id = 1;
    bool fail_start = false;
    std::unordered_map<std::uint64_t, bool> audible{};
    bool IsAvailable() const noexcept override { return true; }
    AudioStartResult StartInstance(AudioTrackId, AudioCategory, AudioOwnership, SessionKey) override {
        if (fail_start) {
            return {};
        }
        const AudioInstanceId id{next_id++};
        audible[id.value] = true;
        return {true, id};
    }
    ReleaseOutcome StopAndReleaseInstance(AudioInstanceId id, AudioOwnership) override {
        audible.erase(id.value);
        return ReleaseOutcome::Completed;
    }
    bool SetInstanceAudible(AudioInstanceId id, bool a) override {
        audible[id.value] = a;
        return true;
    }
    bool SetInstanceVolume(AudioInstanceId, float) override { return true; }
    bool RequestBorrowedTransition(AudioInstanceId, bool) override { return true; }
};

struct RecordingProjector final : ISessionViewProjector {
    struct Call {
        SessionKey key;
        bool visible;
    };
    std::vector<Call> calls{};
    std::unordered_map<std::uint64_t, bool> current_visibility{};
    std::optional<SessionKey> fail_show_for{};

    bool SetSessionViewVisible(SessionKey key, bool visible) override {
        calls.push_back({key, visible});
        if (visible && fail_show_for.has_value() && *fail_show_for == key) {
            return false;
        }
        current_visibility[key.id.value] = visible;
        return true;
    }
};

struct FakeSelectionTrigger final : ISessionSelectionTrigger {
    std::optional<SessionKey> next{};
    std::optional<SessionKey> PollRequestedSession() override {
        auto out = next;
        next.reset();
        return out;
    }
};

SessionKey OpenReadySession(
    SessionRegistry& reg,
    WorldRegistry& worlds,
    ViewAttachment& viewport,
    std::uint64_t owner_id,
    std::uint64_t map_id) {
    const auto opened = reg.BeginOpen(OwnerTag{owner_id});
    REQUIRE(opened.Succeeded());
    REQUIRE(reg.Publish(opened.key) == TransitionStatus::Applied);
    REQUIRE(worlds.BeginMapLoad(opened.key, map_id) == WorldMutationStatus::Applied);
    const std::uint64_t rev = worlds.MapOf(opened.key)->revision.map_revision;
    REQUIRE(worlds.ActivateMap(opened.key, map_id, rev) == WorldMutationStatus::Applied);
    CameraState cam{};
    cam.camera_handle = owner_id * 100u;
    cam.panel_handle = owner_id * 100u + 1u;
    cam.map_revision = rev;
    cam.zoom = 1.0f;
    cam.ortho_size = 5.4f;
    REQUIRE(viewport.RegisterSessionView(opened.key, cam));
    return opened.key;
}

void TestPortableHostServicesShareOneLifetime() {
    using namespace single_window::bootstrap::host;
    using namespace single_window::shared_assets::loading;
    using namespace single_window::core::events;
    struct Provider final : IAssetProvider {
        int loads = 0;
        int releases = 0;
        bool SupportsCancellation() const noexcept override { return false; }
        ProviderStartResult StartLoad(LoadOperationId, const AssetKey&) override {
            ++loads;
            return {ProviderStartStatus::StartedAsync, {}, {}};
        }
        void CancelLoad(LoadOperationId) override { REQUIRE(false); }
        ProviderReleaseOutcome ReleaseHandle(LoadOperationId, ProviderHandle, bool) override {
            ++releases;
            return ProviderReleaseOutcome::Completed;
        }
    } provider;
    HostWiringConfig config{};
    config.asset_provider = &provider;
    HostComposition host(HostIncarnation{1}, nullptr, nullptr, nullptr, config);
    REQUIRE(host.Assets());
    FakeAudioBackend audio;
    RecordingProjector projector;
    SessionKey released{};
    InputCancelCallbacks callbacks{};
    callbacks.on_pointer_released = [&](SessionKey key, std::uint32_t) { released = key; };
    PresentationComposition views(host.Registry(), projector, &audio, callbacks);
    views.Viewport().UpdateHostLayout(1280, 720, 1.0f, false, 0);
    auto publish = [&](std::uint64_t id) {
        const auto opened = host.Registry().BeginOpen(OwnerTag{id});
        REQUIRE(opened.Succeeded());
        const CameraState camera{id * 2, id * 2 + 1};
        REQUIRE(!views.RegisterView(opened.key, camera));
        REQUIRE(host.Registry().Publish(opened.key) == TransitionStatus::Applied);
        REQUIRE(views.RegisterView(opened.key, camera));
        return opened.key;
    };
    const auto a = publish(1);
    const auto b = publish(2);
    REQUIRE(views.Coordinator().SwitchToSession(a, 1).succeeded);
    REQUIRE(views.Input().OnPointerDown(7, 1, GestureKind::Drag).destination == a);

    EventEnvelope event{};
    event.target = b;
    event.order.source = SourceId{1};
    event.order.sequence = 1;
    event.payload_tag = 101;
    REQUIRE(host.Mailbox().Enqueue(std::move(event)).Accepted());
    const auto delivered = host.Mailbox().DeliverOne(b, [&](const EventEnvelope& item) {
        REQUIRE(item.target == b);
        REQUIRE(views.Worlds().RenderedSession() == a);
        REQUIRE(views.Worlds().BeginMapLoad(b, item.payload_tag) == WorldMutationStatus::Applied);
        const auto revision = views.Worlds().MapOf(b)->revision;
        REQUIRE(host.Mailbox().SetWorldRevision(b, revision));
        REQUIRE(views.Worlds().ActivateMap(b, item.payload_tag, revision.map_revision) == WorldMutationStatus::Applied);
        return views.RegisterView(b, CameraState{4, 5, revision.map_revision});
    });
    REQUIRE(delivered.outcome == DeliveryOutcome::Applied);
    REQUIRE(!views.RegisterView(b, CameraState{4, 5}));
    REQUIRE(views.Audio().SetSessionIntent(SessionAudioIntent{b, AudioTrackId{42}}) == AudioActionStatus::Applied);
    const auto selected = views.Coordinator().SwitchToSession(b, 2);
    REQUIRE(selected.succeeded && selected.map_revision == 1u);
    REQUIRE(selected.audio_status == AudioActionStatus::Applied);
    REQUIRE(released == a);
    REQUIRE(views.Input().InteractiveOwner() == b);

    AssetRequest request{};
    request.consumer = a;
    request.key = AssetKey{42, 0, AssetOwnershipKind::HostManagedShared};
    int received = 0;
    request.on_complete = [&](const AssetCompletion& result) {
        REQUIRE(result.status != AssetCompletionStatus::Delivered);
    };
    const auto first = host.Assets()->RequestAsset(request, 3);
    REQUIRE(first.status == AssetRequestStatus::Pending);
    request.consumer = b;
    request.revision_guard.expected_map_revision = selected.map_revision;
    request.on_complete = [&](const AssetCompletion& result) {
        REQUIRE(result.status == AssetCompletionStatus::Delivered);
        ++received;
    };
    const auto second = host.Assets()->RequestAsset(request, 4);
    REQUIRE(second.deduplicated && provider.loads == 1);
    REQUIRE(host.Registry().Close(a) == CloseStatus::ClosedPhysically);
    const auto reopened = publish(1);
    REQUIRE(!views.RegisterView(a, CameraState{2, 3}));
    REQUIRE(host.Assets()->OnLoadCompleted(first.operation_id, ProviderHandle{77}, 5).delivered_consumers == 1);
    REQUIRE(received == 1 && provider.releases == 0);
    REQUIRE(host.Registry().Close(b) == CloseStatus::ClosedPhysically);
    REQUIRE(views.Input().InteractiveOwner() == reopened);
    REQUIRE(provider.releases == 1);
    REQUIRE(host.Registry().Close(reopened) == CloseStatus::ClosedPhysically);
    REQUIRE(host.Assets()->HostLedger().IsBalanced());
    REQUIRE(audio.audible.empty());
}

void TestSceneSweepSchedule() {
    SceneSweepSchedule<8> schedule;
    std::array<bool, 8> due{};
    REQUIRE(!schedule.Select(0, due));
    due.fill(true);
    REQUIRE(!schedule.Select(0, due));
    for (std::uint64_t frame = 1; frame <= 800; ++frame) {
        REQUIRE(schedule.Select(frame, due) == (frame - 1) % 8);
        REQUIRE(!schedule.Select(frame, due));
    }
    due.fill(false);
    due[2] = due[6] = true;
    REQUIRE(schedule.Select(801, due) == 2);
    REQUIRE(schedule.Select(802, due) == 6);
    REQUIRE(schedule.Select(803, due) == 2);
}

void TestLostProjectionBlocksInputUntilRevalidated() {
    SessionRegistry registry(HostIncarnation{1});
    RecordingProjector projector;
    PresentationComposition views(registry, projector);
    views.Viewport().UpdateHostLayout(1280, 720, 1.0f, false, 0);
    const auto a = OpenReadySession(registry, views.Worlds(), views.Viewport(), 1, 100);
    const auto b = OpenReadySession(registry, views.Worlds(), views.Viewport(), 2, 200);
    auto& coordinator = views.Coordinator();
    REQUIRE(coordinator.SwitchToSession(a, 1).succeeded);
    REQUIRE(!coordinator.InvalidateProjection(b));
    REQUIRE(views.Input().OnPointerDown(1, 1, GestureKind::Drag).destination == a);
    REQUIRE(coordinator.InvalidateProjection(a));
    REQUIRE(!coordinator.InvalidateProjection(a));
    REQUIRE(!views.Input().InteractiveOwner().IsValid());
    REQUIRE(!views.Input().HasActivePointerCapture());
    REQUIRE(!views.Worlds().RenderedSession());
    REQUIRE(!projector.current_visibility[a.id.value]);
    projector.fail_show_for = a;
    REQUIRE(!coordinator.SwitchToSession(a, 2).succeeded);
    REQUIRE(views.Viewport().VisiblePanelCount() == 0);
    projector.fail_show_for.reset();
    REQUIRE(coordinator.SwitchToSession(a, 3).succeeded);
    REQUIRE(views.Worlds().RenderedSession() == a);
    REQUIRE(registry.Close(a) == CloseStatus::ClosedPhysically);
    REQUIRE(!coordinator.InvalidateProjection(a));
    REQUIRE(views.Input().InteractiveOwner() == b);
}

void TestAlternatingCloseAndReopen() {
    SessionRegistry registry(HostIncarnation{1});
    WorldRegistry worlds(registry);
    InputGate gate;
    ViewAttachment viewport;
    viewport.UpdateHostLayout(1280, 720, 1.0f, false, 0);
    RecordingProjector projector;
    SessionPresentationCoordinator coordinator(registry, worlds, gate, viewport, nullptr, &projector);
    SessionKey keys[] = {OpenReadySession(registry, worlds, viewport, 1, 100),
                         OpenReadySession(registry, worlds, viewport, 2, 200)};
    REQUIRE(coordinator.SwitchToSession(keys[0], 1).succeeded);
    for (unsigned cycle = 0; cycle < 20; ++cycle) {
        const unsigned i = cycle % 2;
        const auto closing = keys[i];
        const auto survivor = keys[1 - i];
        REQUIRE(gate.InteractiveOwner() == closing);
        REQUIRE(gate.OnPointerDown(1, 1, GestureKind::Drag).destination == closing);
        REQUIRE(gate.BeginTextFocus(42).destination == closing);
        const auto composition = gate.BeginImeComposition("test");
        REQUIRE(composition.has_value());
        REQUIRE(registry.Close(closing) == CloseStatus::ClosedPhysically);
        REQUIRE(!viewport.SavedCameraOf(closing).has_value());
        REQUIRE(!viewport.PanelStateOf(closing).has_value());
        REQUIRE(viewport.AttachedSession() == survivor);
        REQUIRE(viewport.VisiblePanelCount() == 1);
        REQUIRE(gate.InteractiveOwner() == survivor);
        REQUIRE(gate.ActiveCaptureCount() == 0);
        keys[i] = OpenReadySession(registry, worlds, viewport, i + 1, 300 + cycle);
        REQUIRE(keys[i] != closing);
        REQUIRE(!coordinator.SwitchToSession(closing, cycle + 2).succeeded);
        REQUIRE(gate.CommitImeComposition(*composition, "late").outcome == InputDeliveryOutcome::BlockedStaleComposition);
        REQUIRE(gate.OnPointerUp(1, 1).outcome == InputDeliveryOutcome::BlockedRevokedGestureTail);
        REQUIRE(gate.OnWheel(0, 1).destination == survivor);
    }
    REQUIRE(registry.Close(keys[1]) == CloseStatus::ClosedPhysically);
    REQUIRE(!viewport.PanelStateOf(keys[1]));
    REQUIRE(gate.InteractiveOwner() == keys[0]);
    REQUIRE(registry.Close(keys[0]) == CloseStatus::ClosedPhysically);
    REQUIRE(!viewport.SavedCameraOf(keys[0]));
    REQUIRE(!gate.InteractiveOwner().IsValid());
}

void TestUncapturedButtonsStayWithTheirOriginalOwner() {
    SessionRegistry registry(HostIncarnation{1});
    WorldRegistry worlds(registry);
    InputGate gate;
    ViewAttachment viewport;
    viewport.UpdateHostLayout(1280, 720, 1.0f, false, 0);
    RecordingProjector projector;
    SessionPresentationCoordinator coordinator(registry, worlds, gate, viewport, nullptr, &projector);
    const auto a = OpenReadySession(registry, worlds, viewport, 1, 100);
    const auto b = OpenReadySession(registry, worlds, viewport, 2, 200);
    REQUIRE(coordinator.SwitchToSession(a, 1).succeeded);
    REQUIRE(gate.OnPointerDown(9, 1, GestureKind::None).destination == a);
    REQUIRE(coordinator.SwitchToSession(b, 2).succeeded);
    REQUIRE(gate.OnPointerMove(9, 2, 3).outcome == InputDeliveryOutcome::BlockedRevokedGestureTail);
    REQUIRE(gate.OnPointerDown(9, 2, GestureKind::None).outcome == InputDeliveryOutcome::BlockedRevokedGestureTail);
    REQUIRE(gate.OnPointerUp(9, 1).outcome == InputDeliveryOutcome::BlockedRevokedGestureTail);
    REQUIRE(gate.OnPointerUp(9, 2).outcome == InputDeliveryOutcome::BlockedRevokedGestureTail);
    REQUIRE(gate.OnPointerMove(9, 4, 5).destination == b);
    REQUIRE(gate.Counters().cancelled_on_source == 0);
}

void TestViewWithoutWorldOrAudioProvider() {
    SessionRegistry registry(HostIncarnation{1});
    WorldRegistry worlds(registry);
    InputGate gate;
    ViewAttachment viewport;
    viewport.UpdateHostLayout(1280, 720, 1.0f, false, 0);
    AudioArbiter audio(registry);
    RecordingProjector projector;
    SessionPresentationCoordinator coord(registry, worlds, gate, viewport, &audio, &projector);
    const auto opened = registry.BeginOpen(OwnerTag{1});
    REQUIRE(opened.Succeeded());
    REQUIRE(registry.Publish(opened.key) == TransitionStatus::Applied);
    REQUIRE(viewport.RegisterSessionView(opened.key, CameraState{1, 2}));
    const auto result = coord.SwitchToSession(opened.key, 1000u);
    REQUIRE(result.succeeded);
    REQUIRE(result.detail.find("audio committed") == std::string::npos);
    REQUIRE(!result.map_revision.has_value());
    REQUIRE(result.audio_status == AudioActionStatus::UnavailableBackend);
}

void TestTransitionAndAudioFailureAreNotReportedAsReady() {
    SessionRegistry registry(HostIncarnation{1});
    WorldRegistry worlds(registry);
    InputGate gate;
    ViewAttachment viewport;
    viewport.UpdateHostLayout(1280, 720, 1.0f, false, 0);
    FakeAudioBackend backend;
    AudioArbiter audio(registry, &backend);
    RecordingProjector projector;
    SessionPresentationCoordinator coord(registry, worlds, gate, viewport, &audio, &projector);
    const auto a = OpenReadySession(registry, worlds, viewport, 1, 100);
    const auto b = OpenReadySession(registry, worlds, viewport, 2, 200);
    REQUIRE(coord.SwitchToSession(a, 100u).succeeded);

    REQUIRE(worlds.BeginMapLoad(b, 201) == WorldMutationStatus::Applied);
    auto camera = *viewport.SavedCameraOf(b);
    camera.map_revision = worlds.MapOf(b)->revision.map_revision;
    REQUIRE(viewport.RegisterSessionView(b, camera));
    REQUIRE(audio.SetSessionIntent(SessionAudioIntent{b, AudioTrackId{42}}) == AudioActionStatus::Applied);
    backend.fail_start = true;
    const auto loading = coord.SwitchToSession(b, 200u);
    REQUIRE(loading.succeeded);
    REQUIRE(loading.audio_status == AudioActionStatus::StartFailed);
    REQUIRE(!loading.map_revision);

    backend.fail_start = false;
    REQUIRE(worlds.ActivateMap(b, 201, camera.map_revision) == WorldMutationStatus::Applied);
    REQUIRE(coord.SwitchToSession(a, 300u).succeeded);
    const auto ready = coord.SwitchToSession(b, 400u);
    REQUIRE(ready.succeeded);
    REQUIRE(ready.audio_status == AudioActionStatus::Applied);
    REQUIRE(ready.map_revision == camera.map_revision);
}

void TestFullOrchestrationAndExplicitPrimaryHide() {
    SessionRegistry registry(HostIncarnation{1});
    WorldRegistry worlds(registry);
    InputGate input_gate;
    ViewAttachment viewport;
    viewport.UpdateHostLayout(1920, 1080, 1.0f, false);
    FakeAudioBackend audio_backend;
    AudioArbiter audio(registry, &audio_backend);
    RecordingProjector projector;

    SessionPresentationCoordinator coord(
        registry, worlds, input_gate, viewport, &audio, &projector);

    const SessionKey a = OpenReadySession(registry, worlds, viewport, 1, 100);
    const SessionKey b = OpenReadySession(registry, worlds, viewport, 2, 200);

    // Activate primary session A.
    const auto r1 = coord.SwitchToSession(a, 1000u);
    REQUIRE(r1.succeeded);
    REQUIRE(r1.active_session == a);
    REQUIRE(r1.map_revision == worlds.MapOf(a)->revision.map_revision);
    REQUIRE(r1.audio_status == AudioActionStatus::Applied);
    REQUIRE(projector.current_visibility[a.id.value]);
    REQUIRE(viewport.VisiblePanelCount() == 1u);

    // Hold a pointer button on A before switching to B.
    REQUIRE(input_gate.OnPointerDown(1u, 0x1u, GestureKind::Drag).destination == a);
    REQUIRE(input_gate.ActiveCaptureCount() == 1u);

    // Switch A -> B via abstract trigger: A must be explicitly hidden, capture revoked, B shown.
    FakeSelectionTrigger trigger;
    trigger.next = b;
    std::thread poller([&] { coord.PollSelectionTrigger(trigger, 1500u); });
    poller.join();
    REQUIRE(trigger.next == b);
    const auto r2 = coord.PollSelectionTrigger(trigger, 2000u);
    REQUIRE(r2.has_value());
    REQUIRE(r2->succeeded);
    REQUIRE(r2->active_session == b);
    REQUIRE(!projector.current_visibility[a.id.value]);
    REQUIRE(projector.current_visibility[b.id.value]);
    REQUIRE(input_gate.ActiveCaptureCount() == 0u);
    REQUIRE(viewport.AttachedSession() == b);
    REQUIRE(viewport.VisiblePanelCount() == 1u);

    // Reject non-Ready (Opening) session C without perturbing B.
    const auto opening_c = registry.BeginOpen(OwnerTag{3});
    REQUIRE(opening_c.Succeeded());
    const auto r_unready = coord.SwitchToSession(opening_c.key, 3000u);
    REQUIRE(!r_unready.succeeded);
    REQUIRE(r_unready.reject_reason == FocusRejectionReason::SessionNotReady);
    REQUIRE(coord.Snapshot().active_session == b);
    REQUIRE(projector.current_visibility[b.id.value]);

    // Projection failure on B -> A must roll back cleanly and re-show B.
    projector.fail_show_for = a;
    const auto r_fail = coord.SwitchToSession(a, 4000u);
    REQUIRE(!r_fail.succeeded);
    REQUIRE(r_fail.reject_reason == FocusRejectionReason::PreparationFailed);
    REQUIRE(coord.Snapshot().active_session == b);
    REQUIRE(viewport.AttachedSession() == b);
    REQUIRE(projector.current_visibility[b.id.value]);

    // OS Alt+Tab suspends input without losing active session B.
    REQUIRE(coord.SetOsFocusState(OsFocusState::Unfocused, 5000u).applied);
    REQUIRE(!coord.Snapshot().interactive_input_allowed);
    REQUIRE(coord.Snapshot().active_session == b);
    REQUIRE(coord.SetOsFocusState(OsFocusState::Focused, 6000u).applied);
    REQUIRE(coord.Snapshot().interactive_input_allowed);
}

struct FailureModeProjector final : ISessionViewProjector {
    SessionKey a{};
    SessionKey b{};
    int scenario = 0;
    bool visible_a = false;
    bool visible_b = false;

    bool SetSessionViewVisible(SessionKey key, bool visible) override {
        if (scenario == 5 && key == b) {
            // Partial show of B AND subsequent cleanup hide both fail, leaving B stuck visible.
            visible_b = true;
            return false;
        }
        if (scenario == 6 && !visible && key == a) {
            return false;
        }
        if (scenario == 1 && visible) {
            return false;
        }
        if (scenario == 2 && visible && key == b) {
            // Partial show of B before returning failure.
            visible_b = true;
            return false;
        }
        if (scenario == 3 && !visible && key == a) {
            throw 1;
        }
        if (key == a) {
            visible_a = visible;
        } else if (key == b) {
            visible_b = visible;
        }
        return true;
    }
};

void TestRollbackFailureRegressions() {
    // Scenario 1: B show fails AND A restore fails -> neutral state, zero interactive input
    // even across an OS Alt+Tab cycle.
    {
        SessionRegistry registry(HostIncarnation{1});
        WorldRegistry worlds(registry);
        InputGate input_gate;
        ViewAttachment viewport;
        viewport.UpdateHostLayout(1920, 1080, 1.0f, false);
        FailureModeProjector projector;
        SessionPresentationCoordinator coord(registry, worlds, input_gate, viewport, nullptr, &projector);

        const SessionKey a = OpenReadySession(registry, worlds, viewport, 1, 100);
        const SessionKey b = OpenReadySession(registry, worlds, viewport, 2, 200);
        projector.a = a;
        projector.b = b;
        REQUIRE(coord.SwitchToSession(a, 100u).succeeded);
        REQUIRE(projector.visible_a && !projector.visible_b);

        projector.scenario = 1;
        const auto res = coord.SwitchToSession(b, 200u);
        REQUIRE(!res.succeeded);
        REQUIRE(!projector.visible_a && !projector.visible_b);
        REQUIRE(viewport.VisiblePanelCount() == 0u);
        REQUIRE(!input_gate.InteractiveOwner().IsValid());
        REQUIRE(!coord.Snapshot().interactive_input_allowed);
        REQUIRE(coord.Snapshot().neutral_loading_visible);

        // OS focus loss/regain must NOT re-enable input while presentation is unconfirmed.
        REQUIRE(coord.SetOsFocusState(OsFocusState::Unfocused, 300u).applied);
        REQUIRE(coord.SetOsFocusState(OsFocusState::Focused, 400u).applied);
        REQUIRE(!input_gate.InteractiveOwner().IsValid());
        REQUIRE(!coord.Snapshot().interactive_input_allowed);

        projector.scenario = 0;
        SwitchSessionResult worker_result{};
        std::thread worker([&] { worker_result = coord.SwitchToSession(a, 450u); });
        worker.join();
        REQUIRE(worker_result.reject_reason == FocusRejectionReason::WrongThread);
        REQUIRE(!projector.visible_a && !projector.visible_b);
        REQUIRE(!input_gate.InteractiveOwner().IsValid());

        const auto retry = coord.SwitchToSession(a, 500u);
        REQUIRE(retry.succeeded);
        REQUIRE(retry.reject_reason != FocusRejectionReason::AlreadyActive);
        REQUIRE(projector.visible_a && !projector.visible_b);
        REQUIRE(viewport.VisiblePanelCount() == 1u);
        REQUIRE(input_gate.InteractiveOwner() == a);
        REQUIRE(coord.Snapshot().interactive_input_allowed);
    }

    // Scenario 2: Partial show of B followed by failure -> B must be hidden before A is restored.
    {
        SessionRegistry registry(HostIncarnation{1});
        WorldRegistry worlds(registry);
        InputGate input_gate;
        ViewAttachment viewport;
        viewport.UpdateHostLayout(1920, 1080, 1.0f, false);
        FailureModeProjector projector;
        SessionPresentationCoordinator coord(registry, worlds, input_gate, viewport, nullptr, &projector);

        const SessionKey a = OpenReadySession(registry, worlds, viewport, 1, 100);
        const SessionKey b = OpenReadySession(registry, worlds, viewport, 2, 200);
        projector.a = a;
        projector.b = b;
        REQUIRE(coord.SwitchToSession(a, 100u).succeeded);

        projector.scenario = 2;
        const auto res = coord.SwitchToSession(b, 200u);
        REQUIRE(!res.succeeded);
        REQUIRE(projector.visible_a);
        REQUIRE(!projector.visible_b);
        REQUIRE(viewport.VisiblePanelCount() == 1u);
        REQUIRE(input_gate.InteractiveOwner() == a);
        REQUIRE(coord.Snapshot().active_session == a);
    }

    // Scenario 3: Exception thrown while hiding A -> switch must fail, B never shown, A restored.
    {
        SessionRegistry registry(HostIncarnation{1});
        WorldRegistry worlds(registry);
        InputGate input_gate;
        ViewAttachment viewport;
        viewport.UpdateHostLayout(1920, 1080, 1.0f, false);
        FailureModeProjector projector;
        SessionPresentationCoordinator coord(registry, worlds, input_gate, viewport, nullptr, &projector);

        const SessionKey a = OpenReadySession(registry, worlds, viewport, 1, 100);
        const SessionKey b = OpenReadySession(registry, worlds, viewport, 2, 200);
        projector.a = a;
        projector.b = b;
        REQUIRE(coord.SwitchToSession(a, 100u).succeeded);

        projector.scenario = 3;
        const auto res = coord.SwitchToSession(b, 200u);
        REQUIRE(!res.succeeded);
        REQUIRE(projector.visible_a);
        REQUIRE(!projector.visible_b);
        REQUIRE(viewport.VisiblePanelCount() == 1u);
        REQUIRE(input_gate.InteractiveOwner() == a);
    }

    // Scenario 4: Closing active A while fallback B has no registered panel -> neutral state,
    // B must NOT receive input or be marked visible.
    {
        SessionRegistry registry(HostIncarnation{1});
        WorldRegistry worlds(registry);
        InputGate input_gate;
        ViewAttachment viewport;
        viewport.UpdateHostLayout(1920, 1080, 1.0f, false);
        FailureModeProjector projector;
        SessionPresentationCoordinator coord(registry, worlds, input_gate, viewport, nullptr, &projector);

        const SessionKey a = OpenReadySession(registry, worlds, viewport, 1, 100);
        const SessionKey b = OpenReadySession(registry, worlds, viewport, 2, 200);
        projector.a = a;
        projector.b = b;
        REQUIRE(coord.SwitchToSession(a, 100u).succeeded);

        projector.scenario = 4;
        viewport.UnregisterSessionView(b);
        REQUIRE(registry.Close(a) == CloseStatus::ClosedPhysically);
        REQUIRE(!projector.visible_a);
        REQUIRE(!projector.visible_b);
        REQUIRE(viewport.VisiblePanelCount() == 0u);
        REQUIRE(!input_gate.InteractiveOwner().IsValid());
        REQUIRE(!coord.Snapshot().interactive_input_allowed);
        REQUIRE(coord.Snapshot().neutral_loading_visible);

        // Recovery: once B's view is re-registered, re-selecting B must succeed cleanly.
        CameraState cam{};
        cam.camera_handle = 200u;
        cam.panel_handle = 201u;
        cam.map_revision = worlds.MapOf(b)->revision.map_revision;
        cam.zoom = 1.0f;
        cam.ortho_size = 5.4f;
        REQUIRE(viewport.RegisterSessionView(b, cam));
        const auto retry = coord.SwitchToSession(b, 500u);
        REQUIRE(retry.succeeded);
        REQUIRE(retry.reject_reason != FocusRejectionReason::AlreadyActive);
        REQUIRE(!projector.visible_a && projector.visible_b);
        REQUIRE(viewport.VisiblePanelCount() == 1u);
        REQUIRE(input_gate.InteractiveOwner() == b);
    }

    // Scenario 5: Partial show of B AND cleanup hide of B both fail -> must NOT show A
    // (no double visibility) and must block all inputs until B can be hidden.
    {
        SessionRegistry registry(HostIncarnation{1});
        WorldRegistry worlds(registry);
        InputGate input_gate;
        ViewAttachment viewport;
        viewport.UpdateHostLayout(1920, 1080, 1.0f, false);
        FailureModeProjector projector;
        SessionPresentationCoordinator coord(registry, worlds, input_gate, viewport, nullptr, &projector);

        const SessionKey a = OpenReadySession(registry, worlds, viewport, 1, 100);
        const SessionKey b = OpenReadySession(registry, worlds, viewport, 2, 200);
        projector.a = a;
        projector.b = b;
        REQUIRE(coord.SwitchToSession(a, 100u).succeeded);

        projector.scenario = 5;
        const auto res = coord.SwitchToSession(b, 200u);
        REQUIRE(!res.succeeded);
        REQUIRE(!(projector.visible_a && projector.visible_b));
        REQUIRE(!projector.visible_a);
        REQUIRE(viewport.VisiblePanelCount() == 0u);
        REQUIRE(!input_gate.InteractiveOwner().IsValid());
        REQUIRE(!coord.Snapshot().interactive_input_allowed);

        // Once projector heals, retrying A hides stuck B first and restores A cleanly.
        projector.scenario = 0;
        const auto retry = coord.SwitchToSession(a, 300u);
        REQUIRE(retry.succeeded);
        REQUIRE(projector.visible_a && !projector.visible_b);
        REQUIRE(viewport.VisiblePanelCount() == 1u);
        REQUIRE(input_gate.InteractiveOwner() == a);
    }

    // Scenario 6: Active A closes while hiding A fails -> must NOT show B (no double visibility)
    // and must block all inputs until A is hidden.
    {
        SessionRegistry registry(HostIncarnation{1});
        WorldRegistry worlds(registry);
        InputGate input_gate;
        ViewAttachment viewport;
        viewport.UpdateHostLayout(1920, 1080, 1.0f, false);
        FailureModeProjector projector;
        SessionPresentationCoordinator coord(registry, worlds, input_gate, viewport, nullptr, &projector);

        const SessionKey a = OpenReadySession(registry, worlds, viewport, 1, 100);
        const SessionKey b = OpenReadySession(registry, worlds, viewport, 2, 200);
        projector.a = a;
        projector.b = b;
        REQUIRE(coord.SwitchToSession(a, 100u).succeeded);

        projector.scenario = 6;
        REQUIRE(registry.Close(a) == CloseStatus::ClosedPhysically);
        REQUIRE(!(projector.visible_a && projector.visible_b));
        REQUIRE(!projector.visible_b);
        REQUIRE(viewport.VisiblePanelCount() == 0u);
        REQUIRE(!input_gate.InteractiveOwner().IsValid());
        REQUIRE(!coord.Snapshot().interactive_input_allowed);

        // Once projector heals, retrying B hides stuck A first and activates B cleanly.
        projector.scenario = 0;
        const auto retry = coord.SwitchToSession(b, 300u);
        REQUIRE(retry.succeeded);
        REQUIRE(!projector.visible_a && projector.visible_b);
        REQUIRE(viewport.VisiblePanelCount() == 1u);
        REQUIRE(input_gate.InteractiveOwner() == b);
    }
}

void TestStaleMapRevisionRejectedAcrossAllThreePaths() {
    auto advance_map_without_updating_camera = [](WorldRegistry& worlds, SessionKey key, std::uint64_t new_map_id) {
        REQUIRE(worlds.BeginMapLoad(key, new_map_id) == WorldMutationStatus::Applied);
        const std::uint64_t rev = worlds.MapOf(key)->revision.map_revision;
        REQUIRE(worlds.ActivateMap(key, new_map_id, rev) == WorldMutationStatus::Applied);
        return rev;
    };

    // Normal switch: B moved to map revision 2 while B's registered camera is still on revision 1.
    {
        SessionRegistry registry(HostIncarnation{1});
        WorldRegistry worlds(registry);
        InputGate input_gate;
        ViewAttachment viewport;
        viewport.UpdateHostLayout(1920, 1080, 1.0f, false);
        FailureModeProjector projector;
        SessionPresentationCoordinator coord(registry, worlds, input_gate, viewport, nullptr, &projector);

        const SessionKey a = OpenReadySession(registry, worlds, viewport, 1, 100);
        const SessionKey b = OpenReadySession(registry, worlds, viewport, 2, 200);
        projector.a = a;
        projector.b = b;
        REQUIRE(coord.SwitchToSession(a, 100u).succeeded);

        const std::uint64_t rev2 = advance_map_without_updating_camera(worlds, b, 201);
        REQUIRE(rev2 == 2u);
        const auto sw = coord.SwitchToSession(b, 200u);
        REQUIRE(!sw.succeeded);
        REQUIRE(sw.reject_reason == FocusRejectionReason::GeometryInvalid);
        REQUIRE(input_gate.InteractiveOwner() == a);
        REQUIRE(projector.visible_a && !projector.visible_b);
    }

    // Recovery after presentation failure: A moved to map revision 2 while A's camera is on revision 1.
    {
        SessionRegistry registry(HostIncarnation{1});
        WorldRegistry worlds(registry);
        InputGate input_gate;
        ViewAttachment viewport;
        viewport.UpdateHostLayout(1920, 1080, 1.0f, false);
        FailureModeProjector projector;
        SessionPresentationCoordinator coord(registry, worlds, input_gate, viewport, nullptr, &projector);

        const SessionKey a = OpenReadySession(registry, worlds, viewport, 1, 100);
        const SessionKey b = OpenReadySession(registry, worlds, viewport, 2, 200);
        projector.a = a;
        projector.b = b;
        REQUIRE(coord.SwitchToSession(a, 100u).succeeded);

        // Trigger degraded neutral state via Scenario 1.
        projector.scenario = 1;
        REQUIRE(!coord.SwitchToSession(b, 200u).succeeded);
        REQUIRE(!input_gate.InteractiveOwner().IsValid());

        // Projector heals, but A changed map without updating its camera!
        projector.scenario = 0;
        const std::uint64_t rev2 = advance_map_without_updating_camera(worlds, a, 101);
        REQUIRE(rev2 == 2u);
        const auto retry_stale = coord.SwitchToSession(a, 300u);
        REQUIRE(!retry_stale.succeeded);
        REQUIRE(!projector.visible_a && !projector.visible_b);
        REQUIRE(viewport.VisiblePanelCount() == 0u);
        REQUIRE(!input_gate.InteractiveOwner().IsValid());

        // Once A's camera updates to revision 2, recovery succeeds.
        CameraState fresh_cam = *viewport.SavedCameraOf(a);
        fresh_cam.map_revision = rev2;
        REQUIRE(viewport.RegisterSessionView(a, fresh_cam));
        const auto retry_fresh = coord.SwitchToSession(a, 400u);
        REQUIRE(retry_fresh.succeeded);
        REQUIRE(projector.visible_a && !projector.visible_b);
        REQUIRE(input_gate.InteractiveOwner() == a);
    }

    // Fallback restoration after closing A: B moved to map revision 2 while B's camera is on revision 1.
    {
        SessionRegistry registry(HostIncarnation{1});
        WorldRegistry worlds(registry);
        InputGate input_gate;
        ViewAttachment viewport;
        viewport.UpdateHostLayout(1920, 1080, 1.0f, false);
        FailureModeProjector projector;
        SessionPresentationCoordinator coord(registry, worlds, input_gate, viewport, nullptr, &projector);

        const SessionKey a = OpenReadySession(registry, worlds, viewport, 1, 100);
        const SessionKey b = OpenReadySession(registry, worlds, viewport, 2, 200);
        projector.a = a;
        projector.b = b;
        REQUIRE(coord.SwitchToSession(a, 100u).succeeded);

        const std::uint64_t rev2 = advance_map_without_updating_camera(worlds, b, 201);
        REQUIRE(rev2 == 2u);
        REQUIRE(registry.Close(a) == CloseStatus::ClosedPhysically);
        REQUIRE(!projector.visible_a && !projector.visible_b);
        REQUIRE(viewport.VisiblePanelCount() == 0u);
        REQUIRE(!input_gate.InteractiveOwner().IsValid());
        REQUIRE(!coord.Snapshot().interactive_input_allowed);

        REQUIRE(!worlds.RenderedSession().has_value());
        // Once B's camera updates to revision 2, re-selecting B recovers cleanly.
        CameraState fresh_cam = *viewport.SavedCameraOf(b);
        fresh_cam.map_revision = rev2;
        REQUIRE(viewport.RegisterSessionView(b, fresh_cam));
        const auto retry = coord.SwitchToSession(b, 300u);
        REQUIRE(retry.succeeded);
        REQUIRE(!projector.visible_a && projector.visible_b);
        REQUIRE(input_gate.InteractiveOwner() == b);
        REQUIRE(worlds.RenderedSession() == b);
    }
}

}  // namespace

int main() {
    TestSceneSweepSchedule();
    TestLostProjectionBlocksInputUntilRevalidated();
    TestPortableHostServicesShareOneLifetime();
    TestUncapturedButtonsStayWithTheirOriginalOwner();
    TestAlternatingCloseAndReopen();
    TestViewWithoutWorldOrAudioProvider();
    TestTransitionAndAudioFailureAreNotReportedAsReady();
    TestFullOrchestrationAndExplicitPrimaryHide();
    TestRollbackFailureRegressions();
    TestStaleMapRevisionRejectedAcrossAllThreePaths();
    std::cout << "PASS: integration_bootstrap_presentation_coordinator\n";
    return 0;
}
