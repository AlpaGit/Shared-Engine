#pragma once

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Runtime/Core/Combat/SequenceProgress.h"
#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionLifetime.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

namespace single_window::adapters::worlds::dofus {

// Opaque handle identifying a per-session external combat sequencer instance.
struct SequencerSourceId {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0; }
    constexpr bool operator==(const SequencerSourceId& other) const noexcept {
        return value == other.value;
    }
    constexpr bool operator!=(const SequencerSourceId& other) const noexcept {
        return value != other.value;
    }
};

struct SequencerSourceIdHash {
    std::size_t operator()(const SequencerSourceId& id) const noexcept {
        return static_cast<std::size_t>(id.value * 0x9E3779B97F4A7C15ULL);
    }
};

// Binding reference captured at registration time, pairing SequencerSourceId with the full
// SessionKey and a monotonic binding incarnation so reused external IDs never alias stale calls.
struct SequencerBinding {
    SequencerSourceId source_id{};
    core::sessions::SessionKey owner{};
    std::uint64_t binding_incarnation = 0;

    constexpr bool IsValid() const noexcept {
        return source_id.IsValid() && owner.IsValid() && binding_incarnation != 0;
    }
    constexpr bool operator==(const SequencerBinding& other) const noexcept {
        return source_id == other.source_id && owner == other.owner &&
               binding_incarnation == other.binding_incarnation;
    }
    constexpr bool operator!=(const SequencerBinding& other) const noexcept {
        return !(*this == other);
    }
};

// Translates external combat sequencer events to Core::Combat::CombatSequenceTracker
// strictly by explicit SequencerSourceId -> SessionKey binding (never by focus).
class SequenceReader final : private core::sessions::ISessionCloseParticipant {
public:
    SequenceReader(
        core::sessions::SessionRegistry& registry,
        core::combat::CombatSequenceTracker& tracker,
        core::events::SessionMailbox* mailbox = nullptr);
    ~SequenceReader() override;

    SequenceReader(const SequenceReader&) = delete;
    SequenceReader& operator=(const SequenceReader&) = delete;

    bool RegisterSequencer(SequencerSourceId source_id, core::sessions::SessionKey owner);
    std::optional<SequencerBinding> BindSequencer(
        SequencerSourceId source_id,
        core::sessions::SessionKey owner);
    bool RevokeSequencer(SequencerSourceId source_id);
    bool RevokeSequencerBinding(const SequencerBinding& binding);

    std::optional<std::uint64_t> OnCombatStarted(SequencerSourceId source_id);
    std::optional<std::uint64_t> OnCombatStarted(const SequencerBinding& binding);
    bool OnCombatEnded(SequencerSourceId source_id, std::uint64_t expected_combat_revision);
    bool OnCombatEnded(const SequencerBinding& binding, std::uint64_t expected_combat_revision);

    std::optional<core::combat::SequenceId> OnSequenceStarted(
        SequencerSourceId source_id,
        std::uint64_t expected_combat_revision,
        const std::vector<core::combat::MilestoneSpec>& milestones);
    std::optional<core::combat::SequenceId> OnSequenceStarted(
        const SequencerBinding& binding,
        std::uint64_t expected_combat_revision,
        const std::vector<core::combat::MilestoneSpec>& milestones);

    core::combat::MilestoneAdvanceStatus OnMilestoneReached(
        SequencerSourceId source_id,
        core::combat::SequenceId sequence_id,
        std::uint64_t expected_combat_revision,
        std::uint32_t milestone_id,
        std::uint64_t timestamp_ns);
    core::combat::MilestoneAdvanceStatus OnMilestoneReached(
        const SequencerBinding& binding,
        core::combat::SequenceId sequence_id,
        std::uint64_t expected_combat_revision,
        std::uint32_t milestone_id,
        std::uint64_t timestamp_ns);

    bool OnSequenceInterrupted(
        SequencerSourceId source_id,
        core::combat::SequenceId sequence_id);
    bool OnSequenceInterrupted(
        const SequencerBinding& binding,
        core::combat::SequenceId sequence_id);

    std::uint64_t UnknownSourceErrorCount() const noexcept { return unknown_source_errors_; }

private:
    void OnSessionClosing(core::sessions::SessionKey key) override;
    void OnHostShutdown() override;
    bool HasPendingWork(core::sessions::SessionKey key) const noexcept override;
    bool HasAnyPendingWork() const noexcept override;
    void OnRegistryDestroyed(core::sessions::SessionRegistry* registry) noexcept override;

    using SourceRecord = core::sessions::SessionBinding;

    std::optional<core::sessions::SessionKey> ResolveOwner(
        SequencerSourceId source_id,
        const SequencerBinding* expected_binding);

    std::optional<std::uint64_t> OnCombatStartedForOwner(core::sessions::SessionKey owner);
    bool OnCombatEndedForOwner(
        core::sessions::SessionKey owner,
        std::uint64_t expected_combat_revision);
    std::optional<core::combat::SequenceId> OnSequenceStartedForOwner(
        core::sessions::SessionKey owner,
        std::uint64_t expected_combat_revision,
        const std::vector<core::combat::MilestoneSpec>& milestones);
    core::combat::MilestoneAdvanceStatus OnMilestoneReachedForOwner(
        core::sessions::SessionKey owner,
        core::combat::SequenceId sequence_id,
        std::uint64_t expected_combat_revision,
        std::uint32_t milestone_id,
        std::uint64_t timestamp_ns);
    bool OnSequenceInterruptedForOwner(
        core::sessions::SessionKey owner,
        core::combat::SequenceId sequence_id);

    core::sessions::SessionRegistry* registry_ = nullptr;
    core::combat::CombatSequenceTracker& tracker_;
    core::events::SessionMailbox* mailbox_ = nullptr;
    std::uint64_t unknown_source_errors_ = 0;
    std::unordered_map<SequencerSourceId, SourceRecord, SequencerSourceIdHash> sources_{};
    std::unordered_set<SequencerSourceId, SequencerSourceIdHash> used_bare_sources_{};
};

}  // namespace single_window::adapters::worlds::dofus
