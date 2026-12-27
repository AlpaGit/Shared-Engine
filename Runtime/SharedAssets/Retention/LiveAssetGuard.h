#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace single_window::shared_assets::retention {

enum class LiveReleaseDecision : std::uint8_t {
    ReleaseImmediately = 0,
    DeferFirst = 1,
    ReleaseExcessDuplicate = 2,
};

struct DeferredLiveAsset {
    std::uintptr_t asset_key = 0u;
    std::uintptr_t tracking_handle = 0u;
    std::uintptr_t release_tag = 0u;
};

// Portable retention guard preventing shared cache eviction from releasing an asset
// that is still actively referenced by another session. Defers at most one release
// per (asset, release_tag) so repeated evictions never leak references, and emits
// deferred entries once no active session references them or on full shutdown.
class LiveAssetGuard {
public:
    void BeginCleanup() noexcept { ++cleanup_depth_; }
    void EndCleanup() noexcept {
        if (cleanup_depth_ > 0u) {
            --cleanup_depth_;
        }
    }
    bool InCleanup() const noexcept { return cleanup_depth_ > 0u; }

    void SetLiveAssets(std::vector<std::uintptr_t> keys) {
        live_assets_.swap(keys);
        live_assets_.erase(
            std::remove(live_assets_.begin(), live_assets_.end(), static_cast<std::uintptr_t>(0u)),
            live_assets_.end());
        std::sort(live_assets_.begin(), live_assets_.end());
        live_assets_.erase(std::unique(live_assets_.begin(), live_assets_.end()), live_assets_.end());
    }

    void ClearLiveAssets() noexcept { live_assets_.clear(); }

    bool IsLive(std::uintptr_t asset_key) const noexcept {
        if (asset_key == 0u || live_assets_.empty()) {
            return false;
        }
        return std::binary_search(live_assets_.begin(), live_assets_.end(), asset_key);
    }

    template <typename ResolveKeyFn>
    LiveReleaseDecision DecideRelease(
        std::uintptr_t asset_key,
        std::uintptr_t release_tag,
        ResolveKeyFn&& resolve_key) const noexcept {
        if (!InCleanup() || asset_key == 0u || !IsLive(asset_key)) {
            return LiveReleaseDecision::ReleaseImmediately;
        }
        for (const auto& entry : deferred_) {
            if (entry.release_tag != release_tag) {
                continue;
            }
            const std::uintptr_t live_key = entry.tracking_handle != 0u
                ? resolve_key(entry.tracking_handle)
                : entry.asset_key;
            if (live_key == asset_key) {
                return LiveReleaseDecision::ReleaseExcessDuplicate;
            }
        }
        return LiveReleaseDecision::DeferFirst;
    }

    void RecordDeferred(
        std::uintptr_t asset_key,
        std::uintptr_t tracking_handle,
        std::uintptr_t release_tag) {
        if (asset_key == 0u) {
            return;
        }
        deferred_.push_back({asset_key, tracking_handle, release_tag});
    }

    template <typename ResolveKeyFn>
    std::vector<DeferredLiveAsset> ExtractReleasable(
        ResolveKeyFn&& resolve_key,
        bool force_all = false) {
        std::vector<DeferredLiveAsset> releasable;
        if (deferred_.empty()) {
            return releasable;
        }
        std::size_t write = 0u;
        for (std::size_t i = 0u; i < deferred_.size(); ++i) {
            auto entry = deferred_[i];
            const std::uintptr_t resolved_key = entry.tracking_handle != 0u
                ? resolve_key(entry.tracking_handle)
                : entry.asset_key;
            if (force_all || resolved_key == 0u || !IsLive(resolved_key)) {
                entry.asset_key = resolved_key;
                releasable.push_back(entry);
            } else {
                entry.asset_key = resolved_key;
                if (write != i) {
                    deferred_[write] = entry;
                }
                ++write;
            }
        }
        deferred_.resize(write);
        return releasable;
    }

    std::size_t DeferredCount() const noexcept { return deferred_.size(); }
    std::size_t LiveCount() const noexcept { return live_assets_.size(); }

private:
    std::size_t cleanup_depth_ = 0u;
    std::vector<std::uintptr_t> live_assets_{};
    std::vector<DeferredLiveAsset> deferred_{};
};

}  // namespace single_window::shared_assets::retention
