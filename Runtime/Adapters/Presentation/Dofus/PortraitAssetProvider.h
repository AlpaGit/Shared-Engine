#pragma once

#include <cstdint>
#include <functional>
#include <unordered_map>

#include "Runtime/SharedAssets/Loading/AssetProvider.h"

namespace single_window::adapters::presentation::dofus {

// Stable content IDs for shared read-only Inventory showcase textures managed via SharedAssetHost.
inline constexpr std::uint64_t kShowcaseAssetPedestal = 1001u;
inline constexpr std::uint64_t kShowcaseAssetPedestalFallback = 1002u;
inline constexpr std::uint64_t kShowcaseAssetGlow = 1003u;
inline constexpr std::uint64_t kShowcaseAssetRadial = 1004u;
inline constexpr std::uint64_t kShowcaseAssetLight = 1005u;

// Concrete IAssetProvider backing SharedAssetHost for shared read-only UI showcase
// textures (Inventory pedestal, glow, radial aura, volumetric light rays).
// Deduplicates handles per AssetKey, pins loaded managed Texture2D objects via GC handles
// only while at least one consumer holds a lease, and frees handles deterministically when
// SharedAssetHost issues ReleaseHandle.
class PortraitAssetProvider final : public shared_assets::loading::IAssetProvider {
public:
    using TextureResolver = std::function<void*(std::uint64_t content_id)>;
    using GcHandleNewFn = std::uintptr_t (*)(void* obj, bool pinned);
    using GcHandleGetFn = void* (*)(std::uintptr_t handle);
    using GcHandleFreeFn = void (*)(std::uintptr_t handle);

    void BindRuntime(
        TextureResolver resolver,
        GcHandleNewFn gchandle_new,
        GcHandleGetFn gchandle_get,
        GcHandleFreeFn gchandle_free) noexcept;

    void ClearRuntime() noexcept;

    void* ResolveTextureObject(shared_assets::loading::ProviderHandle handle) const noexcept;

    std::size_t ActiveHandleCount() const noexcept { return handles_.size(); }
    std::uint64_t LoadsStarted() const noexcept { return loads_started_; }
    std::uint64_t ReleasesExecuted() const noexcept { return releases_executed_; }

    // IAssetProvider
    bool SupportsCancellation() const noexcept override { return false; }
    shared_assets::loading::ProviderStartResult StartLoad(
        shared_assets::loading::LoadOperationId operation_id,
        const shared_assets::loading::AssetKey& key) override;
    void CancelLoad(shared_assets::loading::LoadOperationId operation_id) override;
    shared_assets::loading::ProviderReleaseOutcome ReleaseHandle(
        shared_assets::loading::LoadOperationId operation_id,
        shared_assets::loading::ProviderHandle handle,
        bool is_derived_instance) override;

private:
    TextureResolver resolver_{};
    GcHandleNewFn gchandle_new_ = nullptr;
    GcHandleGetFn gchandle_get_ = nullptr;
    GcHandleFreeFn gchandle_free_ = nullptr;
    std::uint64_t next_handle_id_ = 1u;
    std::unordered_map<std::uint64_t, std::uintptr_t> handles_{};
    std::uint64_t loads_started_ = 0u;
    std::uint64_t releases_executed_ = 0u;
};

}  // namespace single_window::adapters::presentation::dofus
