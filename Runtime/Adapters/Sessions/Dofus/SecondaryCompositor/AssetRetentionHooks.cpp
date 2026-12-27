#include "Runtime/Adapters/Sessions/Dofus/SecondaryCompositorBootstrap.h"

#include <cstring>
#include <vector>

namespace single_window::adapters::sessions::dofus {

bool SecondaryCompositorBootstrap::HasSecondarySlotSpawned() const noexcept {
    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        if (slots_[i].spawned) {
            return true;
        }
    }
    return false;
}

void* SecondaryCompositorBootstrap::EnsureScratchRootList() noexcept {
    if (scratch_root_list_gchandle_ != 0u) {
        if (void* existing = ResolveHandle(scratch_root_list_gchandle_)) {
            return existing;
        }
        FreeHandle(scratch_root_list_gchandle_);
    }
    const auto& ar = bindings_.asset_retention;
    if (!bindings_.object_new || !bindings_.runtime_invoke || !bindings_.gchandle_new ||
        !ar.game_object_list_class || !ar.game_object_list_ctor) {
        return nullptr;
    }
    void* list_obj = bindings_.object_new(ar.game_object_list_class);
    if (list_obj == nullptr) {
        return nullptr;
    }
    void* exc = nullptr;
    bindings_.runtime_invoke(ar.game_object_list_ctor, list_obj, nullptr, &exc);
    if (exc != nullptr) {
        return nullptr;
    }
    scratch_root_list_gchandle_ = bindings_.gchandle_new(list_obj, false);
    return scratch_root_list_gchandle_ != 0u ? list_obj : nullptr;
}

void SecondaryCompositorBootstrap::CollectSceneAnimatedAssets(
    std::int32_t scene_handle,
    std::vector<std::uintptr_t>& out) {
    const auto& ar = bindings_.asset_retention;
    if (scene_handle == 0 || !ar.ready || !ar.animator2d_class ||
        !ar.scene_is_valid || !ar.scene_is_loaded || !ar.scene_get_root_count ||
        !ar.scene_get_root_game_objects || !ar.game_object_list_get_count ||
        !ar.game_object_list_get_item || !ar.game_object_list_clear ||
        !bindings_.get_components_in_children || !bindings_.class_get_type ||
        !bindings_.type_get_object || !bindings_.array_length || !bindings_.field_get_value) {
        return;
    }
    std::int32_t scene_copy = scene_handle;
    if (!ar.scene_is_valid(&scene_copy, nullptr) || !ar.scene_is_loaded(&scene_copy, nullptr)) {
        return;
    }
    if (ar.scene_get_root_count(&scene_copy, nullptr) <= 0) {
        return;
    }
    void* root_list = EnsureScratchRootList();
    if (root_list == nullptr) {
        return;
    }
    const void* anim_type = bindings_.class_get_type(ar.animator2d_class);
    void* anim_sys_type = anim_type ? bindings_.type_get_object(anim_type) : nullptr;
    if (anim_sys_type == nullptr) {
        return;
    }

    ar.game_object_list_clear(root_list, ar.game_object_list_clear_mi);
    ar.scene_get_root_game_objects(&scene_copy, root_list, nullptr);
    const std::int32_t root_count =
        ar.game_object_list_get_count(root_list, ar.game_object_list_get_count_mi);
    for (std::int32_t i = 0; i < root_count; ++i) {
        void* root_go = ar.game_object_list_get_item(root_list, i, ar.game_object_list_get_item_mi);
        if (root_go == nullptr || (bindings_.object_is_alive && !bindings_.object_is_alive(root_go, nullptr))) {
            continue;
        }
        void* anim_arr = bindings_.get_components_in_children(root_go, anim_sys_type, true, nullptr);
        if (anim_arr == nullptr) {
            continue;
        }
        const std::uint32_t anim_count = bindings_.array_length(anim_arr);
        const auto* anim_base = static_cast<const std::uint8_t*>(anim_arr) + bindings_.array_header_bytes;
        for (std::uint32_t j = 0u; j < anim_count; ++j) {
            void* anim = nullptr;
            std::memcpy(&anim, anim_base + j * sizeof(void*), sizeof(void*));
            if (anim == nullptr || (bindings_.object_is_alive && !bindings_.object_is_alive(anim, nullptr))) {
                continue;
            }
            for (void* ref_field : ar.animator_asset_ref_fields) {
                void* asset = nullptr;
                bindings_.field_get_value(anim, ref_field, &asset);
                if (asset != nullptr) {
                    out.push_back(reinterpret_cast<std::uintptr_t>(asset));
                }
            }
            if (ar.skins_list_items_field != nullptr && ar.skins_list_size_field != nullptr) {
                for (void* list_field : ar.animator_skin_list_fields) {
                    void* skins_list = nullptr;
                    bindings_.field_get_value(anim, list_field, &skins_list);
                    if (skins_list == nullptr) {
                        continue;
                    }
                    std::int32_t size = 0;
                    void* items = nullptr;
                    bindings_.field_get_value(skins_list, ar.skins_list_size_field, &size);
                    bindings_.field_get_value(skins_list, ar.skins_list_items_field, &items);
                    if (size <= 0 || items == nullptr) {
                        continue;
                    }
                    const std::uint32_t cap = bindings_.array_length(items);
                    const std::uint32_t count =
                        static_cast<std::uint32_t>(size) <= cap ? static_cast<std::uint32_t>(size) : cap;
                    const auto* elems = static_cast<const std::uint8_t*>(items) + bindings_.array_header_bytes;
                    for (std::uint32_t k = 0u; k < count; ++k) {
                        void* skin = nullptr;
                        std::memcpy(&skin, elems + k * sizeof(void*), sizeof(void*));
                        if (skin != nullptr) {
                            out.push_back(reinterpret_cast<std::uintptr_t>(skin));
                        }
                    }
                }
            }
        }
    }
    ar.game_object_list_clear(root_list, ar.game_object_list_clear_mi);
}

void SecondaryCompositorBootstrap::PrepareLiveAnimatedAssets(bool force_rescan) {
    const auto& ar = bindings_.asset_retention;
    if (!resolved_ || !ar.ready) {
        live_asset_guard_.ClearLiveAssets();
        live_animated_assets_frame_ = -1;
        return;
    }
    const std::int32_t frame = ar.time_get_frame_count ? ar.time_get_frame_count(nullptr) : -1;
    if (!force_rescan && frame >= 0 && frame == live_animated_assets_frame_) {
        return;
    }
    std::vector<std::uintptr_t> live_keys;
    live_keys.reserve(128u);
    if (primary_scene_handle_ != 0) {
        CollectSceneAnimatedAssets(primary_scene_handle_, live_keys);
    }
    for (std::size_t i = 1u; i < kMaxSlots; ++i) {
        if (slots_[i].spawned && slots_[i].view.scene_handle != 0) {
            CollectSceneAnimatedAssets(slots_[i].view.scene_handle, live_keys);
        }
    }
    live_asset_guard_.SetLiveAssets(std::move(live_keys));
    live_animated_assets_frame_ = frame;
}

void* SecondaryCompositorBootstrap::HandleCleanAnimatedDefinitions(
    void* cache, CleanAnimatedDefsFn fallback, const void* method_info) {
    if (fallback == nullptr) {
        return nullptr;
    }
    if (!resolved_ || !IsCurrentThreadMain() || !bindings_.asset_retention.ready ||
        (!HasSecondarySlotSpawned() && live_asset_guard_.DeferredCount() == 0u)) {
        return fallback(cache, method_info);
    }
    PrepareLiveAnimatedAssets(false);
    ++asset_retention_stats_.cleanups_guarded;
    struct CleanupGuard {
        shared_assets::retention::LiveAssetGuard& guard;
        explicit CleanupGuard(shared_assets::retention::LiveAssetGuard& g) noexcept : guard(g) {
            guard.BeginCleanup();
        }
        ~CleanupGuard() noexcept { guard.EndCleanup(); }
    };
    void* result = nullptr;
    {
        CleanupGuard guard(live_asset_guard_);
        result = fallback(cache, method_info);
    }
    PurgeDeferredAnimatedAssets(false);
    return result;
}

void SecondaryCompositorBootstrap::HandleCleanAnimatedSkins(
    void* cache, ServiceCallback fallback, const void* method_info) {
    if (fallback == nullptr) {
        return;
    }
    if (!resolved_ || !IsCurrentThreadMain() || !bindings_.asset_retention.ready ||
        (!HasSecondarySlotSpawned() && live_asset_guard_.DeferredCount() == 0u)) {
        fallback(cache, method_info);
        return;
    }
    PrepareLiveAnimatedAssets(false);
    ++asset_retention_stats_.cleanups_guarded;
    struct CleanupGuard {
        shared_assets::retention::LiveAssetGuard& guard;
        explicit CleanupGuard(shared_assets::retention::LiveAssetGuard& g) noexcept : guard(g) {
            guard.BeginCleanup();
        }
        ~CleanupGuard() noexcept { guard.EndCleanup(); }
    };
    {
        CleanupGuard guard(live_asset_guard_);
        fallback(cache, method_info);
    }
    PurgeDeferredAnimatedAssets(false);
}

void SecondaryCompositorBootstrap::HandleReleaseLiveAnimatedAsset(
    void* asset, ServiceCallback fallback, const void* method_info) {
    if (fallback == nullptr) {
        return;
    }
    if (!resolved_ || !IsCurrentThreadMain() || asset == nullptr || !live_asset_guard_.InCleanup()) {
        fallback(asset, method_info);
        return;
    }
    const auto key = reinterpret_cast<std::uintptr_t>(asset);
    const auto tag = reinterpret_cast<std::uintptr_t>(method_info);
    const auto decision = live_asset_guard_.DecideRelease(
        key, tag, [this](std::uintptr_t h) noexcept -> std::uintptr_t {
            return reinterpret_cast<std::uintptr_t>(ResolveHandle(h));
        });
    if (decision == shared_assets::retention::LiveReleaseDecision::DeferFirst) {
        std::uintptr_t handle = AllocCallbackTrackingHandle(asset);
        if (handle == 0u && bindings_.gchandle_new != nullptr) {
            handle = bindings_.gchandle_new(asset, false);
        }
        if (handle != 0u) {
            live_asset_guard_.RecordDeferred(key, handle, tag);
            ++asset_retention_stats_.live_assets_protected;
            return;
        }
    } else if (decision == shared_assets::retention::LiveReleaseDecision::ReleaseExcessDuplicate) {
        ++asset_retention_stats_.excess_duplicates_released;
    }
    fallback(asset, method_info);
}

void SecondaryCompositorBootstrap::PurgeDeferredAnimatedAssets(
    bool force_all,
    ServiceCallback release_override) {
    if (purging_deferred_animated_assets_ || live_asset_guard_.DeferredCount() == 0u) {
        return;
    }
    ServiceCallback release_fn = release_override;
    if (release_fn == nullptr) {
        if (void* tramp = detour_release_live_animated_asset_.Trampoline(); tramp != nullptr) {
            std::memcpy(&release_fn, &tramp, sizeof(release_fn));
        }
    }
    if (!force_all && release_fn == nullptr) {
        return;
    }
    struct PurgeGuard {
        bool& active;
        explicit PurgeGuard(bool& a) noexcept : active(a) { active = true; }
        ~PurgeGuard() noexcept { active = false; }
    } purge_guard(purging_deferred_animated_assets_);

    const auto batch = live_asset_guard_.ExtractReleasable(
        [this](std::uintptr_t h) noexcept -> std::uintptr_t {
            return reinterpret_cast<std::uintptr_t>(ResolveHandle(h));
        },
        force_all);
    for (auto entry : batch) {
        void* obj = reinterpret_cast<void*>(entry.asset_key);
        if (obj != nullptr && release_fn != nullptr &&
            (!bindings_.object_is_alive || bindings_.object_is_alive(obj, nullptr))) {
            try {
                release_fn(obj, reinterpret_cast<const void*>(entry.release_tag));
                ++asset_retention_stats_.deferred_assets_released;
            } catch (...) {
            }
        }
        FreeHandle(entry.tracking_handle);
    }
}

std::size_t SecondaryCompositorBootstrap::PurgeIdleDeferredAnimatedAssets(
    ServiceCallback release_override) {
    if (!resolved_ || !IsCurrentThreadMain() || !bindings_.asset_retention.ready ||
        live_asset_guard_.DeferredCount() == 0u) {
        return 0u;
    }
    const std::size_t before = live_asset_guard_.DeferredCount();
    PrepareLiveAnimatedAssets(true);
    PurgeDeferredAnimatedAssets(false, release_override);
    const std::size_t after = live_asset_guard_.DeferredCount();
    return before >= after ? (before - after) : 0u;
}

void SecondaryCompositorBootstrap::ReleaseAllDeferredAnimatedAssets() noexcept {
    // On teardown/uninstall, release GC handles without invoking managed Addressables code
    // if hooks are already being dismantled.
    const auto remaining = live_asset_guard_.ExtractReleasable(
        [this](std::uintptr_t h) noexcept -> std::uintptr_t {
            return reinterpret_cast<std::uintptr_t>(ResolveHandle(h));
        },
        true);
    for (auto entry : remaining) {
        FreeHandle(entry.tracking_handle);
    }
    live_asset_guard_.ClearLiveAssets();
    live_animated_assets_frame_ = -1;
    FreeHandle(scratch_root_list_gchandle_);
}

}  // namespace single_window::adapters::sessions::dofus
