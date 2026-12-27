#pragma once

#include <cstddef>
#include <cstdint>

#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/SharedAssets/Loading/AssetKey.h"

namespace single_window::shared_assets::ownership {

// Monotonic identifier of one granted consumer lease or derived mutable ownership right.
struct LeaseId {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0; }
    constexpr bool operator==(const LeaseId& other) const noexcept { return value == other.value; }
    constexpr bool operator!=(const LeaseId& other) const noexcept { return value != other.value; }
    constexpr bool operator<(const LeaseId& other) const noexcept { return value < other.value; }
};

struct LeaseIdHash {
    std::size_t operator()(const LeaseId& id) const noexcept {
        return static_cast<std::size_t>(id.value * 0x9E3779B97F4A7C15ULL);
    }
};

enum class LeaseKind : std::uint8_t {
    LocalConsumer = 0,      // Per-session lease over a shared or exclusive loaded asset.
    DerivedMutable = 1,     // Per-session mutable object derived from a loaded asset (own obligation).
    ExplicitCacheHold = 2,  // Optional explicit host cache hold (0 by default; visible in ledger).
};

enum class LeaseReleaseStatus : std::uint8_t {
    Released = 0,
    RejectedDuplicateRelease = 1,
    UnknownLease = 2,
    WrongThread = 3,
};

struct AssetLease {
    LeaseId id{};
    core::sessions::SessionKey owner{};
    loading::AssetKey key{};
    loading::LoadOperationId operation_id{};
    loading::ProviderHandle handle{};
    LeaseKind kind = LeaseKind::LocalConsumer;
    bool active = false;
};

struct BorrowedReference {
    loading::BorrowedRefId id{};
    core::sessions::SessionKey owner{};
    loading::AssetKey key{};
    loading::ProviderHandle external_handle{};
    bool attached = false;
};

}  // namespace single_window::shared_assets::ownership
