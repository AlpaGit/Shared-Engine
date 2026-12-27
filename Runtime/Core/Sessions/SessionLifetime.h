#pragma once

#include <cstdint>
#include <functional>

#include "Runtime/Core/Sessions/SessionKey.h"

namespace single_window::core::sessions {

// Session lifecycle state machine:
//   Opening -> Ready -> Closing -> Closed
//   Any non-Closed state may transition to Faulted on unrecoverable violation,
//   failed teardown, or expired diagnostic deadline.
enum class SessionState : std::uint8_t {
    Opening = 0,
    Ready = 1,
    Closing = 2,
    Closed = 3,
    Faulted = 4,
};

enum class FaultReason : std::uint8_t {
    None = 0,
    OpeningFailed = 1,
    ObligationReleaseFailed = 2,
    ObligationExpired = 3,
    IdentityViolation = 4,
    OrderViolation = 5,
    UnrecoverableSaturation = 6,
    ExternalFault = 7,
};

// Monotonic identifier of one reserved or held cleanup obligation.
struct ObligationId {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0; }

    constexpr bool operator==(const ObligationId& other) const noexcept { return value == other.value; }
    constexpr bool operator!=(const ObligationId& other) const noexcept { return value != other.value; }
    constexpr bool operator<(const ObligationId& other) const noexcept { return value < other.value; }
};

// Mutually exclusive states for a tracked obligation.
enum class ObligationState : std::uint8_t {
    Reserved = 0,   // Restitution reserved before an external call that may finish synchronously.
    Held = 1,       // Acquisition confirmed and actively owned by the session.
    Releasing = 2,  // Asynchronous release in flight; awaits explicit physical completion.
    Released = 3,   // Restitution completed cleanly (or reservation cancelled before acquisition).
    Failed = 4,     // Restitution failed; visible in ledger and retryable only if idempotent.
    Expired = 5,    // Diagnostic deadline elapsed without completion proof; blocks owner reuse.
};

enum class ReleaseOutcome : std::uint8_t {
    Completed = 0,  // Synchronous physical release succeeded.
    Pending = 1,    // Asynchronous release initiated; caller must confirm completion before deadline.
    Failed = 2,     // Release attempt failed; obligation remains visible in Failed state.
};

using ReleaseCallback = std::function<ReleaseOutcome()>;

struct ObligationSpec {
    ReleaseCallback release{};
    bool idempotent = true;
    // Manual-clock deadline for asynchronous release completion (0 means no deadline).
    std::uint64_t release_deadline = 0;
};

// Mutually exclusive cumulative ledger for obligations.
// Invariant: total == reserved + held + releasing + released + failed + expired.
struct ObligationBalance {
    std::uint64_t total = 0;
    std::uint64_t reserved = 0;
    std::uint64_t held = 0;
    std::uint64_t releasing = 0;
    std::uint64_t released = 0;
    std::uint64_t failed = 0;
    std::uint64_t expired = 0;

    constexpr std::uint64_t Outstanding() const noexcept {
        return reserved + held + releasing + failed + expired;
    }

    constexpr bool IsBalanced() const noexcept {
        return total == (reserved + held + releasing + released + failed + expired);
    }

    constexpr bool IsPhysicallyClear() const noexcept { return IsBalanced() && Outstanding() == 0; }
};

struct SessionLifetimeSnapshot {
    SessionKey key{};
    OwnerTag owner{};
    SessionState state = SessionState::Closed;
    FaultReason fault = FaultReason::None;
    bool logically_closed = false;
    bool physically_closed = false;
    ObligationBalance obligations{};
};

class SessionRegistry;

// Non-owning lifecycle participant coordinated by SessionRegistry during
// session lifecycle transitions, close, and host shutdown (for example,
// SessionMailbox, FrameBoundaryTracker, or SessionEndpoint).
// Implementations must detach before destruction (or handle OnRegistryDestroyed)
// and must only be invoked on the registry's owner thread.
class ISessionCloseParticipant {
public:
    virtual ~ISessionCloseParticipant() = default;

    // Called when a session transitions to Closing/Faulted so queued work and
    // payload restitutions are drained deterministically.
    virtual void OnSessionClosing(SessionKey key) = 0;

    // Called during BeginHostShutdown so any remaining host-scoped work is drained.
    virtual void OnHostShutdown() = 0;

    // Returns true if this participant still holds queued or in-flight work for key.
    virtual bool HasPendingWork(SessionKey key) const noexcept = 0;

    // Returns true if this participant still holds any queued or in-flight work across the host.
    virtual bool HasAnyPendingWork() const noexcept = 0;

    // Optional exact-once lifecycle notifications emitted by SessionRegistry.
    virtual void OnSessionPublished(SessionKey /*key*/) {}
    virtual void OnSessionAborted(SessionKey /*key*/) {}
    virtual void OnSessionClosed(SessionKey /*key*/) {}
    virtual void OnSessionPhysicallyClosed(SessionKey /*key*/) {}
    virtual void OnSessionFaulted(SessionKey /*key*/) {}

    // Notifies still-attached participants if SessionRegistry is destroyed first
    // so bidirectional RAII detachment never dereferences a dangling pointer.
    virtual void OnRegistryDestroyed(SessionRegistry* /*registry*/) noexcept {}
};

}  // namespace single_window::core::sessions
