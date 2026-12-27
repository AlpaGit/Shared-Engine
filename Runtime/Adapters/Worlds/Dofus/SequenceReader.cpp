#include "Runtime/Adapters/Worlds/Dofus/SequenceReader.h"

namespace single_window::adapters::worlds::dofus {

SequenceReader::SequenceReader(
    core::sessions::SessionRegistry& registry,
    core::combat::CombatSequenceTracker& tracker,
    core::events::SessionMailbox* mailbox)
    : registry_(&registry),
      tracker_(tracker),
      mailbox_(mailbox) {
    registry_->AttachCloseParticipant(this);
}

SequenceReader::~SequenceReader() {
    if (registry_ != nullptr) {
        registry_->DetachCloseParticipant(this);
        registry_ = nullptr;
    }
}

bool SequenceReader::RegisterSequencer(
    SequencerSourceId source_id,
    core::sessions::SessionKey owner) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread() || !source_id.IsValid()) {
        return false;
    }
    if (sources_.find(source_id) != sources_.end() ||
        used_bare_sources_.find(source_id) != used_bare_sources_.end()) {
        return false;
    }
    const auto state = registry_->StateOf(owner);
    if (!state.has_value() ||
        (*state != core::sessions::SessionState::Opening &&
         *state != core::sessions::SessionState::Ready)) {
        return false;
    }
    sources_.emplace(source_id, SourceRecord{owner});
    used_bare_sources_.insert(source_id);
    return true;
}

std::optional<SequencerBinding> SequenceReader::BindSequencer(
    SequencerSourceId source_id,
    core::sessions::SessionKey owner) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread() || !source_id.IsValid()) {
        return std::nullopt;
    }
    if (sources_.find(source_id) != sources_.end()) {
        return std::nullopt;
    }
    const auto binding = registry_->ReserveBinding(owner);
    if (!binding) return std::nullopt;
    sources_.emplace(source_id, *binding);
    return SequencerBinding{source_id, owner, binding->incarnation};
}

bool SequenceReader::RevokeSequencer(SequencerSourceId source_id) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return false;
    }
    const auto it = sources_.find(source_id);
    if (it == sources_.end() || !it->second.IsBare()) return false;
    sources_.erase(it);
    return true;
}

bool SequenceReader::RevokeSequencerBinding(const SequencerBinding& binding) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return false;
    }
    const auto it = sources_.find(binding.source_id);
    if (it == sources_.end() || !it->second.Accepts(&binding)) {
        return false;
    }
    sources_.erase(it);
    return true;
}

std::optional<core::sessions::SessionKey> SequenceReader::ResolveOwner(
    SequencerSourceId source_id,
    const SequencerBinding* expected_binding) {
    const auto it = sources_.find(source_id);
    if (it == sources_.end() || !it->second.Accepts(expected_binding)) {
        ++unknown_source_errors_;
        return std::nullopt;
    }
    return it->second.owner;
}

std::optional<std::uint64_t> SequenceReader::OnCombatStartedForOwner(
    core::sessions::SessionKey owner) {
    const auto rev = tracker_.BeginCombat(owner);
    if (rev.has_value() && mailbox_ != nullptr && tracker_.Mailbox() != mailbox_) {
        mailbox_->SetCombatRevision(owner, *rev);
    }
    return rev;
}

std::optional<std::uint64_t> SequenceReader::OnCombatStarted(SequencerSourceId source_id) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return std::nullopt;
    }
    const auto owner = ResolveOwner(source_id, nullptr);
    if (!owner.has_value()) {
        return std::nullopt;
    }
    return OnCombatStartedForOwner(*owner);
}

std::optional<std::uint64_t> SequenceReader::OnCombatStarted(const SequencerBinding& binding) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return std::nullopt;
    }
    const auto owner = ResolveOwner(binding.source_id, &binding);
    if (!owner.has_value()) {
        return std::nullopt;
    }
    return OnCombatStartedForOwner(*owner);
}

bool SequenceReader::OnCombatEndedForOwner(
    core::sessions::SessionKey owner,
    std::uint64_t expected_combat_revision) {
    const bool ended = tracker_.EndCombat(owner, expected_combat_revision);
    if (ended && mailbox_ != nullptr && tracker_.Mailbox() != mailbox_) {
        mailbox_->SetCombatRevision(owner, 0u);
    }
    return ended;
}

bool SequenceReader::OnCombatEnded(
    SequencerSourceId source_id,
    std::uint64_t expected_combat_revision) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return false;
    }
    const auto owner = ResolveOwner(source_id, nullptr);
    if (!owner.has_value()) {
        return false;
    }
    return OnCombatEndedForOwner(*owner, expected_combat_revision);
}

bool SequenceReader::OnCombatEnded(
    const SequencerBinding& binding,
    std::uint64_t expected_combat_revision) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return false;
    }
    const auto owner = ResolveOwner(binding.source_id, &binding);
    if (!owner.has_value()) {
        return false;
    }
    return OnCombatEndedForOwner(*owner, expected_combat_revision);
}

std::optional<core::combat::SequenceId> SequenceReader::OnSequenceStartedForOwner(
    core::sessions::SessionKey owner,
    std::uint64_t expected_combat_revision,
    const std::vector<core::combat::MilestoneSpec>& milestones) {
    return tracker_.StartSequence(owner, expected_combat_revision, milestones);
}

std::optional<core::combat::SequenceId> SequenceReader::OnSequenceStarted(
    SequencerSourceId source_id,
    std::uint64_t expected_combat_revision,
    const std::vector<core::combat::MilestoneSpec>& milestones) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return std::nullopt;
    }
    const auto owner = ResolveOwner(source_id, nullptr);
    if (!owner.has_value()) {
        return std::nullopt;
    }
    return OnSequenceStartedForOwner(*owner, expected_combat_revision, milestones);
}

std::optional<core::combat::SequenceId> SequenceReader::OnSequenceStarted(
    const SequencerBinding& binding,
    std::uint64_t expected_combat_revision,
    const std::vector<core::combat::MilestoneSpec>& milestones) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return std::nullopt;
    }
    const auto owner = ResolveOwner(binding.source_id, &binding);
    if (!owner.has_value()) {
        return std::nullopt;
    }
    return OnSequenceStartedForOwner(*owner, expected_combat_revision, milestones);
}

core::combat::MilestoneAdvanceStatus SequenceReader::OnMilestoneReachedForOwner(
    core::sessions::SessionKey owner,
    core::combat::SequenceId sequence_id,
    std::uint64_t expected_combat_revision,
    std::uint32_t milestone_id,
    std::uint64_t timestamp_ns) {
    const auto snap = tracker_.InspectSequence(sequence_id);
    if (!snap.has_value()) {
        return core::combat::MilestoneAdvanceStatus::RejectedUnknownSequence;
    }
    // Never allow one session's sequencer source to advance another session's sequence!
    if (snap->owner != owner) {
        return core::combat::MilestoneAdvanceStatus::RejectedInvalidSession;
    }
    return tracker_.CompleteMilestone(
        sequence_id, expected_combat_revision, milestone_id, timestamp_ns);
}

core::combat::MilestoneAdvanceStatus SequenceReader::OnMilestoneReached(
    SequencerSourceId source_id,
    core::combat::SequenceId sequence_id,
    std::uint64_t expected_combat_revision,
    std::uint32_t milestone_id,
    std::uint64_t timestamp_ns) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return core::combat::MilestoneAdvanceStatus::RejectedWrongThread;
    }
    const auto owner = ResolveOwner(source_id, nullptr);
    if (!owner.has_value()) {
        return core::combat::MilestoneAdvanceStatus::RejectedInvalidSession;
    }
    return OnMilestoneReachedForOwner(
        *owner, sequence_id, expected_combat_revision, milestone_id, timestamp_ns);
}

core::combat::MilestoneAdvanceStatus SequenceReader::OnMilestoneReached(
    const SequencerBinding& binding,
    core::combat::SequenceId sequence_id,
    std::uint64_t expected_combat_revision,
    std::uint32_t milestone_id,
    std::uint64_t timestamp_ns) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return core::combat::MilestoneAdvanceStatus::RejectedWrongThread;
    }
    const auto owner = ResolveOwner(binding.source_id, &binding);
    if (!owner.has_value()) {
        return core::combat::MilestoneAdvanceStatus::RejectedInvalidSession;
    }
    return OnMilestoneReachedForOwner(
        *owner, sequence_id, expected_combat_revision, milestone_id, timestamp_ns);
}

bool SequenceReader::OnSequenceInterruptedForOwner(
    core::sessions::SessionKey owner,
    core::combat::SequenceId sequence_id) {
    const auto snap = tracker_.InspectSequence(sequence_id);
    if (!snap.has_value() || snap->owner != owner) {
        return false;
    }
    return tracker_.CancelSequence(sequence_id);
}

bool SequenceReader::OnSequenceInterrupted(
    SequencerSourceId source_id,
    core::combat::SequenceId sequence_id) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return false;
    }
    const auto owner = ResolveOwner(source_id, nullptr);
    if (!owner.has_value()) {
        return false;
    }
    return OnSequenceInterruptedForOwner(*owner, sequence_id);
}

bool SequenceReader::OnSequenceInterrupted(
    const SequencerBinding& binding,
    core::combat::SequenceId sequence_id) {
    if (registry_ == nullptr || !registry_->IsOnOwnerThread()) {
        return false;
    }
    const auto owner = ResolveOwner(binding.source_id, &binding);
    if (!owner.has_value()) {
        return false;
    }
    return OnSequenceInterruptedForOwner(*owner, sequence_id);
}

void SequenceReader::OnSessionClosing(core::sessions::SessionKey key) {
    std::vector<SequencerSourceId> to_remove{};
    for (const auto& [src, rec] : sources_) {
        if (rec.owner == key) {
            to_remove.push_back(src);
        }
    }
    for (const SequencerSourceId src : to_remove) {
        sources_.erase(src);
    }
}

void SequenceReader::OnHostShutdown() { sources_.clear(); }

bool SequenceReader::HasPendingWork(core::sessions::SessionKey /*key*/) const noexcept {
    return false;
}

bool SequenceReader::HasAnyPendingWork() const noexcept { return false; }

void SequenceReader::OnRegistryDestroyed(core::sessions::SessionRegistry* registry) noexcept {
    if (registry == registry_) {
        registry_ = nullptr;
    }
}

}  // namespace single_window::adapters::worlds::dofus
