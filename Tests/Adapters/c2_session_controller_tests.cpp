#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <set>
#include <unordered_map>
#include <vector>

#include "Runtime/Adapters/Sessions/Dofus/SessionBindings.h"
#include "Runtime/Adapters/Sessions/Dofus/SessionController.h"
#include "Runtime/Adapters/Sessions/Dofus/SessionEndpoint.h"
#include "Runtime/Core/Diagnostics/CapabilityContract.h"
#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

namespace {

using namespace single_window::adapters::sessions::dofus;
using namespace single_window::core::diagnostics;
using namespace single_window::core::events;
using namespace single_window::core::sessions;

#define REQUIRE(cond)                                                                             \
    do {                                                                                          \
        if (!(cond)) {                                                                            \
            std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond << "\n";          \
            std::exit(1);                                                                         \
        }                                                                                         \
    } while (0)

struct FakeClass {
    int id = 0;
};

struct FakeField {
    int id = 0;
};

struct FakeMethod {
    int id = 0;
};

struct FakeManagedObject {
    FakeClass* klass = nullptr;
    // Generic payload fields for simulated Dofus session objects.
    void* bus = nullptr;
    void* registry = nullptr;
    void* network_manager = nullptr;
    void* game_transport = nullptr;
    void* channel = nullptr;
    void* game_options = nullptr;
    void* preset_options = nullptr;
    void* values_collection = nullptr;
    std::vector<void*> collection_entries{};
    std::int32_t override_count = -1;
    bool running = true;
    bool connected = true;
    bool async_disconnect = false;
    bool fail_save_options = false;
    bool fail_discovery_invoke = false;
    int save_calls = 0;
    int disconnect_calls = 0;
};

struct FakeIl2CppEnv {
    FakeClass compositor_cls{1};
    FakeClass connection_cls{2};
    FakeClass event_bus_cls{3};
    FakeClass registry_cls{4};
    FakeClass transport_cls{5};
    FakeClass channel_cls{6};
    FakeClass options_cls{7};
    FakeClass game_opts_cls{8};
    FakeClass preset_opts_cls{9};
    FakeClass object_cls{10};
    FakeClass dictionary_cls{11};
    FakeClass collection_cls{12};
    FakeClass network_mgr_cls{13};
    FakeClass other_service_cls{14};

    FakeField f_comp_bus{1};
    FakeField f_comp_reg{2};
    FakeField f_comp_running{3};
    FakeField f_conn_bus{4};
    FakeField f_trans_bus{5};
    FakeField f_trans_chan{6};
    FakeField f_opts_bus{7};
    FakeField f_opts_game{8};
    FakeField f_opts_preset{9};
    FakeField f_conn_net_mgr{10};
    FakeField f_net_mgr_game_trans{11};

    FakeMethod m_is_connected{1};
    FakeMethod m_disconnect{2};
    FakeMethod m_save_all{3};
    FakeMethod m_dict_get_values{4};
    FakeMethod m_coll_get_count{5};
    FakeMethod m_coll_copy_to{6};

    struct FakeManagedArray {
        std::uint64_t header[4]{};  // 32-byte header mirroring Il2CppArray on x64.
        std::uint32_t length = 0;
        std::vector<void*> storage{};
    };
    std::vector<std::unique_ptr<FakeManagedArray>> allocated_arrays{};
    std::int32_t boxed_count_storage = 0;
    bool force_valuetype_declaring_class = false;
    int discovery_invoke_calls = 0;
    int array_alloc_calls = 0;

    // Use >32-bit values matching Unity 6000.3 x64 pointer-sized Il2CppGCHandle.
    std::uintptr_t next_gc_handle = static_cast<std::uintptr_t>(0x000001E310000001ULL);
    std::set<std::uintptr_t> live_gc_handles{};
    std::vector<std::uintptr_t> freed_order{};
    bool fail_next_gc_alloc = false;

    static FakeIl2CppEnv* active;

    struct FakeSessionObjects {
        FakeManagedObject compositor{};
        FakeManagedObject connection{};
        FakeManagedObject event_bus{};
        FakeManagedObject registry{};
        FakeManagedObject transport{};
        FakeManagedObject channel{};
        FakeManagedObject options{};
        FakeManagedObject game_options{};
        FakeManagedObject preset_options{};

        void Wire(FakeIl2CppEnv& env, bool async_disc = false) {
            compositor.klass = &env.compositor_cls;
            connection.klass = &env.connection_cls;
            event_bus.klass = &env.event_bus_cls;
            registry.klass = &env.registry_cls;
            transport.klass = &env.transport_cls;
            channel.klass = &env.channel_cls;
            options.klass = &env.options_cls;
            game_options.klass = &env.game_opts_cls;
            preset_options.klass = &env.preset_opts_cls;

            compositor.bus = &event_bus;
            compositor.registry = &registry;
            compositor.running = true;

            connection.bus = &event_bus;
            transport.bus = &event_bus;
            transport.channel = &channel;
            transport.connected = true;
            transport.async_disconnect = async_disc;

            options.bus = &event_bus;
            options.game_options = &game_options;
            options.preset_options = &preset_options;
            options.fail_save_options = false;
            options.save_calls = 0;
            transport.disconnect_calls = 0;
        }

        OwnedSessionObjects AsOwned() {
            OwnedSessionObjects out{};
            out.compositor = &compositor;
            out.connection = &connection;
            out.event_bus = &event_bus;
            out.registry = &registry;
            out.transport = &transport;
            out.channel = &channel;
            out.options = &options;
            out.game_options = &game_options;
            out.preset_options = &preset_options;
            return out;
        }
    };

    SessionObjectBindings BuildObjectBindings() {
        SessionObjectBindings b{};
        b.object_get_class = [](void* obj) -> void* {
            return static_cast<FakeManagedObject*>(obj)->klass;
        };
        b.is_assignable_from = [](void* base, void* derived) -> bool { return base == derived; };
        b.field_get_value = [](void* obj, void* field, void* out_val) {
            auto* o = static_cast<FakeManagedObject*>(obj);
            const int fid = static_cast<FakeField*>(field)->id;
            if (fid == 3) {
                std::memcpy(out_val, &o->running, sizeof(bool));
                return;
            }
            void* ptr = nullptr;
            switch (fid) {
                case 1:
                case 4:
                case 5:
                case 7:
                    ptr = o->bus;
                    break;
                case 2:
                    ptr = o->registry;
                    break;
                case 6:
                    ptr = o->channel;
                    break;
                case 8:
                    ptr = o->game_options;
                    break;
                case 9:
                    ptr = o->preset_options;
                    break;
                case 10:
                    ptr = o->network_manager;
                    break;
                case 11:
                    ptr = o->game_transport;
                    break;
                default:
                    break;
            }
            std::memcpy(out_val, &ptr, sizeof(void*));
        };
        b.compositor_class = &compositor_cls;
        b.connection_class = &connection_cls;
        b.event_bus_class = &event_bus_cls;
        b.compositor_bus_field = &f_comp_bus;
        b.registry_field = &f_comp_reg;
        b.running_field = &f_comp_running;
        b.connection_bus_field = &f_conn_bus;
        b.transport_class = &transport_cls;
        b.transport_bus_field = &f_trans_bus;
        b.transport_channel_field = &f_trans_chan;
        b.channel_class = &channel_cls;
        b.options_class = &options_cls;
        b.options_bus_field = &f_opts_bus;
        b.game_options_field = &f_opts_game;
        b.preset_options_field = &f_opts_preset;
        return b;
    }

    SessionControlBindings BuildControlBindings() {
        SessionControlBindings c{};
        c.gchandle_new = [](void*, bool pinned) -> std::uintptr_t {
            REQUIRE(!pinned);
            if (active->fail_next_gc_alloc) {
                active->fail_next_gc_alloc = false;
                return 0u;
            }
            const std::uintptr_t h = active->next_gc_handle++;
            active->live_gc_handles.insert(h);
            return h;
        };
        c.gchandle_free = [](std::uintptr_t h) {
            REQUIRE(active->live_gc_handles.erase(h) == 1u);
            active->freed_order.push_back(h);
        };
        c.runtime_invoke = [](const void* method, void* obj, void** params, void** exc) -> void* {
            auto* o = static_cast<FakeManagedObject*>(obj);
            const int mid = static_cast<const FakeMethod*>(method)->id;
            static int managed_exc = 42;
            if (mid == 3) {  // SaveAllOptionsManager(bool createBackup)
                REQUIRE(params != nullptr && params[0] != nullptr);
                ++o->save_calls;
                if (o->fail_save_options) {
                    if (exc != nullptr) {
                        *exc = &managed_exc;
                    }
                    return nullptr;
                }
                if (exc != nullptr) {
                    *exc = nullptr;
                }
                return nullptr;
            }
            if (mid == 2) {  // DisconnectAsync()
                ++o->disconnect_calls;
                if (!o->async_disconnect) {
                    o->connected = false;
                }
                if (exc != nullptr) {
                    *exc = nullptr;
                }
                return nullptr;
            }
            return nullptr;
        };
        c.object_get_class = [](void* obj) -> void* {
            return static_cast<FakeManagedObject*>(obj)->klass;
        };
        c.is_assignable_from = [](void* base, void* derived) -> bool { return base == derived; };
        c.transport_class = &transport_cls;
        c.options_class = &options_cls;
        c.transport_is_connected_method = &m_is_connected;
        c.transport_is_connected_fn = [](void* self, const void*) -> bool {
            return static_cast<FakeManagedObject*>(self)->connected;
        };
        c.transport_disconnect_method = &m_disconnect;
        c.transport_disconnect_fn = &m_disconnect;
        c.options_save_all_method = &m_save_all;
        c.options_save_all_fn = [](void*, bool, const void*) {};
        return c;
    }

    SessionDiscoveryBindings BuildDiscoveryBindings(const SessionObjectBindings& obj_bindings) {
        SessionDiscoveryBindings d{};
        d.object_get_class = obj_bindings.object_get_class;
        d.is_assignable_from = [](void* base, void* derived) -> bool {
            if (base == derived) {
                return true;
            }
            if (base == &active->dictionary_cls && derived == &active->registry_cls) {
                return true;
            }
            return false;
        };
        d.field_get_value = obj_bindings.field_get_value;
        d.object_get_virtual_method = [](void*, const void* iface_method) -> const void* {
            return iface_method;
        };
        d.method_get_class = [](const void* method) -> void* {
            const int mid = static_cast<const FakeMethod*>(method)->id;
            if (mid == 4) {
                return &active->dictionary_cls;
            }
            return &active->collection_cls;
        };
        d.class_is_valuetype = [](const void*) -> bool {
            return active->force_valuetype_declaring_class;
        };
        d.object_unbox = [](void* boxed) -> void* { return boxed; };
        d.array_new = [](void*, std::uintptr_t len) -> void* {
            ++active->array_alloc_calls;
            // Allocate contiguous header + void* slots so offset arithmetic mirrors IL2CPP arrays.
            auto arr = std::make_unique<FakeManagedArray>();
            arr->length = static_cast<std::uint32_t>(len);
            arr->storage.resize(4u + len, nullptr);
            void* raw = arr->storage.data();
            active->allocated_arrays.push_back(std::move(arr));
            return raw;
        };
        d.array_length = [](void* raw) -> std::uint32_t {
            for (const auto& arr : active->allocated_arrays) {
                if (arr->storage.data() == raw) {
                    return arr->length;
                }
            }
            return 0u;
        };
        d.array_header_size = []() -> std::uint32_t {
            return static_cast<std::uint32_t>(4u * sizeof(void*));
        };
        d.runtime_invoke = [](const void* method, void* obj, void** params, void** exc) -> void* {
            ++active->discovery_invoke_calls;
            auto* o = static_cast<FakeManagedObject*>(obj);
            const int mid = static_cast<const FakeMethod*>(method)->id;
            static int managed_exc = 99;
            if (o->fail_discovery_invoke) {
                if (exc != nullptr) {
                    *exc = &managed_exc;
                }
                return nullptr;
            }
            if (exc != nullptr) {
                *exc = nullptr;
            }
            if (mid == 4) {  // IDictionary.get_Values()
                return o->values_collection;
            }
            if (mid == 5) {  // ICollection.get_Count()
                active->boxed_count_storage = o->override_count >= 0
                    ? o->override_count
                    : static_cast<std::int32_t>(o->collection_entries.size());
                return &active->boxed_count_storage;
            }
            if (mid == 6) {  // ICollection.CopyTo(Array, int)
                REQUIRE(params != nullptr && params[0] != nullptr && params[1] != nullptr);
                std::int32_t idx = 0;
                std::memcpy(&idx, params[1], sizeof(idx));
                REQUIRE(idx == 0);
                auto** slots = static_cast<void**>(params[0]) + 4u;
                for (std::size_t i = 0; i < o->collection_entries.size(); ++i) {
                    slots[i] = o->collection_entries[i];
                }
                return nullptr;
            }
            return nullptr;
        };

        d.object_class = &object_cls;
        d.dictionary_class = &dictionary_cls;
        d.dictionary_get_values_method = &m_dict_get_values;
        d.collection_class = &collection_cls;
        d.collection_get_count_method = &m_coll_get_count;
        d.collection_copy_to_method = &m_coll_copy_to;
        d.connection_network_manager_field = &f_conn_net_mgr;
        d.network_manager_class = &network_mgr_cls;
        d.network_manager_game_transport_field = &f_net_mgr_game_trans;
        return d;
    }
};

FakeIl2CppEnv* FakeIl2CppEnv::active = nullptr;

SessionEndpoint BuildTestEndpoint(DofusSessionController& controller) {
    SessionEndpointConfig cfg{};
    cfg.provider_revision = "c2-controller-test";
    cfg.available_capabilities_mask =
        static_cast<std::uint32_t>(CapabilityId::SessionFactory) |
        static_cast<std::uint32_t>(CapabilityId::SessionTeardown) |
        static_cast<std::uint32_t>(CapabilityId::ExclusiveOwnerBinding) |
        static_cast<std::uint32_t>(CapabilityId::SessionObservation);
    cfg.hooks = controller.BuildHooks();
    auto resolver = controller.BuildObjectResolver();
    cfg.resolve_objects = [resolver](const SessionRegistry&, SessionKey key, OwnerTag,
                                     const SessionServiceHandles& handles) {
        return resolver(key, handles);
    };
    return SessionEndpoint(std::move(cfg));
}

// Staging validation, shared mutable conflict rejection, and rollback without save/disconnect.
void TestStagingValidationAndRollbackSafety() {
    FakeIl2CppEnv env{};
    FakeIl2CppEnv::active = &env;

    DofusSessionController controller(env.BuildObjectBindings(), env.BuildControlBindings());
    REQUIRE(controller.IsReady());
    SessionEndpoint endpoint = BuildTestEndpoint(controller);
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    FakeIl2CppEnv::FakeSessionObjects sess_a{};
    sess_a.Wire(env);

    // Invalid (not running) compositor rejected at stage.
    sess_a.compositor.running = false;
    REQUIRE(controller.StageDelegatedSession(OwnerTag{1}, sess_a.AsOwned()) ==
            StageDelegationStatus::RejectedInvalidObjects);
    REQUIRE(env.live_gc_handles.empty());

    // Valid stage for A -> 9 GC handles rooted.
    sess_a.compositor.running = true;
    REQUIRE(controller.StageDelegatedSession(OwnerTag{1}, sess_a.AsOwned()) ==
            StageDelegationStatus::Staged);
    REQUIRE(env.live_gc_handles.size() == 9u);

    // Duplicate owner rejected.
    FakeIl2CppEnv::FakeSessionObjects sess_b{};
    sess_b.Wire(env);
    REQUIRE(controller.StageDelegatedSession(OwnerTag{1}, sess_b.AsOwned()) ==
            StageDelegationStatus::RejectedDuplicateOwner);

    // Shared mutable bus conflict between A and B rejected before GC rooting.
    sess_b.compositor.bus = &sess_a.event_bus;
    sess_b.connection.bus = &sess_a.event_bus;
    sess_b.transport.bus = &sess_a.event_bus;
    sess_b.options.bus = &sess_a.event_bus;
    auto bad_b = sess_b.AsOwned();
    bad_b.event_bus = &sess_a.event_bus;
    REQUIRE(controller.StageDelegatedSession(OwnerTag{2}, bad_b) ==
            StageDelegationStatus::RejectedSharedObjectConflict);
    REQUIRE(env.live_gc_handles.size() == 9u);

    // Rollback before publication: transport disconnected before confirm_ready ->
    // MUST NOT call SaveAllOptionsManager or DisconnectAsync, and MUST release A's 9 GC handles!
    sess_a.transport.connected = false;
    SessionEndpointOpenRequest req{};
    req.owner = OwnerTag{1};
    const auto open_res = endpoint.OpenSession(registry, mailbox, req);
    REQUIRE(!open_res.Published() && open_res.status == EndpointOpenStatus::AcquisitionFailedRolledBack);
    REQUIRE(sess_a.options.save_calls == 0);
    REQUIRE(sess_a.transport.disconnect_calls == 0);
    REQUIRE(env.live_gc_handles.empty());
    REQUIRE(controller.ActiveSessionCount() == 0);
}

// Managed exception during SaveAllOptionsManager + isolated retry, AND async DisconnectAsync
//    polling until physical closure while B stays completely untouched.
void TestOptionsFailureRetryAndAsyncDisconnectPolling() {
    FakeIl2CppEnv env{};
    FakeIl2CppEnv::active = &env;

    std::vector<SessionKey> retired_keys{};
    DofusSessionController controller(
        env.BuildObjectBindings(),
        env.BuildControlBindings(),
        [&](SessionKey k, const OwnedSessionObjects&) { retired_keys.push_back(k); });
    SessionEndpoint endpoint = BuildTestEndpoint(controller);
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    FakeIl2CppEnv::FakeSessionObjects sess_a{};
    FakeIl2CppEnv::FakeSessionObjects sess_b{};
    sess_a.Wire(env, /*async_disc=*/true);
    sess_b.Wire(env, /*async_disc=*/false);

    REQUIRE(controller.StageDelegatedSession(OwnerTag{1}, sess_a.AsOwned()) ==
            StageDelegationStatus::Staged);
    REQUIRE(controller.StageDelegatedSession(OwnerTag{2}, sess_b.AsOwned()) ==
            StageDelegationStatus::Staged);
    REQUIRE(env.live_gc_handles.size() == 18u);

    const auto open_a = endpoint.OpenSession(registry, mailbox, {OwnerTag{1}, {}, 0});
    const auto open_b = endpoint.OpenSession(registry, mailbox, {OwnerTag{2}, {}, 0});
    REQUIRE(open_a.Published() && open_b.Published());

    // Inject managed exception on A's SaveAllOptionsManager AND async disconnect on A's transport.
    sess_a.options.fail_save_options = true;
    const auto close_a = endpoint.CloseSession(registry, mailbox, open_a.key);
    REQUIRE(close_a == CloseStatus::ClosedWithFault);
    REQUIRE(sess_a.options.save_calls == 1);
    REQUIRE(sess_a.transport.disconnect_calls == 1);
    REQUIRE(controller.PendingDisconnectCount() == 1);
    // All 9 GC handles for A remain rooted while disconnect is pending & options failed!
    REQUIRE(env.live_gc_handles.size() == 18u);
    REQUIRE(!registry.IsPhysicallyClosed(open_a.key));
    // B is completely untouched!
    REQUIRE(registry.IsReady(open_b.key));
    REQUIRE(sess_b.options.save_calls == 0 && sess_b.transport.disconnect_calls == 0);

    // Transport finishes disconnecting asynchronously -> poll completes connection obligation,
    // but close stays pending until failed options save is retried!
    sess_a.transport.connected = false;
    const auto polled1 = controller.PollPendingReleases(
        [&](SessionKey k, ObligationId oid, bool ok) {
            REQUIRE(ok);
            REQUIRE(registry.CompletePendingRelease(k, oid) == TransitionStatus::Applied);
        });
    REQUIRE(polled1 == 1);
    REQUIRE(!registry.IsPhysicallyClosed(open_a.key));
    REQUIRE(env.live_gc_handles.size() == 18u);

    // Retry failed options save on A (now succeeds) -> next poll completes A's close & frees 9 GC handles!
    sess_a.options.fail_save_options = false;
    // Obligation 5 is options (open=1, conn=2, reg=3, bus=4, options=5).
    REQUIRE(registry.RetryFailedObligation(open_a.key, ObligationId{5}) == TransitionStatus::Applied);
    REQUIRE(sess_a.options.save_calls == 2);

    const auto polled2 = controller.PollPendingReleases(
        [&](SessionKey k, ObligationId oid, bool ok) {
            REQUIRE(ok);
            REQUIRE(registry.CompletePendingRelease(k, oid) == TransitionStatus::Applied);
        });
    REQUIRE(polled2 == 1);
    REQUIRE(registry.IsPhysicallyClosed(open_a.key));
    REQUIRE(env.live_gc_handles.size() == 9u);  // Only B's 9 handles remain!
    REQUIRE(retired_keys.size() == 1 && retired_keys[0] == open_a.key);

    // Close B synchronously -> 0 live GC handles, B saved once and disconnected once.
    REQUIRE(endpoint.CloseSession(registry, mailbox, open_b.key) == CloseStatus::ClosedPhysically);
    REQUIRE(sess_b.options.save_calls == 1 && sess_b.transport.disconnect_calls == 1);
    REQUIRE(env.live_gc_handles.empty());
    REQUIRE(registry.CanCompleteHostShutdown());
}

// 20-cycle dual-session C2 endurance: B stays connected while A repeatedly opens,
//    persists options, disconnects asynchronously, retires, and reopens with renewed generation.
void TestTwentyCycleDualSessionEndurance() {
    FakeIl2CppEnv env{};
    FakeIl2CppEnv::active = &env;

    std::size_t retire_count = 0;
    DofusSessionController controller(
        env.BuildObjectBindings(),
        env.BuildControlBindings(),
        [&](SessionKey, const OwnedSessionObjects&) { ++retire_count; });
    SessionEndpoint endpoint = BuildTestEndpoint(controller);
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);

    FakeIl2CppEnv::FakeSessionObjects sess_b{};
    sess_b.Wire(env, /*async_disc=*/false);
    REQUIRE(controller.StageDelegatedSession(OwnerTag{2}, sess_b.AsOwned()) ==
            StageDelegationStatus::Staged);
    const auto open_b = endpoint.OpenSession(registry, mailbox, {OwnerTag{2}, {}, 0});
    REQUIRE(open_b.Published());

    for (int cycle = 1; cycle <= 20; ++cycle) {
        FakeIl2CppEnv::FakeSessionObjects sess_a{};
        sess_a.Wire(env, /*async_disc=*/(cycle % 2 == 0));

        REQUIRE(controller.StageDelegatedSession(OwnerTag{1}, sess_a.AsOwned()) ==
                StageDelegationStatus::Staged);
        const auto open_a = endpoint.OpenSession(registry, mailbox, {OwnerTag{1}, {}, 0});
        REQUIRE(open_a.Published());
        REQUIRE(env.live_gc_handles.size() == 18u);

        const auto close_a = endpoint.CloseSession(registry, mailbox, open_a.key);
        if (cycle % 2 == 0) {
            REQUIRE(close_a == CloseStatus::ClosedLogicallyPendingDrain);
            sess_a.transport.connected = false;
            const auto completed = controller.PollPendingReleases(
                [&](SessionKey k, ObligationId oid, bool ok) {
                    REQUIRE(ok);
                    REQUIRE(registry.CompletePendingRelease(k, oid) == TransitionStatus::Applied);
                });
            REQUIRE(completed == 2);
        } else {
            REQUIRE(close_a == CloseStatus::ClosedPhysically);
        }

        REQUIRE(registry.IsPhysicallyClosed(open_a.key));
        REQUIRE(sess_a.options.save_calls == 1 && sess_a.transport.disconnect_calls == 1);
        REQUIRE(env.live_gc_handles.size() == 9u);
        REQUIRE(registry.IsReady(open_b.key));
        REQUIRE(sess_b.options.save_calls == 0 && sess_b.transport.disconnect_calls == 0);
    }

    REQUIRE(endpoint.CloseSession(registry, mailbox, open_b.key) == CloseStatus::ClosedPhysically);
    REQUIRE(retire_count == 21u);
    REQUIRE(sess_b.options.save_calls == 1 && sess_b.transport.disconnect_calls == 1);
    REQUIRE(env.live_gc_handles.empty());
    REQUIRE(controller.ActiveSessionCount() == 0);
    REQUIRE(controller.StagedSessionCount() == 0);
    REQUIRE(registry.CanCompleteHostShutdown());
}

// Read-only 9-object discovery from a live compositor via public collection interfaces,
//    rejecting ambiguity, exceptions, value-type thunks, oversized collections, and feeding
//    discovered objects directly into DofusSessionController for a full open/close cycle.
void TestLiveDiscoveryAndEndToEndControl() {
    FakeIl2CppEnv env{};
    FakeIl2CppEnv::active = &env;

    const SessionObjectBindings obj_bindings = env.BuildObjectBindings();
    const SessionDiscoveryBindings disc = env.BuildDiscoveryBindings(obj_bindings);
    REQUIRE(disc.Complete());

    SessionDiscoveryBindings incomplete_disc{};
    REQUIRE(!incomplete_disc.Complete());

    FakeIl2CppEnv::FakeSessionObjects sess{};
    sess.Wire(env, /*async_disc=*/false);
    FakeManagedObject net_mgr{};
    net_mgr.klass = &env.network_mgr_cls;
    net_mgr.game_transport = &sess.transport;
    sess.connection.network_manager = &net_mgr;

    FakeManagedObject other_svc{};
    other_svc.klass = &env.other_service_cls;

    FakeManagedObject values_coll{};
    values_coll.klass = &env.collection_cls;
    // Same connection registered under two interface keys is deduplicated, not rejected.
    values_coll.collection_entries = {&other_svc, &sess.connection, nullptr, &sess.connection, &sess.options};
    sess.registry.values_collection = &values_coll;

    // Incomplete bindings fail closed.
    REQUIRE(!incomplete_disc.Discover(&sess.compositor, obj_bindings).has_value());

    // Happy path: discovers all 9 pointers and matches expected objects.
    const auto found = disc.Discover(&sess.compositor, obj_bindings);
    REQUIRE(found.has_value());
    REQUIRE(found->compositor == &sess.compositor);
    REQUIRE(found->connection == &sess.connection);
    REQUIRE(found->event_bus == &sess.event_bus);
    REQUIRE(found->registry == &sess.registry);
    REQUIRE(found->transport == &sess.transport);
    REQUIRE(found->channel == &sess.channel);
    REQUIRE(found->options == &sess.options);
    REQUIRE(found->game_options == &sess.game_options);
    REQUIRE(found->preset_options == &sess.preset_options);
    REQUIRE(obj_bindings.Matches(*found));

    // Feed discovered objects straight into DofusSessionController for full open -> close cycle.
    DofusSessionController controller(obj_bindings, env.BuildControlBindings());
    SessionEndpoint endpoint = BuildTestEndpoint(controller);
    SessionRegistry registry(HostIncarnation{1});
    SessionMailbox mailbox(registry);
    REQUIRE(controller.StageDelegatedSession(OwnerTag{7}, *found) == StageDelegationStatus::Staged);
    const auto opened = endpoint.OpenSession(registry, mailbox, {OwnerTag{7}, {}, 0});
    REQUIRE(opened.Published());
    REQUIRE(endpoint.CloseSession(registry, mailbox, opened.key) == CloseStatus::ClosedPhysically);
    REQUIRE(sess.options.save_calls == 1 && sess.transport.disconnect_calls == 1);
    REQUIRE(env.live_gc_handles.empty());

    // Not-running compositor skips managed reflection entirely.
    const int calls_before = env.discovery_invoke_calls;
    sess.compositor.running = false;
    REQUIRE(!disc.Discover(&sess.compositor, obj_bindings).has_value());
    REQUIRE(env.discovery_invoke_calls == calls_before);
    sess.compositor.running = true;

    // Ambiguous duplicate connection (two distinct instances on the same bus) is rejected.
    FakeManagedObject second_conn{};
    second_conn.klass = &env.connection_cls;
    second_conn.bus = &sess.event_bus;
    second_conn.network_manager = &net_mgr;
    values_coll.collection_entries.push_back(&second_conn);
    REQUIRE(!disc.Discover(&sess.compositor, obj_bindings).has_value());
    values_coll.collection_entries.pop_back();

    // Managed exception during get_Values or CopyTo is isolated cleanly.
    sess.registry.fail_discovery_invoke = true;
    REQUIRE(!disc.Discover(&sess.compositor, obj_bindings).has_value());
    sess.registry.fail_discovery_invoke = false;

    values_coll.fail_discovery_invoke = true;
    REQUIRE(!disc.Discover(&sess.compositor, obj_bindings).has_value());
    values_coll.fail_discovery_invoke = false;

    // Value-type declaring class guard prevents invoking boxed value-type methods.
    env.force_valuetype_declaring_class = true;
    REQUIRE(!disc.Discover(&sess.compositor, obj_bindings).has_value());
    env.force_valuetype_declaring_class = false;

    // Oversized count rejected before allocating any managed array.
    const int allocs_before = env.array_alloc_calls;
    values_coll.override_count = SessionDiscoveryBindings::kMaxRegistryServices + 1;
    REQUIRE(!disc.Discover(&sess.compositor, obj_bindings).has_value());
    REQUIRE(env.array_alloc_calls == allocs_before);
    values_coll.override_count = 0;
    REQUIRE(!disc.Discover(&sess.compositor, obj_bindings).has_value());
    REQUIRE(env.array_alloc_calls == allocs_before);
    values_coll.override_count = -1;

    // Missing network_manager or missing channel fails closed.
    sess.connection.network_manager = nullptr;
    REQUIRE(!disc.Discover(&sess.compositor, obj_bindings).has_value());
    sess.connection.network_manager = &net_mgr;

    sess.transport.channel = nullptr;
    REQUIRE(!disc.Discover(&sess.compositor, obj_bindings).has_value());
    sess.transport.channel = &sess.channel;
    REQUIRE(disc.Discover(&sess.compositor, obj_bindings).has_value());
}

}  // namespace

int main() {
    TestStagingValidationAndRollbackSafety();
    TestOptionsFailureRetryAndAsyncDisconnectPolling();
    TestTwentyCycleDualSessionEndurance();
    TestLiveDiscoveryAndEndToEndControl();

    std::cout << "PASS: All C2 DofusSessionController lifecycle, discovery, and 20-cycle endurance tests passed.\n";
    return 0;
}
