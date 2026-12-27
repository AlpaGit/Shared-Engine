#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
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

    // Computes a deterministic 64-bit FNV-1a signature of the slot's captured global
    // shader environment + sync time. Returns 0 when empty (never deduplicated).
    template <typename ResolveHandleFn>
    std::uint64_t ComputeSignature(std::size_t slot, ResolveHandleFn&& resolve_handle) const noexcept {
        if (slot >= MaxSlots) {
            return 0u;
        }
        const auto& snap = snapshots_[slot];
        const auto& st = sync_times_[slot];
        if (snap.empty() && !st.captured) {
            return 0u;
        }
        std::uint64_t h = 14695981039346656037ull;
        auto mix_bytes = [&h](const void* data, std::size_t len) noexcept {
            const auto* p = static_cast<const std::uint8_t*>(data);
            for (std::size_t i = 0u; i < len; ++i) {
                h ^= static_cast<std::uint64_t>(p[i]);
                h *= 1099511628211ull;
            }
        };
        const std::size_t count = snap.size();
        mix_bytes(&count, sizeof(count));
        for (const auto& e : snap) {
            mix_bytes(&e.kind, sizeof(e.kind));
            mix_bytes(&e.name_id, sizeof(e.name_id));
            switch (e.kind) {
                case ShaderEnvEntry::Kind::Float:
                    mix_bytes(&e.float_value, sizeof(e.float_value));
                    break;
                case ShaderEnvEntry::Kind::Vector:
                case ShaderEnvEntry::Kind::Color:
                    mix_bytes(&e.vec4_value, sizeof(e.vec4_value));
                    break;
                case ShaderEnvEntry::Kind::Matrix:
                    mix_bytes(&e.mat4_value, sizeof(e.mat4_value));
                    break;
                case ShaderEnvEntry::Kind::Texture: {
                    const std::uintptr_t ptr = reinterpret_cast<std::uintptr_t>(
                        resolve_handle(e.texture_weak_gchandle));
                    mix_bytes(&ptr, sizeof(ptr));
                    break;
                }
                case ShaderEnvEntry::Kind::Keyword:
                    mix_bytes(&e.keyword_index, sizeof(e.keyword_index));
                    mix_bytes(&e.bool_value, sizeof(e.bool_value));
                    break;
            }
        }
        mix_bytes(&st.captured, sizeof(st.captured));
        if (st.captured) {
            mix_bytes(&st.shader_id, sizeof(st.shader_id));
            mix_bytes(&st.offset, sizeof(st.offset));
        }
        return h == 0u ? 1u : h;
    }

    // Exact element-by-element equality check between two slots' captured environments
    // to eliminate any possibility of hash collisions before skipping GPU shader replay.
    template <typename ResolveHandleFn>
    bool HasIdenticalEnvironment(
        std::size_t slot_a,
        std::size_t slot_b,
        ResolveHandleFn&& resolve_handle) const noexcept {
        if (slot_a >= MaxSlots || slot_b >= MaxSlots) {
            return false;
        }
        const auto& a = snapshots_[slot_a];
        const auto& b = snapshots_[slot_b];
        const auto& sta = sync_times_[slot_a];
        const auto& stb = sync_times_[slot_b];
        if (a.size() != b.size() || sta.captured != stb.captured) {
            return false;
        }
        if (sta.captured) {
            if (sta.shader_id != stb.shader_id ||
                std::memcmp(&sta.offset, &stb.offset, sizeof(sta.offset)) != 0) {
                return false;
            }
        }
        for (std::size_t i = 0u; i < a.size(); ++i) {
            if (a[i].kind != b[i].kind || a[i].name_id != b[i].name_id) {
                return false;
            }
            switch (a[i].kind) {
                case ShaderEnvEntry::Kind::Float:
                    if (std::memcmp(&a[i].float_value, &b[i].float_value, sizeof(float)) != 0) {
                        return false;
                    }
                    break;
                case ShaderEnvEntry::Kind::Vector:
                case ShaderEnvEntry::Kind::Color:
                    if (std::memcmp(&a[i].vec4_value, &b[i].vec4_value, sizeof(ShaderVec4)) != 0) {
                        return false;
                    }
                    break;
                case ShaderEnvEntry::Kind::Matrix:
                    if (std::memcmp(&a[i].mat4_value, &b[i].mat4_value, sizeof(ShaderMat4)) != 0) {
                        return false;
                    }
                    break;
                case ShaderEnvEntry::Kind::Texture:
                    if (resolve_handle(a[i].texture_weak_gchandle) !=
                        resolve_handle(b[i].texture_weak_gchandle)) {
                        return false;
                    }
                    break;
                case ShaderEnvEntry::Kind::Keyword:
                    if (a[i].keyword_index != b[i].keyword_index ||
                        a[i].bool_value != b[i].bool_value) {
                        return false;
                    }
                    break;
            }
        }
        return true;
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
