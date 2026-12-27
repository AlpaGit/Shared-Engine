#pragma once

#include <cstddef>
#include <cstdint>

namespace single_window::shared_assets::loading {

// Explicitly classifies asset ownership so only host-controlled read-only assets
// enter deduplication and client-borrowed references are never destroyed.
enum class AssetOwnershipKind : std::uint8_t {
    Unknown = 0,               // Fail-closed: cannot enter shared loading.
    HostManagedShared = 1,     // Read-only host-managed content eligible for deduplication.
    HostManagedExclusive = 2,  // Host-managed non-shareable or mutable per-consumer asset.
    ClientBorrowed = 3,        // Reference borrowed from the client; detach-only, never released.
};

// Immutable logical key identifying a content asset and its variant.
// Non-equivalent variants (different variant_id or ownership_kind) never deduplicate.
struct AssetKey {
    std::uint64_t content_id = 0;
    std::uint64_t variant_id = 0;
    AssetOwnershipKind ownership_kind = AssetOwnershipKind::Unknown;

    constexpr bool IsValid() const noexcept {
        return content_id != 0 && ownership_kind != AssetOwnershipKind::Unknown;
    }

    constexpr bool IsShareable() const noexcept {
        return IsValid() && ownership_kind == AssetOwnershipKind::HostManagedShared;
    }

    constexpr bool operator==(const AssetKey& other) const noexcept {
        return content_id == other.content_id &&
               variant_id == other.variant_id &&
               ownership_kind == other.ownership_kind;
    }

    constexpr bool operator!=(const AssetKey& other) const noexcept { return !(*this == other); }

    constexpr bool operator<(const AssetKey& other) const noexcept {
        if (content_id != other.content_id) {
            return content_id < other.content_id;
        }
        if (variant_id != other.variant_id) {
            return variant_id < other.variant_id;
        }
        return static_cast<std::uint8_t>(ownership_kind) <
               static_cast<std::uint8_t>(other.ownership_kind);
    }
};

struct AssetKeyHash {
    std::size_t operator()(const AssetKey& key) const noexcept {
        std::uint64_t h = key.content_id * 0x9E3779B97F4A7C15ULL;
        h ^= key.variant_id + 0x9E3779B97F4A7C15ULL + (h << 6) + (h >> 2);
        h ^= static_cast<std::uint64_t>(key.ownership_kind) + 0x9E3779B97F4A7C15ULL +
             (h << 6) + (h >> 2);
        return static_cast<std::size_t>(h);
    }
};

// Monotonic identifier of one real load operation issued to an IAssetProvider.
// A new load after an irreversible cancellation always receives a strictly distinct id.
struct LoadOperationId {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0; }
    constexpr bool operator==(const LoadOperationId& other) const noexcept { return value == other.value; }
    constexpr bool operator!=(const LoadOperationId& other) const noexcept { return value != other.value; }
    constexpr bool operator<(const LoadOperationId& other) const noexcept { return value < other.value; }
};

struct LoadOperationIdHash {
    std::size_t operator()(const LoadOperationId& id) const noexcept {
        return static_cast<std::size_t>(id.value * 0x9E3779B97F4A7C15ULL);
    }
};

// Monotonic identifier of one consumer's pending interest in an operation.
struct ConsumerRequestId {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0; }
    constexpr bool operator==(const ConsumerRequestId& other) const noexcept { return value == other.value; }
    constexpr bool operator!=(const ConsumerRequestId& other) const noexcept { return value != other.value; }
    constexpr bool operator<(const ConsumerRequestId& other) const noexcept { return value < other.value; }
};

struct ConsumerRequestIdHash {
    std::size_t operator()(const ConsumerRequestId& id) const noexcept {
        return static_cast<std::size_t>(id.value * 0x9E3779B97F4A7C15ULL);
    }
};

// Opaque handle issued by an IAssetProvider (never interpreted by SharedAssets).
struct ProviderHandle {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0; }
    constexpr bool operator==(const ProviderHandle& other) const noexcept { return value == other.value; }
    constexpr bool operator!=(const ProviderHandle& other) const noexcept { return value != other.value; }
    constexpr bool operator<(const ProviderHandle& other) const noexcept { return value < other.value; }
};

// Monotonic identifier for a client-borrowed reference attachment (detach-only).
struct BorrowedRefId {
    std::uint64_t value = 0;

    constexpr bool IsValid() const noexcept { return value != 0; }
    constexpr bool operator==(const BorrowedRefId& other) const noexcept { return value == other.value; }
    constexpr bool operator!=(const BorrowedRefId& other) const noexcept { return value != other.value; }
    constexpr bool operator<(const BorrowedRefId& other) const noexcept { return value < other.value; }
};

struct BorrowedRefIdHash {
    std::size_t operator()(const BorrowedRefId& id) const noexcept {
        return static_cast<std::size_t>(id.value * 0x9E3779B97F4A7C15ULL);
    }
};

}  // namespace single_window::shared_assets::loading
