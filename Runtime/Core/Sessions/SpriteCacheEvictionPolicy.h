#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace single_window::core::sessions {

inline constexpr std::uint64_t kSpriteSweepIntervalMs = 60'000ull;   // 60 s
inline constexpr std::uint64_t kSpriteGraceMs = 300'000ull;          // 5 min
inline constexpr std::size_t kSpriteMaxPeriodicEvictions = 64u;
inline constexpr std::size_t kSpriteMaxImmediateEvictions = 512u;
inline constexpr std::size_t kSpriteWarmFloorPerSession = 64u;
inline constexpr std::size_t kSpriteWarmFloorMax = 192u;

constexpr std::size_t ComputeSpriteCacheWarmFloor(std::size_t active_sessions) noexcept {
    if (active_sessions > kSpriteWarmFloorMax / kSpriteWarmFloorPerSession) return kSpriteWarmFloorMax;
    return std::max<std::size_t>(active_sessions, 1u) * kSpriteWarmFloorPerSession;
}

// Tracks unused cached sprite identities across sweeps and selects oldest entries eligible
// for eviction once they remain unreferenced for grace_ms while keeping a warm floor.
class UnusedSpriteTracker final {
public:
    void Reset() noexcept { unused_since_ms_.clear(); }
    std::size_t TrackedCount() const noexcept { return unused_since_ms_.size(); }

    void ObserveAndSelectExpired(
        const std::vector<std::uintptr_t>& current_unused,
        std::size_t total_active_entries,
        std::size_t warm_floor,
        std::uint64_t now_ms,
        std::uint64_t grace_ms,
        std::size_t max_evictions,
        std::vector<std::uintptr_t>& out_evict) {
        out_evict.clear();
        if (total_active_entries <= warm_floor || current_unused.empty()) {
            unused_since_ms_.clear();
            return;
        }

        std::vector<std::uintptr_t> sorted_unused = current_unused;
        std::sort(sorted_unused.begin(), sorted_unused.end());
        sorted_unused.erase(std::unique(sorted_unused.begin(), sorted_unused.end()), sorted_unused.end());

        // Drop previously tracked sprites that became referenced again or disappeared.
        for (auto it = unused_since_ms_.begin(); it != unused_since_ms_.end();) {
            if (!std::binary_search(sorted_unused.begin(), sorted_unused.end(), it->first)) {
                it = unused_since_ms_.erase(it);
            } else {
                ++it;
            }
        }

        for (std::uintptr_t id : sorted_unused) {
            if (id != 0u) unused_since_ms_.emplace(id, now_ms);
        }

        // A zero budget pauses eviction, not observation of renewed references.
        if (max_evictions == 0u) return;
        const std::size_t allowed = std::min(max_evictions, total_active_entries - warm_floor);
        std::vector<std::pair<std::uint64_t, std::uintptr_t>> eligible;
        eligible.reserve(unused_since_ms_.size());
        for (const auto& [id, since] : unused_since_ms_) {
            if (grace_ms == 0u || (now_ms >= since && (now_ms - since) >= grace_ms)) {
                eligible.emplace_back(since, id);
            }
        }
        if (eligible.empty()) {
            return;
        }
        std::sort(eligible.begin(), eligible.end());
        const std::size_t count = std::min(allowed, eligible.size());
        out_evict.reserve(count);
        for (std::size_t i = 0u; i < count; ++i) {
            out_evict.push_back(eligible[i].second);
            unused_since_ms_.erase(eligible[i].second);
        }
        std::sort(out_evict.begin(), out_evict.end());
    }

private:
    std::unordered_map<std::uintptr_t, std::uint64_t> unused_since_ms_{};
};

}  // namespace single_window::core::sessions
