#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <vector>

#include "Runtime/Adapters/Worlds/Dofus/SequenceReader.h"
#include "Runtime/Adapters/Worlds/Dofus/WorldReader.h"
#include "Runtime/Core/Combat/SequenceProgress.h"
#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"
#include "Runtime/Core/Worlds/WorldState.h"

namespace {

using namespace single_window::adapters::worlds::dofus;
using namespace single_window::core::combat;
using namespace single_window::core::events;
using namespace single_window::core::sessions;
using namespace single_window::core::worlds;

#define REQUIRE(cond)                                                                             \
    do {                                                                                          \
        if (!(cond)) {                                                                            \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n";          \
            std::exit(1);                                                                         \
        }                                                                                         \
    } while (0)

SessionKey OpenReady(SessionRegistry& registry, std::uint64_t owner_id) {
    const OpenResult res = registry.BeginOpen(OwnerTag{owner_id});
    REQUIRE(res.Succeeded());
    REQUIRE(registry.Publish(res.key) == TransitionStatus::Applied);
    return res.key;
}

// Session existence, world availability, and render right are strictly orthogonal;
//    same map with different rights & distinct maps keep zero cross-session leakage.
void TestOrthogonalRenderRightSameMapAndDistinctMaps() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    WorldRegistry worlds(registry);
    WorldReader reader(registry, worlds, &mailbox);

    const SessionKey a = OpenReady(registry, 1);
    const SessionKey b = OpenReady(registry, 2);

    REQUIRE(reader.RegisterWorldSource(WorldSourceId{1}, a) == WorldAdapterStatus::Accepted);
    REQUIRE(reader.RegisterWorldSource(WorldSourceId{2}, b) == WorldAdapterStatus::Accepted);
    // Duplicate source binding rejected.
    REQUIRE(reader.RegisterWorldSource(WorldSourceId{1}, b) == WorldAdapterStatus::RejectedDuplicateSource);

    // Grant render right ONLY to A; B has RenderRight::Revoked (no texture/window).
    REQUIRE(worlds.GrantRenderRight(a) == WorldMutationStatus::Applied);
    REQUIRE(worlds.RenderRightOf(a) == RenderRight::Granted);
    REQUIRE(worlds.RenderRightOf(b) == RenderRight::Revoked);

    // Put BOTH A and B on the SAME map (map_id = 42) with different entity control rights.
    std::uint64_t rev_a = 0;
    std::uint64_t rev_b = 0;
    REQUIRE(reader.OnMapLoadStarted(WorldSourceId{1}, 42, &rev_a) == WorldAdapterStatus::Accepted);
    REQUIRE(reader.OnMapLoadStarted(WorldSourceId{2}, 42, &rev_b) == WorldAdapterStatus::Accepted);
    REQUIRE(reader.OnMapActivated(WorldSourceId{1}, 42, rev_a) == WorldAdapterStatus::Accepted);
    REQUIRE(reader.OnMapActivated(WorldSourceId{2}, 42, rev_b) == WorldAdapterStatus::Accepted);

    // A controls entity 100, observes entity 200 non-controllable; B controls entity 200 only.
    REQUIRE(reader.OnEntityObserved(WorldSourceId{1}, rev_a, EntityStamp{100, 1}, 12, true) ==
            WorldAdapterStatus::Accepted);
    REQUIRE(reader.OnEntityObserved(WorldSourceId{1}, rev_a, EntityStamp{200, 1}, 30, false) ==
            WorldAdapterStatus::Accepted);
    REQUIRE(reader.OnEntityObserved(WorldSourceId{2}, rev_b, EntityStamp{200, 1}, 30, true) ==
            WorldAdapterStatus::Accepted);

    const auto snap_a = worlds.SnapshotOf(a);
    const auto snap_b = worlds.SnapshotOf(b);
    REQUIRE(snap_a.has_value() && snap_b.has_value());
    REQUIRE(snap_a->entities.size() == 2 && snap_b->entities.size() == 1);
    REQUIRE(snap_a->entities[1].stamp.entity_id == 200 && !snap_a->entities[1].controllable_by_owner);
    REQUIRE(snap_b->entities[0].stamp.entity_id == 200 && snap_b->entities[0].controllable_by_owner);

    // Repeated visual observations on a shared map update only their original generation.
    for (int pass = 0; pass < 20; ++pass) {
        REQUIRE(reader.OnEntityObserved(WorldSourceId{2}, rev_b, EntityStamp{200, 1}, 41, true) ==
                WorldAdapterStatus::Accepted);
    }
    const auto updated_b = worlds.SnapshotOf(b);
    REQUIRE(updated_b && updated_b->entities.size() == 1);
    REQUIRE(updated_b->entities.front().owner == b && updated_b->entities.front().cell_id == 41);
    REQUIRE(worlds.SnapshotOf(a)->entities[1].owner == a && worlds.SnapshotOf(a)->entities[1].cell_id == 30);
    REQUIRE(worlds.UpsertEntity(a, rev_a, updated_b->entities.front()) == WorldMutationStatus::RejectedInvalidArgument);
    REQUIRE(worlds.SnapshotOf(a)->entities.size() == 2);

    // Revoking A's render target NEVER stops or closes either world.
    REQUIRE(worlds.RevokeRenderRight(a) == WorldMutationStatus::Applied);
    REQUIRE(!worlds.RenderedSession().has_value());
    REQUIRE(worlds.AvailabilityOf(a) == WorldAvailability::Active);
    REQUIRE(worlds.AvailabilityOf(b) == WorldAvailability::Active);

    // Move B to a distinct map (map_id = 99): A remains on map 42 untouched.
    std::uint64_t rev_b2 = 0;
    REQUIRE(reader.OnMapLoadStarted(WorldSourceId{2}, 99, &rev_b2) == WorldAdapterStatus::Accepted);
    REQUIRE(rev_b2 == rev_b + 1);
    REQUIRE(reader.OnMapActivated(WorldSourceId{2}, 99, rev_b2) == WorldAdapterStatus::Accepted);
    REQUIRE(worlds.MapOf(a)->map_id == 42);
    REQUIRE(worlds.MapOf(b)->map_id == 99);
    REQUIRE(worlds.SnapshotOf(a)->entities.size() == 2);
    REQUIRE(worlds.SnapshotOf(b)->entities.empty());
}

// SW-05 / SW-12 / T07: Maintain A visible (RenderRight::Granted) while B progresses
//    offscreen (RenderRight::Revoked) through a completed movement AND a full causal
//    combat sequence (action -> projectile -> animation marker -> 2D/3D contact ->
//    dependent mutation -> end effect -> turn end) BEFORE returning focus to B.
void TestOffscreenMovementAndCombatCausalProgressionBeforeReturn() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    WorldRegistry worlds(registry);
    CombatSequenceTracker combat(registry, &worlds);
    WorldReader world_reader(registry, worlds, &mailbox);
    SequenceReader seq_reader(registry, combat);

    const SessionKey a = OpenReady(registry, 1);
    const SessionKey b = OpenReady(registry, 2);

    REQUIRE(world_reader.RegisterWorldSource(WorldSourceId{1}, a) == WorldAdapterStatus::Accepted);
    REQUIRE(world_reader.RegisterWorldSource(WorldSourceId{2}, b) == WorldAdapterStatus::Accepted);
    REQUIRE(seq_reader.RegisterSequencer(SequencerSourceId{1}, a));
    REQUIRE(seq_reader.RegisterSequencer(SequencerSourceId{2}, b));

    // A stays visible the entire time; B has NO render right / NO texture.
    REQUIRE(worlds.GrantRenderRight(a) == WorldMutationStatus::Applied);

    std::uint64_t rev_a = 0;
    std::uint64_t rev_b = 0;
    REQUIRE(world_reader.OnMapLoadStarted(WorldSourceId{1}, 10, &rev_a) == WorldAdapterStatus::Accepted);
    REQUIRE(world_reader.OnMapActivated(WorldSourceId{1}, 10, rev_a) == WorldAdapterStatus::Accepted);
    REQUIRE(world_reader.OnMapLoadStarted(WorldSourceId{2}, 20, &rev_b) == WorldAdapterStatus::Accepted);
    REQUIRE(world_reader.OnMapActivated(WorldSourceId{2}, 20, rev_b) == WorldAdapterStatus::Accepted);

    REQUIRE(world_reader.OnEntityObserved(WorldSourceId{1}, rev_a, EntityStamp{1, 1}, 5, true) ==
            WorldAdapterStatus::Accepted);
    REQUIRE(world_reader.OnEntityObserved(WorldSourceId{2}, rev_b, EntityStamp{2, 1}, 10, true) ==
            WorldAdapterStatus::Accepted);

    // Start movement on B offscreen (cell 10 -> cell 25 over 100 ms).
    REQUIRE(world_reader.OnMovementStarted(WorldSourceId{2}, rev_b, EntityStamp{2, 1}, 25, 100000000ULL) ==
            WorldAdapterStatus::Accepted);
    const WorldStepReport step1 = world_reader.StepBoundWorld(WorldSourceId{2}, 50000000ULL);
    REQUIRE(step1.executed && step1.render_right_during_step == RenderRight::Revoked);
    REQUIRE(step1.movements_completed == 0);
    const WorldStepReport step2 = world_reader.StepBoundWorld(WorldSourceId{2}, 50000000ULL);
    REQUIRE(step2.executed && step2.render_right_during_step == RenderRight::Revoked);
    REQUIRE(step2.movements_completed == 1);

    // Observe completed movement on B BEFORE any return to focus, while A stays untouched!
    REQUIRE(worlds.MovementTimeline().size() == 1);
    REQUIRE(worlds.MovementTimeline()[0].owner == b);
    REQUIRE(worlds.MovementTimeline()[0].render_right == RenderRight::Revoked);
    REQUIRE(worlds.MovementTimeline()[0].arrived_cell == 25);
    REQUIRE(worlds.SnapshotOf(a)->entities[0].cell_id == 5);

    // Start causal combat sequence on B offscreen:
    // Action (1) -> Projectile (2) -> AnimationMarker (3) -> Contact2D (4) -> Contact3D (5)
    // -> DependentMutation (6) -> EndEffect (7) -> TurnEnd (8).
    const auto cbt_b = seq_reader.OnCombatStarted(SequencerSourceId{2});
    REQUIRE(cbt_b.has_value());
    const std::vector<MilestoneSpec> chain = {
        {1, MilestoneKind::ActionTriggered, 0, false, 1000},
        {2, MilestoneKind::ProjectileTravel, 1, false, 2000},
        {3, MilestoneKind::AnimationMarker, 2, false, 3000},
        {4, MilestoneKind::PhysicsContact2D, 3, false, 4000},
        {5, MilestoneKind::PhysicsContact3D, 4, false, 5000},
        {6, MilestoneKind::DependentMutation, 5, false, 6000},
        {7, MilestoneKind::EndEffect, 6, false, 7000},
        {8, MilestoneKind::TurnEnd, 7, false, 8000},
    };
    const auto seq_b = seq_reader.OnSequenceStarted(SequencerSourceId{2}, *cbt_b, chain);
    REQUIRE(seq_b.has_value());

    // Out-of-order attempt (DependentMutation before prerequisite) MUST be rejected.
    REQUIRE(seq_reader.OnMilestoneReached(SequencerSourceId{2}, *seq_b, *cbt_b, 6, 1500) ==
            MilestoneAdvanceStatus::RejectedMissingPrerequisite);

    // Cross-session attempt (A's sequencer trying to advance B's sequence) MUST be rejected!
    REQUIRE(seq_reader.OnMilestoneReached(SequencerSourceId{1}, *seq_b, *cbt_b, 1, 500) ==
            MilestoneAdvanceStatus::RejectedInvalidSession);

    // Advance all 8 milestones in causal order while B stays offscreen (RenderRight::Revoked).
    for (std::uint32_t m = 1; m <= 7; ++m) {
        REQUIRE(seq_reader.OnMilestoneReached(SequencerSourceId{2}, *seq_b, *cbt_b, m, m * 500ULL) ==
                MilestoneAdvanceStatus::Completed);
    }
    REQUIRE(seq_reader.OnMilestoneReached(SequencerSourceId{2}, *seq_b, *cbt_b, 8, 4500ULL) ==
            MilestoneAdvanceStatus::SequenceCompleted);

    // Duplicate end on completed sequence MUST be rejected (zero double completion).
    REQUIRE(seq_reader.OnMilestoneReached(SequencerSourceId{2}, *seq_b, *cbt_b, 8, 4600ULL) ==
            MilestoneAdvanceStatus::RejectedDuplicateCompletion);

    // Causal proof BEFORE returning focus to B:
    REQUIRE(worlds.RenderRightOf(a) == RenderRight::Granted);
    REQUIRE(worlds.RenderRightOf(b) == RenderRight::Revoked);
    REQUIRE(combat.CompletedEntirelyOffscreen(*seq_b));
    const auto seq_snap = combat.InspectSequence(*seq_b);
    REQUIRE(seq_snap.has_value() && seq_snap->state == SequenceState::Completed);
    REQUIRE(seq_snap->completed_milestones == 8 && seq_snap->missed_deadlines == 0);

    // Now return focus/render right to B -> B already displays its arrived state (cell 25).
    REQUIRE(worlds.GrantRenderRight(b) == WorldMutationStatus::Applied);
    REQUIRE(worlds.RenderRightOf(a) == RenderRight::Revoked);
    REQUIRE(worlds.RenderRightOf(b) == RenderRight::Granted);
    const auto b_after_return = worlds.SnapshotOf(b);
    REQUIRE(b_after_return->entities[0].cell_id == 25);
    REQUIRE(b_after_return->entities[0].movement == MovementState::Arrived);
}

// Render-blocked milestone is explicitly flagged (never faked offscreen).
void TestRenderBlockedMilestoneDetectedExplicitly() {
    SessionRegistry registry(HostIncarnation{1});
    WorldRegistry worlds(registry);
    CombatSequenceTracker combat(registry, &worlds);

    const SessionKey a = OpenReady(registry, 1);
    const SessionKey b = OpenReady(registry, 2);
    REQUIRE(worlds.GrantRenderRight(a) == WorldMutationStatus::Applied);

    const auto cbt_b = combat.BeginCombat(b);
    REQUIRE(cbt_b.has_value());
    const auto seq = combat.StartSequence(
        b, *cbt_b, {{1, MilestoneKind::AnimationMarker, 0, /*requires_render_frame=*/true, 0}});
    REQUIRE(seq.has_value());

    REQUIRE(combat.CompleteMilestone(*seq, *cbt_b, 1, 100) ==
            MilestoneAdvanceStatus::BlockedOnRenderFrame);
    const auto snap = combat.InspectSequence(*seq);
    REQUIRE(snap.has_value() && snap->state == SequenceState::BlockedOnRender);
    REQUIRE(!combat.CompletedEntirelyOffscreen(*seq));
}

// T07 / SW-12: Separate 2D and 3D physics clocks catch up cleanly beyond 8 steps
//    after a long pause without discarding surplus simulation time.
void TestSeparatePhysics2DAnd3DCatchUpBeyondEightSteps() {
    SessionRegistry registry(HostIncarnation{1});
    PhysicsStepConfig cfg{};
    cfg.fixed_step_2d_ns = 10000000ULL;  // 10 ms
    cfg.fixed_step_3d_ns = 20000000ULL;  // 20 ms
    cfg.max_steps_per_tick = 8;
    WorldRegistry worlds(registry, cfg);

    const SessionKey b = OpenReady(registry, 1);
    REQUIRE(worlds.BeginMapLoad(b, 77) == WorldMutationStatus::Applied);
    REQUIRE(worlds.ActivateMap(b, 77, 1) == WorldMutationStatus::Applied);

    // Long pause of 250 ms -> 25 steps of 2D, 12.5 steps of 3D.
    const auto t1 = worlds.StepSessionWorld(b, 250000000ULL);
    REQUIRE(t1.physics_2d_steps == 8 && t1.remaining_2d_accumulator_ns == 170000000ULL);
    REQUIRE(t1.physics_3d_steps == 8 && t1.remaining_3d_accumulator_ns == 90000000ULL);

    const auto t2 = worlds.StepSessionWorld(b, 0);
    REQUIRE(t2.physics_2d_steps == 8 && t2.remaining_2d_accumulator_ns == 90000000ULL);
    REQUIRE(t2.physics_3d_steps == 4 && t2.remaining_3d_accumulator_ns == 10000000ULL);

    const auto t3 = worlds.StepSessionWorld(b, 0);
    REQUIRE(t3.physics_2d_steps == 8 && t3.remaining_2d_accumulator_ns == 10000000ULL);
    REQUIRE(t3.physics_3d_steps == 0 && t3.remaining_3d_accumulator_ns == 10000000ULL);

    const auto t4 = worlds.StepSessionWorld(b, 0);
    REQUIRE(t4.physics_2d_steps == 1 && t4.remaining_2d_accumulator_ns == 0ULL);
    REQUIRE(t4.physics_3d_steps == 0 && t4.remaining_3d_accumulator_ns == 10000000ULL);

    const auto snap = worlds.SnapshotOf(b);
    REQUIRE(snap->physics_2d_steps_executed == 25);
    REQUIRE(snap->physics_3d_steps_executed == 12);
}

// Map change mid-load, return to same map_id with renewed revision, interrupted turn/animation.
void TestMapChangeMidLoadAndInterruptedCombat() {
    SessionRegistry registry(HostIncarnation{1});
    WorldRegistry worlds(registry);
    CombatSequenceTracker combat(registry, &worlds);
    WorldReader w_reader(registry, worlds);
    SequenceReader s_reader(registry, combat);

    const SessionKey a = OpenReady(registry, 1);
    const SessionKey b = OpenReady(registry, 2);
    REQUIRE(w_reader.RegisterWorldSource(WorldSourceId{1}, a) == WorldAdapterStatus::Accepted);
    REQUIRE(w_reader.RegisterWorldSource(WorldSourceId{2}, b) == WorldAdapterStatus::Accepted);
    REQUIRE(s_reader.RegisterSequencer(SequencerSourceId{1}, a));
    REQUIRE(s_reader.RegisterSequencer(SequencerSourceId{2}, b));

    // B starts loading map 10 (rev 1), then switches mid-load to map 20 (rev 2).
    std::uint64_t r1 = 0;
    std::uint64_t r2 = 0;
    REQUIRE(w_reader.OnMapLoadStarted(WorldSourceId{2}, 10, &r1) == WorldAdapterStatus::Accepted);
    REQUIRE(w_reader.OnMapLoadStarted(WorldSourceId{2}, 20, &r2) == WorldAdapterStatus::Accepted);
    REQUIRE(r2 == r1 + 1);
    // Late activation of map 10 (rev 1) MUST be rejected!
    REQUIRE(w_reader.OnMapActivated(WorldSourceId{2}, 10, r1) ==
            WorldAdapterStatus::RejectedByWorldRegistry);
    REQUIRE(w_reader.OnMapActivated(WorldSourceId{2}, 20, r2) == WorldAdapterStatus::Accepted);

    // Returning to map 10 gets rev 3 != rev 1.
    std::uint64_t r3 = 0;
    REQUIRE(w_reader.OnMapLoadStarted(WorldSourceId{2}, 10, &r3) == WorldAdapterStatus::Accepted);
    REQUIRE(r3 == 3 && w_reader.OnMapActivated(WorldSourceId{2}, 10, r3) == WorldAdapterStatus::Accepted);
    REQUIRE(w_reader.OnEntityObserved(WorldSourceId{2}, r1, EntityStamp{5, 1}, 1, true) ==
            WorldAdapterStatus::RejectedByWorldRegistry);

    // Interrupted turn / animation on B leaves A's active combat sequence unaffected.
    const auto cbt_a = s_reader.OnCombatStarted(SequencerSourceId{1});
    const auto cbt_b = s_reader.OnCombatStarted(SequencerSourceId{2});
    const auto seq_a = s_reader.OnSequenceStarted(
        SequencerSourceId{1}, *cbt_a, {{1, MilestoneKind::TurnStart, 0, false, 0}});
    const auto seq_b = s_reader.OnSequenceStarted(
        SequencerSourceId{2},
        *cbt_b,
        {{1, MilestoneKind::ActionTriggered, 0, false, 0},
         {2, MilestoneKind::AnimationMarker, 1, false, 0}});
    REQUIRE(s_reader.OnMilestoneReached(SequencerSourceId{2}, *seq_b, *cbt_b, 1, 100) ==
            MilestoneAdvanceStatus::Completed);
    REQUIRE(s_reader.OnSequenceInterrupted(SequencerSourceId{2}, *seq_b));
    // Late animation marker after interruption MUST be rejected.
    REQUIRE(s_reader.OnMilestoneReached(SequencerSourceId{2}, *seq_b, *cbt_b, 2, 200) ==
            MilestoneAdvanceStatus::RejectedCancelled);
    // A's combat sequence still finishes cleanly!
    REQUIRE(s_reader.OnMilestoneReached(SequencerSourceId{1}, *seq_a, *cbt_a, 1, 210) ==
            MilestoneAdvanceStatus::SequenceCompleted);
}

// Closing the FIRST account (holding render right) never stops B; stale old-world returns
//    are rejected; reopening A gets a clean renewed generation; divergent preferences & save failure.
void TestCloseFirstAccountLateReturnsAndDivergentPreferences() {
    SessionRegistry registry(HostIncarnation{1});
    WorldRegistry worlds(registry);
    CombatSequenceTracker combat(registry, &worlds);
    WorldReader w_reader(registry, worlds);
    SequenceReader s_reader(registry, combat);

    w_reader.PopulateBaselineDependencyInventory();
    REQUIRE(!worlds.ServiceDependencies().empty());
    bool saw_unexplained_preserved = false;
    bool saw_skippable_decorative = false;
    for (const auto& dep : worlds.ServiceDependencies()) {
        if (dep.disposition == DependencyDisposition::UnexplainedMustPreserve) {
            REQUIRE(dep.MustRunOffscreen());
            saw_unexplained_preserved = true;
        }
        if (dep.disposition == DependencyDisposition::VerifiedDecorativeSkippable) {
            REQUIRE(!dep.MustRunOffscreen());
            saw_skippable_decorative = true;
        }
    }
    REQUIRE(saw_unexplained_preserved && saw_skippable_decorative);

    const SessionKey a = OpenReady(registry, 1);
    const SessionKey b = OpenReady(registry, 2);
    REQUIRE(worlds.GrantRenderRight(a) == WorldMutationStatus::Applied);
    REQUIRE(w_reader.RegisterWorldSource(WorldSourceId{10}, a) == WorldAdapterStatus::Accepted);
    REQUIRE(w_reader.RegisterWorldSource(WorldSourceId{20}, b) == WorldAdapterStatus::Accepted);
    REQUIRE(s_reader.RegisterSequencer(SequencerSourceId{10}, a));
    REQUIRE(s_reader.RegisterSequencer(SequencerSourceId{20}, b));

    // Divergent preferences and isolated save failure on A.
    REQUIRE(worlds.UpdatePreferences(a, 1, 3, true) == WorldMutationStatus::Applied);
    REQUIRE(worlds.UpdatePreferences(b, 0, 1, false) == WorldMutationStatus::Applied);
    REQUIRE(!worlds.SavePreferences(a, [](SessionKey, const SessionPreferences&) { return false; }));
    REQUIRE(worlds.SavePreferences(b, [](SessionKey, const SessionPreferences&) { return true; }));
    REQUIRE(worlds.PreferencesOf(a)->last_save_failed && worlds.PreferencesOf(a)->failed_save_count == 1);
    REQUIRE(!worlds.PreferencesOf(b)->last_save_failed && worlds.PreferencesOf(b)->tactical_mode == 0);
    REQUIRE(worlds.PreferencesOf(b)->quality_tier == 1 && !worlds.PreferencesOf(b)->creature_mode);

    std::uint64_t rev_a = 0;
    std::uint64_t rev_b = 0;
    REQUIRE(w_reader.OnMapLoadStarted(WorldSourceId{10}, 50, &rev_a) == WorldAdapterStatus::Accepted);
    REQUIRE(w_reader.OnMapActivated(WorldSourceId{10}, 50, rev_a) == WorldAdapterStatus::Accepted);
    REQUIRE(w_reader.OnMapLoadStarted(WorldSourceId{20}, 60, &rev_b) == WorldAdapterStatus::Accepted);
    REQUIRE(w_reader.OnMapActivated(WorldSourceId{20}, 60, rev_b) == WorldAdapterStatus::Accepted);
    const auto cbt_a = s_reader.OnCombatStarted(SequencerSourceId{10});
    const auto seq_a = s_reader.OnSequenceStarted(
        SequencerSourceId{10}, *cbt_a, {{1, MilestoneKind::TurnEnd, 0, false, 0}});
    const auto cbt_b = s_reader.OnCombatStarted(SequencerSourceId{20});
    const auto seq_b = s_reader.OnSequenceStarted(
        SequencerSourceId{20}, *cbt_b, {{1, MilestoneKind::TurnEnd, 0, false, 0}});

    // Close FIRST account A -> B remains alive and unaffected, render right cleanly cleared!
    REQUIRE(registry.Close(a) == CloseStatus::ClosedPhysically);
    REQUIRE(!worlds.RenderedSession().has_value());
    REQUIRE(worlds.AvailabilityOf(b) == WorldAvailability::Active);
    REQUIRE(registry.IsReady(b));

    // Late returns from A's closed world & sequencer MUST be rejected cleanly!
    REQUIRE(w_reader.OnEntityObserved(WorldSourceId{10}, rev_a, EntityStamp{9, 1}, 1, true) ==
            WorldAdapterStatus::RejectedUnknownSource);
    REQUIRE(s_reader.OnMilestoneReached(SequencerSourceId{10}, *seq_a, *cbt_a, 1, 500) ==
            MilestoneAdvanceStatus::RejectedInvalidSession);
    REQUIRE(worlds.UpsertEntity(a, rev_a, WorldEntity{EntityStamp{9, 1}, a, 1, 1, MovementState::Idle, 0, 0, true}) ==
            WorldMutationStatus::RejectedInvalidSession);

    // B continues progressing normally without A!
    REQUIRE(s_reader.OnMilestoneReached(SequencerSourceId{20}, *seq_b, *cbt_b, 1, 600) ==
            MilestoneAdvanceStatus::SequenceCompleted);
    REQUIRE(combat.CompletedEntirelyOffscreen(*seq_b));

    // Reopen A with renewed generation -> clean independent state.
    const SessionKey a2 = OpenReady(registry, 1);
    REQUIRE(a2.generation.value > a.generation.value);
    REQUIRE(w_reader.RegisterWorldSource(WorldSourceId{11}, a2) == WorldAdapterStatus::Accepted);
    std::uint64_t rev_a2 = 0;
    REQUIRE(w_reader.OnMapLoadStarted(WorldSourceId{11}, 70, &rev_a2) == WorldAdapterStatus::Accepted);
    REQUIRE(w_reader.OnMapActivated(WorldSourceId{11}, 70, rev_a2) == WorldAdapterStatus::Accepted);
    REQUIRE(worlds.MapOf(a2)->map_id == 70);
    REQUIRE(worlds.MapOf(b)->map_id == 60);

    registry.BeginHostShutdown();
    REQUIRE(worlds.ActiveWorldCount() == 0);
    REQUIRE(combat.ActiveSequenceCount() == 0);
    REQUIRE(registry.CanCompleteHostShutdown());
}

// Regression (SW-05 review): Cyclic milestone dependencies (A->B->A and 3-node cycles)
//    MUST be rejected at StartSequence so unprogressable sequences can never be registered.
void TestCyclicMilestoneDependenciesRejected() {
    SessionRegistry registry(HostIncarnation{1});
    WorldRegistry worlds(registry);
    CombatSequenceTracker combat(registry, &worlds);

    const SessionKey s = OpenReady(registry, 1);
    const auto cbt = combat.BeginCombat(s);
    REQUIRE(cbt.has_value());

    // 2-node cycle: 1 waits on 2, 2 waits on 1.
    const auto cyc2 = combat.StartSequence(
        s,
        *cbt,
        {
            {1, MilestoneKind::ActionTriggered, 2, false, 0},
            {2, MilestoneKind::DependentMutation, 1, false, 0},
        });
    REQUIRE(!cyc2.has_value());

    // 3-node cycle: 10 -> 20 -> 30 -> 10 with a valid root 1 attached.
    const auto cyc3 = combat.StartSequence(
        s,
        *cbt,
        {
            {1, MilestoneKind::TurnStart, 0, false, 0},
            {10, MilestoneKind::ActionTriggered, 30, false, 0},
            {20, MilestoneKind::AnimationMarker, 10, false, 0},
            {30, MilestoneKind::DependentMutation, 20, false, 0},
        });
    REQUIRE(!cyc3.has_value());
    REQUIRE(combat.ActiveSequenceCount() == 0);
}

// Regression (SW-05 review): Without WorldRegistry, render right is UNKNOWN and MUST
//    NOT certify offscreen progression (no false positive proof).
void TestUnknownRenderRightWithoutWorldRegistryDoesNotProveOffscreen() {
    SessionRegistry registry(HostIncarnation{1});
    CombatSequenceTracker combat(registry, nullptr);

    const SessionKey s = OpenReady(registry, 1);
    const auto cbt = combat.BeginCombat(s);
    REQUIRE(cbt.has_value());

    const auto seq = combat.StartSequence(
        s, *cbt, {{1, MilestoneKind::ActionTriggered, 0, false, 0}});
    REQUIRE(seq.has_value());
    REQUIRE(combat.CompleteMilestone(*seq, *cbt, 1, 100) ==
            MilestoneAdvanceStatus::SequenceCompleted);

    // Without WorldRegistry, render right was unknown -> CANNOT certify offscreen completion!
    REQUIRE(!combat.CompletedEntirelyOffscreen(*seq));
    const auto snap = combat.InspectSequence(*seq);
    REQUIRE(snap.has_value() && snap->state == SequenceState::Completed);
    REQUIRE(!snap->all_completed_offscreen);
    REQUIRE(!combat.Timeline().empty() && !combat.Timeline().back().render_right.has_value());
}

// Regression (SW-05 review): 10,000 completed combat sequences followed by combat end
//    and physical session close must stay strictly bounded in RAM with zero retained
//    sequences for the closed session and bounded diagnostic timeline.
void TestBoundedSequenceAndTimelineRetentionAfterTenThousandSequences() {
    SessionRegistry registry(HostIncarnation{1});
    WorldRegistry worlds(registry);
    CombatSequenceTracker combat(registry, &worlds);

    const SessionKey s = OpenReady(registry, 1);
    const auto cbt = combat.BeginCombat(s);
    REQUIRE(cbt.has_value());

    std::vector<SequenceId> ids;
    ids.reserve(10000);
    for (std::uint64_t i = 0; i < 10000; ++i) {
        const auto seq = combat.StartSequence(
            s, *cbt, {{1, MilestoneKind::ActionTriggered, 0, false, 0}});
        REQUIRE(seq.has_value());
        REQUIRE(combat.CompleteMilestone(*seq, *cbt, 1, 1000 + i) ==
                MilestoneAdvanceStatus::SequenceCompleted);
        ids.push_back(*seq);
    }

    // Even before closing the session, diagnostic timeline retention must stay bounded.
    REQUIRE(combat.Timeline().size() <= 256);

    REQUIRE(combat.EndCombat(s, *cbt));
    REQUIRE(registry.Close(s) == CloseStatus::ClosedPhysically);

    // After physical close, closed session's sequences must NOT remain retained indefinitely.
    std::size_t still_inspectable = 0;
    for (const SequenceId id : ids) {
        if (combat.InspectSequence(id).has_value()) {
            ++still_inspectable;
        }
    }
    REQUIRE(still_inspectable == 0);
    REQUIRE(combat.ArchivedSequenceCount() == 0);
    REQUIRE(combat.Timeline().size() <= 256);
    REQUIRE(combat.ActiveSequenceCount() == 0);
}

// Regression (P1.3 & P1.4): Reusing bare source IDs after close MUST be rejected,
//     and map transitions MUST invalidate entity incarnations in SessionMailbox so
//     entity-only RevisionGuards cannot slip through after a map change.
void TestBareSourceReuseRejectedAndMapChangeInvalidatesMailboxEntities() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    WorldRegistry worlds(registry);
    CombatSequenceTracker combat(registry, &worlds);
    WorldReader w_reader(registry, worlds, &mailbox);
    SequenceReader s_reader(registry, combat);

    const SessionKey a1 = OpenReady(registry, 1);
    REQUIRE(w_reader.RegisterWorldSource(WorldSourceId{12}, a1) == WorldAdapterStatus::Accepted);
    REQUIRE(s_reader.RegisterSequencer(SequencerSourceId{13}, a1));
    REQUIRE(registry.Close(a1) == CloseStatus::ClosedPhysically);

    const SessionKey a2 = OpenReady(registry, 1);
    REQUIRE(w_reader.RegisterWorldSource(WorldSourceId{12}, a2) ==
            WorldAdapterStatus::RejectedDuplicateSource);
    REQUIRE(!s_reader.RegisterSequencer(SequencerSourceId{13}, a2));

    // Entity observed on map 50 MUST be invalidated in SessionMailbox once map 51 begins loading.
    REQUIRE(w_reader.RegisterWorldSource(WorldSourceId{14}, a2) == WorldAdapterStatus::Accepted);
    std::uint64_t map1 = 0;
    REQUIRE(w_reader.OnMapLoadStarted(WorldSourceId{14}, 50, &map1) == WorldAdapterStatus::Accepted);
    REQUIRE(w_reader.OnMapActivated(WorldSourceId{14}, 50, map1) == WorldAdapterStatus::Accepted);
    REQUIRE(w_reader.OnEntityObserved(WorldSourceId{14}, map1, EntityStamp{15, 1}, 2, true) ==
            WorldAdapterStatus::Accepted);

    EventEnvelope entity_guarded{};
    entity_guarded.target = a2;
    entity_guarded.revision_guard.expected_entity = EntityStamp{15, 1};
    REQUIRE(mailbox.Enqueue(std::move(entity_guarded)).Accepted());

    std::uint64_t map2 = 0;
    REQUIRE(w_reader.OnMapLoadStarted(WorldSourceId{14}, 51, &map2) == WorldAdapterStatus::Accepted);
    REQUIRE(w_reader.OnMapActivated(WorldSourceId{14}, 51, map2) == WorldAdapterStatus::Accepted);

    bool stale_delivered = false;
    const auto res = mailbox.DeliverOne(a2, [&](const EventEnvelope&) {
        stale_delivered = true;
        return true;
    });
    REQUIRE(!stale_delivered);
    REQUIRE(res.outcome == DeliveryOutcome::RejectedStaleEntityIncarnation);
    REQUIRE(!mailbox.EntityIncarnationOf(a2, 15).has_value());
    REQUIRE(registry.Close(a2) == CloseStatus::ClosedPhysically);
}

// Regression (P1.3 & P1.4): 20-cycle close/reopen with reused external world & sequencer
//     IDs via binding tokens, unified mailbox combat/map/entity revision sync, return to the
//     same map_id, entity replacement, and EndCombat received mid-map-load.
void TestTokenizedWorldAndSequencer20CyclesAndUnifiedRevisionSync() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    WorldRegistry worlds(registry, PhysicsStepConfig{}, &mailbox);
    CombatSequenceTracker combat(registry, &worlds, &mailbox);
    WorldReader w_reader(registry, worlds, &mailbox);
    SequenceReader s_reader(registry, combat, &mailbox);

    const SessionKey b = OpenReady(registry, 2);

    WorldSourceBinding retired_world{};
    SequencerBinding retired_sequence{};
    {
        WorldReader previous_world(registry, worlds, &mailbox);
        SequenceReader previous_sequence(registry, combat, &mailbox);
        const auto world = previous_world.BindWorldSource(WorldSourceId{42}, b);
        const auto sequence = previous_sequence.BindSequencer(SequencerSourceId{43}, b);
        REQUIRE(world && sequence);
        retired_world = *world;
        retired_sequence = *sequence;
    }
    const auto world = w_reader.BindWorldSource(WorldSourceId{42}, b);
    const auto sequence = s_reader.BindSequencer(SequencerSourceId{43}, b);
    REQUIRE(world && sequence);
    REQUIRE(!w_reader.RevokeWorldSourceBinding(retired_world));
    REQUIRE(!s_reader.RevokeSequencerBinding(retired_sequence));
    REQUIRE(w_reader.RevokeWorldSourceBinding(*world));
    REQUIRE(s_reader.RevokeSequencerBinding(*sequence));

    for (unsigned cycle = 0; cycle < 20; ++cycle) {
        const SessionKey a1 = OpenReady(registry, 1);
        const auto wb1 = w_reader.BindWorldSource(WorldSourceId{12}, a1);
        const auto sb1 = s_reader.BindSequencer(SequencerSourceId{13}, a1);
        REQUIRE(wb1.has_value() && sb1.has_value());

        // Same-session revoke & re-bind with the same external IDs rejects stale tokens.
        REQUIRE(w_reader.RevokeWorldSourceBinding(*wb1));
        REQUIRE(s_reader.RevokeSequencerBinding(*sb1));
        const auto wb1_re = w_reader.BindWorldSource(WorldSourceId{12}, a1);
        const auto sb1_re = s_reader.BindSequencer(SequencerSourceId{13}, a1);
        REQUIRE(wb1_re.has_value() && wb1_re->binding_incarnation > wb1->binding_incarnation);
        REQUIRE(sb1_re.has_value() && sb1_re->binding_incarnation > sb1->binding_incarnation);
        const bool bare_world_removed = w_reader.RevokeWorldSource(WorldSourceId{12});
        const bool bare_sequencer_removed = s_reader.RevokeSequencer(SequencerSourceId{13});
        REQUIRE(!bare_world_removed && !bare_sequencer_removed);
        REQUIRE(!w_reader.RevokeWorldSourceBinding(*wb1));
        REQUIRE(!s_reader.RevokeSequencerBinding(*sb1));
        REQUIRE(w_reader.OnMapLoadStarted(*wb1, 50) == WorldAdapterStatus::RejectedUnknownSource);
        REQUIRE(!s_reader.OnCombatStarted(*sb1).has_value());

        std::uint64_t old_map_rev = 0;
        REQUIRE(w_reader.OnMapLoadStarted(*wb1_re, 50, &old_map_rev) == WorldAdapterStatus::Accepted);
        REQUIRE(w_reader.OnMapActivated(*wb1_re, 50, old_map_rev) == WorldAdapterStatus::Accepted);
        const auto old_cbt = s_reader.OnCombatStarted(*sb1_re);
        REQUIRE(old_cbt.has_value());
        REQUIRE(mailbox.WorldRevisionOf(a1)->combat_revision == *old_cbt);

        REQUIRE(registry.Close(a1) == CloseStatus::ClosedPhysically);

        // Reopen A2 and re-bind the SAME external IDs {12} and {13}.
        const SessionKey a2 = OpenReady(registry, 1);
        REQUIRE(a2 != a1);
        const auto wb2 = w_reader.BindWorldSource(WorldSourceId{12}, a2);
        const auto sb2 = s_reader.BindSequencer(SequencerSourceId{13}, a2);
        REQUIRE(wb2.has_value() && sb2.has_value());

        std::uint64_t cur_map_rev = 0;
        REQUIRE(w_reader.OnMapLoadStarted(*wb2, 50, &cur_map_rev) == WorldAdapterStatus::Accepted);
        REQUIRE(w_reader.OnMapActivated(*wb2, 50, cur_map_rev) == WorldAdapterStatus::Accepted);
        const auto cur_cbt = s_reader.OnCombatStarted(*sb2);
        REQUIRE(cur_cbt.has_value());
        REQUIRE(mailbox.WorldRevisionOf(a2)->map_revision == cur_map_rev);
        REQUIRE(mailbox.WorldRevisionOf(a2)->combat_revision == *cur_cbt);

        // Late old-generation entity observation & combat end MUST be rejected!
        REQUIRE(w_reader.OnEntityObserved(*wb1_re, old_map_rev, EntityStamp{9, 1}, 1, true) ==
                WorldAdapterStatus::RejectedUnknownSource);
        REQUIRE(!s_reader.OnCombatEnded(*sb1_re, *old_cbt));
        REQUIRE(combat.ActiveCombatRevision(a2) == cur_cbt);

        // Current combat-guarded event MUST be delivered cleanly (never RejectedStaleCombatRevision).
        EventEnvelope cbt_ev{};
        cbt_ev.target = a2;
        cbt_ev.order.source = SourceId{5};
        cbt_ev.order.sequence = 1;
        cbt_ev.category = EventCategory::Combat;
        cbt_ev.revision_guard.expected_combat_revision = *cur_cbt;
        REQUIRE(mailbox.Enqueue(std::move(cbt_ev)).Accepted());
        bool delivered = false;
        const auto cbt_res = mailbox.DeliverOne(a2, [&](const EventEnvelope&) {
            delivered = true;
            return true;
        });
        REQUIRE(delivered && cbt_res.outcome == DeliveryOutcome::Applied);

        // Entity replacement on same map (incarnation 1 -> 2): stale incarnation rejected, new accepted.
        REQUIRE(w_reader.OnEntityObserved(*wb2, cur_map_rev, EntityStamp{15, 1}, 2, true) ==
                WorldAdapterStatus::Accepted);
        REQUIRE(w_reader.OnEntityObserved(*wb2, cur_map_rev, EntityStamp{15, 2}, 4, true) ==
                WorldAdapterStatus::Accepted);
        {
            EventEnvelope old_inc{};
            old_inc.target = a2;
            old_inc.revision_guard.expected_entity = EntityStamp{15, 1};
            REQUIRE(mailbox.Enqueue(std::move(old_inc)).Accepted());
            REQUIRE(mailbox.DeliverOne(a2, [](const EventEnvelope&) { return true; }).outcome ==
                    DeliveryOutcome::RejectedStaleEntityIncarnation);

            EventEnvelope new_inc{};
            new_inc.target = a2;
            new_inc.revision_guard.expected_entity = EntityStamp{15, 2};
            REQUIRE(mailbox.Enqueue(std::move(new_inc)).Accepted());
            REQUIRE(mailbox.DeliverOne(a2, [](const EventEnvelope&) { return true; }).outcome ==
                    DeliveryOutcome::Applied);
        }

        // Combat end received DURING a map load (50 -> 51) + return to same map_id (50):
        // EndCombat clears mailbox combat_revision without breaking map transition, and
        // returning to map 50 invalidates prior entity incarnations.
        const auto active_seq = s_reader.OnSequenceStarted(
            *sb2, *cur_cbt, {{1, MilestoneKind::TurnEnd, 0, false, 0}});
        REQUIRE(active_seq.has_value());
        std::uint64_t next_map_rev = 0;
        REQUIRE(w_reader.OnMapLoadStarted(*wb2, 51, &next_map_rev) == WorldAdapterStatus::Accepted);
        REQUIRE(worlds.AvailabilityOf(a2) == WorldAvailability::Transitioning);
        REQUIRE(!mailbox.EntityIncarnationOf(a2, 15).has_value());
        REQUIRE(s_reader.OnCombatEnded(*sb2, *cur_cbt));
        REQUIRE(!combat.ActiveCombatRevision(a2).has_value());
        REQUIRE(mailbox.WorldRevisionOf(a2)->combat_revision == 0u);
        {
            EventEnvelope stale_cbt{};
            stale_cbt.target = a2;
            stale_cbt.revision_guard.expected_combat_revision = *cur_cbt;
            REQUIRE(mailbox.Enqueue(std::move(stale_cbt)).Accepted());
            REQUIRE(mailbox.DeliverOne(a2, [](const EventEnvelope&) { return true; }).outcome ==
                    DeliveryOutcome::RejectedStaleCombatRevision);
        }
        REQUIRE(w_reader.OnMapActivated(*wb2, 51, next_map_rev) == WorldAdapterStatus::Accepted);

        // Return to the same map_id 50 gets a fresh map_revision and keeps old entity invalid.
        std::uint64_t return_map_rev = 0;
        REQUIRE(w_reader.OnMapLoadStarted(*wb2, 50, &return_map_rev) == WorldAdapterStatus::Accepted);
        REQUIRE(return_map_rev > next_map_rev);
        REQUIRE(w_reader.OnMapActivated(*wb2, 50, return_map_rev) == WorldAdapterStatus::Accepted);
        REQUIRE(!mailbox.EntityIncarnationOf(a2, 15).has_value());

        REQUIRE(registry.IsReady(b));
        REQUIRE(registry.Close(a2) == CloseStatus::ClosedPhysically);
    }

    REQUIRE(registry.Close(b) == CloseStatus::ClosedPhysically);
    REQUIRE(mailbox.HostAccounting().IsDrained());
    registry.BeginHostShutdown();
    REQUIRE(registry.CanCompleteHostShutdown());
}

}  // namespace

int main() {
    TestOrthogonalRenderRightSameMapAndDistinctMaps();
    TestOffscreenMovementAndCombatCausalProgressionBeforeReturn();
    TestRenderBlockedMilestoneDetectedExplicitly();
    TestSeparatePhysics2DAnd3DCatchUpBeyondEightSteps();
    TestMapChangeMidLoadAndInterruptedCombat();
    TestCloseFirstAccountLateReturnsAndDivergentPreferences();
    TestCyclicMilestoneDependenciesRejected();
    TestUnknownRenderRightWithoutWorldRegistryDoesNotProveOffscreen();
    TestBoundedSequenceAndTimelineRetentionAfterTenThousandSequences();
    TestBareSourceReuseRejectedAndMapChangeInvalidatesMailboxEntities();
    TestTokenizedWorldAndSequencer20CyclesAndUnifiedRevisionSync();

    std::cout << "PASS: All SW-05/SW-12 T07 worlds and causal combat progression tests passed.\n";
    return 0;
}
