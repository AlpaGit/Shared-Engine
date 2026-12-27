#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "Runtime/Core/Events/EventOrder.h"
#include "Runtime/Core/Sessions/SessionKey.h"

namespace single_window::core::events {

enum class EnqueueStatus : std::uint8_t {
    Accepted = 0,
    RejectedInvalidKey = 1,
    RejectedWrongHostIncarnation = 2,
    RejectedUnknownSession = 3,
    RejectedSessionClosingOrClosed = 4,
    RejectedSessionFaulted = 5,
    RejectedQueueFull = 6,
    RejectedDuplicateSequence = 7,
    RejectedSequenceRegression = 8,
    RejectedSequenceCancelled = 9,
    RejectedWrongThread = 10,
    RejectedByteBudgetFull = 11,
    RejectedInvalidReplacement = 12,
};

struct EnqueueResult {
    EnqueueStatus status = EnqueueStatus::RejectedInvalidKey;
    bool restitution_invoked = false;
    bool restitution_succeeded = true;

    constexpr bool Accepted() const noexcept { return status == EnqueueStatus::Accepted; }
};

enum class DeliveryOutcome : std::uint8_t {
    Applied = 0,
    NoReadyEvents = 1,
    DeferredOpening = 2,
    DeferredOutOfOrder = 3,
    RejectedWrongHostIncarnation = 4,
    RejectedUnknownSession = 5,
    RejectedSessionNotReady = 6,
    RejectedStaleMapRevision = 7,
    RejectedStaleCombatRevision = 8,
    RejectedStaleEntityIncarnation = 9,
    RejectedReentrantCycle = 10,
    Cancelled = 11,
    FailedHandler = 12,
    RejectedMissingHandler = 13,
    RejectedWrongThread = 14,
};

struct DeliveryResult {
    DeliveryOutcome outcome = DeliveryOutcome::NoReadyEvents;
    sessions::SessionKey target{};
    std::uint64_t sequence = 0;
    bool restitution_invoked = false;
    bool restitution_succeeded = true;
};

// Mutually exclusive event accounting snapshot.
// Invariants:
//   proposed == rejected + accepted
//   accepted == processed + replaced + queued + in_progress + cancelled + failed
//   queued   == ReadyQueued() + waiting_for_order
struct AccountingSummary {
    std::uint64_t proposed = 0;
    std::uint64_t rejected = 0;
    std::uint64_t accepted = 0;
    std::uint64_t processed = 0;
    std::uint64_t replaced = 0;
    std::uint64_t queued = 0;
    std::uint64_t waiting_for_order = 0;
    std::uint64_t in_progress = 0;
    std::uint64_t cancelled = 0;
    std::uint64_t failed = 0;
    std::uint64_t restitutions_expected = 0;
    std::uint64_t restitutions_executed = 0;
    std::uint64_t restitutions_failed = 0;

    constexpr std::uint64_t ReadyQueued() const noexcept {
        return queued >= waiting_for_order ? (queued - waiting_for_order) : 0;
    }

    constexpr bool IsBalanced() const noexcept {
        return proposed == (rejected + accepted) &&
               accepted == (processed + replaced + queued + in_progress + cancelled + failed) &&
               waiting_for_order <= queued;
    }

    constexpr bool IsDrained() const noexcept {
        return IsBalanced() && queued == 0 && waiting_for_order == 0 && in_progress == 0;
    }
};

// Operational queue telemetry (units, bytes, age, reorder debt, and rejections).
struct QueueMetrics {
    std::size_t queued_units = 0;
    std::size_t queued_bytes = 0;
    std::size_t peak_queued_units = 0;
    std::size_t peak_queued_bytes = 0;
    std::size_t waiting_for_order_units = 0;
    std::size_t waiting_for_order_bytes = 0;
    std::size_t in_progress_units = 0;
    std::size_t in_progress_bytes = 0;
    std::uint64_t accepted_bytes = 0;
    std::uint64_t processed_bytes = 0;
    std::uint64_t rejected_queue_full = 0;
    std::uint64_t rejected_byte_budget_full = 0;
    std::uint64_t rejected_unknown_target = 0;
    std::uint64_t rejected_order_violation = 0;
    std::uint64_t missing_predecessor_stalls = 0;
    std::optional<std::uint64_t> oldest_queued_timestamp_ns{};
    std::optional<std::uint64_t> oldest_ready_timestamp_ns{};
    std::optional<std::uint64_t> oldest_waiting_for_order_timestamp_ns{};
    std::uint64_t max_reception_to_apply_age_ns = 0;
    std::uint64_t max_ready_to_apply_wait_ns = 0;
    bool unrecoverable_saturation = false;
};

// Read-only head-of-queue view inspected by Core/Scheduling without mutating state.
struct ReadyHeadInfo {
    bool has_ready = false;
    bool has_waiting_for_order = false;
    std::size_t ready_units = 0;
    std::size_t waiting_for_order_units = 0;
    std::uint64_t head_sequence = 0;
    std::uint64_t head_enqueue_timestamp_ns = 0;
    std::uint64_t head_ready_timestamp_ns = 0;
    std::size_t head_payload_bytes = 0;
    EventOriginKind head_origin = EventOriginKind::SynchronousEvent;
    OrderingAuthority head_authority = OrderingAuthority::ClientGuaranteed;
    std::optional<std::uint64_t> head_deadline_ns{};
    std::optional<std::uint64_t> earliest_ready_deadline_ns{};
};

}  // namespace single_window::core::events
