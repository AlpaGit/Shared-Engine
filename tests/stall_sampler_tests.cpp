#include "runtime/stall_sampler.h"
#include "test_check.h"

#include <array>
#include <cstring>
#include <string>

namespace {

using shared_engine::FormatStallStackLine;
using shared_engine::MakeModuleTag;
using shared_engine::StallModuleTable;
using shared_engine::StallSamplingPolicy;
using shared_engine::StallSamplingState;

void SamplingPolicyEnforcesThresholdsAndCaps() {
    StallSamplingState state{};
    CHECK(!state.ShouldSample(0, 100, 1000));
    CHECK(!state.ShouldSample(1, StallSamplingPolicy::ThresholdMs - 1, 1000));
    CHECK(!state.ShouldSample(1, StallSamplingPolicy::MaxStallMs + 1, 1000));
    CHECK(state.ShouldSample(1, StallSamplingPolicy::ThresholdMs, 1000));

    state.RecordSample(1, 1000);
    CHECK(!state.ShouldSample(1, 70, 1000 + StallSamplingPolicy::SampleIntervalMs - 1));
    CHECK(state.ShouldSample(1, 75, 1000 + StallSamplingPolicy::SampleIntervalMs));

    std::uint64_t t = 1000;
    for (std::uint32_t i = 1; i < StallSamplingPolicy::MaxSamplesPerFrame; ++i) {
        t += StallSamplingPolicy::SampleIntervalMs;
        CHECK(state.ShouldSample(1, 100, t));
        state.RecordSample(1, t);
    }
    CHECK(!state.ShouldSample(1, 500, t + 100));
    CHECK(state.ShouldSample(2, 45, t + 10));

    // Exhaust the per-window cap so startup bursts cannot starve steady-state sampling.
    std::uint64_t seq = 2;
    while (state.samplesInWindow < StallSamplingPolicy::MaxSamplesPerWindow) {
        t += StallSamplingPolicy::SampleIntervalMs;
        CHECK(state.ShouldSample(seq, 100, t));
        state.RecordSample(seq++, t);
    }
    CHECK(!state.ShouldSample(seq, 100, state.windowStartMs + StallSamplingPolicy::WindowMs - 1));
    CHECK(state.ShouldSample(seq, 100, state.windowStartMs + StallSamplingPolicy::WindowMs));
    state.RecordSample(seq++, state.windowStartMs + StallSamplingPolicy::WindowMs);
    CHECK(state.samplesInWindow == 1);

    state.totalSamples = StallSamplingPolicy::MaxTotalSamples;
    CHECK(!state.ShouldSample(seq, 100, state.windowStartMs + StallSamplingPolicy::WindowMs * 2));
}

void ModuleTagsAndFormattingMatchContract() {
    char tag[24]{};
    MakeModuleTag("GameAssembly.dll", false, tag);
    CHECK(std::strcmp(tag, "GA") == 0);
    MakeModuleTag("UnityPlayer.dll", false, tag);
    CHECK(std::strcmp(tag, "UP") == 0);
    MakeModuleTag("anything.dll", true, tag);
    CHECK(std::strcmp(tag, "SE") == 0);
    MakeModuleTag("KERNELBASE.dll", false, tag);
    CHECK(std::strcmp(tag, "KERNELBASE") == 0);

    StallModuleTable table{};
    table.AddForTest(0x7FF000000000ULL, 0x2000000, "GameAssembly.dll");
    table.AddForTest(0x7FE000000000ULL, 0x1000000, "UnityPlayer.dll");

    CHECK(table.FindModule(0x7FF000001234ULL) != nullptr);
    CHECK(std::strcmp(table.FindModule(0x7FF000001234ULL)->tag, "GA") == 0);
    CHECK(table.FindModule(0x7FE000000010ULL) != nullptr);
    CHECK(std::strcmp(table.FindModule(0x7FE000000010ULL)->tag, "UP") == 0);
    CHECK(table.FindModule(0x100000ULL) == nullptr);

    const std::array<std::uintptr_t, 3> frames{
        0x7FF000001234ULL,
        0x7FE000000011ULL, // Look up the instruction before the return address.
        0x123456ULL,
    };
    char line[256]{};
    FormatStallStackLine(line, sizeof(line), 42, 120, 39600, table, frames.data(), frames.size());
    const std::string text(line);
    CHECK(text == "PERF_STALL_STACK seq=42 stall_ms=120 elapsed_ms=39600 depth=3 stack=GA+0x1234>UP+0x10>0x123456");
}

#ifdef _WIN64
__declspec(noinline) std::size_t CaptureSelfStackInner(const StallModuleTable& table,
                                                       std::uintptr_t* outFrames, std::size_t maxFrames) {
    alignas(16) CONTEXT ctx{};
    RtlCaptureContext(&ctx);
    return shared_engine::UnwindContextLockFree(table, ctx, outFrames, maxFrames);
}

__declspec(noinline) std::size_t CaptureSelfStackOuter(const StallModuleTable& table,
                                                       std::uintptr_t* outFrames, std::size_t maxFrames) {
    return CaptureSelfStackInner(table, outFrames, maxFrames);
}

void LockFreePdataUnwindCapturesLiveFrames() {
    StallModuleTable table{};
    table.Refresh(GetModuleHandleW(nullptr));
    CHECK(table.count >= 2);

    std::array<std::uintptr_t, 12> frames{};
    const std::size_t depth = CaptureSelfStackOuter(table, frames.data(), frames.size());
    CHECK(depth >= 3);

    char line[512]{};
    FormatStallStackLine(line, sizeof(line), 7, 50, 1000, table, frames.data(), depth);
    const std::string text(line);
    CHECK(text.find("stack=SE+0x") != std::string::npos);
}
#endif

} // namespace

int main() {
    SamplingPolicyEnforcesThresholdsAndCaps();
    ModuleTagsAndFormattingMatchContract();
#ifdef _WIN64
    LockFreePdataUnwindCapturesLiveFrames();
#endif
}
