#include "Runtime/Adapters/Metrics/Windows/ProcessCounters.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#endif

namespace single_window::adapters::metrics::windows {

namespace {

#ifdef _WIN32
std::uint64_t FileTimeToNanoseconds(const FILETIME& ft) noexcept {
    const std::uint64_t ticks =
        (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32u) |
        static_cast<std::uint64_t>(ft.dwLowDateTime);
    return ticks * 100ULL;
}
#endif

core::diagnostics::CounterSample MakeUnavailable(
    const char* name,
    std::uint64_t timestamp_ns,
    core::diagnostics::CounterUnit unit) {
    core::diagnostics::CounterSample s{};
    s.name = name;
    s.timestamp_ns = timestamp_ns;
    s.availability = core::diagnostics::CounterAvailability::Unavailable;
    s.unit = unit;
    s.value = std::nullopt;
    return s;
}

}  // namespace

std::uint32_t ProcessCounters::SupportedCounterCapabilitiesMask() const noexcept {
    if (released_) {
        return 0u;
    }
#ifdef _WIN32
    return static_cast<std::uint32_t>(core::diagnostics::CapabilityId::ProcessMemoryCounters);
#else
    return 0u;
#endif
}

std::vector<core::diagnostics::CounterSample> ProcessCounters::Sample(
    std::uint64_t timestamp_ns,
    std::uint32_t enabled_counter_mask) {
    using core::diagnostics::CapabilityId;
    using core::diagnostics::CounterAvailability;
    using core::diagnostics::CounterSample;
    using core::diagnostics::CounterUnit;

    if (released_ ||
        !core::diagnostics::HasCapability(enabled_counter_mask, CapabilityId::ProcessMemoryCounters)) {
        return {};
    }

    ++sample_calls_;
    std::vector<CounterSample> samples;
    samples.reserve(3u);

#ifdef _WIN32
    const HANDLE process = GetCurrentProcess();

    PROCESS_MEMORY_COUNTERS_EX mem{};
    mem.cb = sizeof(mem);
    if (GetProcessMemoryInfo(
            process,
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),
            sizeof(mem)) != 0) {
        CounterSample priv{};
        priv.name = "process.private_bytes";
        priv.timestamp_ns = timestamp_ns;
        priv.availability = CounterAvailability::Available;
        priv.unit = CounterUnit::Bytes;
        priv.value = static_cast<double>(mem.PrivateUsage);
        samples.push_back(std::move(priv));

        CounterSample ws{};
        ws.name = "process.working_set_bytes";
        ws.timestamp_ns = timestamp_ns;
        ws.availability = CounterAvailability::Available;
        ws.unit = CounterUnit::Bytes;
        ws.value = static_cast<double>(mem.WorkingSetSize);
        samples.push_back(std::move(ws));
    } else {
        samples.push_back(MakeUnavailable("process.private_bytes", timestamp_ns, CounterUnit::Bytes));
        samples.push_back(MakeUnavailable("process.working_set_bytes", timestamp_ns, CounterUnit::Bytes));
    }

    FILETIME create_t{}, exit_t{}, kernel_t{}, user_t{};
    if (GetProcessTimes(process, &create_t, &exit_t, &kernel_t, &user_t) != 0) {
        CounterSample cpu{};
        cpu.name = "process.cpu_time_ns";
        cpu.timestamp_ns = timestamp_ns;
        cpu.availability = CounterAvailability::Available;
        cpu.unit = CounterUnit::Nanoseconds;
        cpu.value = static_cast<double>(
            FileTimeToNanoseconds(kernel_t) + FileTimeToNanoseconds(user_t));
        samples.push_back(std::move(cpu));
    } else {
        samples.push_back(MakeUnavailable("process.cpu_time_ns", timestamp_ns, CounterUnit::Nanoseconds));
    }
#else
    samples.push_back(MakeUnavailable("process.private_bytes", timestamp_ns, CounterUnit::Bytes));
#endif

    return samples;
}

}  // namespace single_window::adapters::metrics::windows
