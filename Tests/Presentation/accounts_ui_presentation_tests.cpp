#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#include "Runtime/Core/Sessions/SessionRegistry.h"
#include "Runtime/Core/Sessions/SessionSlotPolicy.h"
#include "Runtime/Presentation/Accounts/AccountManagerModel.h"
#include "Runtime/Presentation/Input/InputGate.h"
#include "Runtime/Presentation/Input/ShortcutRegistry.h"
#include "Runtime/Presentation/Tabs/TabStrip.h"
#include "Runtime/Presentation/Viewport/StartupLoadingPresenter.h"
#include "Runtime/Presentation/Widgets/AccountsWidgetModel.h"

namespace {

using namespace single_window::core::sessions;
using namespace single_window::presentation::accounts;
using namespace single_window::presentation::input;
using namespace single_window::presentation::tabs;
using namespace single_window::presentation::viewport;
using namespace single_window::presentation::widgets;

#define REQUIRE(expr)                                                               \
    do {                                                                            \
        if (!(expr)) {                                                              \
            std::cerr << "FAIL (" << __LINE__ << "): " #expr << "\n";              \
            std::exit(1);                                                           \
        }                                                                           \
    } while (false)

class MemoryPreferencesStore final : public IUiPreferencesStore {
public:
    bool Load(std::string& out_utf8) const override {
        if (!has_data) return false;
        out_utf8 = payload;
        return true;
    }

    bool Save(std::string_view utf8) override {
        payload.assign(utf8.data(), utf8.size());
        has_data = true;
        ++save_count;
        return true;
    }

    std::string payload{};
    bool has_data = false;
    int save_count = 0;
};

SessionKey Key(std::uint32_t id, std::uint64_t gen) {
    return SessionKey{HostIncarnation{1u}, SessionId{id}, SessionGeneration{gen}};
}

TabEntry MakeTab(SessionKey key, bool switchable, TabStatus status, const char* label, std::int32_t breed = 1) {
    TabEntry entry{};
    entry.key = key;
    entry.switchable = switchable;
    entry.status = status;
    entry.label = label;
    entry.breed_id = breed;
    return entry;
}

void TestStartupLoadingPresenter() {
    StartupLoadingPresenter presenter;

    StartupLoadingInput in{};
    in.is_neutral = true;
    in.phase = StartupLoadingPhase::EngineInitializing;
    in.now_ns = 1'000'000'000ull;

    const auto s0 = presenter.Update(in);
    REQUIRE(s0.show_overlay);
    REQUIRE(s0.stage == LoadingDisplayStage::EngineInitializing);
    REQUIRE(std::string(s0.label_utf8) == "Initialisation du moteur...");
    REQUIRE(s0.progress >= 0.04f && s0.progress <= 0.35f);

    in.phase = StartupLoadingPhase::AccountsLoading;
    in.now_ns = 2'000'000'000ull;
    const auto s1 = presenter.Update(in);
    REQUIRE(s1.show_overlay);
    REQUIRE(s1.stage == LoadingDisplayStage::AccountsLoading);
    REQUIRE(std::string(s1.label_utf8) == "Chargement des comptes...");
    REQUIRE(s1.progress >= s0.progress);

    in.phase = StartupLoadingPhase::ViewAttaching;
    in.now_ns = 3'000'000'000ull;
    const auto s2 = presenter.Update(in);
    REQUIRE(s2.show_overlay);
    REQUIRE(s2.stage == LoadingDisplayStage::ViewAttaching);
    REQUIRE(std::string(s2.label_utf8) == "Ouverture de la vue...");
    REQUIRE(s2.progress >= s1.progress);

    in.phase = StartupLoadingPhase::RenderConfirmed;
    in.is_verified = true;
    in.has_confirmed_view = true;
    in.now_ns = 4'000'000'000ull;
    const auto s3 = presenter.Update(in);
    REQUIRE(!s3.show_overlay);
    REQUIRE(s3.stage == LoadingDisplayStage::Ready);

    // The last account can close before the host receives the exit request.
    in.has_confirmed_view = false;
    in.closing_last_account = true;
    in.now_ns = 5'000'000'000ull;
    const auto s4 = presenter.Update(in);
    REQUIRE(s4.show_overlay);
    REQUIRE(s4.stage == LoadingDisplayStage::Closing);
    REQUIRE(std::string(s4.label_utf8) == "Fermeture...");

    in.exit_requested = true;
    in.now_ns = 6'000'000'000ull;
    const auto s5 = presenter.Update(in);
    REQUIRE(s5.show_overlay);
    REQUIRE(s5.stage == LoadingDisplayStage::Closing);
    REQUIRE(std::fabs(s5.progress - 1.0f) < 0.001f);

    presenter.Reset();
    REQUIRE(presenter.CurrentStage() == LoadingDisplayStage::EngineInitializing);
}

void TestTabStripOrderingWheelAndRetirement() {
    TabStrip strip;
    const auto k1 = Key(1u, 1u);
    const auto k2 = Key(2u, 1u);
    const auto k3 = Key(3u, 1u);

    strip.Sync(
        {
            MakeTab(k1, true, TabStatus::InGame, "Alpha", 12),
            MakeTab(k2, false, TabStatus::Opening, "Beta", 0),
            MakeTab(k3, true, TabStatus::InGame, "Gamma", 9),
        },
        k1);
    REQUIRE(strip.Count() == 3u);
    REQUIRE(strip.ConfirmedActive() == k1);
    REQUIRE(strip.OrderedEntries()[0].order_number == 1u);
    REQUIRE(strip.OrderedEntries()[1].order_number == 2u);
    REQUIRE(strip.OrderedEntries()[2].order_number == 3u);

    // Wheel cycling skips non-switchable k2 (Opening) and lands directly on k3.
    REQUIRE(strip.StepWheel(1, k1) == k3);
    REQUIRE(strip.StepWheel(-1, k1) == k3);

    // Reorder k3 to front and verify Sync preserves user visual order.
    REQUIRE(strip.Reorder(k3, 0u));
    REQUIRE(strip.KeyAtOrderIndex(0u) == k3);
    REQUIRE(strip.KeyAtOrderIndex(1u) == k1);
    REQUIRE(strip.KeyAtOrderIndex(2u) == k2);

    strip.Sync(
        {
            MakeTab(k1, true, TabStatus::InGame, "Alpha", 12),
            MakeTab(k2, true, TabStatus::CharacterSelection, "Beta", 0),
            MakeTab(k3, true, TabStatus::InGame, "Gamma", 9),
        },
        k3);
    REQUIRE(strip.KeyAtOrderIndex(0u) == k3);
    REQUIRE(strip.KeyAtOrderIndex(1u) == k1);
    REQUIRE(strip.KeyAtOrderIndex(2u) == k2);
    REQUIRE(strip.StepWheel(1, k3) == k1);
    REQUIRE(strip.StepWheel(1, k1) == k2);

    // Retiring k1 prunes it immediately from order and active tracking.
    strip.OnSessionClosed(k1);
    REQUIRE(!strip.Contains(k1));
    REQUIRE(strip.Count() == 2u);
    REQUIRE(strip.KeyAtOrderIndex(0u) == k3);
    REQUIRE(strip.KeyAtOrderIndex(1u) == k2);
}

void TestTabStripStableStorageAndGenerationReplacement() {
    TabStrip strip;
    std::vector<TabEntry> entries;
    for (std::uint32_t n = 1; n <= 8u; ++n) {
        entries.push_back(MakeTab(Key(n, 1u), true, TabStatus::InGame, "Long account name for stable storage"));
    }
    strip.Sync(entries, entries[0].key);
    const auto* data = strip.OrderedEntries().data();
    const auto* label = data[0].label.data();
    const auto revision = strip.Revision();
    for (int tick = 0; tick < 100; ++tick) {
        strip.Sync(entries, entries[0].key);
        REQUIRE(strip.OrderedEntries().data() == data);
        REQUIRE(strip.OrderedEntries()[0].label.data() == label);
        REQUIRE(strip.Revision() == revision);
    }
    REQUIRE(strip.Reorder(entries[0].key, 7u));
    REQUIRE(strip.OrderedEntries().data() == data);
    REQUIRE(strip.Reorder(entries[0].key, 0u));
    const auto retired = entries[0].key;
    entries[0].key = Key(1u, 2u);
    entries.push_back(entries[1]);
    entries.emplace_back();
    strip.Sync(entries, retired);
    REQUIRE(!strip.Contains(retired));
    REQUIRE(!strip.ConfirmedActive().IsValid());
    REQUIRE(strip.Count() == 8u);
    REQUIRE(strip.KeyAtOrderIndex(7u) == entries[0].key);
    for (std::size_t i = 0; i < strip.Count(); ++i) {
        REQUIRE(strip.OrderedEntries()[i].order_number == i + 1u);
        REQUIRE(!strip.OrderedEntries()[i].active);
    }
}

void TestAccountManagerGenerationSafeCommands() {
    TabStrip strip;
    AccountManagerModel model;

    const auto a_gen1 = Key(1u, 1u);
    const auto a_gen2 = Key(1u, 2u);  // Same logical slot/id, newer generation!
    const auto b_gen1 = Key(2u, 1u);

    strip.Sync(
        {
            MakeTab(a_gen1, true, TabStatus::InGame, "OldOccupant", 12),
            MakeTab(b_gen1, true, TabStatus::InGame, "Partner", 8),
        },
        b_gen1);

    REQUIRE(model.LayoutMode(4u) == AccountManagerLayoutMode::Showcase1To4);
    REQUIRE(model.LayoutMode(5u) == AccountManagerLayoutMode::CompactGrid5To8);

    // Regression: queue close and select for a_gen1, then a_gen1 retires and a_gen2 takes its place.
    model.SetMenuOpen(true);
    model.SetHoverState(a_gen1, a_gen1);
    REQUIRE(model.BeginCardDrag(a_gen1, strip));
    model.QueueClose(a_gen1);
    model.QueueSelect(a_gen1);

    strip.OnSessionClosed(a_gen1);
    model.OnSessionClosed(a_gen1);
    strip.Sync(
        {
            MakeTab(a_gen2, true, TabStatus::InGame, "NewOccupant", 12),
            MakeTab(b_gen1, true, TabStatus::InGame, "Partner", 8),
        },
        b_gen1);

    REQUIRE(!model.ConsumeClose(strip).has_value());
    REQUIRE(!model.ConsumeSelect(strip).has_value());
    REQUIRE(!model.DraggingCard().IsValid());
    REQUIRE(!model.HoveredCard().IsValid());
    REQUIRE(!model.HoveredClose().IsValid());

    // Even if OnSessionClosed was not called yet, ConsumeClose/ConsumeSelect reject stale generation.
    model.QueueClose(a_gen1);
    model.QueueSelect(a_gen1);
    REQUIRE(!model.ConsumeClose(strip).has_value());
    REQUIRE(!model.ConsumeSelect(strip).has_value());

    // Valid commands targeting live a_gen2 succeed cleanly.
    model.QueueSelect(a_gen2);
    REQUIRE(model.ConsumeSelect(strip) == a_gen2);
    REQUIRE(!model.ConsumeSelect(strip).has_value());

    model.QueueClose(a_gen2);
    REQUIRE(model.ConsumeClose(strip) == a_gen2);

    model.SetHoverState(b_gen1, b_gen1);
    REQUIRE(model.BeginCardDrag(b_gen1, strip));
    model.RevokeActiveInteractions();
    REQUIRE(!model.DraggingCard().IsValid());
    REQUIRE(!model.HoveredCard().IsValid());
    REQUIRE(!model.HoveredClose().IsValid());
}

void TestAccountsWidgetModelPreferencesAndPopoverClamping() {
    MemoryPreferencesStore store;
    AccountsWidgetModel widget(&store);

    widget.SetOrientation(WidgetOrientation::Vertical);
    widget.SetDensity(WidgetDensity::Compact);
    widget.SetShowShortcuts(false);
    widget.SetWidgetVisible(false);
    widget.SetOrderShortcut(0u, ShortcutChord{0x70u, true, false, false});  // Ctrl+F1
    widget.SetOrderShortcut(2u, ShortcutChord{0x72u, false, true, true});   // Alt+Shift+F3
    widget.SetPrevAccountShortcut(ShortcutChord{0x09u, true, false, true});  // Ctrl+Shift+Tab
    widget.SetNextAccountShortcut(ShortcutChord{0x09u, true, false, false}); // Ctrl+Tab
    const int saves_before_drag = store.save_count;

    // Position debounce waits settle_frames before saving.
    widget.ObserveWidgetPosition(240.0f, 180.0f, 3);
    widget.TickPositionPersistence();
    widget.TickPositionPersistence();
    REQUIRE(store.save_count == saves_before_drag);
    widget.TickPositionPersistence();
    REQUIRE(store.save_count == saves_before_drag + 1);

    // Round-trip into a fresh model from the serialized store.
    AccountsWidgetModel reloaded(&store);
    REQUIRE(reloaded.LoadPreferences());
    REQUIRE(!reloaded.IsWidgetVisible());
    REQUIRE(reloaded.Preferences().orientation == WidgetOrientation::Vertical);
    REQUIRE(reloaded.Preferences().density == WidgetDensity::Compact);
    REQUIRE(!reloaded.Preferences().show_shortcuts);
    REQUIRE(reloaded.Preferences().has_saved_position);
    REQUIRE(std::fabs(reloaded.Preferences().left_px - 240.0f) < 0.01f);
    REQUIRE(std::fabs(reloaded.Preferences().top_px - 180.0f) < 0.01f);
    REQUIRE(reloaded.OrderShortcut(0u) == (ShortcutChord{0x70u, true, false, false}));
    REQUIRE(reloaded.OrderShortcut(2u) == (ShortcutChord{0x72u, false, true, true}));
    REQUIRE(reloaded.PrevAccountShortcut() == (ShortcutChord{0x09u, true, false, true}));
    REQUIRE(reloaded.NextAccountShortcut() == (ShortcutChord{0x09u, true, false, false}));

    // Cross-conflict clearing: assigning Prev's shortcut to slot 0 clears Prev.
    reloaded.SetOrderShortcut(0u, ShortcutChord{0x09u, true, false, true});
    REQUIRE(!reloaded.PrevAccountShortcut().IsSet());
    REQUIRE(reloaded.OrderShortcut(0u) == (ShortcutChord{0x09u, true, false, true}));

    // Popover placement clamps cleanly inside viewport on right and bottom edges.
    const UiRect viewport{0.0f, 0.0f, 1280.0f, 720.0f};
    const UiRect parent{0.0f, 0.0f, 1280.0f, 720.0f};
    const UiRect right_edge_widget{1180.0f, 650.0f, 92.0f, 60.0f};
    const auto placed = ComputePopoverPlacement(right_edge_widget, parent, viewport, 220.0f, 180.0f);
    REQUIRE(placed.left_px >= 8.0f && placed.left_px + 220.0f <= 1280.0f - 8.0f + 0.01f);
    REQUIRE(placed.top_px >= 8.0f && placed.top_px + 180.0f <= 720.0f - 8.0f + 0.01f);
    // Placed to the left of the right-edge widget rather than overlapping it.
    REQUIRE(placed.left_px + 220.0f <= right_edge_widget.x);

    // The panel and the mounting parent can have distinct, non-zero world origins.
    const UiRect offset_parent{23.f, 14.f, 800.f, 600.f};
    const UiRect clipped{100.f, 120.f, 98.f, 90.f};
    const UiRect anchor{134.f, 180.f, 22.f, 18.f};
    const auto above = ComputePopoverPlacement(anchor, offset_parent, clipped, 70.f, 40.f, 6.f, 8.f);
    REQUIRE(above.left_px == 97.f);
    REQUIRE(above.top_px == 120.f);
    const auto fallback = ComputePopoverPlacement({720.f, 48.f, 40.f, 20.f}, offset_parent, {},
                                                  200.f, 60.f, 6.f, 8.f);
    REQUIRE(fallback.left_px == 491.f);
    REQUIRE(fallback.top_px == 34.f);
}

void TestShortcutRegistryInputGateAndDoubleClickReset() {
    ShortcutRegistry reg;
    InputGate gate;
    const auto k1 = Key(1u, 1u);
    const auto k2 = Key(2u, 1u);

    // Assign F1 to k1, then reassign F1 to k2 -> k1 binding must be cleared automatically.
    const ShortcutChord f1{0x70u, false, false, false};
    reg.SetBinding(k1, f1);
    REQUIRE(reg.BindingOf(k1) == f1);
    reg.SetBinding(k2, f1);
    REQUIRE(!reg.BindingOf(k1).IsSet());
    REQUIRE(reg.BindingOf(k2) == f1);

    // Single click on k2 pill arms capture (returns false); rapid second click within 450 ms
    // resets the shortcut and disarms capture (returns true).
    REQUIRE(!reg.OnShortcutPillClicked(k2, 1000u));
    REQUIRE(reg.IsCapturing() && reg.CapturingSession() == k2);
    REQUIRE(reg.OnShortcutPillClicked(k2, 1200u));
    REQUIRE(!reg.IsCapturing());
    REQUIRE(!reg.BindingOf(k2).IsSet());

    // Capture a new shortcut Ctrl+F2 for k1.
    REQUIRE(reg.BeginCapture(k1));
    const ShortcutChord ctrl_f2{0x71u, true, false, false};
    const auto assigned = reg.OnKeyDown(ctrl_f2, gate, true, false);
    REQUIRE(assigned.outcome == ShortcutKeyOutcome::CaptureAssigned);
    REQUIRE(assigned.target == k1);
    REQUIRE(reg.BindingOf(k1) == ctrl_f2);
    REQUIRE(!reg.IsCapturing());

    // Text input focus and IME composition on active session must suppress global shortcuts.
    single_window::core::focus::FocusSnapshot focus{};
    focus.active_session = k1;
    focus.interactive_input_allowed = true;
    focus.os_focus = single_window::core::focus::OsFocusState::Focused;
    focus.revision = single_window::core::focus::FocusRevision{1u};
    gate.ApplyFocusSnapshot(focus);
    REQUIRE(gate.BeginTextFocus(42u).outcome == InputDeliveryOutcome::RoutedToActive);
    const auto blocked_text = reg.OnKeyDown(ctrl_f2, gate, false, false);
    REQUIRE(blocked_text.outcome == ShortcutKeyOutcome::BlockedByTextInput);

    const auto comp_rev = gate.BeginImeComposition("ni");
    REQUIRE(comp_rev.has_value());
    const auto blocked_ime = reg.OnKeyDown(ctrl_f2, gate, false, false);
    REQUIRE(blocked_ime.outcome == ShortcutKeyOutcome::BlockedByTextInput);

    gate.RevokeOwnerInput(k1);
    const auto triggered = reg.OnKeyDown(ctrl_f2, gate, false, false);
    REQUIRE(triggered.outcome == ShortcutKeyOutcome::SelectTriggered);
    REQUIRE(triggered.target == k1);

    // Escape closes UI modal when open and not covered by a client modal.
    const auto esc_close = reg.OnKeyDown(ShortcutChord{kKeyEscape}, gate, true, false);
    REQUIRE(esc_close.outcome == ShortcutKeyOutcome::EscapeCloseUi);
    const auto esc_pass = reg.OnKeyDown(ShortcutChord{kKeyEscape}, gate, true, true);
    REQUIRE(esc_pass.outcome == ShortcutKeyOutcome::PassThrough);

    // Closing session revokes capture and removes bindings for that generation.
    REQUIRE(reg.BeginCapture(k1));
    reg.OnSessionClosed(k1);
    REQUIRE(!reg.IsCapturing());
    REQUIRE(!reg.BindingOf(k1).IsSet());

    // Previous / Next pill click capture, cross-conflict clearing, StepPrevious/StepNext, and double-click reset.
    const ShortcutChord prev_key{0xDBu, false, false, false};  // '['
    const ShortcutChord next_key{0xDDu, false, false, false};  // ']'
    REQUIRE(!reg.OnPreviousPillClicked(2000u));
    REQUIRE(reg.IsCapturingPrevious());
    const auto cap_prev = reg.OnKeyDown(prev_key, gate, true, false);
    REQUIRE(cap_prev.outcome == ShortcutKeyOutcome::CaptureAssigned);
    REQUIRE(cap_prev.capture_target == ShortcutCaptureTarget::PreviousAccount);
    REQUIRE(reg.PreviousBinding() == prev_key);
    REQUIRE(!reg.IsCapturing());

    REQUIRE(!reg.OnNextPillClicked(3000u));
    REQUIRE(reg.IsCapturingNext());
    const auto cap_next = reg.OnKeyDown(next_key, gate, true, false);
    REQUIRE(cap_next.outcome == ShortcutKeyOutcome::CaptureAssigned);
    REQUIRE(cap_next.capture_target == ShortcutCaptureTarget::NextAccount);
    REQUIRE(reg.NextBinding() == next_key);

    // Assigning next_key to k2 clears NextBinding (cross-conflict).
    reg.SetBinding(k2, next_key);
    REQUIRE(!reg.NextBinding().IsSet());
    REQUIRE(reg.BindingOf(k2) == next_key);
    // Re-assigning next_key back to Next clears k2.
    reg.SetNextBinding(next_key);
    REQUIRE(!reg.BindingOf(k2).IsSet());
    REQUIRE(reg.NextBinding() == next_key);

    // Triggering StepPrevious / StepNext works when no text input is active, and is blocked during text focus.
    REQUIRE(reg.OnKeyDown(prev_key, gate, false, false).outcome == ShortcutKeyOutcome::StepPrevious);
    REQUIRE(reg.OnKeyDown(next_key, gate, false, false).outcome == ShortcutKeyOutcome::StepNext);
    gate.ApplyFocusSnapshot(focus);
    REQUIRE(gate.BeginTextFocus(77u).outcome == InputDeliveryOutcome::RoutedToActive);
    REQUIRE(reg.OnKeyDown(prev_key, gate, false, false).outcome == ShortcutKeyOutcome::BlockedByTextInput);
    REQUIRE(reg.OnKeyDown(next_key, gate, false, false).outcome == ShortcutKeyOutcome::BlockedByTextInput);
    gate.RevokeOwnerInput(k1);

    // Rapid double-click on Previous pill resets and disarms capture.
    REQUIRE(!reg.OnPreviousPillClicked(4000u));
    REQUIRE(reg.IsCapturingPrevious());
    REQUIRE(reg.OnPreviousPillClicked(4150u));
    REQUIRE(!reg.IsCapturing());
    REQUIRE(!reg.PreviousBinding().IsSet());

    // Completing a capture ends the click sequence, even if the next click is fast.
    REQUIRE(!reg.OnShortcutPillClicked(k2, 5000u));
    REQUIRE(reg.OnKeyDown(f1, gate, true, false).outcome == ShortcutKeyOutcome::CaptureAssigned);
    REQUIRE(!reg.OnShortcutPillClicked(k2, 5100u));
    REQUIRE(reg.BindingOf(k2) == f1);
    reg.CancelCapture();
    REQUIRE(!reg.OnShortcutPillClicked(k2, 5150u));
    REQUIRE(!reg.OnNextPillClicked(5200u));
    REQUIRE(reg.OnNextPillClicked(5250u));
    REQUIRE(!reg.NextBinding().IsSet());
    REQUIRE(reg.BindingOf(k2) == f1);
}

void TestSessionSlotPolicyRules() {
    SessionRegistry registry(HostIncarnation{1u});
    const auto opened = registry.BeginOpen(OwnerTag{1u});
    REQUIRE(opened.Succeeded());
    REQUIRE(registry.Publish(opened.key) == TransitionStatus::Applied);

    REQUIRE(IsSlotPhaseTransitioning(AccountSlotPhase::Linking));
    REQUIRE(IsSlotPhaseTransitioning(AccountSlotPhase::Disconnecting));
    REQUIRE(!IsSlotPhaseTransitioning(AccountSlotPhase::SessionObserved));
    REQUIRE(IsSlotPhaseInteractive(AccountSlotPhase::Running));
    REQUIRE(IsSlotPhaseInteractive(AccountSlotPhase::SessionObserved));
    REQUIRE(!IsSlotPhaseInteractive(AccountSlotPhase::Booting));

    REQUIRE(IsSlotSwitchable(AccountSlotPhase::Running, false, opened.key, registry));
    REQUIRE(!IsSlotSwitchable(AccountSlotPhase::Running, true, opened.key, registry));
    REQUIRE(!IsSlotSwitchable(AccountSlotPhase::Booting, false, opened.key, registry));

    std::uint64_t started_ns = 0u;
    const auto d0 = EvaluateDisconnectWait(
        AccountSlotPhase::Disconnecting, false, 1'000'000'000ull, started_ns, 10u, 10u);
    REQUIRE(!d0.should_retry && !d0.should_quarantine && started_ns == 1'000'000'000ull);

    const auto d1 = EvaluateDisconnectWait(
        AccountSlotPhase::Disconnecting, false, 2'000'000'000ull, started_ns, 20u, 10u);
    REQUIRE(d1.should_retry && !d1.should_quarantine);

    const auto d2 = EvaluateDisconnectWait(
        AccountSlotPhase::Disconnecting, true, 6'000'000'000ull, started_ns, 30u, 10u);
    REQUIRE(!d2.should_retry && d2.should_quarantine);

    IdleExitGraceTracker idle;
    REQUIRE(!idle.Update(1'000'000'000ull, true, true, false, false, false, true));
    REQUIRE(idle.IsArmed());
    REQUIRE(!idle.Update(1'249'999'999ull, true, true, false, false, false, true));
    REQUIRE(idle.Update(1'250'000'000ull, true, true, false, false, false, true));
    // Any queued launch resets the grace window.
    REQUIRE(!idle.Update(1'300'000'000ull, true, true, false, true, false, true));
    REQUIRE(!idle.IsArmed());
}

}  // namespace

int main() {
    TestStartupLoadingPresenter();
    TestTabStripOrderingWheelAndRetirement();
    TestTabStripStableStorageAndGenerationReplacement();
    TestAccountManagerGenerationSafeCommands();
    TestAccountsWidgetModelPreferencesAndPopoverClamping();
    TestShortcutRegistryInputGateAndDoubleClickReset();
    TestSessionSlotPolicyRules();
    std::cout << "PASS: presentation_accounts_ui (6 suites).\n";
    return 0;
}
