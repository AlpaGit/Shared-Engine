#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace shared_engine {

class AudioEventHistory {
public:
    static constexpr std::size_t capacity = 24;

    AudioEventHistory() = default;
    AudioEventHistory(const AudioEventHistory&) = delete;
    AudioEventHistory& operator=(const AudioEventHistory&) = delete;

    template <typename Matches>
    bool SuppressDuplicate(int session, std::uint64_t nowMs, std::uint64_t maxAgeMs, Matches matches) {
        for (auto& entry : entries_) {
            if (!entry.guid || entry.session == session || nowMs - entry.seenAt >= maxAgeMs) continue;
            if (matches(entry.guid)) {
                // Refresh the source event so a burst across several windows stays deduplicated.
                entry.seenAt = nowMs;
                return true;
            }
        }
        return false;
    }

    // Accepts an already retained handle and returns the evicted handle to its owner.
    [[nodiscard]] void* Remember(int session, std::uint64_t nowMs, void* retainedGuid) noexcept {
        if (!retainedGuid) return nullptr;
        auto& entry = entries_[next_];
        void* evicted = entry.guid;
        entry = {retainedGuid, nowMs, session};
        next_ = (next_ + 1) % entries_.size();
        return evicted;
    }

    template <typename Release>
    void ForgetSession(int session, Release release) {
        for (auto& entry : entries_) {
            if (entry.guid && entry.session == session) release(std::exchange(entry.guid, nullptr));
        }
    }

    template <typename Release>
    void Clear(Release release) {
        for (auto& entry : entries_) {
            if (entry.guid) release(std::exchange(entry.guid, nullptr));
        }
        next_ = 0;
    }

private:
    struct Entry {
        void* guid;
        std::uint64_t seenAt;
        int session;
    };

    std::array<Entry, capacity> entries_{};
    std::size_t next_ = 0;
};

} // namespace shared_engine
