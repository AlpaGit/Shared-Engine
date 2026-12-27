#include "Runtime/Bootstrap/Frame/FrameCoordinator.h"

#include <utility>

namespace single_window::bootstrap::frame {

namespace {

core::diagnostics::CounterSample MakeUnavailableCounter(
    const char* name,
    std::uint64_t timestamp_ns) {
    core::diagnostics::CounterSample sample{};
    sample.name = name;
    sample.timestamp_ns = timestamp_ns;
    sample.availability = core::diagnostics::CounterAvailability::Unavailable;
    sample.unit = core::diagnostics::CounterUnit::Unknown;
    sample.value = std::nullopt;
    return sample;
}

}  // namespace

FrameCoordinator::FrameCoordinator(
    core::sessions::SessionRegistry& registry,
    core::events::SessionMailbox& mailbox,
    core::diagnostics::FrameBoundaryTracker& tracker,
    core::diagnostics::ICounterProvider* optional_counters,
    FrameCoordinatorConfig config)
    : registry_(registry),
      mailbox_(mailbox),
      scheduler_(mailbox),
      tracker_(tracker),
      optional_counters_(optional_counters),
      config_(config) {
    scheduler_.Reserve(16u);
}

void FrameCoordinator::SetDeliveryHandler(core::events::DeliveryHandler handler) {
    delivery_handler_ = std::move(handler);
}

FrameStepResult FrameCoordinator::OnCompositorPass(
    const core::diagnostics::FrameObservationInput& input) {
    FrameStepResult result{};

    core::diagnostics::FrameObservationInput enriched = input;
    enriched.active_session_count = static_cast<std::uint32_t>(registry_.ActiveSessionCount());

    result.tick_status = tracker_.RecordObservation(enriched);
    if (result.tick_status != core::diagnostics::FrameTickStatus::AcceptedNewFrame) {
        // Deduplicated compositor passes in the same frame, wrong-thread calls,
        // or stopped-tracker calls never re-run logical frame dispatch.
        return result;
    }

    result.ran_logical_frame_work = true;

    if (delivery_handler_ && config_.max_events_per_frame > 0) {
        core::scheduling::WorkBudget budget{};
        budget.max_units_per_turn = config_.max_events_per_frame;
        budget.max_units_per_session_per_turn = config_.max_events_per_session_per_frame;
        scheduler_.RunTurn(input.timestamp_ns, budget, delivery_handler_, last_turn_report_, clock_);
        result.events_dispatched = last_turn_report_.units_dispatched;
    }

    if (config_.perturbation_mode == core::diagnostics::PerturbationMode::Off) {
        last_counter_samples_.clear();
        return result;
    }

    last_counter_samples_.clear();
    const std::uint32_t active_counter_mask =
        (optional_counters_ != nullptr && !optional_counters_->IsReleased())
            ? (enabled_counter_mask_ &
               optional_counters_->SupportedCounterCapabilitiesMask() &
               core::diagnostics::kOptionalCountersMask)
            : 0u;

    if (active_counter_mask != 0u) {
        last_counter_samples_ = optional_counters_->Sample(input.timestamp_ns, active_counter_mask);
        result.counters_sampled = last_counter_samples_.size();
    } else {
        // Explicitly surface missing or blocked optional counters as Unavailable (never 0).
        last_counter_samples_.push_back(
            MakeUnavailableCounter("optional.counters", input.timestamp_ns));
        result.counters_sampled = 0;
    }

    return result;
}

}  // namespace single_window::bootstrap::frame
