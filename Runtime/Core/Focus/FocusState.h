#pragma once

#include <cstdint>
#include <optional>

#include "Runtime/Core/Sessions/SessionKey.h"

namespace single_window::core::focus {

struct FocusRevision {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0u; }
    constexpr bool operator==(const FocusRevision& other) const noexcept { return value == other.value; }
    constexpr bool operator!=(const FocusRevision& other) const noexcept { return value != other.value; }
    constexpr bool operator<(const FocusRevision& other) const noexcept { return value < other.value; }
};

struct TransferId {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0u; }
    constexpr bool operator==(const TransferId& other) const noexcept { return value == other.value; }
    constexpr bool operator!=(const TransferId& other) const noexcept { return value != other.value; }
};

// Distinguishes OS window focus, window minimization, and logical session visibility.
enum class OsFocusState : std::uint8_t {
    Focused = 0,
    Unfocused = 1,
    Minimized = 2,
};

// Distinguishes session focus commits and fallback restorations from OS window focus changes
// so viewport restoration never runs during an OS Alt+Tab while a transfer is in flight.
enum class FocusChangeKind : std::uint8_t {
    SessionCommitted = 0,
    FallbackRestored = 1,
    OsFocusChanged = 2,
    HostShutdown = 3,
};

enum class FocusTransferPhase : std::uint8_t {
    Idle = 0,
    RevokingSource = 1,
    DetachingSource = 2,
    PreparingTarget = 3,
    ValidatingGeometry = 4,
};

enum class TransferOutcome : std::uint8_t {
    InProgress = 0,
    Succeeded = 1,
    Superseded = 2,
    Rejected = 3,
    Failed = 4,
};

enum class FocusRejectionReason : std::uint8_t {
    None = 0,
    WrongThread = 1,
    InvalidTargetSession = 2,
    SessionNotReady = 3,
    AlreadyActive = 4,
    HostShuttingDown = 5,
    TargetClosedDuringTransfer = 6,
    StaleTransferId = 7,
    StaleWorldRevision = 8,
    GeometryInvalid = 9,
    RevocationIncomplete = 10,
    PreparationFailed = 11,
    ReentrancyBlocked = 12,
};

// Immutable snapshot of the host-wide focus decision. Presentation and Audio read this
// single common revision after commit; business event routing must never depend on it.
struct FocusSnapshot {
    FocusRevision revision{};
    sessions::SessionKey active_session{};
    OsFocusState os_focus = OsFocusState::Focused;
    FocusChangeKind last_change = FocusChangeKind::SessionCommitted;
    FocusTransferPhase phase = FocusTransferPhase::Idle;
    std::optional<TransferId> active_transfer_id{};
    std::optional<sessions::SessionKey> pending_target{};
    bool interactive_input_allowed = false;
    bool neutral_loading_visible = false;
};

struct TransferAttemptRecord {
    TransferId id{};
    FocusRevision revision{};
    sessions::SessionKey source{};
    sessions::SessionKey target{};
    TransferOutcome outcome = TransferOutcome::InProgress;
    FocusRejectionReason reason = FocusRejectionReason::None;
    std::uint64_t requested_ns = 0;
    std::optional<std::uint64_t> revoked_ns{};
    std::optional<std::uint64_t> prepared_ns{};
    std::optional<std::uint64_t> geometry_valid_ns{};
    std::optional<std::uint64_t> first_correct_frame_ns{};
    std::optional<std::uint64_t> input_enabled_ns{};
    std::optional<std::uint64_t> first_visible_response_ns{};
    std::optional<std::uint64_t> completed_ns{};

    // Interaction-ready instant is the later of first correct frame and input authorization.
    std::optional<std::uint64_t> InteractionReadyNs() const noexcept {
        if (!first_correct_frame_ns.has_value() || !input_enabled_ns.has_value()) {
            return std::nullopt;
        }
        return *first_correct_frame_ns >= *input_enabled_ns ? first_correct_frame_ns : input_enabled_ns;
    }
};

// Cumulative transfer denominator accounting: superseded attempts are never dropped.
// Invariant: total_requests == in_progress + succeeded + superseded + rejected + failed.
struct TransferMetrics {
    std::uint64_t total_requests = 0;
    std::uint64_t in_progress = 0;
    std::uint64_t succeeded = 0;
    std::uint64_t superseded = 0;
    std::uint64_t rejected = 0;
    std::uint64_t failed = 0;

    bool IsBalanced() const noexcept {
        return total_requests == (in_progress + succeeded + superseded + rejected + failed);
    }
};

}  // namespace single_window::core::focus
