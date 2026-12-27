#include "Runtime/Core/Combat/SequenceProgress.h"

#include <algorithm>
#include <limits>
#include <unordered_map>

namespace single_window::core::combat {

CombatSequenceTracker::CombatSequenceTracker(
    sessions::SessionRegistry& registry,
    const worlds::WorldRegistry* worlds,
    CombatTrackerConfig config,
    events::SessionMailbox* mailbox)
    : registry_(&registry),
      worlds_(worlds),
      mailbox_(mailbox),
      config_(config) {
    registry_->AttachCloseParticipant(this);
}

CombatSequenceTracker::CombatSequenceTracker(
    sessions::SessionRegistry& registry,
    const worlds::WorldRegistry* worlds,
    events::SessionMailbox* mailbox,
    CombatTrackerConfig config)
    : CombatSequenceTracker(registry, worlds, config, mailbox) {}

CombatSequenceTracker::~CombatSequenceTracker() {
    if (registry_ != nullptr) {
        registry_->DetachCloseParticipant(this);
        registry_ = nullptr;
    }
}

bool CombatSequenceTracker::IsOnOwnerThread() const noexcept {
    return registry_ != nullptr && registry_->IsOnOwnerThread();
}

bool CombatSequenceTracker::IsSessionLive(sessions::SessionKey key) const noexcept {
    if (registry_ == nullptr || !key.IsValid() || key.host != registry_->Host()) {
        return false;
    }
    const auto state = registry_->StateOf(key);
    return state.has_value() &&
           (*state == sessions::SessionState::Opening || *state == sessions::SessionState::Ready);
}

SequenceSnapshot CombatSequenceTracker::BuildSnapshot(const SequenceRecord& seq) noexcept {
    SequenceSnapshot snap{};
    snap.owner = seq.owner;
    snap.combat_revision = seq.combat_revision;
    snap.id = seq.id;
    snap.state = seq.state;
    snap.total_milestones = seq.milestones.size();
    snap.completed_milestones = seq.completed_count;
    snap.missed_deadlines = seq.missed_deadlines;
    snap.all_completed_offscreen =
        seq.state == SequenceState::Completed && seq.all_completed_offscreen;
    return snap;
}

void CombatSequenceTracker::RemoveFromOwnerIndex(sessions::SessionKey owner, SequenceId id) {
    const auto it = active_by_owner_.find(owner);
    if (it == active_by_owner_.end()) {
        return;
    }
    auto& ids = it->second;
    ids.erase(std::remove(ids.begin(), ids.end(), id), ids.end());
    if (ids.empty()) {
        active_by_owner_.erase(it);
    }
}

void CombatSequenceTracker::ArchiveFinishedSequence(const SequenceRecord& seq) {
    if (config_.max_archived_sequences == 0) {
        return;
    }
    const SequenceSnapshot snap = BuildSnapshot(seq);
    const auto [it, inserted] = archived_sequences_.insert_or_assign(seq.id, snap);
    if (inserted) {
        archived_order_.push_back(seq.id);
    }
    while (archived_sequences_.size() > config_.max_archived_sequences &&
           !archived_order_.empty()) {
        const SequenceId oldest = archived_order_.front();
        archived_order_.pop_front();
        archived_sequences_.erase(oldest);
    }
}

void CombatSequenceTracker::PurgeArchivedForOwner(sessions::SessionKey owner) {
    for (auto it = archived_sequences_.begin(); it != archived_sequences_.end();) {
        if (it->second.owner == owner) {
            it = archived_sequences_.erase(it);
        } else {
            ++it;
        }
    }
    // Compact stale IDs out of archived_order_ so its size stays bounded too.
    archived_order_.erase(
        std::remove_if(
            archived_order_.begin(),
            archived_order_.end(),
            [&](SequenceId id) {
                return archived_sequences_.find(id) == archived_sequences_.end();
            }),
        archived_order_.end());
}

void CombatSequenceTracker::AppendTimelineEntry(const CausalTimelineEntry& entry) {
    if (config_.max_timeline_entries == 0) {
        return;
    }
    timeline_.push_back(entry);
    while (timeline_.size() > config_.max_timeline_entries) {
        timeline_.pop_front();
    }
}

std::optional<std::uint64_t> CombatSequenceTracker::BeginCombat(sessions::SessionKey key) {
    if (!IsOnOwnerThread() || !IsSessionLive(key)) {
        return std::nullopt;
    }
    CancelSessionSequences(key);
    auto& state = session_combat_[key];
    state.current_combat_revision = state.next_combat_revision++;
    state.in_combat = true;
    if (mailbox_ != nullptr) {
        mailbox_->SetCombatRevision(key, state.current_combat_revision);
    }
    return state.current_combat_revision;
}

bool CombatSequenceTracker::EndCombat(
    sessions::SessionKey key,
    std::uint64_t expected_combat_revision) {
    if (!IsOnOwnerThread() || !IsSessionLive(key)) {
        return false;
    }
    const auto it = session_combat_.find(key);
    if (it == session_combat_.end() || !it->second.in_combat ||
        it->second.current_combat_revision != expected_combat_revision) {
        return false;
    }
    CancelSessionSequences(key);
    it->second.in_combat = false;
    if (mailbox_ != nullptr) {
        mailbox_->SetCombatRevision(key, 0u);
    }
    return true;
}

std::optional<std::uint64_t> CombatSequenceTracker::ActiveCombatRevision(
    sessions::SessionKey key) const noexcept {
    const auto it = session_combat_.find(key);
    if (it == session_combat_.end() || !it->second.in_combat) {
        return std::nullopt;
    }
    return it->second.current_combat_revision;
}

std::optional<SequenceId> CombatSequenceTracker::StartSequence(
    sessions::SessionKey key,
    std::uint64_t expected_combat_revision,
    const std::vector<MilestoneSpec>& milestones) {
    if (!IsOnOwnerThread() || !IsSessionLive(key) || milestones.empty() || sequence_id_exhausted_) {
        return std::nullopt;
    }
    const auto cit = session_combat_.find(key);
    if (cit == session_combat_.end() || !cit->second.in_combat ||
        cit->second.current_combat_revision != expected_combat_revision) {
        return std::nullopt;
    }

    // Validate unique non-zero milestone IDs, existing prerequisites, and acyclicity (O(N)).
    const std::size_t n = milestones.size();
    std::unordered_map<std::uint32_t, std::size_t> id_to_index{};
    id_to_index.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t id = milestones[i].milestone_id;
        if (id == 0 || !id_to_index.emplace(id, i).second) {
            return std::nullopt;
        }
    }

    std::vector<std::optional<std::size_t>> prereq_index(n, std::nullopt);
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t prereq_id = milestones[i].prerequisite_id;
        if (prereq_id == 0) {
            continue;
        }
        const auto pit = id_to_index.find(prereq_id);
        if (pit == id_to_index.end() || pit->second == i) {
            return std::nullopt;
        }
        prereq_index[i] = pit->second;
    }

    // 3-color cycle detection (0 = unvisited, 1 = visiting on current path, 2 = verified acyclic).
    std::vector<std::uint8_t> color(n, 0u);
    std::vector<std::size_t> path{};
    path.reserve(n);
    for (std::size_t start = 0; start < n; ++start) {
        if (color[start] != 0u) {
            continue;
        }
        path.clear();
        std::optional<std::size_t> cur = start;
        while (cur.has_value()) {
            const std::size_t idx = *cur;
            if (color[idx] == 1u) {
                return std::nullopt;  // Cyclic prerequisite chain detected.
            }
            if (color[idx] == 2u) {
                break;
            }
            color[idx] = 1u;
            path.push_back(idx);
            cur = prereq_index[idx];
        }
        for (const std::size_t visited : path) {
            color[visited] = 2u;
        }
    }

    const SequenceId seq_id{next_sequence_id_};
    if (next_sequence_id_ == std::numeric_limits<std::uint64_t>::max()) {
        sequence_id_exhausted_ = true;
    } else {
        ++next_sequence_id_;
    }

    SequenceRecord record{};
    record.id = seq_id;
    record.owner = key;
    record.combat_revision = expected_combat_revision;
    record.state = SequenceState::InProgress;
    record.milestones.reserve(n);
    for (const auto& spec : milestones) {
        MilestoneRuntime rt{};
        rt.spec = spec;
        record.milestones.push_back(rt);
    }

    active_sequences_.emplace(seq_id, std::move(record));
    active_by_owner_[key].push_back(seq_id);
    return seq_id;
}

MilestoneAdvanceStatus CombatSequenceTracker::CompleteMilestone(
    SequenceId sequence_id,
    std::uint64_t expected_combat_revision,
    std::uint32_t milestone_id,
    std::uint64_t timestamp_ns) {
    if (!IsOnOwnerThread()) {
        return MilestoneAdvanceStatus::RejectedWrongThread;
    }
    const auto it = active_sequences_.find(sequence_id);
    if (it == active_sequences_.end()) {
        const auto arch = archived_sequences_.find(sequence_id);
        if (arch != archived_sequences_.end()) {
            if (!IsSessionLive(arch->second.owner)) {
                return MilestoneAdvanceStatus::RejectedInvalidSession;
            }
            if (arch->second.state == SequenceState::Cancelled) {
                return MilestoneAdvanceStatus::RejectedCancelled;
            }
            if (arch->second.state == SequenceState::Completed) {
                return MilestoneAdvanceStatus::RejectedDuplicateCompletion;
            }
        }
        return MilestoneAdvanceStatus::RejectedUnknownSequence;
    }

    SequenceRecord& seq = it->second;
    if (!IsSessionLive(seq.owner)) {
        return MilestoneAdvanceStatus::RejectedInvalidSession;
    }

    const auto cit = session_combat_.find(seq.owner);
    if (cit == session_combat_.end() || !cit->second.in_combat ||
        cit->second.current_combat_revision != expected_combat_revision ||
        seq.combat_revision != expected_combat_revision) {
        return MilestoneAdvanceStatus::RejectedStaleRevision;
    }

    MilestoneRuntime* target = nullptr;
    for (auto& m : seq.milestones) {
        if (m.spec.milestone_id == milestone_id) {
            target = &m;
            break;
        }
    }
    if (target == nullptr) {
        return MilestoneAdvanceStatus::RejectedUnknownMilestone;
    }
    if (target->completed) {
        return MilestoneAdvanceStatus::RejectedDuplicateCompletion;
    }

    if (target->spec.prerequisite_id != 0) {
        bool prereq_done = false;
        for (const auto& m : seq.milestones) {
            if (m.spec.milestone_id == target->spec.prerequisite_id) {
                prereq_done = m.completed;
                break;
            }
        }
        if (!prereq_done) {
            return MilestoneAdvanceStatus::RejectedMissingPrerequisite;
        }
    }

    // Keep presentation right strictly unknown (std::nullopt) when no WorldRegistry is attached.
    // Never fabricate RenderRight::Revoked or certify offscreen completion without proof.
    const std::optional<worlds::RenderRight> current_render_right =
        worlds_ != nullptr ? std::optional<worlds::RenderRight>(worlds_->RenderRightOf(seq.owner))
                           : std::nullopt;
    if (target->spec.requires_render_frame &&
        (!current_render_right.has_value() ||
         *current_render_right != worlds::RenderRight::Granted)) {
        seq.state = SequenceState::BlockedOnRender;
        return MilestoneAdvanceStatus::BlockedOnRenderFrame;
    }

    target->completed = true;
    target->completed_render_right = current_render_right;
    target->completed_at_ns = timestamp_ns;
    target->missed_deadline =
        target->spec.deadline_ns > 0 && timestamp_ns > target->spec.deadline_ns;
    if (target->missed_deadline) {
        ++seq.missed_deadlines;
    }
    if (!current_render_right.has_value() ||
        *current_render_right != worlds::RenderRight::Revoked) {
        seq.all_completed_offscreen = false;
    }
    ++seq.completed_count;

    AppendTimelineEntry(CausalTimelineEntry{
        seq.owner,
        seq.combat_revision,
        seq.id,
        target->spec.milestone_id,
        target->spec.kind,
        timestamp_ns,
        current_render_right,
        target->missed_deadline,
    });

    if (seq.completed_count == seq.milestones.size()) {
        seq.state = SequenceState::Completed;
        const sessions::SessionKey owner = seq.owner;
        ArchiveFinishedSequence(seq);
        active_sequences_.erase(it);
        RemoveFromOwnerIndex(owner, sequence_id);
        return MilestoneAdvanceStatus::SequenceCompleted;
    }
    return MilestoneAdvanceStatus::Completed;
}

bool CombatSequenceTracker::CancelSequence(SequenceId sequence_id) {
    if (!IsOnOwnerThread()) {
        return false;
    }
    const auto it = active_sequences_.find(sequence_id);
    if (it == active_sequences_.end()) {
        return false;
    }
    it->second.state = SequenceState::Cancelled;
    const sessions::SessionKey owner = it->second.owner;
    ArchiveFinishedSequence(it->second);
    active_sequences_.erase(it);
    RemoveFromOwnerIndex(owner, sequence_id);
    return true;
}

std::optional<SequenceSnapshot> CombatSequenceTracker::InspectSequence(
    SequenceId sequence_id) const noexcept {
    const auto it = active_sequences_.find(sequence_id);
    if (it != active_sequences_.end()) {
        return BuildSnapshot(it->second);
    }
    const auto arch = archived_sequences_.find(sequence_id);
    if (arch != archived_sequences_.end()) {
        return arch->second;
    }
    return std::nullopt;
}

bool CombatSequenceTracker::CompletedEntirelyOffscreen(SequenceId sequence_id) const noexcept {
    const auto snap = InspectSequence(sequence_id);
    return snap.has_value() && snap->all_completed_offscreen;
}

void CombatSequenceTracker::CancelSessionSequences(sessions::SessionKey key) {
    const auto it = active_by_owner_.find(key);
    if (it == active_by_owner_.end()) {
        return;
    }
    const std::vector<SequenceId> owned_ids = std::move(it->second);
    active_by_owner_.erase(it);

    for (const SequenceId id : owned_ids) {
        const auto sit = active_sequences_.find(id);
        if (sit != active_sequences_.end()) {
            sit->second.state = SequenceState::Cancelled;
            ArchiveFinishedSequence(sit->second);
            active_sequences_.erase(sit);
        }
    }
}

void CombatSequenceTracker::OnSessionClosing(sessions::SessionKey key) {
    CancelSessionSequences(key);
    session_combat_.erase(key);
    PurgeArchivedForOwner(key);
}

void CombatSequenceTracker::OnHostShutdown() {
    active_sequences_.clear();
    active_by_owner_.clear();
    session_combat_.clear();
    archived_sequences_.clear();
    archived_order_.clear();
}

bool CombatSequenceTracker::HasPendingWork(sessions::SessionKey /*key*/) const noexcept {
    return false;
}

bool CombatSequenceTracker::HasAnyPendingWork() const noexcept { return false; }

void CombatSequenceTracker::OnRegistryDestroyed(sessions::SessionRegistry* registry) noexcept {
    if (registry == registry_) {
        registry_ = nullptr;
    }
}

}  // namespace single_window::core::combat
