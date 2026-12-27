#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>

#include "Runtime/Core/Sessions/SessionKey.h"

namespace single_window::core::events {

// Identifies a producer stream bound to a session.
struct SourceId {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0; }

    constexpr bool operator==(const SourceId& other) const noexcept { return value == other.value; }
    constexpr bool operator!=(const SourceId& other) const noexcept { return value != other.value; }
    constexpr bool operator<(const SourceId& other) const noexcept { return value < other.value; }
};

struct SourceIdHash {
    std::size_t operator()(const SourceId& id) const noexcept {
        return static_cast<std::size_t>(id.value * 0x9E3779B97F4A7C15ULL);
    }
};

// Independent world and combat revisions for a single session.
// Replacing a map invalidates pending results from the prior map even while
// SessionKey and generation stay unchanged.
struct WorldRevision {
    std::uint64_t map_revision = 0;
    std::uint64_t combat_revision = 0;

    constexpr bool operator==(const WorldRevision& other) const noexcept {
        return map_revision == other.map_revision && combat_revision == other.combat_revision;
    }
    constexpr bool operator!=(const WorldRevision& other) const noexcept { return !(*this == other); }
};

// Tracks a specific spawn/incarnation of an entity so results for a destroyed
// and recreated entity ID are rejected as stale.
struct EntityStamp {
    std::uint64_t entity_id = 0;
    std::uint64_t incarnation = 0;

    constexpr bool IsValid() const noexcept { return entity_id != 0 && incarnation != 0; }

    constexpr bool operator==(const EntityStamp& other) const noexcept {
        return entity_id == other.entity_id && incarnation == other.incarnation;
    }
    constexpr bool operator!=(const EntityStamp& other) const noexcept { return !(*this == other); }
};

enum class EventCategory : std::uint8_t {
    Lifecycle = 0,
    Network = 1,
    World = 2,
    Combat = 3,
    AsyncResult = 4,
    Preferences = 5,
    PresentationProjection = 6,
};

// Only explicit presentation-only projections may supersede older queued copies;
// business categories can never be merged or dropped by adapter configuration.
constexpr bool IsReplaceableProjectionCategory(EventCategory category) noexcept {
    return category == EventCategory::PresentationProjection;
}

// Distinguishes producer arrival paths bound to a SessionKey at registration.
enum class EventOriginKind : std::uint8_t {
    SynchronousEvent = 0,
    DeferredContinuation = 1,
    OperationResult = 2,
};

// Distinguishes strict client-guaranteed ordering from scheduler-planned work units.
enum class OrderingAuthority : std::uint8_t {
    ClientGuaranteed = 0,
    SchedulerPlanned = 1,
};

// Source ordering metadata. When sequence >= 1, envelopes from the same SourceId
// are delivered strictly in ascending sequence order (1, 2, 3, ...). When
// sequence == 0, arrival order is preserved directly.
struct EventOrder {
    SourceId source{1};
    std::uint64_t sequence = 0;
    std::uint64_t monotonic_timestamp = 0;
};

// Optional staleness guards re-validated right before applying an envelope.
struct RevisionGuard {
    std::optional<std::uint64_t> expected_map_revision{};
    std::optional<std::uint64_t> expected_combat_revision{};
    std::optional<EntityStamp> expected_entity{};
};

// Move-only once-only restitution wrapper for an envelope's payload obligation.
// Guarantees the restitution callback runs at most once.
class PayloadRestitution {
public:
    using Callback = std::function<bool()>;

    PayloadRestitution() noexcept = default;
    explicit PayloadRestitution(Callback callback) noexcept : callback_(std::move(callback)) {}

    PayloadRestitution(const PayloadRestitution&) = delete;
    PayloadRestitution& operator=(const PayloadRestitution&) = delete;

    PayloadRestitution(PayloadRestitution&& other) noexcept
        : callback_(std::move(other.callback_)), executed_(other.executed_) {
        other.callback_ = {};
        other.executed_ = true;
    }

    PayloadRestitution& operator=(PayloadRestitution&& other) noexcept {
        if (this != &other) {
            callback_ = std::move(other.callback_);
            executed_ = other.executed_;
            other.callback_ = {};
            other.executed_ = true;
        }
        return *this;
    }

    ~PayloadRestitution() = default;

    bool HasCallback() const noexcept { return static_cast<bool>(callback_); }
    bool WasExecuted() const noexcept { return executed_; }

    // Executes the restitution callback at most once. Returns true on success
    // or if no callback was attached; returns false if the callback failed or threw.
    bool ExecuteOnce() noexcept {
        if (executed_) {
            return true;
        }
        executed_ = true;
        if (!callback_) {
            return true;
        }
        Callback local = std::move(callback_);
        callback_ = {};
        try {
            return local();
        } catch (...) {
            return false;
        }
    }

private:
    Callback callback_{};
    bool executed_ = false;
};

struct EventEnvelope {
    sessions::SessionKey target{};
    EventOrder order{};
    EventCategory category = EventCategory::Network;
    EventOriginKind origin_kind = EventOriginKind::SynchronousEvent;
    OrderingAuthority ordering_authority = OrderingAuthority::ClientGuaranteed;
    RevisionGuard revision_guard{};
    std::uint64_t payload_tag = 0;
    std::size_t payload_bytes = 0;
    std::optional<std::uint64_t> deadline_ns{};
    // Only non-business projections (SchedulerPlanned, unsequenced, non-zero key)
    // may supersede an older queued projection for the same owner.
    bool replaceable_projection = false;
    std::uint64_t projection_key = 0;
    std::uint64_t ready_timestamp_ns = 0;
    PayloadRestitution restitution{};
};

}  // namespace single_window::core::events
