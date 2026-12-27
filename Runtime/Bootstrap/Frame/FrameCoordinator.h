#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "Runtime/Core/Diagnostics/CapabilityContract.h"
#include "Runtime/Core/Diagnostics/CounterSample.h"
#include "Runtime/Core/Diagnostics/FrameBoundary.h"
#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Scheduling/SessionScheduler.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

namespace single_window::bootstrap::frame {

struct FrameCoordinatorConfig {
    std::size_t max_events_per_frame = 64;
    std::size_t max_events_per_session_per_frame = 8;
    core::diagnostics::PerturbationMode perturbation_mode =
        core::diagnostics::PerturbationMode::Lightweight;
};

struct FrameStepResult {
    core::diagnostics::FrameTickStatus tick_status =
        core::diagnostics::FrameTickStatus::TrackerStopped;
    std::size_t events_dispatched = 0;
    std::size_t counters_sampled = 0;
    bool ran_logical_frame_work = false;
};

// Coordinates one stable frame boundary on the main thread:
// - Deduplicates multiple compositor passes per engine frame token.
// - Runs bounded SessionScheduler turns over SessionMailbox at most once per logical frame.
// - Optionally samples ICounterProvider (marking absent optional counters Unavailable).
class FrameCoordinator {
public:
    FrameCoordinator(
        core::sessions::SessionRegistry& registry,
        core::events::SessionMailbox& mailbox,
        core::diagnostics::FrameBoundaryTracker& tracker,
        core::diagnostics::ICounterProvider* optional_counters,
        FrameCoordinatorConfig config = {});

    void SetOptionalCounterProvider(core::diagnostics::ICounterProvider* optional_counters) noexcept {
        optional_counters_ = optional_counters;
    }

    // Sets the validated operational counter bitmask allowed during sampling.
    // Defaults to 0 (fail-closed) until HostLifetime::Start confirms readiness.
    void SetEnabledCounterCapabilitiesMask(std::uint32_t mask) noexcept {
        enabled_counter_mask_ = mask & core::diagnostics::kOptionalCountersMask;
    }
    std::uint32_t EnabledCounterCapabilitiesMask() const noexcept {
        return enabled_counter_mask_;
    }

    void SetDeliveryHandler(core::events::DeliveryHandler handler);
    void SetFocusedSession(std::optional<core::sessions::SessionKey> focused) noexcept {
        scheduler_.SetFocusedSession(focused);
    }
    std::optional<core::sessions::SessionKey> FocusedSession() const noexcept {
        return scheduler_.FocusedSession();
    }
    void SetClock(core::scheduling::MonotonicClock clock) {
        clock_ = std::move(clock);
    }
    void SetPerturbationMode(core::diagnostics::PerturbationMode mode) noexcept {
        config_.perturbation_mode = mode;
    }
    core::diagnostics::PerturbationMode PerturbationMode() const noexcept {
        return config_.perturbation_mode;
    }

    FrameStepResult OnCompositorPass(const core::diagnostics::FrameObservationInput& input);

    core::scheduling::SessionScheduler& Scheduler() noexcept { return scheduler_; }
    const core::scheduling::SessionScheduler& Scheduler() const noexcept { return scheduler_; }
    const core::scheduling::TurnReport& LastTurnReport() const noexcept { return last_turn_report_; }

    const std::vector<core::diagnostics::CounterSample>& LastCounterSamples() const noexcept {
        return last_counter_samples_;
    }

private:
    core::sessions::SessionRegistry& registry_;
    core::events::SessionMailbox& mailbox_;
    core::scheduling::SessionScheduler scheduler_;
    core::scheduling::TurnReport last_turn_report_{};
    core::scheduling::MonotonicClock clock_{};
    core::diagnostics::FrameBoundaryTracker& tracker_;
    core::diagnostics::ICounterProvider* optional_counters_ = nullptr;
    std::uint32_t enabled_counter_mask_ = 0u;
    FrameCoordinatorConfig config_{};
    core::events::DeliveryHandler delivery_handler_{};
    std::vector<core::diagnostics::CounterSample> last_counter_samples_{};
};

}  // namespace single_window::bootstrap::frame
