#include "runtime/performance_metrics.h"
#include "runtime/frame_diagnostics.h"
#include "test_check.h"
#include <vector>

namespace {

using shared_engine::FrameTimes;
using shared_engine::MeasureCpu;

void CompareWithFullSort(FrameTimes& times, std::vector<std::uint32_t> samples) {
    std::uint64_t elapsed = 0;
    for (auto us : samples) {
        CHECK(elapsed < FrameTimes::WindowUs);
        times.Add(us);
        elapsed += us;
    }
    const auto result = times.Finish();
    std::sort(samples.begin(), samples.end());
    CHECK(result.p50 == samples[(samples.size() - 1) * 50 / 100]);
    CHECK(result.p95 == samples[(samples.size() - 1) * 95 / 100]);
    CHECK(result.p99 == samples[(samples.size() - 1) * 99 / 100]);
}

void CheckFrameTimes() {
    static_assert(sizeof(FrameTimes) <= 20 * 1024);
    FrameTimes times;
    CHECK(times.Finish().p99 == 0);
    CompareWithFullSort(times, {FrameTimes::WindowUs});
    CompareWithFullSort(times, {0, 2047, 2048, 2049, 2047, 0});
    CompareWithFullSort(times, std::vector<std::uint32_t>(FrameTimes::WindowUs / 2048 + 1, 2048));
    // A missed reporting deadline must not publish the retained prefix as if
    // it described the entire interval, or poison the next valid measurement.
    for (unsigned i = 0; i < FrameTimes::WindowUs / 2048 + 2; ++i) times.Add(2048);
    const auto overflow = times.Finish();
    CHECK(overflow.p50 == 0 && overflow.p95 == 0 && overflow.p99 == 0);
    CompareWithFullSort(times, {100, 4000, 9000});
    // A late spike must count even after the first 600 frames.
    std::vector<std::uint32_t> late(900, 4000);
    late.insert(late.end(), 100, 14000);
    CompareWithFullSort(times, late);
    for (unsigned hz : {30u, 60u, 120u, 144u, 165u, 240u, 360u, 480u, 540u, 1000u}) {
        std::vector<std::uint32_t> samples;
        std::uint64_t elapsed = 0;
        while (elapsed < FrameTimes::WindowUs) {
            const auto dt = 1'000'000u / hz + static_cast<unsigned>(samples.size() % 71);
            samples.push_back(dt);
            elapsed += dt;
        }
        CompareWithFullSort(times, samples);
    }
    CHECK(times.Finish().p95 == 0);
}

void CheckCpuUsage() {
    for (unsigned cores : {1u, 2u, 4u, 8u, 12u, 16u, 64u, 96u, 128u}) {
        auto cpu = MeasureCpu(1, 1 + 25'000'000ULL * cores, 5, cores);
        CHECK(cpu.processPercent == 50 && cpu.corePercent == 50.0 * cores);
        CHECK(MeasureCpu(1, 1, 5, cores).processPercent == 0);
    }
    CHECK(MeasureCpu(0, 100'000'000, 5, 4).processPercent == -1);
    CHECK(MeasureCpu(10, 0, 5, 4).processPercent == -1);
    CHECK(MeasureCpu(10, 9, 5, 4).processPercent == -1);
    CHECK(MeasureCpu(1, 2, 0, 4).processPercent == -1);
    CHECK(MeasureCpu(1, 2, 5, 0).processPercent == -1);
    CHECK(MeasureCpu(1, 50'000'002, 5, 1).processPercent == 100);
}

void CheckNestedTimers() {
    shared_engine::FrameIntervals<1, 128> intervals;
    intervals.Add(0, 30, 50);
    intervals.Add(0, 60, 75);
    CHECK(intervals.Total(0) == 35);
    intervals.Add(0, 20, 85);
    intervals.Add(0, 80, 90);
    intervals.Add(0, 100, 105);
    intervals.Add(0, 101, 101);
    CHECK(intervals.Total(0) == 75 && !intervals.Limited());
    intervals.Reset();
    for (unsigned i = 0; i < 200; ++i) intervals.Add(0, i * 2, i * 2 + 1);
    CHECK(intervals.Limited() && intervals.Total(0) <= 200);
    intervals.Reset();
    CHECK(!intervals.Limited() && intervals.Total(0) == 0);

    // Compare the union against independent per-tick coverage for overlapping ranges.
    for (unsigned seed = 0; seed < 50; ++seed) {
        std::array<bool, 300> ticks{};
        for (unsigned end = 1; end < ticks.size(); ++end) {
            const auto start = end - (seed * end + 17) % (end + 1);
            intervals.Add(0, start, end);
            std::fill(ticks.begin() + start, ticks.begin() + end, true);
            CHECK(intervals.Total(0) == static_cast<std::uint64_t>(std::count(ticks.begin(), ticks.end(), true)));
        }
        intervals.Reset();
    }
}

void CheckSharedStorage() {
    shared_engine::FrameIntervals<24> pool;
    static_assert(sizeof(pool) < 100 * 1024);
    for (unsigned i = 0; i < 4096; ++i) {
        pool.Add(i % 4, i * 2, i * 2 + 1);
    }
    for (unsigned i = 0; i < 4; ++i) CHECK(pool.Total(i) == 1024);
    // Merge a full chain, then borrow its released slots for another section.
    pool.Add(0, 0, 8200);
    for (unsigned i = 0; i < 1023; ++i) pool.Add(5, 8300 + i * 2, 8301 + i * 2);
    CHECK(!pool.Limited() && pool.Total(0) == 8200 && pool.Total(5) == 1023);
    pool.Add(1, 12000, 12002);
    CHECK(pool.Limited() && pool.Total(1) == 1024);
    pool.Reset();
    for (unsigned i = 0; i < 24; ++i) CHECK(pool.Total(i) == 0);
    CHECK(!pool.Limited());
    pool.Add(3, 10, 20);
    pool.Add(3, 20, 40);
    CHECK(pool.Total(3) == 30);
}

void CheckLateStalls() {
    shared_engine::SpikeBudget budget;
    for (int i = 0; i < 8; ++i) CHECK(budget.Admit(30000, 0));
    CHECK(!budget.Admit(149999, 0));
    CHECK(budget.Admit(150000, 0));
    CHECK(budget.Admit(30000, -64LL * 1024 * 1024));
    for (int i = 0; i < 6; ++i) CHECK(budget.Admit(600000, 0));
    CHECK(!budget.Admit(600000, 0) && budget.omitted == 2);
}

void CheckManagedDrops() {
    constexpr std::int64_t mb = 1024 * 1024;
    shared_engine::ManagedDrop drop;
    drop.Observe(800 * mb, 737 * mb, 300, 0);
    drop.Observe(800 * mb, -1, 200, -1);
    CHECK(!drop.bytes);
    drop.Observe(800 * mb, 736 * mb, 12000, 5);
    CHECK(drop.bytes == 64 * mb && drop.remaining == 736 * mb);
    drop.Observe(2576 * mb, 1950 * mb, 610000, 137);
    drop.Observe(1950 * mb, 1750 * mb, 880000, 600);
    CHECK(drop.bytes == 626 * mb && drop.remaining == 1950 * mb);
    CHECK(drop.frameUs == 610000 && drop.threadMs == 137);
}

void CheckWaitGap() {
    shared_engine::FrameWaitGap gap;
    gap.BeginFrame(100);
    gap.EndFrame(250);
    CHECK(gap.maxGapTicks == 150
        && gap.gapAfter == shared_engine::FrameWaitGap::FrameBoundary
        && gap.gapBefore == shared_engine::FrameWaitGap::FrameBoundary);

    // The longest wait falls between phases 2 and 5.
    gap.BeginFrame(1000);
    gap.Observe(2, 1010, 1025);
    gap.Observe(5, 2525, 2540);
    // A nested call can finish before its parent without creating a negative gap.
    gap.Observe(1, 2500, 2560);
    gap.EndFrame(2600);
    CHECK(gap.maxGapTicks == 1500 && gap.gapAfter == 2 && gap.gapBefore == 5);

    // Include the wait from the final phase to the next frame.
    gap.BeginFrame(5000);
    gap.Observe(7, 5005, 5020);
    gap.EndFrame(7020);
    CHECK(gap.maxGapTicks == 2000 && gap.gapAfter == 7
        && gap.gapBefore == shared_engine::FrameWaitGap::FrameBoundary);
}

} // namespace

int main() {
    CheckFrameTimes();
    CheckCpuUsage();
    CheckNestedTimers();
    CheckSharedStorage();
    CheckLateStalls();
    CheckManagedDrops();
    CheckWaitGap();
}
