#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace single_window::adapters::sessions::dofus::secondary_compositor {

struct ShaderVec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

struct ShaderMat4 {
    std::array<float, 16> m{};
};

struct ShaderEnvEntry {
    enum class Kind : std::uint8_t {
        Float = 0,
        Vector = 1,
        Color = 2,
        Matrix = 3,
        Texture = 4,
        Keyword = 5,
    };
    Kind kind = Kind::Float;
    std::int32_t name_id = 0;
    std::uint32_t keyword_index = 0u;
    bool bool_value = false;
    float float_value = 0.0f;
    ShaderVec4 vec4_value{};
    ShaderMat4 mat4_value{};
    std::uintptr_t texture_weak_gchandle = 0u;
};

struct SlotSyncTime {
    bool captured = false;
    std::int32_t shader_id = 0;
    float offset = 0.0f;
};

// Owns per-slot captured global shader environment snapshots and sync-time offsets
// so background map loads can be captured without mutating live GPU state and replayed on focus.
template <std::size_t MaxSlots>
class MapEnvironmentStore final {
public:
    void RecordProperty(std::size_t slot, const ShaderEnvEntry& entry) {
        if (slot < MaxSlots) {
            snapshots_[slot].push_back(entry);
        }
    }

    void SetSyncTime(std::size_t slot, SlotSyncTime sync_time) noexcept {
        if (slot < MaxSlots) {
            sync_times_[slot] = sync_time;
        }
    }

    void ResetSyncTime(std::size_t slot) noexcept {
        if (slot < MaxSlots) {
            sync_times_[slot] = {};
        }
    }

    const std::vector<ShaderEnvEntry>& SnapshotOf(std::size_t slot) const noexcept {
        return snapshots_[slot];
    }

    const SlotSyncTime& SyncTimeOf(std::size_t slot) const noexcept {
        return sync_times_[slot];
    }

    template <typename FreeHandleFn>
    void ClearSnapshot(std::size_t slot, FreeHandleFn&& free_handle) noexcept {
        if (slot >= MaxSlots) {
            return;
        }
        for (auto& entry : snapshots_[slot]) {
            if (entry.kind == ShaderEnvEntry::Kind::Texture) {
                free_handle(entry.texture_weak_gchandle);
            }
        }
        snapshots_[slot].clear();
    }

    template <typename FreeHandleFn>
    void ClearAll(FreeHandleFn&& free_handle) noexcept {
        for (std::size_t i = 0u; i < MaxSlots; ++i) {
            ClearSnapshot(i, free_handle);
            sync_times_[i] = {};
        }
    }

private:
    std::array<std::vector<ShaderEnvEntry>, MaxSlots> snapshots_{};
    std::array<SlotSyncTime, MaxSlots> sync_times_{};
};

}  // namespace single_window::adapters::sessions::dofus::secondary_compositor
