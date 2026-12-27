#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>

#include "Runtime/Core/Events/DeliveryResult.h"
#include "Runtime/Core/Events/EventOrder.h"
#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionLifetime.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

namespace single_window::adapters::events::dofus {

// Opaque token reserved BEFORE starting an external asynchronous operation.
struct OperationToken {
    std::uint64_t value = 0;
    core::sessions::SessionKey owner{};

    constexpr bool IsValid() const noexcept { return value != 0 && owner.IsValid(); }
    constexpr bool operator==(const OperationToken& other) const noexcept {
        return value == other.value && owner == other.owner;
    }
    constexpr bool operator!=(const OperationToken& other) const noexcept { return value != other.value; }
};

struct OperationTokenHash {
    std::size_t operator()(const OperationToken& t) const noexcept {
        return static_cast<std::size_t>(t.value * 0x9E3779B97F4A7C15ULL);
    }
};

struct OperationReserveRequest {
    core::sessions::SessionKey owner{};
    core::events::SourceId source{1};
    std::uint64_t sequence = 0;
    core::events::EventCategory category = core::events::EventCategory::AsyncResult;
    core::events::OrderingAuthority ordering_authority =
        core::events::OrderingAuthority::ClientGuaranteed;
    core::events::RevisionGuard revision_guard{};
};

struct OperationCompletionData {
    std::uint64_t timestamp_ns = 0;
    std::uint64_t payload_tag = 0;
    std::size_t payload_bytes = 0;
    std::optional<std::uint64_t> deadline_ns{};
    core::events::PayloadRestitution restitution{};
};

// Dofus async operation completion source.
// Reserves explicit SessionKey + sequence + revision ownership BEFORE calling
// external APIs (safe even when the external call completes synchronously),
// unblocks sequences on cancellation, and guarantees late completions after
// session retirement only execute their restitution once with zero mutation.
class CompletionSource final : private core::sessions::ISessionCloseParticipant {
public:
    CompletionSource(
        core::sessions::SessionRegistry& registry,
        core::events::SessionMailbox& mailbox);
    ~CompletionSource() override;

    CompletionSource(const CompletionSource&) = delete;
    CompletionSource& operator=(const CompletionSource&) = delete;

    // Reserves tracking for an asynchronous operation before external dispatch.
    std::optional<OperationToken> ReserveOperation(const OperationReserveRequest& request);

    // Completes a reserved operation, delivering an OperationResult envelope into
    // SessionMailbox. Late, unknown, or cancelled tokens execute restitution once
    // without mutating any session.
    core::events::EnqueueResult CompleteOperation(
        OperationToken token,
        OperationCompletionData&& data);

    // Cancels a pending reservation and terminates its sequence position in
    // SessionMailbox so subsequent out-of-order completions are unblocked.
    bool CancelOperation(OperationToken token);

    std::size_t RevokeSessionOperations(core::sessions::SessionKey owner);

    bool IsPending(OperationToken token) const noexcept;
    std::size_t PendingOperationCount() const noexcept { return pending_.size(); }
    std::size_t PendingOperationCountFor(core::sessions::SessionKey owner) const noexcept;
    std::uint64_t LateCompletionRejectionCount() const noexcept {
        return late_completion_rejections_;
    }

private:
    struct PendingOp {
        OperationReserveRequest request{};
    };

    void OnSessionClosing(core::sessions::SessionKey key) override;
    void OnHostShutdown() override;
    bool HasPendingWork(core::sessions::SessionKey /*key*/) const noexcept override { return false; }
    bool HasAnyPendingWork() const noexcept override { return false; }
    void OnRegistryDestroyed(core::sessions::SessionRegistry* registry) noexcept override;

    core::sessions::SessionRegistry* registry_ = nullptr;
    core::events::SessionMailbox& mailbox_;
    std::unordered_map<OperationToken, PendingOp, OperationTokenHash> pending_{};
    std::uint64_t late_completion_rejections_ = 0;
};

}  // namespace single_window::adapters::events::dofus
