#include "Runtime/Adapters/Presentation/Dofus/PortraitAssetProvider.h"

#include <utility>

namespace single_window::adapters::presentation::dofus {

void PortraitAssetProvider::BindRuntime(
    TextureResolver resolver,
    GcHandleNewFn gchandle_new,
    GcHandleGetFn gchandle_get,
    GcHandleFreeFn gchandle_free) noexcept {
    resolver_ = std::move(resolver);
    gchandle_new_ = gchandle_new;
    gchandle_get_ = gchandle_get;
    gchandle_free_ = gchandle_free;
}

void PortraitAssetProvider::ClearRuntime() noexcept {
    if (gchandle_free_ != nullptr) {
        for (const auto& [id, gch] : handles_) {
            if (gch != 0u) {
                gchandle_free_(gch);
            }
        }
    }
    handles_.clear();
    resolver_ = {};
    gchandle_new_ = nullptr;
    gchandle_get_ = nullptr;
    gchandle_free_ = nullptr;
}

void* PortraitAssetProvider::ResolveTextureObject(
    shared_assets::loading::ProviderHandle handle) const noexcept {
    if (!handle.IsValid() || gchandle_get_ == nullptr) {
        return nullptr;
    }
    auto it = handles_.find(handle.value);
    if (it == handles_.end() || it->second == 0u) {
        return nullptr;
    }
    return gchandle_get_(it->second);
}

shared_assets::loading::ProviderStartResult PortraitAssetProvider::StartLoad(
    shared_assets::loading::LoadOperationId,
    const shared_assets::loading::AssetKey& key) {
    shared_assets::loading::ProviderStartResult res{};
    ++loads_started_;
    if (!resolver_ || gchandle_new_ == nullptr || !key.IsValid()) {
        res.status = shared_assets::loading::ProviderStartStatus::FailedSynchronously;
        return res;
    }
    void* obj = resolver_(key.content_id);
    if (obj == nullptr) {
        res.status = shared_assets::loading::ProviderStartStatus::FailedSynchronously;
        return res;
    }
    const std::uintptr_t gch = gchandle_new_(obj, false);
    if (gch == 0u) {
        res.status = shared_assets::loading::ProviderStartStatus::FailedSynchronously;
        return res;
    }
    const std::uint64_t id = next_handle_id_++;
    handles_[id] = gch;
    res.status = shared_assets::loading::ProviderStartStatus::CompletedSynchronously;
    res.immediate_handle = shared_assets::loading::ProviderHandle{id};
    return res;
}

void PortraitAssetProvider::CancelLoad(shared_assets::loading::LoadOperationId) {}

shared_assets::loading::ProviderReleaseOutcome PortraitAssetProvider::ReleaseHandle(
    shared_assets::loading::LoadOperationId,
    shared_assets::loading::ProviderHandle handle,
    bool) {
    ++releases_executed_;
    if (!handle.IsValid()) {
        return shared_assets::loading::ProviderReleaseOutcome::Completed;
    }
    auto it = handles_.find(handle.value);
    if (it != handles_.end()) {
        if (it->second != 0u && gchandle_free_ != nullptr) {
            gchandle_free_(it->second);
        }
        handles_.erase(it);
    }
    return shared_assets::loading::ProviderReleaseOutcome::Completed;
}

}  // namespace single_window::adapters::presentation::dofus
