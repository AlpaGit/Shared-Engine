#pragma once

#include <cstdint>

#include "Runtime/SharedAssets/Ownership/ConsumerLedger.h"

namespace single_window::shared_assets::retention {

// Point-in-time diagnostic snapshot of SharedAssets operations, ownership rights,
// pending release obligations, age, and external retention separated from local rights.
struct RetentionSample {
    std::uint64_t sample_timestamp_ns = 0;
    std::uint64_t active_operations = 0;
    std::uint64_t in_flight_operations = 0;
    std::uint64_t cancelling_operations = 0;
    std::uint64_t ready_operations = 0;
    std::uint64_t pending_interests = 0;
    std::uint64_t pending_release_obligations = 0;
    std::uint64_t failed_release_obligations = 0;
    std::uint64_t expired_release_obligations = 0;
    std::uint64_t oldest_pending_release_age_ns = 0;
    ownership::LedgerSummary ledger{};

    constexpr bool IsCleanAtIdle() const noexcept {
        return active_operations == 0 &&
               in_flight_operations == 0 &&
               cancelling_operations == 0 &&
               ready_operations == 0 &&
               pending_interests == 0 &&
               pending_release_obligations == 0 &&
               failed_release_obligations == 0 &&
               expired_release_obligations == 0 &&
               ledger.IsDrained();
    }
};

}  // namespace single_window::shared_assets::retention
