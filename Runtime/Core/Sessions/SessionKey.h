#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace single_window::core::sessions {

// Monotonic identifier of one host lifetime. A reopened host receives a
// strictly greater incarnation so late callbacks from a prior host are rejected.
struct HostIncarnation {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0; }

    constexpr bool operator==(const HostIncarnation& other) const noexcept { return value == other.value; }
    constexpr bool operator!=(const HostIncarnation& other) const noexcept { return value != other.value; }
    constexpr bool operator<(const HostIncarnation& other) const noexcept { return value < other.value; }
};

// Monotonic logical session identifier. Never a reusable slot index, account
// identifier, or client pointer.
struct SessionId {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0; }

    constexpr bool operator==(const SessionId& other) const noexcept { return value == other.value; }
    constexpr bool operator!=(const SessionId& other) const noexcept { return value != other.value; }
    constexpr bool operator<(const SessionId& other) const noexcept { return value < other.value; }
};

// Monotonic generation counter. Never reused after invalidation or close.
struct SessionGeneration {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0; }

    constexpr bool operator==(const SessionGeneration& other) const noexcept { return value == other.value; }
    constexpr bool operator!=(const SessionGeneration& other) const noexcept { return value != other.value; }
    constexpr bool operator<(const SessionGeneration& other) const noexcept { return value < other.value; }
};

// Opaque local owner tag used solely to reject duplicate live ownership or
// premature reuse while a prior generation has not reached physical closure.
// An OwnerTag alone is never sufficient to address a session.
struct OwnerTag {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0; }

    constexpr bool operator==(const OwnerTag& other) const noexcept { return value == other.value; }
    constexpr bool operator!=(const OwnerTag& other) const noexcept { return value != other.value; }
    constexpr bool operator<(const OwnerTag& other) const noexcept { return value < other.value; }
};

// Unique addressing key scoped to a single host incarnation.
struct SessionKey {
    HostIncarnation host{};
    SessionId id{};
    SessionGeneration generation{};

    constexpr bool IsValid() const noexcept {
        return host.IsValid() && id.IsValid() && generation.IsValid();
    }

    constexpr bool operator==(const SessionKey& other) const noexcept {
        return host == other.host && id == other.id && generation == other.generation;
    }

    constexpr bool operator!=(const SessionKey& other) const noexcept { return !(*this == other); }

    constexpr bool operator<(const SessionKey& other) const noexcept {
        if (host != other.host) {
            return host < other.host;
        }
        if (id != other.id) {
            return id < other.id;
        }
        return generation < other.generation;
    }
};

// A legacy registration has no incarnation. Its external ID alone must never
// authorize an operation on a later, token-bound registration (or vice versa).
struct SessionBinding {
    SessionKey owner{};
    std::uint64_t incarnation = 0;

    constexpr bool IsBare() const noexcept { return incarnation == 0; }

    template <typename Token>
    constexpr bool Accepts(const Token* token) const noexcept {
        if (token == nullptr) return IsBare();
        return !IsBare() && token->IsValid() && owner == token->owner &&
               incarnation == token->binding_incarnation;
    }
};

struct SessionKeyHash {
    std::size_t operator()(const SessionKey& key) const noexcept {
        // SplitMix-style mixing for deterministic hash dispersion without OS state.
        std::uint64_t h = key.host.value * 0x9E3779B97F4A7C15ULL;
        h ^= key.id.value + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
        h ^= key.generation.value + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
        return static_cast<std::size_t>(h);
    }
};

struct OwnerTagHash {
    std::size_t operator()(const OwnerTag& tag) const noexcept {
        return static_cast<std::size_t>(tag.value * 0x9E3779B97F4A7C15ULL);
    }
};

// Instance-owned monotonic host incarnation generator (no mutable static state).
class HostIncarnationSequence {
public:
    explicit constexpr HostIncarnationSequence(std::uint64_t next_value = 1) noexcept
        : next_value_(next_value) {}

    // Returns std::nullopt instead of wrapping around when the counter is exhausted.
    std::optional<HostIncarnation> Next() noexcept {
        if (exhausted_ || next_value_ == 0) {
            return std::nullopt;
        }
        const HostIncarnation allocated{next_value_};
        if (next_value_ == std::numeric_limits<std::uint64_t>::max()) {
            exhausted_ = true;
        } else {
            ++next_value_;
        }
        return allocated;
    }

private:
    std::uint64_t next_value_ = 1;
    bool exhausted_ = false;
};

}  // namespace single_window::core::sessions
