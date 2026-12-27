#pragma once

#include <cstdint>
#include <vector>

#include "Runtime/Core/Diagnostics/CapabilityContract.h"

namespace single_window::adapters::metrics::windows {

// Optional Windows process memory and CPU counter provider implementing
// ICounterProvider strictly under Runtime/Adapters/Metrics/Windows/.
// Collects only when CapabilityId::ProcessMemoryCounters is present in the
// validated enabled_counter_mask passed by FrameCoordinator.
class ProcessCounters final : public core::diagnostics::ICounterProvider {
public:
    ProcessCounters() noexcept = default;
    ~ProcessCounters() override { Release(); }

    ProcessCounters(const ProcessCounters&) = delete;
    ProcessCounters& operator=(const ProcessCounters&) = delete;

    std::uint32_t SupportedCounterCapabilitiesMask() const noexcept override;

    std::vector<core::diagnostics::CounterSample> Sample(
        std::uint64_t timestamp_ns,
        std::uint32_t enabled_counter_mask) override;

    void Release() override { released_ = true; }
    bool IsReleased() const noexcept override { return released_; }

    std::uint64_t SampleCallCount() const noexcept { return sample_calls_; }

private:
    bool released_ = false;
    std::uint64_t sample_calls_ = 0;
};

}  // namespace single_window::adapters::metrics::windows
