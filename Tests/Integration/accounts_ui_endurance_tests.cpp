#include <cstdlib>
#include <iostream>
#include <unordered_map>
#include <vector>

#include "Runtime/Bootstrap/Presentation/PresentationComposition.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"
#include "Runtime/SharedAssets/Loading/AssetProvider.h"
#include "Runtime/SharedAssets/Loading/SharedLoad.h"

namespace {

using namespace single_window::bootstrap::presentation;
using namespace single_window::core::sessions;
using namespace single_window::presentation::input;
using namespace single_window::presentation::tabs;
using namespace single_window::presentation::viewport;
using namespace single_window::presentation::widgets;
using namespace single_window::shared_assets::loading;

#define REQUIRE(expr)                                                               \
    do {                                                                            \
        if (!(expr)) {                                                              \
            std::cerr << "FAIL (" << __LINE__ << "): " #expr << "\n";              \
            std::exit(1);                                                           \
        }                                                                           \
    } while (false)

class FakeProjector final : public ISessionViewProjector {
public:
    SessionKey visible{};

    bool SetSessionViewVisible(SessionKey key, bool show) override {
        if (show && visible.IsValid() && visible != key) return false;
        if (show) {
            visible = key;
        } else if (visible == key) {
            visible = {};
        }
        return true;
    }
};

class FakePortraitProvider final : public IAssetProvider {
public:
    bool SupportsCancellation() const noexcept override { return true; }

    ProviderStartResult StartLoad(LoadOperationId op_id, const AssetKey&) override {
        ++start_calls;
        pending_ops.push_back(op_id);
        ProviderStartResult res{};
        res.status = ProviderStartStatus::StartedAsync;
        return res;
    }

    void CancelLoad(LoadOperationId op_id) override {
        ++cancel_calls;
        cancelled_ops.push_back(op_id);
    }

    ProviderReleaseOutcome ReleaseHandle(
        LoadOperationId,
        ProviderHandle handle,
        bool) override {
        ++release_calls;
        active_handles.erase(handle.value);
        return ProviderReleaseOutcome::Completed;
    }

    ProviderHandle AllocateHandle() {
        const std::uint64_t raw = ++next_handle;
        active_handles[raw] = true;
        return ProviderHandle{raw};
    }

    std::uint64_t next_handle = 100u;
    int start_calls = 0;
    int cancel_calls = 0;
    int release_calls = 0;
    std::vector<LoadOperationId> pending_ops{};
    std::vector<LoadOperationId> cancelled_ops{};
    std::unordered_map<std::uint64_t, bool> active_handles{};
};

TabEntry MakeEntry(SessionKey key, const char* name, std::int32_t breed) {
    TabEntry e{};
    e.key = key;
    e.switchable = true;
    e.status = TabStatus::InGame;
    e.breed_id = breed;
    e.label = name;
    return e;
}

void TestOrderShortcutsFollowRetirement() {
    SessionRegistry registry(HostIncarnation{3u});
    InputGate input;
    AccountsUiCoordinator ui(registry, input);
    const auto a = registry.BeginOpen(OwnerTag{1u}).key;
    const auto b = registry.BeginOpen(OwnerTag{2u}).key;
    REQUIRE(registry.Publish(a) == TransitionStatus::Applied);
    REQUIRE(registry.Publish(b) == TransitionStatus::Applied);
    const ShortcutChord first{0x70u};
    const ShortcutChord second{0x71u};
    ui.Widget().SetOrderShortcut(0u, first);
    ui.Widget().SetOrderShortcut(1u, second);
    ui.SyncAccounts({MakeEntry(a, "Alpha", 12), MakeEntry(b, "Beta", 9)}, b);
    REQUIRE(ui.Shortcuts().BindingOf(b) == second);
    REQUIRE(registry.Close(a) == CloseStatus::ClosedPhysically);
    ui.SyncAccounts({MakeEntry(b, "Beta", 9)}, b);
    REQUIRE(ui.Shortcuts().BindingOf(b) == first);

    // The host removes closing tabs before the registry finishes physical teardown.
    REQUIRE(ui.Shortcuts().BeginCapture(b));
    ui.RequestCloseSession(b);
    ui.SyncAccounts({}, {});
    REQUIRE(!ui.Shortcuts().IsCapturing());
    REQUIRE(!ui.Shortcuts().BindingOf(b).IsSet());
    ui.SyncAccounts({MakeEntry(b, "Beta", 9)}, b);
    REQUIRE(!ui.PollRequestedClose().has_value());
    REQUIRE(!ui.HandleShortcutPillClick(b, 100u));
    REQUIRE(!ui.HandleShortcutPillClick(a, 200u, true));
    REQUIRE(ui.Shortcuts().CapturingSession() == b);
    REQUIRE(ui.HandleShortcutPillClick(b, 300u, true));
    REQUIRE(!ui.Widget().OrderShortcut(0u).IsSet());
    REQUIRE(!ui.Shortcuts().BindingOf(b).IsSet());
    REQUIRE(!ui.HandleShortcutPillClick(b, 350u));
    REQUIRE(!ui.HandlePrevShortcutPillClick(400u));
    REQUIRE(ui.HandleKeyDown(first).outcome == ShortcutKeyOutcome::CaptureAssigned);
    REQUIRE(ui.Widget().PrevAccountShortcut() == first);
    REQUIRE(ui.HandlePrevShortcutPillClick(900u, true));
    REQUIRE(!ui.Widget().PrevAccountShortcut().IsSet());
    REQUIRE(!ui.HandleNextShortcutPillClick(1000u));
    REQUIRE(ui.HandleKeyDown(second).outcome == ShortcutKeyOutcome::CaptureAssigned);
    REQUIRE(ui.Widget().NextAccountShortcut() == second);
    REQUIRE(ui.HandleNextShortcutPillClick(1500u, true));
    REQUIRE(!ui.Widget().NextAccountShortcut().IsSet());
    REQUIRE(registry.Close(b) == CloseStatus::ClosedPhysically);
}

void TestOwnerRevocationWithoutPointerOrIme() {
    SessionRegistry registry(HostIncarnation{2u});
    FakeProjector projector;
    std::vector<SessionKey> revoked;
    InputCancelCallbacks callbacks{};
    callbacks.on_owner_revoked = [&](SessionKey key) { revoked.push_back(key); };
    PresentationComposition pres(registry, projector, nullptr, callbacks);
    pres.Viewport().UpdateHostLayout(1280, 720, 1.0f, false, 0u);
    const auto a = registry.BeginOpen(OwnerTag{1u}).key;
    const auto b = registry.BeginOpen(OwnerTag{2u}).key;
    REQUIRE(registry.Publish(a) == TransitionStatus::Applied);
    REQUIRE(registry.Publish(b) == TransitionStatus::Applied);
    CameraState camera{};
    camera.camera_handle = 1u;
    camera.panel_handle = 2u;
    REQUIRE(pres.RegisterView(a, camera));
    camera.camera_handle = 3u;
    camera.panel_handle = 4u;
    REQUIRE(pres.RegisterView(b, camera));
    auto& ui = pres.AccountsUi();
    const std::vector<TabEntry> entries{MakeEntry(a, "Alpha", 12), MakeEntry(b, "Beta", 9)};
    std::uint64_t time = 0u;
    using single_window::core::focus::OsFocusState;
    for (int cycle = 0; cycle < 20; ++cycle) {
        REQUIRE(pres.Coordinator().SwitchToSession(a, ++time).succeeded);
        ui.SyncAccounts(entries, a);
        ui.Widget().SetPopoverOpen(true);
        ui.Accounts().SetHoverState(b, b);
        REQUIRE(!ui.HandleShortcutPillClick(b, ++time));
        REQUIRE(ui.Shortcuts().IsCapturing());
        REQUIRE(pres.Coordinator().SwitchToSession(b, ++time).succeeded);
        ui.SyncAccounts(entries, b);
        REQUIRE(!ui.Shortcuts().IsCapturing());
        REQUIRE(!ui.Widget().IsPopoverOpen());
        REQUIRE(!ui.Accounts().HoveredCard().IsValid());

        // A late cancellation from the previous session cannot disable the next owner.
        pres.Input().RevokeOwnerInput(a);
        auto stale = b;
        ++stale.generation.value;
        pres.Input().RevokeOwnerInput(stale);
        REQUIRE(pres.Input().InteractiveOwner() == b);
        REQUIRE(!ui.HandleShortcutPillClick(b, ++time));
        REQUIRE(pres.Coordinator().SetOsFocusState(OsFocusState::Unfocused, ++time).applied);
        REQUIRE(!ui.Shortcuts().IsCapturing());
        REQUIRE(pres.Coordinator().SetOsFocusState(OsFocusState::Focused, ++time).applied);
        REQUIRE(revoked.size() == static_cast<std::size_t>(3 * cycle + 2));
        REQUIRE(revoked[revoked.size() - 2] == a && revoked.back() == b);
    }
    REQUIRE(registry.Close(a) == CloseStatus::ClosedPhysically);
    REQUIRE(registry.Close(b) == CloseStatus::ClosedPhysically);
}

void RunTwentyCycleAccountsUiAndSharedAssetsEndurance() {
    SessionRegistry registry(HostIncarnation{1u});
    FakeProjector projector;
    FakePortraitProvider provider;
    SharedAssetHost assets(registry, provider);

    int external_gesture_cancels = 0;
    int owner_revocations = 0;
    int external_ime_cancels = 0;
    InputCancelCallbacks host_cancellations{};
    host_cancellations.on_owner_revoked = [&](SessionKey) { ++owner_revocations; };
    host_cancellations.on_gesture_cancelled = [&](SessionKey, std::uint32_t, GestureKind) {
        ++external_gesture_cancels;
    };
    host_cancellations.on_ime_cancelled = [&](SessionKey, std::uint64_t, std::uint64_t) {
        ++external_ime_cancels;
    };

    PresentationComposition pres(registry, projector, nullptr, host_cancellations, nullptr);
    pres.Viewport().UpdateHostLayout(1920, 1080, 1.0f, false, 0u);

    const AssetKey pedestal_key{1001u, 1u, AssetOwnershipKind::HostManagedShared};
    const AssetKey late_emblem_key{1002u, 1u, AssetOwnershipKind::HostManagedShared};

    std::uint64_t timestamp_ns = 1'000'000'000ull;

    for (std::size_t cycle = 0; cycle < 20u; ++cycle) {
        const auto open_a = registry.BeginOpen(OwnerTag{1u});
        const auto open_b = registry.BeginOpen(OwnerTag{2u});
        REQUIRE(open_a.Succeeded() && open_b.Succeeded());
        REQUIRE(registry.Publish(open_a.key) == TransitionStatus::Applied);
        REQUIRE(registry.Publish(open_b.key) == TransitionStatus::Applied);

        CameraState cam_a{};
        cam_a.camera_handle = 100u + cycle * 4u + 1u;
        cam_a.panel_handle = 200u + cycle * 4u + 1u;
        CameraState cam_b{};
        cam_b.camera_handle = 100u + cycle * 4u + 2u;
        cam_b.panel_handle = 200u + cycle * 4u + 2u;
        REQUIRE(pres.RegisterView(open_a.key, cam_a));
        REQUIRE(pres.RegisterView(open_b.key, cam_b));

        const auto sw_a = pres.Coordinator().SwitchToSession(open_a.key, timestamp_ns += 1'000u);
        REQUIRE(sw_a.succeeded && projector.visible == open_a.key);

        auto& ui = pres.AccountsUi();
        ui.SyncAccounts(
            {MakeEntry(open_a.key, "Alpha", 12), MakeEntry(open_b.key, "Beta", 9)},
            open_a.key);

        // Bind a shortcut on B while A is active, then verify InputGate text focus / IME
        // on A suppresses the shortcut, and switching to B revokes A's drag/popover/capture/IME.
        const ShortcutChord f2{0x71u, false, false, false};
        ui.Shortcuts().SetBinding(open_b.key, f2);
        ui.Widget().SetPopoverOpen(true);
        ui.Accounts().SetMenuOpen(true);
        REQUIRE(ui.Accounts().BeginCardDrag(open_a.key, ui.Tabs()));
        REQUIRE(ui.Shortcuts().BeginCapture(open_a.key));

        REQUIRE(pres.Input().BeginTextFocus(99u).outcome == InputDeliveryOutcome::RoutedToActive);
        REQUIRE(pres.Input().BeginImeComposition("comp").has_value());
        REQUIRE(pres.Input().OnPointerDown(1u, 1u, GestureKind::Drag).outcome ==
                InputDeliveryOutcome::RoutedToActive);

        // Even after cancelling capture, text focus + IME on A must block the global shortcut to B.
        ui.Shortcuts().CancelCapture();
        const auto blocked = ui.HandleKeyDown(f2);
        REQUIRE(blocked.outcome == ShortcutKeyOutcome::BlockedByTextInput);
        REQUIRE(!ui.PollRequestedSession().has_value());

        // Re-arm capture and switch to B directly via Coordinator: chained InputCancelCallbacks
        // must revoke A's drag, IME, popover, card drag, and shortcut capture automatically.
        REQUIRE(ui.Shortcuts().BeginCapture(open_a.key));
        const auto before_switch = owner_revocations;
        const auto sw_b = pres.Coordinator().SwitchToSession(open_b.key, timestamp_ns += 1'000u);
        REQUIRE(sw_b.succeeded && projector.visible == open_b.key);
        REQUIRE(owner_revocations == before_switch + 1);
        REQUIRE(!ui.Shortcuts().IsCapturing());
        REQUIRE(!ui.Widget().IsPopoverOpen());
        REQUIRE(!ui.Accounts().DraggingCard().IsValid());
        // Physical mouse release of the revoked drag must be absorbed as revoked tail, never routed to B.
        REQUIRE(pres.Input().OnPointerUp(1u, 1u).outcome == InputDeliveryOutcome::BlockedRevokedGestureTail);

        // Shared portrait asset deduplication: A and B both request pedestal_key -> single provider start.
        const int starts_before = provider.start_calls;
        single_window::shared_assets::ownership::LeaseId lease_b{};
        AssetRequest req_a_spec{};
        req_a_spec.consumer = open_a.key;
        req_a_spec.key = pedestal_key;
        AssetRequest req_b_spec{};
        req_b_spec.consumer = open_b.key;
        req_b_spec.key = pedestal_key;
        req_b_spec.on_complete = [&](const AssetCompletion& comp) {
            if (comp.status == AssetCompletionStatus::Delivered) lease_b = comp.lease_id;
        };
        const auto req_a = assets.RequestAsset(req_a_spec, timestamp_ns += 1'000u);
        const auto req_b = assets.RequestAsset(req_b_spec, timestamp_ns += 1'000u);
        REQUIRE(req_a.status == AssetRequestStatus::Pending);
        REQUIRE(req_b.status == AssetRequestStatus::Pending && req_b.deduplicated);
        REQUIRE(provider.start_calls == starts_before + 1);
        const auto op_pedestal = provider.pending_ops.back();

        // Cancel A's request before completion -> B's interest keeps the load alive!
        REQUIRE(assets.CancelRequest(req_a.request_id, timestamp_ns += 1'000u) ==
                CancelRequestStatus::Cancelled);
        const auto ped_handle = provider.AllocateHandle();
        const auto ped_done = assets.OnLoadCompleted(op_pedestal, ped_handle, timestamp_ns += 1'000u);
        REQUIRE(ped_done.accepted && ped_done.delivered_consumers == 1u);
        REQUIRE(lease_b.IsValid());
        REQUIRE(provider.active_handles.count(ped_handle.value) == 1u);

        // Queue a late load for A alone, then close A before completion -> late completion must
        // immediately release its handle without leaking.
        AssetRequest req_late_spec{};
        req_late_spec.consumer = open_a.key;
        req_late_spec.key = late_emblem_key;
        const auto req_late = assets.RequestAsset(req_late_spec, timestamp_ns += 1'000u);
        REQUIRE(req_late.status == AssetRequestStatus::Pending);
        const auto op_late = provider.pending_ops.back();

        // Poll AccountsUiCoordinator as a standalone trigger (without any diagnostic hotkeys).
        ui.RequestSelectSession(open_a.key);
        REQUIRE(ui.PollRequestedSession() == open_a.key);

        // Verify previous/next account shortcuts respect visual order (after reorder) via HandleKeyDown.
        const ShortcutChord prev_chord{0xDCu, false, false, false};
        const ShortcutChord next_chord{0xDDu, false, false, false};
        ui.Shortcuts().SetPreviousBinding(prev_chord);
        ui.Shortcuts().SetNextBinding(next_chord);
        ui.SyncAccounts(
            {MakeEntry(open_a.key, "Alpha", 12), MakeEntry(open_b.key, "Beta", 9)},
            open_b.key);
        REQUIRE(ui.HandleKeyDown(next_chord).outcome == ShortcutKeyOutcome::StepNext);
        REQUIRE(ui.PollRequestedSession() == open_a.key);
        REQUIRE(ui.HandleKeyDown(prev_chord).outcome == ShortcutKeyOutcome::StepPrevious);
        REQUIRE(ui.PollRequestedSession() == open_a.key);

        // Queue delayed select & close targeting open_a.key, then retire A and open A2.
        ui.RequestCloseSession(open_a.key);
        ui.RequestSelectSession(open_a.key);
        REQUIRE(registry.Close(open_a.key) == CloseStatus::ClosedPhysically);

        // Late completion arrives for retired A -> handle must be released immediately.
        const auto late_handle = provider.AllocateHandle();
        const auto late_done = assets.OnLoadCompleted(op_late, late_handle, timestamp_ns += 1'000u);
        REQUIRE(late_done.accepted && late_done.handle_released_immediately);
        REQUIRE(provider.active_handles.count(late_handle.value) == 0u);

        // Open replacement session A2 immediately; stale queued commands for A must be discarded.
        const auto open_a2 = registry.BeginOpen(OwnerTag{1u});
        REQUIRE(open_a2.Succeeded());
        REQUIRE(registry.Publish(open_a2.key) == TransitionStatus::Applied);
        CameraState cam_a2{};
        cam_a2.camera_handle = 100u + cycle * 4u + 3u;
        cam_a2.panel_handle = 200u + cycle * 4u + 3u;
        REQUIRE(pres.RegisterView(open_a2.key, cam_a2));
        ui.SyncAccounts(
            {MakeEntry(open_a2.key, "AlphaReborn", 12), MakeEntry(open_b.key, "Beta", 9)},
            open_b.key);
        REQUIRE(!ui.PollRequestedClose().has_value());
        REQUIRE(!ui.PollRequestedSession().has_value());
        REQUIRE(projector.visible == open_b.key);

        // Release B's lease and close both remaining sessions.
        REQUIRE(assets.ReleaseLease(lease_b, timestamp_ns += 1'000u) ==
                single_window::shared_assets::ownership::LeaseReleaseStatus::Released);
        REQUIRE(registry.Close(open_b.key) == CloseStatus::ClosedPhysically);
        REQUIRE(registry.Close(open_a2.key) == CloseStatus::ClosedPhysically);

        const auto ledger = assets.HostLedger();
        REQUIRE(provider.active_handles.empty());
        REQUIRE(ledger.IsDrained());
        REQUIRE(assets.Releases().PendingCount() == 0u);
    }

    REQUIRE(external_gesture_cancels >= 20);
    REQUIRE(external_ime_cancels >= 20);
    REQUIRE(provider.active_handles.empty());
    REQUIRE(registry.CanCompleteHostShutdown());
}

}  // namespace

int main() {
    TestOrderShortcutsFollowRetirement();
    TestOwnerRevocationWithoutPointerOrIme();
    RunTwentyCycleAccountsUiAndSharedAssetsEndurance();
    std::cout << "PASS: integration_accounts_ui_endurance (20 cycles, zero leaks/misroutes).\n";
    return 0;
}
