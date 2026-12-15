#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace shared_engine {

// Attached to queue records, never to the objects they reference. Copies made by
// compaction and interrupted cleanup must preserve the identity of the record.
struct RetentionStamp {
    std::uint64_t serial = 0;
    std::uint32_t firstSecond = 0;
    std::uint32_t firstDrop = 0;
};

class RetentionSampler {
public:
    static constexpr std::size_t MaxDetails = 8;
    static constexpr std::uint32_t PeriodSeconds = 60;

    // A window can contain multiple drops. Only count observed windows, not GC cycles.
    bool BeginWindow(std::uint32_t seconds, bool hasDrop) noexcept {
        if (hasDrop) ++drops_;
        now_ = seconds;
        if (sampled_ && seconds - last_ < PeriodSeconds && !hasDrop) return false;
        sampled_ = true;
        last_ = seconds;
        return true;
    }

    template<class Queue, class Units, class Emit>
    void Report(const char* owner, Queue& queue, Units units, Emit emit) noexcept {
        std::array<Detail, MaxDetails> details{};
        std::size_t count = 0, overMinute = 0, overFive = 0;
        std::uint64_t total = 0;
        for (auto& entry : queue) {
            auto& stamp = entry.retention;
            if (!stamp.serial) stamp = {++serial_, now_, drops_};
            const auto age = now_ - stamp.firstSecond;
            const auto weight = static_cast<std::uint32_t>(units(entry));
            total += weight;
            if (age >= 60) ++overMinute;
            if (age >= 300) ++overFive;
            // Bounded insertion sort. Keep oldest observations, then largest
            // remaining counts, then serial order for deterministic ties.
            const Detail candidate{stamp.serial, age, drops_ - stamp.firstDrop, weight};
            if (count == MaxDetails && !Before(candidate, details.back())) continue;
            if (count < MaxDetails) ++count;
            auto i = count - 1;
            while (i && Before(candidate, details[i - 1])) {
                details[i] = details[i - 1];
                --i;
            }
            details[i] = candidate;
        }
        char line[768];
        int pos = std::snprintf(line, sizeof(line),
            "  RETENTION owner=%s t_s=%u entries=%zu units=%llu storage_b=%zu age60=%zu age300=%zu omitted=%zu ids=",
            owner, now_, queue.size(), static_cast<unsigned long long>(total),
            queue.capacity() * sizeof(typename Queue::value_type), overMinute, overFive, queue.size() - count);
        if (pos < 0 || static_cast<std::size_t>(pos) >= sizeof(line)) return;
        for (std::size_t i = 0; i < count; ++i) {
            const auto& d = details[i];
            const auto available = sizeof(line) - static_cast<std::size_t>(pos);
            const int n = std::snprintf(line + pos, available, "%s%llu:%u:%u:%u", i ? "," : "",
                static_cast<unsigned long long>(d.serial), d.age, d.drops, d.units);
            if (n < 0 || static_cast<std::size_t>(n) >= available) return;
            pos += n;
        }
        emit(line);
    }

private:
    struct Detail {
        std::uint64_t serial;
        std::uint32_t age, drops, units;
    };
    static bool Before(const Detail& a, const Detail& b) noexcept {
        if (a.age != b.age) return a.age > b.age;
        if (a.units != b.units) return a.units > b.units;
        return a.serial < b.serial;
    }
    std::uint64_t serial_ = 0;
    std::uint32_t now_ = 0, last_ = 0, drops_ = 0;
    bool sampled_ = false;
};

// Keep the largest managed collections in fixed storage to avoid render-thread allocations.
template<std::size_t MaxItems = 6>
class TopManagedCollections {
public:
    struct Entry {
        const char* name = nullptr;
        std::int64_t total = 0;
        std::int64_t maxSingle = 0;
    };

    void Reset() noexcept {
        count_ = 0;
        tracked_ = 0;
        sumAll_ = 0;
    }

    void Observe(const char* name, std::int64_t total, std::int64_t maxSingle) noexcept {
        if (!name || name[0] == '\0' || total < 0) return;
        ++tracked_;
        sumAll_ += total;
        if (total == 0) return;
        const Entry candidate{name, total, maxSingle};
        if (count_ == MaxItems && !Before(candidate, items_.back())) return;
        if (count_ < MaxItems) ++count_;
        auto i = count_ - 1;
        while (i && Before(candidate, items_[i - 1])) {
            items_[i] = items_[i - 1];
            --i;
        }
        items_[i] = candidate;
    }

    std::size_t Count() const noexcept { return count_; }
    std::size_t Tracked() const noexcept { return tracked_; }
    std::int64_t SumAll() const noexcept { return sumAll_; }
    const Entry& At(std::size_t i) const noexcept { return items_[i]; }

    void FormatTop(char* buffer, std::size_t size) const noexcept {
        if (!buffer || size == 0) return;
        buffer[0] = '\0';
        std::size_t pos = 0;
        for (std::size_t i = 0; i < count_; ++i) {
            const auto& e = items_[i];
            const int n = std::snprintf(buffer + pos, size - pos, "%s%s:%lld/%lld",
                i ? "," : "", e.name,
                static_cast<long long>(e.total), static_cast<long long>(e.maxSingle));
            if (n < 0 || static_cast<std::size_t>(n) >= size - pos) {
                buffer[pos] = '\0';
                break;
            }
            pos += static_cast<std::size_t>(n);
        }
    }

private:
    static bool Before(const Entry& a, const Entry& b) noexcept {
        if (a.total != b.total) return a.total > b.total;
        if (a.maxSingle != b.maxSingle) return a.maxSingle > b.maxSingle;
        return std::strcmp(a.name, b.name) < 0;
    }

    std::array<Entry, MaxItems> items_{};
    std::size_t count_ = 0;
    std::size_t tracked_ = 0;
    std::int64_t sumAll_ = 0;
};

// Count objects by runtime class without allocating on the render thread.
template<std::size_t MaxBuckets = 64, std::size_t TopItems = 6>
class ManagedTypeHistogram {
public:
    void Reset() noexcept {
        used_ = 0;
        overflow_ = 0;
    }

    void Add(const char* name) noexcept {
        if (!name || name[0] == '\0') name = "?";
        for (std::size_t i = 0; i < used_; ++i) {
            if (buckets_[i].name == name || std::strcmp(buckets_[i].name, name) == 0) {
                ++buckets_[i].count;
                return;
            }
        }
        if (used_ < MaxBuckets) {
            buckets_[used_++] = {name, 1};
        } else {
            ++overflow_;
        }
    }

    void FormatTop(char* buffer, std::size_t size) const noexcept {
        if (!buffer || size == 0) return;
        buffer[0] = '\0';
        std::array<Bucket, TopItems> top{};
        std::size_t topCount = 0;
        auto push = [&](const Bucket& candidate) {
            if (candidate.count <= 0) return;
            if (topCount == TopItems && !Before(candidate, top.back())) return;
            if (topCount < TopItems) ++topCount;
            auto i = topCount - 1;
            while (i && Before(candidate, top[i - 1])) {
                top[i] = top[i - 1];
                --i;
            }
            top[i] = candidate;
        };
        for (std::size_t i = 0; i < used_; ++i) push(buckets_[i]);
        if (overflow_ > 0) push({"other", overflow_});

        std::size_t pos = 0;
        for (std::size_t i = 0; i < topCount; ++i) {
            const int n = std::snprintf(buffer + pos, size - pos, "%s%s:%lld",
                i ? "," : "", top[i].name, static_cast<long long>(top[i].count));
            if (n < 0 || static_cast<std::size_t>(n) >= size - pos) {
                buffer[pos] = '\0';
                break;
            }
            pos += static_cast<std::size_t>(n);
        }
    }

private:
    struct Bucket {
        const char* name = nullptr;
        std::int64_t count = 0;
    };
    static bool Before(const Bucket& a, const Bucket& b) noexcept {
        if (a.count != b.count) return a.count > b.count;
        return std::strcmp(a.name, b.name) < 0;
    }

    std::array<Bucket, MaxBuckets> buckets_{};
    std::size_t used_ = 0;
    std::int64_t overflow_ = 0;
};

} // namespace shared_engine
