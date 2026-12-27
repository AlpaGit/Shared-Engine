#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <set>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <vector>

#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"
#include "Runtime/SharedAssets/Loading/AssetKey.h"
#include "Runtime/SharedAssets/Loading/AssetProvider.h"
#include "Runtime/SharedAssets/Loading/SharedLoad.h"
#include "Runtime/SharedAssets/Retention/LiveAssetGuard.h"

namespace {

using namespace single_window::core::events;
using namespace single_window::core::sessions;
using namespace single_window::shared_assets::loading;
using namespace single_window::shared_assets::ownership;
using namespace single_window::shared_assets::retention;

#define REQUIRE(cond)                                                                             \
    do {                                                                                          \
        if (!(cond)) {                                                                            \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n";          \
            std::exit(1);                                                                         \
        }                                                                                         \
    } while (0)

SessionKey OpenReady(SessionRegistry& registry, std::uint64_t owner_id) {
    const OpenResult res = registry.BeginOpen(OwnerTag{owner_id});
    REQUIRE(res.Succeeded());
    REQUIRE(registry.Publish(res.key) == TransitionStatus::Applied);
    return res.key;
}

class FakeAssetProvider final : public IAssetProvider {
public:
    bool supports_cancellation = true;
    ProviderReleaseOutcome next_release_outcome = ProviderReleaseOutcome::Completed;
    std::uint64_t external_bundle_refs = 0;

    std::uint64_t next_handle_value = 100;
    std::size_t start_calls = 0;
    std::size_t cancel_calls = 0;
    std::size_t release_calls = 0;
    std::size_t derived_release_calls = 0;
    std::size_t double_release_errors = 0;

    std::vector<LoadOperationId> started_ops{};
    std::vector<LoadOperationId> cancelled_ops{};
    std::set<std::uint64_t> live_handles{};
    std::set<std::uint64_t> released_handles{};
    std::unordered_map<std::uint64_t, std::uint64_t> op_to_handle{};

    std::function<ProviderStartResult(LoadOperationId, const AssetKey&)> custom_start{};
    std::function<ProviderReleaseOutcome(LoadOperationId, ProviderHandle, bool)> custom_release{};

    bool SupportsCancellation() const noexcept override { return supports_cancellation; }

    ProviderStartResult StartLoad(LoadOperationId operation_id, const AssetKey& key) override {
        ++start_calls;
        started_ops.push_back(operation_id);
        if (custom_start) {
            return custom_start(operation_id, key);
        }
        return ProviderStartResult{ProviderStartStatus::StartedAsync, {}, {}};
    }

    void CancelLoad(LoadOperationId operation_id) override {
        ++cancel_calls;
        cancelled_ops.push_back(operation_id);
    }

    ProviderReleaseOutcome ReleaseHandle(
        LoadOperationId operation_id,
        ProviderHandle handle,
        bool is_derived_instance) override {
        ++release_calls;
        if (is_derived_instance) {
            ++derived_release_calls;
        }
        if (custom_release) {
            const auto res = custom_release(operation_id, handle, is_derived_instance);
            if (res == ProviderReleaseOutcome::Completed) {
                live_handles.erase(handle.value);
                released_handles.insert(handle.value);
            }
            return res;
        }
        if (released_handles.find(handle.value) != released_handles.end()) {
            ++double_release_errors;
        }
        if (next_release_outcome == ProviderReleaseOutcome::Completed) {
            live_handles.erase(handle.value);
            released_handles.insert(handle.value);
        }
        return next_release_outcome;
    }

    ProviderHandle AllocateHandleFor(LoadOperationId op_id) {
        const ProviderHandle h{next_handle_value++};
        live_handles.insert(h.value);
        op_to_handle[op_id.value] = h.value;
        return h;
    }

    std::uint64_t ObservedExternalBundleReferenceCount() const noexcept override {
        return external_bundle_refs;
    }
};

// Deduplication of concurrent equivalent shareable requests, non-equivalent variants,
//    exclusive ownership, Unknown ownership fail-closed, and idempotent duplicate release.
void TestDeduplicationVariantsAndDuplicateRelease() {
    SessionRegistry registry(HostIncarnation{1});
    FakeAssetProvider provider{};
    SharedAssetHost host(registry, provider);

    const SessionKey a = OpenReady(registry, 1);
    const SessionKey b = OpenReady(registry, 2);

    // Unknown ownership MUST be rejected fail-closed.
    {
        AssetRequest req{};
        req.consumer = a;
        req.key = AssetKey{10, 1, AssetOwnershipKind::Unknown};
        const auto res = host.RequestAsset(req, 100);
        REQUIRE(res.status == AssetRequestStatus::RejectedUnknownOwnership);
        REQUIRE(provider.start_calls == 0);
    }

    // Two concurrent consumers of the same shareable key -> 1 provider StartLoad!
    const AssetKey k_shared{10, 1, AssetOwnershipKind::HostManagedShared};
    AssetCompletion comp_a{};
    AssetCompletion comp_b{};
    int cb_a = 0;
    int cb_b = 0;

    const auto r_a = host.RequestAsset(
        AssetRequest{a, k_shared, {}, [&](const AssetCompletion& c) { comp_a = c; ++cb_a; }},
        100);
    const auto r_b = host.RequestAsset(
        AssetRequest{b, k_shared, {}, [&](const AssetCompletion& c) { comp_b = c; ++cb_b; }},
        105);

    REQUIRE(r_a.status == AssetRequestStatus::Pending && !r_a.deduplicated);
    REQUIRE(r_b.status == AssetRequestStatus::Pending && r_b.deduplicated);
    REQUIRE(r_a.operation_id == r_b.operation_id);
    REQUIRE(r_a.request_id != r_b.request_id);
    REQUIRE(provider.start_calls == 1);

    // Non-equivalent variant (variant_id=2) MUST start a separate operation.
    const AssetKey k_variant2{10, 2, AssetOwnershipKind::HostManagedShared};
    const auto r_v2 = host.RequestAsset(AssetRequest{a, k_variant2, {}, {}}, 110);
    REQUIRE(r_v2.status == AssetRequestStatus::Pending && !r_v2.deduplicated);
    REQUIRE(r_v2.operation_id != r_a.operation_id);
    REQUIRE(provider.start_calls == 2);

    // HostManagedExclusive MUST NOT deduplicate across A and B.
    const AssetKey k_excl{20, 1, AssetOwnershipKind::HostManagedExclusive};
    const auto r_ex_a = host.RequestAsset(AssetRequest{a, k_excl, {}, {}}, 115);
    const auto r_ex_b = host.RequestAsset(AssetRequest{b, k_excl, {}, {}}, 116);
    REQUIRE(r_ex_a.operation_id != r_ex_b.operation_id);
    REQUIRE(!r_ex_a.deduplicated && !r_ex_b.deduplicated);
    REQUIRE(provider.start_calls == 4);

    // Complete shared op 1 -> both A and B receive distinct local leases over 1 provider handle.
    const ProviderHandle h1 = provider.AllocateHandleFor(r_a.operation_id);
    const auto disp = host.OnLoadCompleted(r_a.operation_id, h1, 200);
    REQUIRE(disp.accepted && disp.delivered_consumers == 2 && disp.rejected_consumers == 0);
    REQUIRE(!disp.handle_released_immediately);
    REQUIRE(cb_a == 1 && cb_b == 1);
    REQUIRE(comp_a.status == AssetCompletionStatus::Delivered && comp_a.handle == h1);
    REQUIRE(comp_b.status == AssetCompletionStatus::Delivered && comp_b.handle == h1);
    REQUIRE(comp_a.lease_id != comp_b.lease_id);

    const LedgerSummary mid = host.HostLedger();
    REQUIRE(mid.IsBalanced());
    REQUIRE(mid.provider_acquisitions.obtained == 1 && mid.provider_acquisitions.held == 1);
    REQUIRE(mid.local_leases.obtained == 2 && mid.local_leases.held == 2);

    // Release A's lease, then attempt a DUPLICATE release of A's lease -> MUST NOT drop B's handle!
    REQUIRE(host.ReleaseLease(comp_a.lease_id, 210) == LeaseReleaseStatus::Released);
    REQUIRE(host.ReleaseLease(comp_a.lease_id, 211) == LeaseReleaseStatus::RejectedDuplicateRelease);
    REQUIRE(provider.release_calls == 0);
    REQUIRE(provider.live_handles.count(h1.value) == 1);
    REQUIRE(host.HostLedger().duplicate_release_attempts == 1);

    // Release B's lease -> underlying provider handle released EXACTLY ONCE.
    REQUIRE(host.ReleaseLease(comp_b.lease_id, 220) == LeaseReleaseStatus::Released);
    REQUIRE(provider.release_calls == 1);
    REQUIRE(provider.double_release_errors == 0);
    REQUIRE(provider.live_handles.count(h1.value) == 0);

    // Clean up remaining in-flight operations.
    const ProviderHandle hv2 = provider.AllocateHandleFor(r_v2.operation_id);
    host.OnLoadCompleted(r_v2.operation_id, hv2, 230);
    const ProviderHandle hexa = provider.AllocateHandleFor(r_ex_a.operation_id);
    host.OnLoadCompleted(r_ex_a.operation_id, hexa, 231);
    const ProviderHandle hexb = provider.AllocateHandleFor(r_ex_b.operation_id);
    host.OnLoadCompleted(r_ex_b.operation_id, hexb, 232);
    registry.BeginHostShutdown();
    REQUIRE(host.SampleRetention(240).IsCleanAtIdle());
    REQUIRE(registry.CanCompleteHostShutdown());
    REQUIRE(provider.live_handles.empty());
    REQUIRE(provider.double_release_errors == 0);
}

// Independent cancellation of one consumer, irreversible cancellation of the last
//    consumer followed by a fresh operation with independent accounting, plus non-cancellable provider.
void TestCancellationAndIrreversibleNewOperation() {
    // Part A: Provider supporting cancellation.
    {
        SessionRegistry registry(HostIncarnation{1});
        FakeAssetProvider provider{};
        provider.supports_cancellation = true;
        SharedAssetHost host(registry, provider);

        const SessionKey a = OpenReady(registry, 1);
        const SessionKey b = OpenReady(registry, 2);
        const AssetKey k{55, 1, AssetOwnershipKind::HostManagedShared};

        // Two consumers share op1; cancelling A keeps op1 running for B.
        AssetCompletion comp_a{};
        AssetCompletion comp_b{};
        const auto ra = host.RequestAsset(
            AssetRequest{a, k, {}, [&](const AssetCompletion& c) { comp_a = c; }}, 100);
        const auto rb = host.RequestAsset(
            AssetRequest{b, k, {}, [&](const AssetCompletion& c) { comp_b = c; }}, 101);
        REQUIRE(host.CancelRequest(ra.request_id, 102) == CancelRequestStatus::Cancelled);
        REQUIRE(host.CancelRequest(ra.request_id, 103) == CancelRequestStatus::AlreadyCancelled);
        REQUIRE(comp_a.status == AssetCompletionStatus::Cancelled);
        REQUIRE(provider.cancel_calls == 0);

        // Now cancel B (last interest) -> CancelLoad(op1) called ONCE, op1 becomes non-reusable!
        REQUIRE(host.CancelRequest(rb.request_id, 104) == CancelRequestStatus::Cancelled);
        REQUIRE(comp_b.status == AssetCompletionStatus::Cancelled);
        REQUIRE(provider.cancel_calls == 1);
        REQUIRE(provider.cancelled_ops[0] == ra.operation_id);

        // New request for the SAME key while op1 is still cancelling -> MUST start distinct op2!
        AssetCompletion comp_b2{};
        const auto rb2 = host.RequestAsset(
            AssetRequest{b, k, {}, [&](const AssetCompletion& c) { comp_b2 = c; }}, 105);
        REQUIRE(rb2.status == AssetRequestStatus::Pending);
        REQUIRE(!rb2.deduplicated);
        REQUIRE(rb2.operation_id != ra.operation_id);
        REQUIRE(provider.start_calls == 2);

        // Late completion of cancelled op1 -> handle h1 immediately released once; op2 unaffected!
        const ProviderHandle h1 = provider.AllocateHandleFor(ra.operation_id);
        const auto d1 = host.OnLoadCompleted(ra.operation_id, h1, 110);
        REQUIRE(d1.accepted && d1.delivered_consumers == 0 && d1.handle_released_immediately);
        REQUIRE(provider.release_calls == 1);
        REQUIRE(provider.live_handles.count(h1.value) == 0);

        // Completion of op2 -> B receives lease on h2 cleanly!
        const ProviderHandle h2 = provider.AllocateHandleFor(rb2.operation_id);
        const auto d2 = host.OnLoadCompleted(rb2.operation_id, h2, 120);
        REQUIRE(d2.accepted && d2.delivered_consumers == 1 && !d2.handle_released_immediately);
        REQUIRE(comp_b2.status == AssetCompletionStatus::Delivered && comp_b2.handle == h2);

        const LedgerSummary led = host.HostLedger();
        REQUIRE(led.IsBalanced());
        REQUIRE(led.provider_acquisitions.obtained == 2);
        REQUIRE(led.provider_acquisitions.released == 1);
        REQUIRE(led.provider_acquisitions.held == 1);
        REQUIRE(led.local_leases.obtained == 1 && led.local_leases.held == 1);

        registry.BeginHostShutdown();
        REQUIRE(host.SampleRetention(130).IsCleanAtIdle());
        REQUIRE(registry.CanCompleteHostShutdown());
        REQUIRE(provider.live_handles.empty());
    }

    // Part B: Provider NOT supporting cancellation.
    {
        SessionRegistry registry(HostIncarnation{2});
        FakeAssetProvider provider{};
        provider.supports_cancellation = false;
        SharedAssetHost host(registry, provider);

        const SessionKey a = OpenReady(registry, 1);
        const AssetKey k{56, 1, AssetOwnershipKind::HostManagedShared};

        const auto ra = host.RequestAsset(AssetRequest{a, k, {}, {}}, 100);
        REQUIRE(host.CancelRequest(ra.request_id, 101) == CancelRequestStatus::Cancelled);
        // Provider does not support cancellation -> CancelLoad MUST NOT be called.
        REQUIRE(provider.cancel_calls == 0);

        // Host still retains completion responsibility: late completion releases handle once!
        const ProviderHandle h = provider.AllocateHandleFor(ra.operation_id);
        const auto disp = host.OnLoadCompleted(ra.operation_id, h, 110);
        REQUIRE(disp.accepted && disp.delivered_consumers == 0 && disp.handle_released_immediately);
        REQUIRE(provider.release_calls == 1);
        REQUIRE(host.SampleRetention(115).IsCleanAtIdle());
        REQUIRE(provider.live_handles.empty());
    }
}

// Synchronous completion during registration (both reentrant callback and immediate return),
//    immediate release inside callback, and partial failure rolling back acquired sub-resources.
void TestSynchronousCompletionAndPartialFailureRollback() {
    SessionRegistry registry(HostIncarnation{1});
    FakeAssetProvider provider{};
    SharedAssetHost host(registry, provider);

    const SessionKey a = OpenReady(registry, 1);
    const SessionKey b = OpenReady(registry, 2);

    // Reentrant synchronous completion inside StartLoad + inline lease release!
    provider.custom_start = [&](LoadOperationId op_id, const AssetKey&) {
        const ProviderHandle h = provider.AllocateHandleFor(op_id);
        host.OnLoadCompleted(op_id, h, 100);
        return ProviderStartResult{ProviderStartStatus::StartedAsync, {}, {}};
    };

    int sync_cb_calls = 0;
    const auto r_sync = host.RequestAsset(
        AssetRequest{
            a,
            AssetKey{70, 1, AssetOwnershipKind::HostManagedShared},
            {},
            [&](const AssetCompletion& c) {
                ++sync_cb_calls;
                REQUIRE(c.status == AssetCompletionStatus::Delivered);
                // Immediately release the lease from inside the synchronous completion callback.
                REQUIRE(host.ReleaseLease(c.lease_id, 100) == LeaseReleaseStatus::Released);
            },
        },
        100);
    REQUIRE(r_sync.status == AssetRequestStatus::DeliveredImmediately);
    REQUIRE(sync_cb_calls == 1);
    REQUIRE(provider.release_calls == 1);
    REQUIRE(host.SampleRetention(101).IsCleanAtIdle());

    // Partial failure after acquiring 3 sub-resources rolls back all 3 and notifies every consumer once.
    provider.custom_start = {};
    const AssetKey k_fail{71, 1, AssetOwnershipKind::HostManagedShared};
    int fail_a = 0;
    int fail_b = 0;
    const auto rf_a = host.RequestAsset(
        AssetRequest{a, k_fail, {}, [&](const AssetCompletion& c) {
            REQUIRE(c.status == AssetCompletionStatus::LoadFailed);
            ++fail_a;
        }},
        200);
    const auto rf_b = host.RequestAsset(
        AssetRequest{b, k_fail, {}, [&](const AssetCompletion& c) {
            REQUIRE(c.status == AssetCompletionStatus::LoadFailed);
            ++fail_b;
        }},
        201);
    REQUIRE(rf_a.operation_id == rf_b.operation_id);

    const ProviderHandle sub1 = provider.AllocateHandleFor(rf_a.operation_id);
    const ProviderHandle sub2 = provider.AllocateHandleFor(rf_a.operation_id);
    const ProviderHandle sub3 = provider.AllocateHandleFor(rf_a.operation_id);
    REQUIRE(host.OnLoadFailed(rf_a.operation_id, {sub1, sub2, sub3}, 210));
    REQUIRE(fail_a == 1 && fail_b == 1);
    REQUIRE(provider.live_handles.empty());
    REQUIRE(host.HostLedger().provider_acquisitions.obtained == 4);
    REQUIRE(host.HostLedger().provider_acquisitions.released == 4);
    REQUIRE(host.SampleRetention(215).IsCleanAtIdle());
}

// Critical example from 02-target-architecture.md:
//    A7 and B4 request the same appearance. A7 closes, A8 reopens, B4 changes map.
//    Completion validates each consumer, map, and entity separately: no lease transfers
//    from A7 to A8, B4 is rejected as stale, handle is released once, and A8's fresh
//    request gets its own acquisition.
void TestCriticalExampleA7A8B4AndEntityStaleness() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    FakeAssetProvider provider{};
    SharedAssetHost host(registry, provider, &mailbox);

    const SessionKey a7 = OpenReady(registry, 1);
    const SessionKey b4 = OpenReady(registry, 2);

    REQUIRE(mailbox.SetWorldRevision(a7, WorldRevision{1, 0}));
    REQUIRE(mailbox.SetWorldRevision(b4, WorldRevision{1, 0}));
    REQUIRE(mailbox.SetEntityIncarnation(a7, EntityStamp{500, 1}));
    REQUIRE(mailbox.SetEntityIncarnation(b4, EntityStamp{500, 1}));

    const AssetKey appearance{900, 1, AssetOwnershipKind::HostManagedShared};
    RevisionGuard guard{};
    guard.expected_map_revision = 1;
    guard.expected_entity = EntityStamp{500, 1};

    AssetCompletion comp_a7{};
    AssetCompletion comp_b4{};
    int calls_a7 = 0;
    int calls_b4 = 0;

    const auto ra7 = host.RequestAsset(
        AssetRequest{a7, appearance, guard, [&](const AssetCompletion& c) { comp_a7 = c; ++calls_a7; }},
        1000);
    const auto rb4 = host.RequestAsset(
        AssetRequest{b4, appearance, guard, [&](const AssetCompletion& c) { comp_b4 = c; ++calls_b4; }},
        1005);
    REQUIRE(ra7.operation_id == rb4.operation_id);
    REQUIRE(provider.start_calls == 1);

    // A7 closes -> cancels A7's interest without cancelling B4's shared op, reaches physical closure.
    REQUIRE(registry.Close(a7) == CloseStatus::ClosedPhysically);
    REQUIRE(calls_a7 == 1 && comp_a7.status == AssetCompletionStatus::Cancelled);
    REQUIRE(provider.cancel_calls == 0);

    // A8 reopens on OwnerTag 1 (strictly greater generation).
    const SessionKey a8 = OpenReady(registry, 1);
    REQUIRE(a8.generation.value > a7.generation.value);
    REQUIRE(mailbox.SetWorldRevision(a8, WorldRevision{2, 0}));
    REQUIRE(mailbox.SetEntityIncarnation(a8, EntityStamp{500, 2}));

    // B4 changes map (map_revision 1 -> 2) before op1 finishes.
    REQUIRE(mailbox.AdvanceMapRevision(b4).value() == 2);

    // Now op1 completes: B4's guard fails (map 1 != 2), A8 receives NOTHING, handle released once!
    const ProviderHandle h1 = provider.AllocateHandleFor(ra7.operation_id);
    const auto d1 = host.OnLoadCompleted(ra7.operation_id, h1, 1050);
    REQUIRE(d1.accepted && d1.delivered_consumers == 0 && d1.rejected_consumers == 1);
    REQUIRE(d1.handle_released_immediately);
    REQUIRE(calls_b4 == 1 && comp_b4.status == AssetCompletionStatus::RejectedStaleRevision);
    REQUIRE(provider.release_calls == 1);
    REQUIRE(provider.live_handles.empty());
    REQUIRE(!host.SessionLedger(a8).has_value());

    // A8 makes its own fresh request -> receives a brand-new operation and lease!
    RevisionGuard guard_a8{};
    guard_a8.expected_map_revision = 2;
    guard_a8.expected_entity = EntityStamp{500, 2};
    AssetCompletion comp_a8{};
    const auto ra8 = host.RequestAsset(
        AssetRequest{a8, appearance, guard_a8, [&](const AssetCompletion& c) { comp_a8 = c; }},
        1100);
    REQUIRE(ra8.operation_id != ra7.operation_id);
    const ProviderHandle h2 = provider.AllocateHandleFor(ra8.operation_id);
    const auto d2 = host.OnLoadCompleted(ra8.operation_id, h2, 1110);
    REQUIRE(d2.accepted && d2.delivered_consumers == 1);
    REQUIRE(comp_a8.status == AssetCompletionStatus::Delivered && comp_a8.handle == h2);

    // Entity incarnation staleness: map transition cleared map 1's entity 500; B4 observes
    // entity {500, 1} on map 2, requests an asset for it, and the entity respawns as {500, 2}.
    REQUIRE(!mailbox.EntityIncarnationOf(b4, 500).has_value());
    REQUIRE(mailbox.SetEntityIncarnation(b4, EntityStamp{500, 1}));
    RevisionGuard guard_ent{};
    guard_ent.expected_map_revision = 2;
    guard_ent.expected_entity = EntityStamp{500, 1};
    AssetCompletion comp_ent{};
    const auto rent = host.RequestAsset(
        AssetRequest{
            b4,
            AssetKey{901, 1, AssetOwnershipKind::HostManagedShared},
            guard_ent,
            [&](const AssetCompletion& c) { comp_ent = c; },
        },
        1120);
    REQUIRE(mailbox.SetEntityIncarnation(b4, EntityStamp{500, 2}));
    const ProviderHandle h3 = provider.AllocateHandleFor(rent.operation_id);
    const auto d3 = host.OnLoadCompleted(rent.operation_id, h3, 1130);
    REQUIRE(d3.accepted && d3.delivered_consumers == 0 && d3.rejected_consumers == 1);
    REQUIRE(d3.handle_released_immediately);
    REQUIRE(comp_ent.status == AssetCompletionStatus::RejectedStaleRevision);

    registry.BeginHostShutdown();
    REQUIRE(host.SampleRetention(1200).IsCleanAtIdle());
    REQUIRE(registry.CanCompleteHostShutdown());
}

// ClientBorrowed references are detach-only (never destroyed), DerivedMutable instances
//    own independent obligations, and external bundle refs stay strictly separate from local leases.
void TestBorrowedDerivedAndExternalBundleSeparation() {
    SessionRegistry registry(HostIncarnation{1});
    FakeAssetProvider provider{};
    provider.external_bundle_refs = 7;
    SharedAssetHost host(registry, provider);

    const SessionKey a = OpenReady(registry, 1);
    const SessionKey b = OpenReady(registry, 2);

    const AssetKey borrowed_key{300, 1, AssetOwnershipKind::ClientBorrowed};
    // Cannot load a ClientBorrowed key through RequestAsset.
    REQUIRE(host.RequestAsset(AssetRequest{a, borrowed_key, {}, {}}, 100).status ==
            AssetRequestStatus::RejectedBorrowedMustUseAttach);

    const auto ref_a = host.AttachBorrowedReference(a, borrowed_key, ProviderHandle{9001});
    const auto ref_b = host.AttachBorrowedReference(b, borrowed_key, ProviderHandle{9001});
    REQUIRE(ref_a.has_value() && ref_b.has_value());

    // Share one real asset between A and B, plus register a derived mutable instance for A.
    const AssetKey shared_key{301, 1, AssetOwnershipKind::HostManagedShared};
    const auto ra = host.RequestAsset(AssetRequest{a, shared_key, {}, {}}, 100);
    const auto rb = host.RequestAsset(AssetRequest{b, shared_key, {}, {}}, 101);
    const ProviderHandle h_shared = provider.AllocateHandleFor(ra.operation_id);
    host.OnLoadCompleted(ra.operation_id, h_shared, 110);

    const ProviderHandle h_derived{9999};
    provider.live_handles.insert(h_derived.value);
    const auto derived_a = host.RegisterDerivedMutableInstance(a, shared_key, h_derived, 115);
    REQUIRE(derived_a.has_value());

    // Close A: A's borrowed ref is detached (NEVER released via ReleaseHandle!),
    // A's derived instance IS released, and B's shared handle stays 100% alive!
    REQUIRE(registry.Close(a) == CloseStatus::ClosedPhysically);
    REQUIRE(provider.derived_release_calls == 1);
    REQUIRE(provider.release_calls == 1);  // Only h_derived released!
    REQUIRE(provider.live_handles.count(h_derived.value) == 0);
    REQUIRE(provider.live_handles.count(h_shared.value) == 1);
    REQUIRE(host.HostLedger().borrowed_references.attached == 1);
    REQUIRE(host.HostLedger().borrowed_references.detached == 1);

    // Close B -> shared handle released once, B's borrowed ref detached (still never destroyed).
    REQUIRE(registry.Close(b) == CloseStatus::ClosedPhysically);
    REQUIRE(provider.release_calls == 2);  // h_derived + h_shared; NEVER 9001!
    REQUIRE(provider.released_handles.count(9001) == 0);

    const RetentionSample snap = host.SampleRetention(200);
    // External bundle reference count (7) is reported separately and NEVER inflates local leases!
    REQUIRE(snap.ledger.external_bundle_references == 7);
    REQUIRE(snap.ledger.local_leases.held == 0);
    REQUIRE(snap.IsCleanAtIdle());
    REQUIRE(registry.CanCompleteHostShutdown());
}

void TestReleaseRetryCannotReenterOrRepeatAnAmbiguousRelease() {
    for (bool throws : {false, true}) {
        SessionRegistry registry(HostIncarnation{1});
        FakeAssetProvider provider{};
        SharedAssetHostConfig cfg{};
        cfg.releases_idempotent = true;
        SharedAssetHost host(registry, provider, nullptr, cfg);
        const SessionKey a = OpenReady(registry, 1);
        const auto request = host.RequestAsset(
            AssetRequest{a, AssetKey{400, 1, AssetOwnershipKind::HostManagedShared}, {}, {}}, 1000);
        host.OnLoadCompleted(request.operation_id, provider.AllocateHandleFor(request.operation_id), 1000);
        provider.next_release_outcome = ProviderReleaseOutcome::Pending;
        host.SetClockNs(1000);
        REQUIRE(registry.Close(a) == CloseStatus::ClosedLogicallyPendingDrain);
        const ReleaseObligationId id{1};
        REQUIRE(host.OnReleaseFailed(id));
        bool entered = false;
        bool nested = false;
        provider.custom_release = [&](LoadOperationId, ProviderHandle, bool) {
            if (throws) throw std::runtime_error("unknown release outcome");
            if (!entered) {
                entered = true;
                nested = host.RetryFailedRelease(id, 1200);
            }
            return ProviderReleaseOutcome::Completed;
        };
        REQUIRE(host.RetryFailedRelease(id, 1200) == !throws);
        REQUIRE(!nested);
        REQUIRE(provider.release_calls == 2u);
        REQUIRE(!host.RetryFailedRelease(id, 1300));
        REQUIRE(provider.release_calls == 2u);
        REQUIRE(registry.IsPhysicallyClosed(a) == !throws);
        REQUIRE(host.SampleRetention(1300).IsCleanAtIdle() == !throws);
    }
}

// Asynchronous release age tracking, failed release + idempotent retry, and
//    expired release deadline permanently blocking physical closure & owner reuse.
void TestAsyncReleaseAgeRetryAndDeadlineExpiration() {
    SessionRegistry registry(HostIncarnation{1});
    FakeAssetProvider provider{};
    provider.next_release_outcome = ProviderReleaseOutcome::Pending;

    SharedAssetHostConfig cfg{};
    cfg.default_release_deadline_duration_ns = 500;
    cfg.releases_idempotent = true;
    SharedAssetHost host(registry, provider, nullptr, cfg);

    // Session A: pending async release -> age measured -> fail -> idempotent retry succeeds -> closes cleanly.
    const SessionKey a = OpenReady(registry, 1);
    const auto ra = host.RequestAsset(
        AssetRequest{a, AssetKey{400, 1, AssetOwnershipKind::HostManagedShared}, {}, {}}, 1000);
    const ProviderHandle ha = provider.AllocateHandleFor(ra.operation_id);
    host.OnLoadCompleted(ra.operation_id, ha, 1000);

    host.SetClockNs(1000);
    REQUIRE(registry.Close(a) == CloseStatus::ClosedLogicallyPendingDrain);
    REQUIRE(!registry.IsPhysicallyClosed(a));

    const RetentionSample s_wait = host.SampleRetention(1200);
    REQUIRE(s_wait.pending_release_obligations == 1);
    REQUIRE(s_wait.oldest_pending_release_age_ns == 200);
    REQUIRE(s_wait.ledger.provider_acquisitions.releasing == 1);

    // Fail async release -> still blocks physical closure.
    REQUIRE(host.OnReleaseFailed(ReleaseObligationId{1}));
    REQUIRE(host.SampleRetention(1250).failed_release_obligations == 1);
    REQUIRE(!registry.IsPhysicallyClosed(a));

    // A definite failure leaves the idempotent retry available.
    provider.next_release_outcome = ProviderReleaseOutcome::Failed;
    REQUIRE(!host.RetryFailedRelease(ReleaseObligationId{1}, 1260));
    REQUIRE(host.SampleRetention(1260).failed_release_obligations == 1);
    provider.next_release_outcome = ProviderReleaseOutcome::Pending;
    REQUIRE(host.RetryFailedRelease(ReleaseObligationId{1}, 1270));
    REQUIRE(!host.RetryFailedRelease(ReleaseObligationId{1}, 1271));
    REQUIRE(host.SampleRetention(1271).pending_release_obligations == 1);
    REQUIRE(host.OnReleaseFailed(ReleaseObligationId{1}));
    // Retry succeeds synchronously -> physical closure unblocks!
    provider.next_release_outcome = ProviderReleaseOutcome::Completed;
    REQUIRE(host.RetryFailedRelease(ReleaseObligationId{1}, 1300));
    REQUIRE(registry.IsPhysicallyClosed(a));
    REQUIRE(host.SampleRetention(1300).IsCleanAtIdle());

    // Reopening OwnerTag 1 succeeds after clean physical closure.
    const SessionKey a2 = OpenReady(registry, 1);
    REQUIRE(registry.Close(a2) == CloseStatus::ClosedPhysically);

    // Session B: async release whose deadline expires -> permanently blocks physical closure & reuse.
    provider.next_release_outcome = ProviderReleaseOutcome::Pending;
    const SessionKey b = OpenReady(registry, 2);
    const auto rb = host.RequestAsset(
        AssetRequest{b, AssetKey{401, 1, AssetOwnershipKind::HostManagedShared}, {}, {}}, 2000);
    const ProviderHandle hb = provider.AllocateHandleFor(rb.operation_id);
    host.OnLoadCompleted(rb.operation_id, hb, 2000);

    host.SetClockNs(2000);
    REQUIRE(registry.Close(b) == CloseStatus::ClosedLogicallyPendingDrain);
    REQUIRE(host.ExpireReleaseDeadlines(2499) == 0);
    REQUIRE(host.ExpireReleaseDeadlines(2500) == 1);

    const RetentionSample s_exp = host.SampleRetention(2500);
    REQUIRE(s_exp.expired_release_obligations == 1);
    REQUIRE(s_exp.ledger.provider_acquisitions.expired_release == 1);
    REQUIRE(s_exp.ledger.IsBalanced());
    REQUIRE(!registry.IsPhysicallyClosed(b));
    REQUIRE(registry.HasIncompleteShutdown());
    REQUIRE(registry.BeginOpen(OwnerTag{2}).status == OpenStatus::OwnerReuseBlocked);
}

// Off-thread mutating calls are rejected cleanly without mutating state.
void TestOffThreadRejection() {
    SessionRegistry registry(HostIncarnation{1});
    FakeAssetProvider provider{};
    SharedAssetHost host(registry, provider);

    const SessionKey a = OpenReady(registry, 1);
    const AssetKey k{500, 1, AssetOwnershipKind::HostManagedShared};

    AssetRequestStatus off_req_status = AssetRequestStatus::Pending;
    CancelRequestStatus off_cancel_status = CancelRequestStatus::Cancelled;
    LeaseReleaseStatus off_rel_status = LeaseReleaseStatus::Released;
    bool off_comp_accepted = true;

    std::thread worker([&]() {
        off_req_status = host.RequestAsset(AssetRequest{a, k, {}, {}}, 100).status;
        off_cancel_status = host.CancelRequest(ConsumerRequestId{1}, 100);
        off_rel_status = host.ReleaseLease(LeaseId{1}, 100);
        off_comp_accepted = host.OnLoadCompleted(LoadOperationId{1}, ProviderHandle{1}, 100).accepted;
    });
    worker.join();

    REQUIRE(off_req_status == AssetRequestStatus::RejectedWrongThread);
    REQUIRE(off_cancel_status == CancelRequestStatus::WrongThread);
    REQUIRE(off_rel_status == LeaseReleaseStatus::WrongThread);
    REQUIRE(!off_comp_accepted);
    REQUIRE(provider.start_calls == 0);
    REQUIRE(host.SampleRetention(100).IsCleanAtIdle());
}

// T11 / SW-07: 20-cycle reference endurance alternating roles (including closing first account),
//    closing mid-load, reopening on a new map, stale old completion before new completion,
//    verifying B stays intact at every cycle and host drains to exact zero at shutdown.
void TestTwentyCycleReferenceEndurance() {
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    FakeAssetProvider provider{};
    SharedAssetHost host(registry, provider, &mailbox);

    std::uint64_t stable_owner = 1;
    SessionKey stable = OpenReady(registry, stable_owner);
    REQUIRE(mailbox.SetWorldRevision(stable, WorldRevision{1, 0}));

    std::uint64_t clock_ns = 10000;
    std::uint64_t stale_deliveries = 0;

    for (std::uint64_t cycle = 1; cycle <= 20; ++cycle) {
        // Alternate closing the first owner every 5 cycles to test closing primary/first session too.
        const std::uint64_t transient_owner = (stable_owner == 1) ? 2 : 1;
        SessionKey transient = OpenReady(registry, transient_owner);
        REQUIRE(mailbox.SetWorldRevision(transient, WorldRevision{cycle * 10, 0}));

        // Both stable (B) and transient (A) request the same shared asset -> 1 provider op!
        const AssetKey shared_key{1000 + cycle, 1, AssetOwnershipKind::HostManagedShared};
        const std::size_t starts_before = provider.start_calls;

        LeaseId stable_lease{};
        LeaseId transient_lease{};
        const auto r_b = host.RequestAsset(
            AssetRequest{
                stable,
                shared_key,
                RevisionGuard{mailbox.WorldRevisionOf(stable)->map_revision, std::nullopt, std::nullopt},
                [&](const AssetCompletion& c) {
                    REQUIRE(c.status == AssetCompletionStatus::Delivered);
                    stable_lease = c.lease_id;
                },
            },
            clock_ns);
        const auto r_a = host.RequestAsset(
            AssetRequest{
                transient,
                shared_key,
                RevisionGuard{cycle * 10, std::nullopt, std::nullopt},
                [&](const AssetCompletion& c) {
                    REQUIRE(c.status == AssetCompletionStatus::Delivered);
                    transient_lease = c.lease_id;
                },
            },
            clock_ns + 1);
        REQUIRE(provider.start_calls == starts_before + 1);
        REQUIRE(r_a.operation_id == r_b.operation_id);

        // Complete shared load -> both hold active local leases over 1 handle.
        const ProviderHandle h_shared = provider.AllocateHandleFor(r_b.operation_id);
        host.OnLoadCompleted(r_b.operation_id, h_shared, clock_ns + 5);
        REQUIRE(stable_lease.IsValid() && transient_lease.IsValid());

        // Start a second in-flight load ONLY on transient, plus attach a borrowed ref & derived mutable.
        const AssetKey transient_only{2000 + cycle, 1, AssetOwnershipKind::HostManagedShared};
        const auto r_mid = host.RequestAsset(
            AssetRequest{
                transient,
                transient_only,
                RevisionGuard{cycle * 10, std::nullopt, std::nullopt},
                [&](const AssetCompletion& c) {
                    if (c.status == AssetCompletionStatus::Delivered) {
                        ++stale_deliveries;
                    }
                },
            },
            clock_ns + 10);
        const auto borrowed_a = host.AttachBorrowedReference(
            transient,
            AssetKey{3000 + cycle, 1, AssetOwnershipKind::ClientBorrowed},
            ProviderHandle{80000 + cycle});
        REQUIRE(borrowed_a.has_value());
        const ProviderHandle h_der{90000 + cycle};
        provider.live_handles.insert(h_der.value);
        const auto derived_a = host.RegisterDerivedMutableInstance(
            transient, shared_key, h_der, clock_ns + 11);
        REQUIRE(derived_a.has_value());

        // Close transient MID-LOAD:
        // - transient_only is cancelled, borrowed_a detached (never destroyed), derived_a released,
        // - shared_key stays 100% ALIVE for stable (B)!
        host.SetClockNs(clock_ns + 15);
        REQUIRE(registry.Close(transient) == CloseStatus::ClosedPhysically);
        REQUIRE(provider.live_handles.count(h_shared.value) == 1);
        REQUIRE(provider.live_handles.count(h_der.value) == 0);
        REQUIRE(host.InspectLease(stable_lease).has_value());

        // Reopen transient on a NEW map and request transient_only again (new operation!).
        const SessionKey reopened = OpenReady(registry, transient_owner);
        REQUIRE(mailbox.SetWorldRevision(reopened, WorldRevision{cycle * 10 + 1, 0}));
        LeaseId reopened_lease{};
        const auto r_new = host.RequestAsset(
            AssetRequest{
                reopened,
                transient_only,
                RevisionGuard{cycle * 10 + 1, std::nullopt, std::nullopt},
                [&](const AssetCompletion& c) {
                    REQUIRE(c.status == AssetCompletionStatus::Delivered);
                    reopened_lease = c.lease_id;
                },
            },
            clock_ns + 20);
        REQUIRE(r_new.operation_id != r_mid.operation_id);

        // Deliver OLD cancelled operation first -> released immediately, ZERO stale delivery!
        const ProviderHandle h_old = provider.AllocateHandleFor(r_mid.operation_id);
        const auto d_old = host.OnLoadCompleted(r_mid.operation_id, h_old, clock_ns + 25);
        REQUIRE(d_old.accepted && d_old.delivered_consumers == 0 && d_old.handle_released_immediately);

        // Deliver NEW operation -> reopened receives its lease cleanly!
        const ProviderHandle h_new = provider.AllocateHandleFor(r_new.operation_id);
        const auto d_new = host.OnLoadCompleted(r_new.operation_id, h_new, clock_ns + 30);
        REQUIRE(d_new.accepted && d_new.delivered_consumers == 1);
        REQUIRE(reopened_lease.IsValid());

        // Release stable's lease from this cycle and verify accounting stays balanced.
        REQUIRE(host.ReleaseLease(stable_lease, clock_ns + 35) == LeaseReleaseStatus::Released);
        REQUIRE(provider.live_handles.count(h_shared.value) == 0);

        // Every 5 cycles swap which session stays open so the original first session gets closed too!
        if (cycle % 5 == 0) {
            REQUIRE(registry.Close(stable) == CloseStatus::ClosedPhysically);
            stable = reopened;
            stable_owner = transient_owner;
            REQUIRE(host.ReleaseLease(reopened_lease, clock_ns + 40) == LeaseReleaseStatus::Released);
        } else {
            REQUIRE(registry.Close(reopened) == CloseStatus::ClosedPhysically);
        }

        REQUIRE(host.HostLedger().IsBalanced());
        clock_ns += 100;
    }

    // Final host shutdown: zero orphaned leases, zero live handles, zero double releases!
    registry.BeginHostShutdown();
    const RetentionSample final_snap = host.SampleRetention(clock_ns + 100);
    REQUIRE(stale_deliveries == 0);
    REQUIRE(final_snap.IsCleanAtIdle());
    REQUIRE(final_snap.ledger.IsDrained());
    REQUIRE(final_snap.ledger.duplicate_release_attempts == 0);
    REQUIRE(final_snap.ledger.borrowed_references.total == 20);
    REQUIRE(final_snap.ledger.borrowed_references.detached == 20);
    REQUIRE(provider.live_handles.empty());
    REQUIRE(provider.double_release_errors == 0);
    REQUIRE(host.TrackedOperationCount() == 0);
    REQUIRE(host.TrackedLeaseCount() == 0);
    REQUIRE(registry.CanCompleteHostShutdown());
}

// Regression (SW-07 review): A and B share one load; A releases its lease immediately
//    inside its completion callback while B is still awaiting delivery in the same dispatch.
//    The shared handle MUST remain pinned until all pending consumers are served!
void TestImmediateReleaseInCallbackDoesNotStarveSiblingConsumer() {
    SessionRegistry registry(HostIncarnation{1});
    FakeAssetProvider provider{};
    SharedAssetHost host(registry, provider);

    const SessionKey a = OpenReady(registry, 1);
    const SessionKey b = OpenReady(registry, 2);
    const AssetKey k{777, 1, AssetOwnershipKind::HostManagedShared};

    AssetCompletion comp_a{};
    AssetCompletion comp_b{};
    int calls_a = 0;
    int calls_b = 0;

    const auto ra = host.RequestAsset(
        AssetRequest{
            a,
            k,
            {},
            [&](const AssetCompletion& c) {
                comp_a = c;
                ++calls_a;
                if (c.status == AssetCompletionStatus::Delivered) {
                    REQUIRE(host.ReleaseLease(c.lease_id, 200) == LeaseReleaseStatus::Released);
                }
            },
        },
        100);
    const auto rb = host.RequestAsset(
        AssetRequest{
            b,
            k,
            {},
            [&](const AssetCompletion& c) {
                comp_b = c;
                ++calls_b;
            },
        },
        105);
    REQUIRE(ra.operation_id == rb.operation_id);
    REQUIRE(provider.start_calls == 1);

    const ProviderHandle h = provider.AllocateHandleFor(ra.operation_id);
    const auto disp = host.OnLoadCompleted(ra.operation_id, h, 200);
    REQUIRE(disp.accepted);
    REQUIRE(disp.delivered_consumers == 2);
    REQUIRE(disp.rejected_consumers == 0);
    REQUIRE(!disp.handle_released_immediately);
    REQUIRE(calls_a == 1 && calls_b == 1);
    REQUIRE(comp_a.status == AssetCompletionStatus::Delivered);
    REQUIRE(comp_b.status == AssetCompletionStatus::Delivered && comp_b.handle == h);
    REQUIRE(provider.release_calls == 0);
    REQUIRE(provider.live_handles.count(h.value) == 1);

    // Releasing B now releases the shared handle exactly once.
    REQUIRE(host.ReleaseLease(comp_b.lease_id, 210) == LeaseReleaseStatus::Released);
    REQUIRE(provider.release_calls == 1);
    REQUIRE(provider.live_handles.empty());
    REQUIRE(provider.double_release_errors == 0);

    // Variant: BOTH A and B release immediately inside their completion callbacks ->
    // BOTH are delivered and the handle is released exactly once after dispatch finishes.
    const AssetKey k2{778, 1, AssetOwnershipKind::HostManagedShared};
    int both_delivered = 0;
    const auto ra2 = host.RequestAsset(
        AssetRequest{
            a,
            k2,
            {},
            [&](const AssetCompletion& c) {
                if (c.status == AssetCompletionStatus::Delivered) {
                    ++both_delivered;
                    REQUIRE(host.ReleaseLease(c.lease_id, 300) == LeaseReleaseStatus::Released);
                }
            },
        },
        250);
    const auto rb2 = host.RequestAsset(
        AssetRequest{
            b,
            k2,
            {},
            [&](const AssetCompletion& c) {
                if (c.status == AssetCompletionStatus::Delivered) {
                    ++both_delivered;
                    REQUIRE(host.ReleaseLease(c.lease_id, 300) == LeaseReleaseStatus::Released);
                }
            },
        },
        251);
    REQUIRE(ra2.operation_id == rb2.operation_id);
    const ProviderHandle h2 = provider.AllocateHandleFor(ra2.operation_id);
    const auto disp2 = host.OnLoadCompleted(ra2.operation_id, h2, 300);
    REQUIRE(disp2.accepted && disp2.delivered_consumers == 2 && disp2.rejected_consumers == 0);
    REQUIRE(disp2.handle_released_immediately);
    REQUIRE(both_delivered == 2);
    REQUIRE(provider.release_calls == 2);
    REQUIRE(provider.live_handles.empty());
    REQUIRE(provider.double_release_errors == 0);
    REQUIRE(host.SampleRetention(310).IsCleanAtIdle());
}

// Regression (SW-07 review): A throwing consumer callback during OnLoadCompleted MUST NOT
//     leave dispatch_pin_count stuck, MUST NOT prevent sibling B from receiving its lease,
//     and closing A and B MUST release the underlying provider handle cleanly.
void TestThrowingCallbackIsolatesSiblingsAndReleasesPinGuard() {
    SessionRegistry registry(HostIncarnation{1});
    FakeAssetProvider provider{};
    SharedAssetHost host(registry, provider);

    const SessionKey a = OpenReady(registry, 1);
    const SessionKey b = OpenReady(registry, 2);
    const AssetKey k{779, 1, AssetOwnershipKind::HostManagedShared};

    AssetCompletion comp_b{};
    int calls_a = 0;
    int calls_b = 0;

    const auto ra = host.RequestAsset(
        AssetRequest{
            a,
            k,
            {},
            [&](const AssetCompletion&) {
                ++calls_a;
                throw std::runtime_error("simulated consumer callback failure");
            },
        },
        100);
    const auto rb = host.RequestAsset(
        AssetRequest{
            b,
            k,
            {},
            [&](const AssetCompletion& c) {
                comp_b = c;
                ++calls_b;
            },
        },
        105);
    REQUIRE(ra.operation_id == rb.operation_id);

    const ProviderHandle h = provider.AllocateHandleFor(ra.operation_id);
    bool escaped_exception = false;
    CompletionDispatchResult disp{};
    try {
        disp = host.OnLoadCompleted(ra.operation_id, h, 200);
    } catch (...) {
        escaped_exception = true;
    }

    REQUIRE(!escaped_exception);
    REQUIRE(disp.accepted && disp.delivered_consumers == 2 && disp.rejected_consumers == 0);
    REQUIRE(calls_a == 1 && calls_b == 1);
    REQUIRE(comp_b.status == AssetCompletionStatus::Delivered && comp_b.handle == h);

    // Closing both A and B MUST release the provider handle and leave zero active operations.
    REQUIRE(registry.Close(a) == CloseStatus::ClosedPhysically);
    REQUIRE(provider.live_handles.count(h.value) == 1);  // Still held by B!
    REQUIRE(registry.Close(b) == CloseStatus::ClosedPhysically);
    REQUIRE(provider.release_calls == 1);
    REQUIRE(provider.live_handles.empty());
    REQUIRE(host.TrackedOperationCount() == 0);
    REQUIRE(host.SampleRetention(250).IsCleanAtIdle());
    REQUIRE(registry.CanCompleteHostShutdown());
}

void TestLiveAssetGuardRetentionAndDeduplication() {
    LiveAssetGuard guard;
    std::unordered_map<std::uintptr_t, std::uintptr_t> handles;
    auto resolve = [&](std::uintptr_t h) noexcept -> std::uintptr_t {
        const auto it = handles.find(h);
        return it != handles.end() ? it->second : 0u;
    };

    // Outside cleanup, even live assets release immediately.
    guard.SetLiveAssets({0x1000u, 0x2000u, 0x1000u, 0u});
    REQUIRE(guard.LiveCount() == 2u);
    REQUIRE(guard.IsLive(0x1000u) && guard.IsLive(0x2000u) && !guard.IsLive(0x3000u));
    REQUIRE(guard.DecideRelease(0x1000u, 0xAAu, resolve) == LiveReleaseDecision::ReleaseImmediately);

    // Nested cleanup scopes keep the guard active until the outermost scope exits.
    guard.BeginCleanup();
    guard.BeginCleanup();
    REQUIRE(guard.InCleanup());
    REQUIRE(guard.DecideRelease(0x3000u, 0xAAu, resolve) == LiveReleaseDecision::ReleaseImmediately);
    REQUIRE(guard.DecideRelease(0x1000u, 0xAAu, resolve) == LiveReleaseDecision::DeferFirst);
    handles[1u] = 0x1000u;
    guard.RecordDeferred(0x1000u, 1u, 0xAAu);
    REQUIRE(guard.DeferredCount() == 1u);

    // Second eviction of the same (asset, tag) releases excess duplicate so refcount never leaks.
    REQUIRE(guard.DecideRelease(0x1000u, 0xAAu, resolve) == LiveReleaseDecision::ReleaseExcessDuplicate);
    // Distinct release tag on the same asset can still defer independently.
    REQUIRE(guard.DecideRelease(0x1000u, 0xBBu, resolve) == LiveReleaseDecision::DeferFirst);
    handles[2u] = 0x1000u;
    guard.RecordDeferred(0x1000u, 2u, 0xBBu);
    handles[3u] = 0x2000u;
    guard.RecordDeferred(0x2000u, 3u, 0xAAu);

    guard.EndCleanup();
    REQUIRE(guard.InCleanup());
    guard.EndCleanup();
    REQUIRE(!guard.InCleanup());

    // While both 0x1000 and 0x2000 remain live, nothing is releasable.
    REQUIRE(guard.ExtractReleasable(resolve, false).empty());
    REQUIRE(guard.DeferredCount() == 3u);

    // Once 0x2000 leaves the live set and handle 2 expires (collected), both are extracted.
    guard.SetLiveAssets({0x1000u});
    handles[2u] = 0u;
    const auto released = guard.ExtractReleasable(resolve, false);
    REQUIRE(released.size() == 2u);
    REQUIRE(released[0].tracking_handle == 2u && released[0].asset_key == 0u);
    REQUIRE(released[1].tracking_handle == 3u && released[1].asset_key == 0x2000u);
    REQUIRE(guard.DeferredCount() == 1u);

    // Full shutdown force-drains all remaining deferred entries.
    const auto forced = guard.ExtractReleasable(resolve, true);
    REQUIRE(forced.size() == 1u);
    REQUIRE(forced[0].tracking_handle == 1u && forced[0].asset_key == 0x1000u);
    REQUIRE(guard.DeferredCount() == 0u);
}

// Regression (P1.5): Provider C++ exceptions in StartLoad, CancelLoad, and ReleaseHandle
//     (including two consumers, sync-completion-before-throw, and SessionRegistry::Close teardown)
//     MUST preserve exact accounting, never leave ghost in-flight ops, and keep ambiguous release
//     obligations tracked without automatic non-idempotent retries.
void TestProviderExceptionsStartReleaseCancelAndTwoConsumers() {
    struct ThrowingProvider final : IAssetProvider {
        bool throw_on_start = false;
        bool sync_complete_before_throw = false;
        bool throw_on_release = false;
        bool throw_on_cancel = false;
        bool supports_cancel = true;
        unsigned start_calls = 0;
        unsigned release_calls = 0;
        unsigned cancel_calls = 0;
        SharedAssetHost* host_for_reentry = nullptr;
        std::function<void(LoadOperationId)> on_start_hook{};

        bool SupportsCancellation() const noexcept override { return supports_cancel; }
        void CancelLoad(LoadOperationId) override {
            ++cancel_calls;
            if (throw_on_cancel) {
                throw std::runtime_error("provider cancel failed");
            }
        }
        ProviderStartResult StartLoad(LoadOperationId op_id, const AssetKey&) override {
            ++start_calls;
            if (on_start_hook) {
                on_start_hook(op_id);
            }
            if (sync_complete_before_throw && host_for_reentry != nullptr) {
                host_for_reentry->OnLoadCompleted(op_id, ProviderHandle{900 + start_calls}, 10);
                throw std::runtime_error("provider threw after sync completion");
            }
            if (throw_on_start) {
                throw std::runtime_error("provider start failed");
            }
            return {ProviderStartStatus::StartedAsync, {}, {}};
        }
        ProviderReleaseOutcome ReleaseHandle(LoadOperationId, ProviderHandle, bool) override {
            ++release_calls;
            if (throw_on_release) {
                throw std::runtime_error("provider release failed");
            }
            return ProviderReleaseOutcome::Completed;
        }
    };

    // A. StartLoad throws -> op cleaned up, retry starts fresh (no ghost dedup), shutdown clean.
    {
        SessionRegistry rs(HostIncarnation{41});
        ThrowingProvider provider{};
        provider.throw_on_start = true;
        SharedAssetHost assets(rs, provider);
        const SessionKey owner = OpenReady(rs, 1);
        const AssetKey key{1, 1, AssetOwnershipKind::HostManagedShared};

        int failed_cb = 0;
        const auto first = assets.RequestAsset(
            AssetRequest{
                owner,
                key,
                {},
                [&](const AssetCompletion& c) {
                    if (c.status == AssetCompletionStatus::LoadFailed) ++failed_cb;
                },
            },
            1);
        REQUIRE(first.status == AssetRequestStatus::FailedSynchronously);
        REQUIRE(failed_cb == 1);
        REQUIRE(assets.SampleRetention(2).in_flight_operations == 0);

        const auto retry = assets.RequestAsset(AssetRequest{owner, key, {}, {}}, 3);
        REQUIRE(!retry.deduplicated);
        REQUIRE(retry.status == AssetRequestStatus::FailedSynchronously);
        REQUIRE(provider.start_calls == 2);

        REQUIRE(rs.Close(owner) == CloseStatus::ClosedPhysically);
        rs.BeginHostShutdown();
        REQUIRE(assets.SampleRetention(4).in_flight_operations == 0);
        REQUIRE(rs.CanCompleteHostShutdown());
    }

    // B. StartLoad throws with TWO consumers (second joins reentrantly before throw) -> both fail cleanly.
    {
        SessionRegistry rs(HostIncarnation{42});
        ThrowingProvider provider{};
        provider.throw_on_start = true;
        SharedAssetHost assets(rs, provider);
        const SessionKey a = OpenReady(rs, 1);
        const SessionKey b = OpenReady(rs, 2);
        const AssetKey key{2, 1, AssetOwnershipKind::HostManagedShared};

        int fails_a = 0;
        int fails_b = 0;
        bool second_joined = false;
        provider.on_start_hook = [&](LoadOperationId) {
            if (!second_joined) {
                second_joined = true;
                const auto rb = assets.RequestAsset(
                    AssetRequest{
                        b,
                        key,
                        {},
                        [&](const AssetCompletion& c) {
                            if (c.status == AssetCompletionStatus::LoadFailed) ++fails_b;
                        },
                    },
                    2);
                REQUIRE(rb.deduplicated);
            }
        };
        const auto ra = assets.RequestAsset(
            AssetRequest{
                a,
                key,
                {},
                [&](const AssetCompletion& c) {
                    if (c.status == AssetCompletionStatus::LoadFailed) ++fails_a;
                },
            },
            1);
        REQUIRE(ra.status == AssetRequestStatus::FailedSynchronously);
        REQUIRE(fails_a == 1 && fails_b == 1);
        REQUIRE(assets.SampleRetention(3).in_flight_operations == 0);
        REQUIRE(rs.Close(a) == CloseStatus::ClosedPhysically);
        REQUIRE(rs.Close(b) == CloseStatus::ClosedPhysically);
        rs.BeginHostShutdown();
        REQUIRE(rs.CanCompleteHostShutdown());
    }

    // C. StartLoad completes synchronously BEFORE throwing -> delivered lease is preserved!
    {
        SessionRegistry rs(HostIncarnation{43});
        ThrowingProvider provider{};
        provider.sync_complete_before_throw = true;
        SharedAssetHost assets(rs, provider);
        provider.host_for_reentry = &assets;
        const SessionKey owner = OpenReady(rs, 1);
        const AssetKey key{3, 1, AssetOwnershipKind::HostManagedShared};

        int delivered_cb = 0;
        const auto res = assets.RequestAsset(
            AssetRequest{
                owner,
                key,
                {},
                [&](const AssetCompletion& c) {
                    if (c.status == AssetCompletionStatus::Delivered) ++delivered_cb;
                },
            },
            1);
        REQUIRE(res.status == AssetRequestStatus::DeliveredImmediately);
        REQUIRE(delivered_cb == 1);
        REQUIRE(assets.ReleaseLease(res.lease_id, 20) == LeaseReleaseStatus::Released);
        REQUIRE(rs.Close(owner) == CloseStatus::ClosedPhysically);
        rs.BeginHostShutdown();
        REQUIRE(rs.CanCompleteHostShutdown());
    }

    // D. ReleaseDerivedInstance throws -> obligation stays Failed (non-idempotent), shutdown blocked.
    {
        SessionRegistry rs(HostIncarnation{44});
        ThrowingProvider provider{};
        provider.throw_on_release = true;
        SharedAssetHost assets(rs, provider);
        const SessionKey owner = OpenReady(rs, 1);
        const AssetKey key{4, 1, AssetOwnershipKind::HostManagedShared};

        const auto lease = assets.RegisterDerivedMutableInstance(owner, key, ProviderHandle{7}, 1);
        REQUIRE(lease.has_value());
        REQUIRE(assets.ReleaseDerivedInstance(*lease, 2) == LeaseReleaseStatus::Released);
        REQUIRE(assets.Releases().FailedCount() == 1);
        // Ambiguous thrown release MUST NOT be auto-retried as idempotent.
        REQUIRE(!assets.RetryFailedRelease(ReleaseObligationId{1}, 3));
        REQUIRE(provider.release_calls == 1);

        REQUIRE(rs.Close(owner) == CloseStatus::ClosedWithFault);
        rs.BeginHostShutdown();
        REQUIRE(!rs.CanCompleteHostShutdown());
    }

    // E. Last consumer CancelRequest throws in provider_.CancelLoad -> no crash, new request gets fresh op.
    {
        SessionRegistry rs(HostIncarnation{45});
        ThrowingProvider provider{};
        provider.throw_on_cancel = true;
        SharedAssetHost assets(rs, provider);
        const SessionKey owner = OpenReady(rs, 1);
        const AssetKey key{5, 1, AssetOwnershipKind::HostManagedShared};

        const auto r1 = assets.RequestAsset(AssetRequest{owner, key, {}, {}}, 1);
        REQUIRE(r1.status == AssetRequestStatus::Pending);
        REQUIRE(assets.CancelRequest(r1.request_id, 2) == CancelRequestStatus::Cancelled);
        REQUIRE(provider.cancel_calls == 1);

        const auto r2 = assets.RequestAsset(AssetRequest{owner, key, {}, {}}, 3);
        REQUIRE(r2.status == AssetRequestStatus::Pending && !r2.deduplicated);
        REQUIRE(r2.operation_id != r1.operation_id);
        // Clean up both operations so host shutdown drains cleanly.
        REQUIRE(assets.OnLoadFailed(r1.operation_id, {}, 4));
        REQUIRE(assets.OnLoadFailed(r2.operation_id, {}, 5));
        REQUIRE(rs.Close(owner) == CloseStatus::ClosedPhysically);
        rs.BeginHostShutdown();
        REQUIRE(rs.CanCompleteHostShutdown());
    }

    // F. ReleaseDerivedInstance throws during SessionRegistry::Close (RunTeardown) ->
    //    second Close is ClosedWithFault (never AlreadyClosing), sibling B stays Ready,
    //    other participants still receive close/fault notifications, owner reuse stays blocked.
    {
        struct ObservingParticipant final : ISessionCloseParticipant {
            int closing_calls = 0;
            int closed_calls = 0;
            int faulted_calls = 0;
            void OnSessionClosing(SessionKey) override { ++closing_calls; }
            void OnSessionClosed(SessionKey) override { ++closed_calls; }
            void OnSessionFaulted(SessionKey) override { ++faulted_calls; }
            void OnHostShutdown() override {}
            bool HasPendingWork(SessionKey) const noexcept override { return false; }
            bool HasAnyPendingWork() const noexcept override { return false; }
        };

        SessionRegistry rs(HostIncarnation{46});
        ThrowingProvider provider{};
        provider.throw_on_release = true;
        SharedAssetHost assets(rs, provider);
        ObservingParticipant observer{};
        rs.AttachCloseParticipant(&observer);

        const SessionKey owner = OpenReady(rs, 1);
        const SessionKey sibling = OpenReady(rs, 2);
        const AssetKey key{6, 1, AssetOwnershipKind::HostManagedShared};
        REQUIRE(assets.RegisterDerivedMutableInstance(owner, key, ProviderHandle{7}, 1).has_value());

        REQUIRE(rs.Close(owner) == CloseStatus::ClosedWithFault);
        REQUIRE(rs.Close(owner) == CloseStatus::ClosedWithFault);
        REQUIRE(rs.IsReady(sibling));
        REQUIRE(rs.BeginOpen(OwnerTag{1}).status == OpenStatus::OwnerReuseBlocked);
        REQUIRE(observer.closing_calls == 1 && observer.closed_calls == 1 && observer.faulted_calls == 1);
        REQUIRE(assets.Releases().FailedCount() == 1);

        REQUIRE(rs.Close(sibling) == CloseStatus::ClosedPhysically);
        rs.DetachCloseParticipant(&observer);
    }
}

// Regression (P2.1): ReleaseQueue MUST bound completed records during long endurance runs
//     while preserving exact cumulative counts and NEVER evicting Pending/Failed/Expired records.
void TestReleaseQueueBoundedCompletedHistoryPreservesOpenObligations() {
    ReleaseQueue q{};
    const SessionKey a{HostIncarnation{1}, SessionId{1}, SessionGeneration{1}};

    // Add one Pending and one Failed obligation BEFORE 20,000 completed releases.
    ReleaseQueueSpec pending_spec{};
    pending_spec.attributing_session = a;
    pending_spec.initial_state = ReleaseObligationState::Pending;
    const auto pending_id = q.Add(pending_spec);
    REQUIRE(pending_id.has_value());

    ReleaseQueueSpec failed_spec{};
    failed_spec.attributing_session = a;
    failed_spec.initial_state = ReleaseObligationState::Failed;
    const auto failed_id = q.Add(failed_spec);
    REQUIRE(failed_id.has_value());

    for (int i = 0; i < 20000; ++i) {
        const auto id = q.Add({});
        REQUIRE(id.has_value() && q.MarkCompleted(*id));
    }

    // Pending and Failed obligations MUST survive intact, while completed archive stays bounded.
    REQUIRE(q.PendingCount() == 1u);
    REQUIRE(q.FailedCount() == 1u);
    REQUIRE(q.Find(*pending_id) != nullptr);
    REQUIRE(q.Find(*failed_id) != nullptr);
    REQUIRE(q.HasBlockingForSession(a));

    std::size_t retained_completed = 0u;
    for (std::uint64_t i = 3u; i <= 20002u; ++i) {
        if (q.Find(ReleaseObligationId{i}) != nullptr) {
            ++retained_completed;
        }
    }
    REQUIRE(retained_completed <= 256u);
    REQUIRE(q.TotalCompletedCount() == 20000u);
    REQUIRE(q.TotalAddedCount() == 20002u);
    REQUIRE(q.OpenCount() == 2u);
    REQUIRE(q.ArchivedCompletedCount() == 256u);
    REQUIRE(q.TrackedRecordCount() == 258u);
    REQUIRE(q.Find(ReleaseObligationId{20002u}) != nullptr);  // Most recent still inspectable.
}

}  // namespace

int main() {
    TestDeduplicationVariantsAndDuplicateRelease();
    TestCancellationAndIrreversibleNewOperation();
    TestSynchronousCompletionAndPartialFailureRollback();
    TestCriticalExampleA7A8B4AndEntityStaleness();
    TestBorrowedDerivedAndExternalBundleSeparation();
    TestAsyncReleaseAgeRetryAndDeadlineExpiration();
    TestReleaseRetryCannotReenterOrRepeatAnAmbiguousRelease();
    TestOffThreadRejection();
    TestTwentyCycleReferenceEndurance();
    TestImmediateReleaseInCallbackDoesNotStarveSiblingConsumer();
    TestThrowingCallbackIsolatesSiblingsAndReleasesPinGuard();
    TestLiveAssetGuardRetentionAndDeduplication();
    TestProviderExceptionsStartReleaseCancelAndTwoConsumers();
    TestReleaseQueueBoundedCompletedHistoryPreservesOpenObligations();

    std::cout << "PASS: All SW-07 SharedAssets T05/T11 and 20-cycle endurance tests passed.\n";
    return 0;
}
