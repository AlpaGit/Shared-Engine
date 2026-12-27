#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <unordered_map>
#include <vector>

#include "Runtime/Core/Combat/RequiredMilestones.h"
#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionLifetime.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"
#include "Runtime/Core/Worlds/WorldState.h"

namespace single_window::core::combat {

struct CombatTrackerConfig {
    // Upper bound on completed/cancelled sequence snapshots retained for recent inspection.
    std::size_t max_archived_sequences = 64;
    // Upper bound on causal timeline entries retained in memory for diagnostics.
    std::size_t max_timeline_entries = 256;
};

struct SequenceSnapshot {
    sessions::SessionKey owner{};
    std::uint64_t combat_revision = 0;
    SequenceId id{};
    SequenceState state = SequenceState::InProgress;
    std::size_t total_milestones = 0;
    std::size_t completed_milestones = 0;
    std::size_t missed_deadlines = 0;
    // True ONLY when every milestone was observed with confirmed RenderRight::Revoked.
    // Remains false whenever presentation right was unknown (no WorldRegistry) or Granted.
    bool all_completed_offscreen = false;
};

// Each owner has an acyclic graph. Stale revisions and interrupted animations cannot complete it.
// Live tracking scales with active milestones. Bounded history keeps completed
// or interrupted sequences from growing the active dependency graph.
class CombatSequenceTracker final : private sessions::ISessionCloseParticipant {
public:
    explicit CombatSequenceTracker(
        sessions::SessionRegistry& registry,
        const worlds::WorldRegistry* worlds = nullptr,
        CombatTrackerConfig config = {},
        events::SessionMailbox* mailbox = nullptr);
    CombatSequenceTracker(
        sessions::SessionRegistry& registry,
        const worlds::WorldRegistry* worlds,
        events::SessionMailbox* mailbox,
        CombatTrackerConfig config = {});
    ~CombatSequenceTracker() override;

    CombatSequenceTracker(const CombatSequenceTracker&) = delete;
    CombatSequenceTracker& operator=(const CombatSequenceTracker&) = delete;

    bool IsOnOwnerThread() const noexcept;
    void AttachMailbox(events::SessionMailbox* mailbox) noexcept { mailbox_ = mailbox; }
    events::SessionMailbox* Mailbox() const noexcept { return mailbox_; }

    // Starts or advances a session's active combat revision (cancelling prior revision sequences).
    std::optional<std::uint64_t> BeginCombat(sessions::SessionKey key);
    bool EndCombat(sessions::SessionKey key, std::uint64_t expected_combat_revision);
    std::optional<std::uint64_t> ActiveCombatRevision(sessions::SessionKey key) const noexcept;

    // Registers an acyclic ordered causal sequence belonging strictly to (key, combat_revision).
    std::optional<SequenceId> StartSequence(
        sessions::SessionKey key,
        std::uint64_t expected_combat_revision,
        const std::vector<MilestoneSpec>& milestones);

    // Advances one required milestone at timestamp_ns, verifying owner, revision,
    // prerequisite ordering, duplicate completion, and offscreen render independence.
    MilestoneAdvanceStatus CompleteMilestone(
        SequenceId sequence_id,
        std::uint64_t expected_combat_revision,
        std::uint32_t milestone_id,
        std::uint64_t timestamp_ns);

    // Explicitly cancels an interrupted turn, animation, or spell sequence.
    bool CancelSequence(SequenceId sequence_id);

    // Inspection & causal proof queries.
    std::optional<SequenceSnapshot> InspectSequence(SequenceId sequence_id) const noexcept;
    bool CompletedEntirelyOffscreen(SequenceId sequence_id) const noexcept;
    const std::deque<CausalTimelineEntry>& Timeline() const noexcept { return timeline_; }
    std::size_t ActiveSequenceCount() const noexcept { return active_sequences_.size(); }
    std::size_t ArchivedSequenceCount() const noexcept { return archived_sequences_.size(); }

private:
    void OnSessionClosing(sessions::SessionKey key) override;
    void OnHostShutdown() override;
    bool HasPendingWork(sessions::SessionKey key) const noexcept override;
    bool HasAnyPendingWork() const noexcept override;
    void OnRegistryDestroyed(sessions::SessionRegistry* registry) noexcept override;

    struct MilestoneRuntime {
        MilestoneSpec spec{};
        bool completed = false;
        std::optional<worlds::RenderRight> completed_render_right{};
        std::uint64_t completed_at_ns = 0;
        bool missed_deadline = false;
    };

    struct SequenceRecord {
        SequenceId id{};
        sessions::SessionKey owner{};
        std::uint64_t combat_revision = 0;
        SequenceState state = SequenceState::InProgress;
        std::vector<MilestoneRuntime> milestones{};
        std::size_t completed_count = 0;
        std::size_t missed_deadlines = 0;
        bool all_completed_offscreen = true;
    };

    struct SessionCombatState {
        std::uint64_t current_combat_revision = 0;
        std::uint64_t next_combat_revision = 1;
        bool in_combat = false;
    };

    static SequenceSnapshot BuildSnapshot(const SequenceRecord& seq) noexcept;
    bool IsSessionLive(sessions::SessionKey key) const noexcept;
    void RemoveFromOwnerIndex(sessions::SessionKey owner, SequenceId id);
    void ArchiveFinishedSequence(const SequenceRecord& seq);
    void PurgeArchivedForOwner(sessions::SessionKey owner);
    void AppendTimelineEntry(const CausalTimelineEntry& entry);
    void CancelSessionSequences(sessions::SessionKey key);

    sessions::SessionRegistry* registry_ = nullptr;
    const worlds::WorldRegistry* worlds_ = nullptr;
    events::SessionMailbox* mailbox_ = nullptr;
    CombatTrackerConfig config_{};
    std::uint64_t next_sequence_id_ = 1;
    bool sequence_id_exhausted_ = false;

    std::unordered_map<sessions::SessionKey, SessionCombatState, sessions::SessionKeyHash>
        session_combat_{};
    // Active sequences indexed by SequenceId and by owner for O(active_of_owner) cancellation.
    std::unordered_map<SequenceId, SequenceRecord, SequenceIdHash> active_sequences_{};
    std::unordered_map<sessions::SessionKey, std::vector<SequenceId>, sessions::SessionKeyHash>
        active_by_owner_{};
    // Bounded archive of recently finished/cancelled sequence snapshots.
    std::unordered_map<SequenceId, SequenceSnapshot, SequenceIdHash> archived_sequences_{};
    std::deque<SequenceId> archived_order_{};
    // Bounded diagnostic causal timeline ring buffer.
    std::deque<CausalTimelineEntry> timeline_{};
};

}  // namespace single_window::core::combat
