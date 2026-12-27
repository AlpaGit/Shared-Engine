#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "Runtime/Adapters/Compatibility/Dofus/CompatibilityProfile.h"
#include "Runtime/Adapters/Compatibility/Dofus/ProfileLoader.h"
#include "Runtime/Adapters/Lifecycle/Dofus/HostBoundary.h"
#include "Runtime/Adapters/Sessions/Dofus/SessionEndpoint.h"
#include "Runtime/Bootstrap/Host/CompatibilityHostBuilder.h"
#include "Runtime/Bootstrap/Host/HostComposition.h"
#include "Runtime/Bootstrap/Host/HostLifetime.h"
#include "Runtime/Core/Diagnostics/CapabilityContract.h"
#include "Runtime/Core/Events/SessionMailbox.h"
#include "Runtime/Core/Sessions/SessionKey.h"
#include "Runtime/Core/Sessions/SessionRegistry.h"

namespace {

using namespace single_window::core::diagnostics;
using namespace single_window::core::events;
using namespace single_window::core::sessions;
using single_window::adapters::compatibility::dofus::ClientFingerprint;
using single_window::adapters::compatibility::dofus::ComputeSha256Hex;
using single_window::adapters::compatibility::dofus::ProfileLoader;
using single_window::adapters::compatibility::dofus::ProfileLoadRequest;
using single_window::adapters::compatibility::dofus::ProfileLoadStatus;
using single_window::adapters::lifecycle::dofus::DofusLifecycleHooks;
using single_window::adapters::lifecycle::dofus::HostBoundary;
using single_window::adapters::lifecycle::dofus::HostBoundaryConfig;
using single_window::adapters::sessions::dofus::DofusSessionHooks;
using single_window::adapters::sessions::dofus::SessionEndpoint;
using single_window::adapters::sessions::dofus::SessionEndpointConfig;
using single_window::bootstrap::host::BuildLifecycleConfig;
using single_window::bootstrap::host::BuildSessionConfig;
using single_window::bootstrap::host::HostComposition;
using single_window::bootstrap::host::HostLifetime;

int g_failures = 0;

void Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "[FAIL] " << message << "\n";
        ++g_failures;
    }
}

constexpr std::uint32_t kLifecycleCaps =
    static_cast<std::uint32_t>(CapabilityId::MainThreadIdentity) |
    static_cast<std::uint32_t>(CapabilityId::StableFrameBoundary) |
    static_cast<std::uint32_t>(CapabilityId::HostShutdownHook);

constexpr std::uint32_t kSessionCaps =
    static_cast<std::uint32_t>(CapabilityId::SessionFactory) |
    static_cast<std::uint32_t>(CapabilityId::SessionTeardown) |
    static_cast<std::uint32_t>(CapabilityId::ExclusiveOwnerBinding);

const std::string kFixtureAssemblySha =
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
const std::string kFixtureMetadataSha =
    "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";

struct TempProfileDir {
    std::filesystem::path path;

    explicit TempProfileDir(const std::string& label) {
        static std::uint64_t seq = 0;
        ++seq;
        const auto stamp = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        path = std::filesystem::temp_directory_path() /
               ("sw_t09_" + label + "_" + std::to_string(stamp) + "_" + std::to_string(seq));
        std::filesystem::create_directories(path);
    }

    ~TempProfileDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void WriteFixtureProfileBundle(
    const std::filesystem::path& bundle_dir,
    const std::string& client_version,
    const std::string& engine_version,
    const std::string& provenance,
    const std::string& revision) {
    std::filesystem::create_directories(bundle_dir);

    std::ostringstream sym_os;
    sym_os << "{\n"
           << "  \"schema_version\": 1,\n"
           << "  \"client_version\": \"" << client_version << "\",\n"
           << "  \"provenance\": \"" << provenance << "\",\n"
           << "  \"catalog_revision\": \"" << revision << "\",\n"
           << "  \"metadata_sha256\": \"" << kFixtureMetadataSha << "\",\n"
           << "  \"symbols\": {\n"
           << "    \"lifecycle.compositor.type\": {\"target\": \"FixComp\", \"kind\": \"type\"},\n"
           << "    \"lifecycle.compositor.base_type\": {\"target\": \"FixBaseComp\", \"kind\": \"type\"},\n"
           << "    \"lifecycle.compositor.update_method\": {\"target\": \"FixUpdate\", \"kind\": \"method\"},\n"
           << "    \"lifecycle.compositor.quit_method\": {\"target\": \"FixQuit\", \"kind\": \"method\"},\n"
           << "    \"lifecycle.time.frame_count_method\": {\"target\": \"get_frameCount\", \"kind\": \"method\"},\n"
           << "    \"lifecycle.application.quitting_add_method\": {\"target\": \"add_q\", \"kind\": \"method\"},\n"
           << "    \"lifecycle.application.quitting_remove_method\": {\"target\": \"rem_q\", \"kind\": \"method\"},\n"
           << "    \"lifecycle.sync_context.type\": {\"target\": \"FixSyncCtx\", \"kind\": \"type\"},\n"
           << "    \"lifecycle.sync_context.get_current_method\": {\"target\": \"get_Current\", \"kind\": \"method\"},\n"
           << "    \"lifecycle.unity_sync_context.type\": {\"target\": \"FixHostSyncCtx\", \"kind\": \"type\"},\n"
           << "    \"lifecycle.unity_sync_context.main_thread_id_method\": {\"target\": \"get_MainThreadId\", \"kind\": \"method\"},\n"
           << "    \"lifecycle.thread.type\": {\"target\": \"FixThread\", \"kind\": \"type\"},\n"
           << "    \"lifecycle.thread.get_current_method\": {\"target\": \"get_CurrentThread\", \"kind\": \"method\"},\n"
           << "    \"lifecycle.thread.managed_id_method\": {\"target\": \"get_ManagedThreadId\", \"kind\": \"method\"},\n"
           << "    \"session.compositor.bus_field\": {\"target\": \"f_bus\", \"kind\": \"field\"},\n"
           << "    \"session.compositor.registry_field\": {\"target\": \"f_reg\", \"kind\": \"field\"},\n"
           << "    \"session.compositor.running_field\": {\"target\": \"f_running\", \"kind\": \"field\"},\n"
           << "    \"session.transport.type\": {\"target\": \"test_session_transport_type\", \"kind\": \"type\"},\n"
           << "    \"session.transport.bus_field\": {\"target\": \"test_session_transport_bus_field\", \"kind\": \"field\"},\n"
           << "    \"session.transport.channel_field\": {\"target\": \"test_session_transport_channel_field\", \"kind\": \"field\"},\n"
           << "    \"session.transport.is_connected_method\": {\"target\": \"test_is_connected\", \"kind\": \"method\"},\n"
           << "    \"session.transport.disconnect_method\": {\"target\": \"test_disconnect\", \"kind\": \"method\"},\n"
           << "    \"session.channel.type\": {\"target\": \"test_session_channel_type\", \"kind\": \"type\"},\n"
           << "    \"session.options.bus_field\": {\"target\": \"test_session_options_bus_field\", \"kind\": \"field\"},\n"
           << "    \"session.options.game_field\": {\"target\": \"test_session_options_game_field\", \"kind\": \"field\"},\n"
           << "    \"session.options.presets_field\": {\"target\": \"test_session_options_presets_field\", \"kind\": \"field\"},\n"
           << "    \"session.options.save_all_method\": {\"target\": \"test_save_all_options\", \"kind\": \"method\"},\n"
           << "    \"session.event_bus.type\": {\"target\": \"t_bus\", \"kind\": \"type\"},\n"
           << "    \"session.connection.type\": {\"target\": \"t_conn\", \"kind\": \"type\"},\n"
           << "    \"session.connection.bus_field\": {\"target\": \"f_cbus\", \"kind\": \"field\"},\n"
           << "    \"session.connection.network_manager_field\": {\"target\": \"f_cnet\", \"kind\": \"field\"},\n"
           << "    \"session.network_manager.type\": {\"target\": \"t_net\", \"kind\": \"type\"},\n"
           << "    \"session.network_manager.game_transport_field\": {\"target\": \"f_ntrans\", \"kind\": \"field\"},\n"
           << "    \"session.object.type\": {\"target\": \"Object\", \"kind\": \"type\"},\n"
           << "    \"session.dictionary.type\": {\"target\": \"IDictionary\", \"kind\": \"type\"},\n"
           << "    \"session.dictionary.get_values_method\": {\"target\": \"get_Values\", \"kind\": \"method\"},\n"
           << "    \"session.collection.type\": {\"target\": \"ICollection\", \"kind\": \"type\"},\n"
           << "    \"session.collection.get_count_method\": {\"target\": \"get_Count\", \"kind\": \"method\"},\n"
           << "    \"session.collection.copy_to_method\": {\"target\": \"CopyTo\", \"kind\": \"method\"},\n"
           << "    \"session.options.type\": {\"target\": \"t_opts\", \"kind\": \"type\"}\n"
           << "  }\n"
           << "}\n";
    const std::string sym_json = sym_os.str();
    const std::string sym_sha = ComputeSha256Hex(sym_json);
    {
        std::ofstream out(bundle_dir / "symbols.json", std::ios::binary | std::ios::trunc);
        out.write(sym_json.data(), static_cast<std::streamsize>(sym_json.size()));
    }

    std::ostringstream prof_os;
    prof_os << "{\n"
            << "  \"schema_version\": 1,\n"
            << "  \"client_version\": \"" << client_version << "\",\n"
            << "  \"engine_version\": \"" << engine_version << "\",\n"
            << "  \"assembly_sha256\": \"" << kFixtureAssemblySha << "\",\n"
            << "  \"metadata_sha256\": \"" << kFixtureMetadataSha << "\",\n"
            << "  \"provenance\": \"" << provenance << "\",\n"
            << "  \"catalog_revision\": \"" << revision << "\",\n"
            << "  \"symbols_file\": \"symbols.json\",\n"
            << "  \"symbols_sha256\": \"" << sym_sha << "\",\n"
            << "  \"capabilities\": {\n"
            << "    \"mandatory\": [\n"
            << "      \"MainThreadIdentity\",\n"
            << "      \"StableFrameBoundary\",\n"
            << "      \"HostShutdownHook\",\n"
            << "      \"SessionFactory\",\n"
            << "      \"SessionTeardown\",\n"
            << "      \"ExclusiveOwnerBinding\"\n"
            << "    ],\n"
            << "    \"optional_counters\": [\"ProcessMemoryCounters\"]\n"
            << "  },\n"
            << "  \"verification\": {\n"
            << "    \"static_only\": true,\n"
            << "    \"runtime_playability_verified\": false\n"
            << "  }\n"
            << "}\n";
    const std::string prof_json = prof_os.str();
    {
        std::ofstream out(bundle_dir / "profile.json", std::ios::binary | std::ios::trunc);
        out.write(prof_json.data(), static_cast<std::streamsize>(prof_json.size()));
    }
}

ClientFingerprint MakeMatchingObserved() {
    ClientFingerprint fp{};
    fp.client_version = "9.8.4.9";
    fp.engine_version = "6000.3.16f1";
    fp.assembly_sha256 = kFixtureAssemblySha;
    fp.metadata_sha256 = kFixtureMetadataSha;
    fp.profile_provenance = "fixture-catalog-alpha";
    fp.catalog_revision = "rev-01";
    return fp;
}

class FakeOptionalCounterProvider final : public ICounterProvider {
public:
    explicit FakeOptionalCounterProvider(std::uint32_t caps) : caps_(caps) {}

    std::uint32_t SupportedCounterCapabilitiesMask() const noexcept override { return caps_; }

    std::vector<CounterSample> Sample(
        std::uint64_t timestamp_ns,
        std::uint32_t enabled_counter_mask) override {
        ++sample_calls;
        if (!HasCapability(enabled_counter_mask, CapabilityId::ProcessMemoryCounters)) {
            return {};
        }
        CounterSample s{};
        s.name = "process.working_set_private";
        s.timestamp_ns = timestamp_ns;
        s.availability = CounterAvailability::Available;
        s.unit = CounterUnit::Bytes;
        s.value = 1048576.0;
        return {s};
    }

    void Release() override { released_ = true; }
    bool IsReleased() const noexcept override { return released_; }

    std::uint64_t sample_calls = 0;

private:
    std::uint32_t caps_ = 0;
    bool released_ = false;
};

SessionEndpointOpenRequest MakeOpenRequest(
    OwnerTag owner,
    std::uint64_t base_handle,
    std::vector<std::uint64_t> immutable = {},
    std::uint64_t release_deadline = 0) {
    SessionEndpointOpenRequest req{};
    req.owner = owner;
    req.handles.connection_handle = base_handle + 1;
    req.handles.event_bus_handle = base_handle + 2;
    req.handles.mutable_registry_handle = base_handle + 3;
    req.handles.options_store_handle = base_handle + 4;
    req.handles.immutable_resource_handles = std::move(immutable);
    req.release_deadline = release_deadline;
    return req;
}

// Explicit functional test doubles live strictly under Tests/ (never defaulted in production adapters).
DofusLifecycleHooks MakeTestLifecycleHooks() {
    DofusLifecycleHooks hooks{};
    hooks.install_hooks = []() { return true; };
    hooks.uninstall_hooks = []() {};
    return hooks;
}

DofusSessionHooks MakeTestSessionHooks() {
    DofusSessionHooks hooks{};
    hooks.open_session = [](SessionKey, ObligationId, const SessionEndpointOpenRequest& request) {
        return request.handles;
    };
    hooks.confirm_ready = [](SessionKey, const SessionServiceHandles&) { return true; };
    hooks.close_session = [](SessionKey, bool) { return ReleaseOutcome::Completed; };
    hooks.acquire_connection = [](SessionKey, ObligationId, std::uint64_t) { return true; };
    hooks.acquire_options = [](SessionKey, ObligationId, std::uint64_t) { return true; };
    hooks.release_options = [](SessionKey, std::uint64_t, bool) { return ReleaseOutcome::Completed; };
    hooks.release_connection = [](SessionKey, std::uint64_t) { return ReleaseOutcome::Completed; };
    hooks.attach_mutable_registry = [](SessionKey, ObligationId, std::uint64_t) { return true; };
    hooks.detach_mutable_registry = [](SessionKey, std::uint64_t) { return ReleaseOutcome::Completed; };
    hooks.subscribe_event_bus = [](SessionKey, ObligationId, std::uint64_t) { return true; };
    hooks.unsubscribe_event_bus = [](SessionKey, std::uint64_t) { return ReleaseOutcome::Completed; };
    hooks.acquire_immutable_resource = [](SessionKey, ObligationId, std::uint64_t) { return true; };
    hooks.release_immutable_resource = [](SessionKey, std::uint64_t) { return ReleaseOutcome::Completed; };
    return hooks;
}

CapabilityCheckResult MakeAdmittedReadiness(std::uint32_t caps = kLifecycleCaps) {
    CapabilityCheckResult r{};
    r.precheck_admitted = true;
    r.runtime_playability_verified = false;
    r.reason = ReadinessReason::Admitted;
    r.declared_mask = caps;
    r.static_compatible_mask = caps;
    r.available_mask = caps;
    r.detail = "Fixture readiness admitted.";
    return r;
}

HostBoundaryConfig MakeTestLifecycleConfig(std::uint32_t caps = kLifecycleCaps) {
    HostBoundaryConfig cfg{};
    cfg.provider_revision = "fixture-lifecycle-rev-01";
    cfg.readiness = MakeAdmittedReadiness(caps);
    cfg.available_capabilities_mask = caps;
    cfg.hooks = MakeTestLifecycleHooks();
    return cfg;
}

SessionEndpointConfig MakeTestSessionConfig(std::uint32_t caps = kSessionCaps) {
    SessionEndpointConfig cfg{};
    cfg.provider_revision = "fixture-sessions-rev-01";
    cfg.available_capabilities_mask = caps;
    cfg.hooks = MakeTestSessionHooks();
    return cfg;
}

void TestReferenceHooksAloneCannotControlSessions() {
    DofusSessionHooks refs{};
    const auto full = MakeTestSessionHooks();
    refs.acquire_connection = full.acquire_connection;
    refs.release_connection = full.release_connection;
    refs.attach_mutable_registry = full.attach_mutable_registry;
    refs.detach_mutable_registry = full.detach_mutable_registry;
    refs.subscribe_event_bus = full.subscribe_event_bus;
    refs.unsubscribe_event_bus = full.unsubscribe_event_bus;
    auto cfg = MakeTestSessionConfig();
    cfg.hooks = refs;
    SessionEndpoint endpoint(cfg);
    Expect(!HasCapability(endpoint.AvailableCapabilitiesMask(), CapabilityId::SessionFactory) &&
               !HasCapability(endpoint.AvailableCapabilitiesMask(), CapabilityId::SessionTeardown),
           "Six reference hooks cannot create or retire a client session");
    auto missing_options = MakeTestSessionConfig();
    missing_options.hooks.acquire_options = {};
    missing_options.hooks.release_options = {};
    SessionEndpoint incomplete(missing_options);
    Expect(!HasCapability(incomplete.AvailableCapabilitiesMask(), CapabilityId::SessionFactory) &&
               !HasCapability(incomplete.AvailableCapabilitiesMask(), CapabilityId::SessionTeardown),
           "A session endpoint cannot omit the entire options lifecycle");

    HostIncarnationSequence hosts;
    HostBoundary lifecycle(MakeTestLifecycleConfig());
    SessionEndpoint sessions(MakeTestSessionConfig());
    HostComposition comp(*hosts.Next(), &lifecycle, &sessions, nullptr);
    HostLifetime lifetime(comp);
    Expect(lifetime.Start().precheck_admitted, "Start with complete control");
    auto req = MakeOpenRequest(OwnerTag{1}, 100);
    req.handles.connection_handle = req.handles.event_bus_handle;
    Expect(!lifetime.OpenSession(req, 0).Published(), "Connection and bus cannot alias");
    req = MakeOpenRequest(OwnerTag{2}, 200);
    req.handles.immutable_resource_handles = {req.handles.options_store_handle};
    Expect(!lifetime.OpenSession(req, 0).Published(), "Mutable options cannot be shared as an immutable asset");

    single_window::bootstrap::host::HostWiringConfig wiring{};
    wiring.registry_config.initial_obligation_id = UINT64_MAX;
    HostBoundary other_lifecycle(MakeTestLifecycleConfig());
    HostComposition exhausted(*hosts.Next(), &other_lifecycle, &sessions, nullptr, wiring);
    HostLifetime other(exhausted);
    Expect(other.Start().precheck_admitted, "Start with a final available obligation");
    auto result = other.OpenSession(MakeOpenRequest(OwnerTag{3}, 300), 0);
    Expect(!result.Published() && !sessions.IsSessionBound(result.key) &&
               exhausted.Registry().HostObligationBalance().IsPhysicallyClear(),
           "Exhaustion during opening cannot strand a session or lease");
}

void TestControlledSessionTransfer() {
    using single_window::adapters::sessions::dofus::OwnedSessionObjects;
    using single_window::adapters::sessions::dofus::SessionObjectBindings;
    using single_window::bootstrap::host::BuildControlledSessionConfig;
    TempProfileDir dir("owned");
    WriteFixtureProfileBundle(dir.path / "9.8.4.9", "9.8.4.9", "6000.3.16f1", "fixture-catalog-alpha", "rev-01");
    ProfileLoader loader;
    ProfileLoadRequest req{};
    req.profiles_root = dir.path;
    req.observed = MakeMatchingObserved();
    const auto profile = loader.LoadOnce(req);
    HostBoundary lifecycle(BuildLifecycleConfig(profile, MakeTestLifecycleHooks()));

    struct Object {
        void* type;
        void* bus = nullptr;
        void* registry = nullptr;
        bool running = true;
        void* channel = nullptr;
        void* game = nullptr;
        void* presets = nullptr;
    };
    int compositor_type{}, connection_type{}, bus_type{}, bus_field = 1, registry_field = 2, running_field = 3;
    SessionObjectBindings objects{};
    int transport_type{}, channel_type{}, channel_field = 4;
    int options_type{}, game_field = 5, presets_field = 6;
    objects.is_assignable_from = [](void* base, void* concrete) { return base == concrete; };
    objects.object_get_class = [](void* instance) { return static_cast<Object*>(instance)->type; };
    objects.field_get_value = [](void* instance, void* field, void* out) {
        const auto* obj = static_cast<Object*>(instance);
        if (*static_cast<int*>(field) == 3) {
            *static_cast<bool*>(out) = obj->running;
            return;
        }
        const auto id = *static_cast<int*>(field);
        switch (id) {
            case 1: *static_cast<void**>(out) = obj->bus; break;
            case 2: *static_cast<void**>(out) = obj->registry; break;
            case 4: *static_cast<void**>(out) = obj->channel; break;
            case 5: *static_cast<void**>(out) = obj->game; break;
            case 6: *static_cast<void**>(out) = obj->presets; break;
        }
    };
    objects.compositor_class = &compositor_type;
    objects.connection_class = &connection_type;
    objects.event_bus_class = &bus_type;
    objects.registry_field = &registry_field;
    objects.running_field = &running_field;
    objects.connection_bus_field = objects.compositor_bus_field = &bus_field;
    objects.transport_class = &transport_type;
    objects.channel_class = &channel_type;
    objects.transport_bus_field = &bus_field;
    objects.transport_channel_field = &channel_field;
    objects.options_class = &options_type;
    objects.options_bus_field = &bus_field;
    objects.game_options_field = &game_field;
    objects.preset_options_field = &presets_field;
    struct World {
        int registry{};
        Object bus, compositor, connection, transport, channel, options;
        int game{}, presets{};
        std::shared_ptr<int> lease = std::make_shared<int>(0);
    };
    World worlds[2]{};
    for (auto& world : worlds) {
        world.bus.type = &bus_type;
        world.compositor = {&compositor_type, &world.bus, &world.registry};
        world.connection = {&connection_type, &world.bus};
        world.transport = {&transport_type, &world.bus};
        world.channel.type = &channel_type;
        world.transport.channel = &world.channel;
        world.options = {&options_type, &world.bus};
        world.options.game = &world.game;
        world.options.presets = &world.presets;
    }

    HostIncarnationSequence hosts;
    auto hooks = MakeTestSessionHooks();
    int opens = 0, closes = 0, subscriptions = 0, retirements = 0;
    int saves = 0, discarded = 0, option_leases = 0;
    bool defer_save = false;
    int saved_values[2]{};
    int saved_presets[2]{};
    bool ready = true, pending = false, close_inline = false, omit_transport = false;
    bool close_on_ready = false, close_on_resolve = false;
    HostLifetime* host = nullptr;
    ObligationId close_id{}, connection_id{}, options_id{};
    hooks.open_session = [&](SessionKey key, ObligationId oid, const SessionEndpointOpenRequest& intent) {
        Expect(intent.handles.connection_handle == 0, "Factory receives only owner intent");
        ++opens;
        close_id = oid;
        if (close_inline) {
            host->CloseSession(key, 0);
        }
        return MakeOpenRequest(intent.owner, intent.owner.value * 100).handles;
    };
    hooks.close_session = [&](SessionKey, bool published) {
        ++closes;
        if (published) ++retirements;
        return pending ? ReleaseOutcome::Pending : ReleaseOutcome::Completed;
    };
    hooks.acquire_connection = [&](SessionKey, ObligationId id, std::uint64_t) {
        connection_id = id;
        return true;
    };
    hooks.release_connection = [&](SessionKey, std::uint64_t) {
        return pending ? ReleaseOutcome::Pending : ReleaseOutcome::Completed;
    };
    hooks.subscribe_event_bus = [&](SessionKey, ObligationId, std::uint64_t) { ++subscriptions; return true; };
    hooks.unsubscribe_event_bus = [&](SessionKey, std::uint64_t) { --subscriptions; return ReleaseOutcome::Completed; };
    hooks.acquire_options = [&](SessionKey, ObligationId id, std::uint64_t handle) {
        Expect(handle == 104 || handle == 204, "Options belong to the factory transfer");
        options_id = id;
        ++option_leases;
        return true;
    };
    hooks.release_options = [&](SessionKey, std::uint64_t handle, bool save) {
        const auto index = handle == 104 ? 0 : 1;
        if (defer_save) {
            Expect(save && subscriptions == 2, "Capture published options before service removal");
            return ReleaseOutcome::Pending;
        }
        --option_leases;
        if (save) {
            saved_values[index] = worlds[index].game;
            saved_presets[index] = worlds[index].presets;
            ++saves;
        } else {
            ++discarded;
        }
        return pending ? ReleaseOutcome::Pending : ReleaseOutcome::Completed;
    };
    bool replace_on_ready = false;
    bool replace_lease = false;
    int replacement{};
    hooks.confirm_ready = [&](SessionKey key, const SessionServiceHandles&) {
        if (replace_on_ready) {
            worlds[0].options.game = &replacement;
        }
        if (replace_lease) {
            worlds[0].lease = std::make_shared<int>(0);
        }
        if (close_on_ready) {
            host->CloseSession(key, 0);
            Expect(!host->CanCompleteShutdown(), "An outer provider call still borrows the host after nested close");
        }
        return ready;
    };
    bool reuse_b = false, foreign_owner = false, stale = false, unrooted = false;
    int resolutions = 0;
    auto resolve = [&](SessionKey key, const SessionServiceHandles& handles) {
        ++resolutions;
        if (close_on_resolve) {
            host->CloseSession(key, 0);
        }
        auto& world = worlds[handles.connection_handle == 101 && !reuse_b ? 0 : 1];
        if (stale) ++key.generation.value;
        const auto owner = foreign_owner ? 9ULL : handles.connection_handle / 100;
        return OwnedSessionObjects{&world.compositor, &world.connection, &world.bus, &world.registry,
                                   omit_transport ? nullptr : &world.transport, &world.channel, &world.options,
                                   world.options.game, world.options.presets, OwnerTag{owner}, key,
                                   unrooted ? nullptr : world.lease};
    };
    SessionEndpoint missing(BuildControlledSessionConfig(profile, lifecycle, nullptr, hooks, resolve));
    Expect(!HasCapability(missing.AvailableCapabilitiesMask(), CapabilityId::SessionFactory),
           "Unresolved IL2CPP objects cannot grant control");
    auto incomplete = objects;
    incomplete.running_field = nullptr;
    SessionEndpoint unchecked(BuildControlledSessionConfig(profile, lifecycle, &incomplete, hooks, resolve));
    Expect(!HasCapability(unchecked.AvailableCapabilitiesMask(), CapabilityId::SessionFactory),
           "A missing compositor readiness field blocks control");
    SessionEndpoint sessions(BuildControlledSessionConfig(profile, lifecycle, &objects, hooks, resolve));
    HostComposition comp(*hosts.Next(), &lifecycle, &sessions, nullptr);
    HostLifetime lifetime(comp);
    host = &lifetime;
    Expect(lifetime.Start().precheck_admitted, "Complete provider and profile admitted");
    auto open = [&](std::uint64_t owner) { return lifetime.OpenSession(MakeOpenRequest(OwnerTag{owner}, 900), 0); };
    Expect(!open(1).Published() && opens == 0, "Unverified thread cannot invoke the session factory");
    lifecycle.ReportObservedEngineThread(std::this_thread::get_id(), true);
    close_inline = true;
    Expect(!open(1).Published() && closes == 1, "Synchronous close retires the transfer exactly once");
    close_inline = false;
    ready = false;
    Expect(!open(1).Published() && closes == 2 && subscriptions == 0,
           "Reference acquisition alone cannot publish an unready client");
    ready = true;
    worlds[0].connection.bus = &worlds[1].bus;
    Expect(!open(1).Published() && closes == 3 && subscriptions == 0,
           "Connection and compositor must resolve to the same live bus");
    worlds[0].connection.bus = &worlds[0].bus;
    worlds[0].compositor.registry = &worlds[1].registry;
    Expect(!open(1).Published() && closes == 4 && subscriptions == 0, "Replaced registry blocks publication");
    worlds[0].compositor.registry = &worlds[0].registry;
    worlds[0].bus.type = &connection_type;
    Expect(!open(1).Published() && subscriptions == 0, "A foreign bus type cannot be published");
    worlds[0].bus.type = &bus_type;
    worlds[0].compositor.registry = &worlds[0].bus;
    Expect(!objects.Matches({&worlds[0].compositor, &worlds[0].connection, &worlds[0].bus, &worlds[0].bus,
                             &worlds[0].transport, &worlds[0].channel, &worlds[0].options,
                             &worlds[0].game, &worlds[0].presets}),
           "Opaque identities cannot hide a live registry alias");
    worlds[0].compositor.registry = &worlds[0].registry;
    close_on_ready = true;
    const int before_ready = resolutions;
    Expect(!open(1).Published() && subscriptions == 0, "Close during final readiness prevents publication");
    Expect(resolutions == before_ready + 1, "Do not resolve objects again after close during readiness");
    Expect(lifetime.CanCompleteShutdown(), "Nested close drains after the outer provider returns");
    close_on_ready = false;
    close_on_resolve = true;
    Expect(!open(1).Published() && subscriptions == 0, "Close during object resolution prevents publication");
    close_on_resolve = false;
    worlds[0].compositor.running = false;
    Expect(objects.Inspect(&worlds[0].compositor).has_value(), "An initializing compositor remains observable");
    Expect(!objects.InspectRunning(&worlds[0].compositor), "Wait until the technical compositor runs");
    const auto initializing = open(1);
    Expect(!initializing.Published() && subscriptions == 0 && !sessions.IsSessionBound(initializing.key),
           "A provider cannot publish an initializing compositor even with coherent objects");
    worlds[0].compositor.running = true;
    omit_transport = true;
    Expect(objects.InspectRunning(&worlds[0].compositor).has_value(), "Host identity needs no transport");
    Expect(!open(1).Published(), "An initialized compositor without a transport cannot publish");
    omit_transport = false;
    worlds[0].transport.bus = &worlds[1].bus;
    Expect(!open(1).Published(), "A foreign transport bus prevents publication");
    worlds[0].transport.bus = &worlds[0].bus;
    worlds[0].transport.channel = &worlds[1].channel;
    Expect(!open(1).Published(), "A replaced channel prevents publication");
    worlds[0].transport.channel = &worlds[0].channel;
    worlds[0].channel.type = &bus_type;
    Expect(!open(1).Published() && subscriptions == 0, "A foreign channel type rolls back all leases");
    worlds[0].channel.type = &channel_type;
    foreign_owner = true;
    Expect(!open(1).Published(), "A delegation cannot transfer another owner");
    foreign_owner = false;
    stale = true;
    Expect(!open(1).Published(), "A stale delegation cannot transfer to a new generation");
    stale = false;
    unrooted = true;
    Expect(!open(1).Published(), "Unrooted object addresses are never accepted");
    unrooted = false;
    worlds[0].options.bus = &worlds[1].bus;
    Expect(!open(1).Published(), "A foreign options cache cannot be acquired");
    worlds[0].options.bus = &worlds[0].bus;
    replace_on_ready = true;
    Expect(!open(1).Published() && saves == 0 && discarded == 3 && option_leases == 0,
           "Changing containers before publication rolls back without saving");
    replace_on_ready = false;
    worlds[0].options.game = &worlds[0].game;
    replace_lease = true;
    const auto switched = open(1);
    Expect(!switched.Published(), "Identical addresses after a lease replacement do not prove ownership");
    replace_lease = false;
    const auto b = open(2);
    Expect(b.Published(), "Second owner starts independently");
    worlds[1].game = 71;
    worlds[1].presets = 72;
    reuse_b = true;
    const auto alias = open(1);
    Expect(!alias.Published() && retirements == 0 && subscriptions == 1 && comp.Registry().IsReady(b.key),
           "A second set of opaque handles cannot republish the same live session");
    reuse_b = false;
    worlds[0].options.presets = &worlds[1].presets;
    Expect(!open(1).Published() && option_leases == 1 && subscriptions == 1,
           "A shared mutable preset container blocks acquisition even with distinct caches");
    worlds[0].options.presets = &worlds[0].presets;
    const auto retry_owner = open(1);
    const auto retry_id = options_id;
    worlds[0].game = 31;
    worlds[0].presets = 32;
    defer_save = true;
    Expect(lifetime.CloseSession(retry_owner.key) == CloseStatus::ClosedLogicallyPendingDrain &&
               lifetime.FinishRelease(retry_owner.key, retry_id, false) == TransitionStatus::Applied &&
               lifetime.FinishRelease(retry_owner.key, retry_id, true) != TransitionStatus::Applied &&
               !open(1).Published() && sessions.IsSessionBound(retry_owner.key),
           "A failed save cannot be acknowledged as a success or silently free the owner");
    defer_save = false;
    const int prior_closes = closes;
    Expect(lifetime.RetryFailedRelease(retry_owner.key, retry_id) == TransitionStatus::Applied &&
               lifetime.RetryFailedRelease(retry_owner.key, retry_id) != TransitionStatus::Applied &&
               !sessions.IsSessionBound(retry_owner.key) && prior_closes == closes && subscriptions == 1 &&
               saved_values[0] == 31 && saved_presets[0] == 32 && saved_values[1] == 0 && saved_presets[1] == 0,
           "Retry saves only the retiring owner's options without closing its services twice");
    for (int i = 0; i < 20; ++i) {
        const auto a = open(1);
        Expect(a.Published() && subscriptions == 2, "Two owners use separate services");
        worlds[0].game = i + 1;
        worlds[0].presets = i + 21;
        pending = true;
        const auto id = close_id;
        const auto channel_id = connection_id;
        const auto save_id = options_id;
        Expect(lifetime.CloseSession(a.key, 0) == CloseStatus::ClosedLogicallyPendingDrain &&
                   sessions.IsSessionBound(a.key) && !open(1).Published(), "Physical close gates owner reuse");
        pending = false;
        const auto first = i % 2 == 0 ? channel_id : id;
        const auto last = i % 2 == 0 ? id : channel_id;
        Expect(comp.Registry().CompletePendingRelease(a.key, first) == TransitionStatus::Applied &&
                   sessions.IsSessionBound(a.key) && !open(1).Published() && comp.Registry().IsReady(b.key),
               "Neither transport nor owner completion alone releases the session");
        Expect(comp.Registry().CompletePendingRelease(a.key, first) != TransitionStatus::Applied &&
                   comp.Registry().CompletePendingRelease(a.key, last) == TransitionStatus::Applied &&
                   sessions.IsSessionBound(a.key) && !open(1).Published() && worlds[0].lease.use_count() == 2,
               "Options still pin the owner after both transport and session close");
        Expect(lifetime.FinishRelease(a.key, save_id, true) == TransitionStatus::Applied &&
                   worlds[0].lease.use_count() == 1 && saved_values[0] == i + 1 && saved_presets[0] == i + 21 &&
                   worlds[1].game == 71 && worlds[1].presets == 72 && saved_values[1] == 0,
               "Final save confirmation frees only the retiring owner's rooted objects");
        const auto reopened = open(1);
        Expect(reopened.Published() && reopened.key.generation != a.key.generation &&
                   comp.Registry().CompletePendingRelease(a.key, id) != TransitionStatus::Applied &&
                   comp.Registry().CompletePendingRelease(a.key, channel_id) != TransitionStatus::Applied &&
                   comp.Registry().CompletePendingRelease(a.key, save_id) != TransitionStatus::Applied &&
                   comp.Registry().IsReady(reopened.key), "Stale close cannot affect a new generation");
        lifetime.CloseSession(reopened.key, 0);
        Expect(comp.Registry().IsReady(b.key) && subscriptions == 1, "B survives A retirement");
    }
    lifecycle.ReportObservedEngineThread(std::this_thread::get_id(), false);
    Expect(!open(1).Published(), "Thread conflict blocks new transfers");
    lifetime.CloseSession(b.key, 0);
    Expect(saves == 42 && retirements == 42 && saved_values[1] == 71 && saved_presets[1] == 72 &&
               option_leases == 0 && worlds[1].lease.use_count() == 1 &&
               opens == closes && subscriptions == 0 && sessions.ActiveBoundCount() == 0 &&
               comp.Registry().HostObligationBalance().IsPhysicallyClear() && lifetime.IsStarted(),
           "All transfers balanced without shutting down the host");
}

void TestCloseDuringPublication() {
    struct ClosingParticipant final : ISessionCloseParticipant {
        SessionRegistry* registry{};
        void OnSessionPublished(SessionKey key) override { registry->Close(key); }
        void OnSessionClosing(SessionKey) override {}
        void OnHostShutdown() override {}
        bool HasPendingWork(SessionKey) const noexcept override { return false; }
        bool HasAnyPendingWork() const noexcept override { return false; }
    } closer;
    HostBoundary lifecycle(MakeTestLifecycleConfig());
    auto cfg = MakeTestSessionConfig();
    cfg.hooks.close_session = [](SessionKey, bool published) {
        Expect(!published, "Immediate close only returns the provisional delegation");
        return ReleaseOutcome::Completed;
    };
    SessionEndpoint endpoint(cfg);
    HostComposition comp(HostIncarnation{1}, &lifecycle, &endpoint, nullptr);
    HostLifetime lifetime(comp);
    closer.registry = &comp.Registry();
    closer.registry->AttachCloseParticipant(&closer);
    Expect(lifetime.Start().precheck_admitted, "Start with an immediate close listener");
    const auto result = lifetime.OpenSession(MakeOpenRequest(OwnerTag{1}, 100));
    Expect(result.status == EndpointOpenStatus::ClosedSynchronouslyDuringOpen &&
               !endpoint.IsSessionBound(result.key) && lifetime.CanCompleteShutdown(),
           "A close inside the publication notification cannot return a playable session");
    closer.registry->DetachCloseParticipant(&closer);
}

// T09-A: Compatible profile admits precheck, waits for effective availability
// before publication, removes cleanly once, and never claims playability.
void TestT09ACompatible() {
    TempProfileDir dir("t09a");
    WriteFixtureProfileBundle(dir.path / "9.8.4.9", "9.8.4.9", "6000.3.16f1", "fixture-catalog-alpha", "rev-01");

    ProfileLoader loader;
    ProfileLoadRequest load_req{};
    load_req.profiles_root = dir.path;
    load_req.observed = MakeMatchingObserved();
    const auto loaded = loader.LoadOnce(load_req);
    Expect(loaded.Succeeded(), "T09-A: compatibility profile loaded once");

    HostIncarnationSequence hosts;
    const auto host = *hosts.Next();

    int hook_installs = 0;
    int hook_uninstalls = 0;
    bool seen_ready_during_acquire = false;
    int release_conn = 0;
    int release_reg = 0;
    int release_bus = 0;

    DofusLifecycleHooks lc_hooks{};
    lc_hooks.install_hooks = [&]() {
        ++hook_installs;
        return true;
    };
    lc_hooks.uninstall_hooks = [&]() { ++hook_uninstalls; };
    HostBoundary lifecycle(BuildLifecycleConfig(loaded, std::move(lc_hooks)));

    HostComposition* comp_ptr = nullptr;
    DofusSessionHooks sess_hooks = MakeTestSessionHooks();
    sess_hooks.acquire_connection = [&](SessionKey key, ObligationId, std::uint64_t) {
        seen_ready_during_acquire = comp_ptr->Registry().IsReady(key);
        return true;
    };
    sess_hooks.release_connection = [&](SessionKey, std::uint64_t) {
        ++release_conn;
        return ReleaseOutcome::Completed;
    };
    sess_hooks.detach_mutable_registry = [&](SessionKey, std::uint64_t) {
        ++release_reg;
        return ReleaseOutcome::Completed;
    };
    sess_hooks.unsubscribe_event_bus = [&](SessionKey, std::uint64_t) {
        ++release_bus;
        return ReleaseOutcome::Completed;
    };
    SessionEndpoint sessions(BuildSessionConfig(loaded, std::move(sess_hooks)));

    FakeOptionalCounterProvider counters(
        static_cast<std::uint32_t>(CapabilityId::ProcessMemoryCounters));
    HostComposition comp(host, &lifecycle, &sessions, &counters);
    comp_ptr = &comp;
    HostLifetime lifetime(comp);

    const auto check = lifetime.Start(kSessionControlCapabilitiesMask, 100);
    Expect(check.precheck_admitted, "T09-A: matching profile must admit precheck");
    Expect(!check.runtime_playability_verified, "T09-A: static precheck must never claim playability");
    Expect(check.reason == ReadinessReason::Admitted, "T09-A: reason must be Admitted");
    Expect(HasCapability(check.available_mask, CapabilityId::ProcessMemoryCounters),
           "T09-A: live optional counter provider exposed in available_mask");
    Expect(hook_installs == 1 && lifecycle.IsRegistered(), "T09-A: lifecycle registered once");

    const auto second_start = lifetime.Start(kSessionControlCapabilitiesMask, 150);
    Expect(!second_start.precheck_admitted &&
               second_start.reason == ReadinessReason::AlreadyStarted &&
               lifetime.IsStarted() && hook_installs == 1,
           "T09-A: duplicate Start refused without disturbing active host");

    const auto opened = lifetime.OpenSession(MakeOpenRequest(OwnerTag{1}, 1000), 200);
    Expect(opened.Published(), "T09-A: session should publish after all acquisitions succeed");
    Expect(!seen_ready_during_acquire, "T09-A: session must not be Ready before acquisitions complete");
    Expect(comp.Registry().IsReady(opened.key), "T09-A: session Ready after Publish");

    const auto close_1 = lifetime.CloseSession(opened.key, 300);
    const auto close_2 = lifetime.CloseSession(opened.key, 400);
    Expect(close_1 == CloseStatus::ClosedPhysically, "T09-A: first close completes physically");
    Expect(close_2 == CloseStatus::AlreadyClosed, "T09-A: repeated close is idempotent");
    Expect(release_conn == 1 && release_reg == 1 && release_bus == 1,
           "T09-A: each external handle released exactly once");
    Expect(comp.Registry().HostObligationBalance().IsPhysicallyClear(),
           "T09-A: obligation ledger balanced and clear");

    lifetime.BeginShutdown(500);
    Expect(hook_uninstalls == 1 && !lifecycle.IsRegistered(), "T09-A: lifecycle unregistered once");
    Expect(counters.IsReleased(), "T09-A: optional counters released on shutdown");
    Expect(lifetime.CanCompleteShutdown(), "T09-A: host can complete shutdown cleanly");
}

// T09-B: Unknown version, then altered assembly hash, metadata hash, and engine version
// individually — each refused by the single ProfileLoader path before hook registration.
void TestT09BUnknownAndMismatched() {
    TempProfileDir dir("t09b");
    WriteFixtureProfileBundle(dir.path / "9.8.4.9", "9.8.4.9", "6000.3.16f1", "fixture-catalog-alpha", "rev-01");
    HostIncarnationSequence hosts;

    auto run_case = [&](ClientFingerprint observed, ProfileLoadStatus expected_load_status, const char* label) {
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = std::move(observed);
        const auto loaded = loader.LoadOnce(req);
        Expect(!loaded.Succeeded() && loaded.status == expected_load_status, label);

        const auto host = *hosts.Next();
        int installs = 0;
        DofusLifecycleHooks hooks{};
        hooks.install_hooks = [&]() {
            ++installs;
            return true;
        };
        hooks.uninstall_hooks = []() {};
        HostBoundary lifecycle(BuildLifecycleConfig(loaded, std::move(hooks)));
        SessionEndpoint sessions(BuildSessionConfig(loaded, MakeTestSessionHooks()));
        HostComposition comp(host, &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);

        const auto res = lifetime.Start(kSessionControlCapabilitiesMask, 10);
        Expect(!res.precheck_admitted && res.reason == ReadinessReason::CompatibilityRejected, label);
        Expect(installs == 0 && !lifecycle.IsRegistered(), "T09-B: rejected profile must not register hooks");
        const auto open_res = lifetime.OpenSession(MakeOpenRequest(OwnerTag{1}, 100), 20);
        Expect(!open_res.Published(), "T09-B: rejected host must refuse session opening");
    };

    {
        auto fp = MakeMatchingObserved();
        fp.client_version = "9.9.0.0";
        run_case(fp, ProfileLoadStatus::UnknownClientVersion, "T09-B: unknown version rejected");
    }
    {
        auto fp = MakeMatchingObserved();
        fp.assembly_sha256 = "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc";
        run_case(fp, ProfileLoadStatus::AssemblyHashMismatch, "T09-B: assembly hash mismatch rejected");
    }
    {
        auto fp = MakeMatchingObserved();
        fp.metadata_sha256 = "dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd";
        run_case(fp, ProfileLoadStatus::MetadataHashMismatch, "T09-B: metadata hash mismatch rejected");
    }
    {
        auto fp = MakeMatchingObserved();
        fp.engine_version = "6000.3.99f1";
        run_case(fp, ProfileLoadStatus::EngineVersionMismatch, "T09-B: engine version mismatch rejected");
    }
}

// T09-C: Incomplete profile observation (omitted required metadata hash) and two
// differing catalogs with identical binary hashes without selected provenance.
void TestT09CIncompleteAndAmbiguousCatalog() {
    TempProfileDir dir("t09c");
    WriteFixtureProfileBundle(dir.path / "9.8.4.9-alpha", "9.8.4.9", "6000.3.16f1", "fixture-catalog-alpha", "rev-01");
    WriteFixtureProfileBundle(dir.path / "9.8.4.9-beta", "9.8.4.9", "6000.3.16f1", "fixture-catalog-beta", "rev-02");
    HostIncarnationSequence hosts;

    // Missing required metadata hash.
    {
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeMatchingObserved();
        req.observed.metadata_sha256.clear();
        const auto loaded = loader.LoadOnce(req);
        Expect(!loaded.Succeeded() && loaded.status == ProfileLoadStatus::MissingRequiredObservation,
               "T09-C: omitted metadata hash rejected by ProfileLoader");

        HostBoundary lifecycle(BuildLifecycleConfig(loaded, MakeTestLifecycleHooks()));
        SessionEndpoint sessions(BuildSessionConfig(loaded, MakeTestSessionHooks()));
        HostComposition comp(*hosts.Next(), &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);

        const auto res = lifetime.Start(kSessionControlCapabilitiesMask, 10);
        Expect(!res.precheck_admitted && res.reason == ReadinessReason::InvalidConfiguration,
               "T09-C: omitted metadata hash surfaces as InvalidConfiguration in HostLifetime");
        Expect(!lifecycle.IsRegistered(), "T09-C: incomplete profile must not register");
    }

    // Two distinct catalogs share identical assembly+metadata SHA-256 without provenance selection.
    {
        ProfileLoader loader;
        ProfileLoadRequest req{};
        req.profiles_root = dir.path;
        req.observed = MakeMatchingObserved();
        req.observed.profile_provenance.clear();
        req.observed.catalog_revision.clear();
        const auto loaded = loader.LoadOnce(req);
        Expect(!loaded.Succeeded() && loaded.status == ProfileLoadStatus::AmbiguousProfile,
               "T09-C: ambiguous catalogs without selected provenance rejected by ProfileLoader");

        HostBoundary lifecycle(BuildLifecycleConfig(loaded, MakeTestLifecycleHooks()));
        SessionEndpoint sessions(BuildSessionConfig(loaded, MakeTestSessionHooks()));
        HostComposition comp(*hosts.Next(), &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);

        const auto res = lifetime.Start(kSessionControlCapabilitiesMask, 10);
        Expect(!res.precheck_admitted && res.reason == ReadinessReason::AmbiguousConfiguration,
               "T09-C: ambiguous catalog surfaces as AmbiguousConfiguration in HostLifetime");
        Expect(!lifecycle.IsRegistered(), "T09-C: ambiguous catalog must not register");
    }
}

// T09-D: Remove each mandatory provider/capability in turn -> blocks before
// publication; remove only optional counter -> succeeds with Unavailable state.
void TestT09DMissingMandatoryVsOptionalCounter() {
    HostIncarnationSequence hosts;

    {
        const auto host = *hosts.Next();
        SessionEndpoint sessions(MakeTestSessionConfig());
        HostComposition comp(host, nullptr, &sessions, nullptr);
        HostLifetime lifetime(comp);
        const auto res = lifetime.Start(kSessionControlCapabilitiesMask, 10);
        Expect(!res.precheck_admitted && res.reason == ReadinessReason::ProviderUnavailable,
               "T09-D: missing Lifecycle provider blocks startup");
    }

    {
        const auto host = *hosts.Next();
        HostBoundary lifecycle(MakeTestLifecycleConfig());
        HostComposition comp(host, &lifecycle, nullptr, nullptr);
        HostLifetime lifetime(comp);
        const auto res = lifetime.Start(kSessionControlCapabilitiesMask, 10);
        Expect(!res.precheck_admitted && res.reason == ReadinessReason::ProviderUnavailable,
               "T09-D: missing Sessions provider blocks startup");
        Expect(!lifecycle.IsRegistered(), "T09-D: Lifecycle not registered when Sessions missing");
    }

    {
        const auto host = *hosts.Next();
        HostBoundary lifecycle(MakeTestLifecycleConfig());
        SessionEndpoint sessions(MakeTestSessionConfig(
            kSessionCaps & ~static_cast<std::uint32_t>(CapabilityId::SessionTeardown)));
        HostComposition comp(host, &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);
        const auto res = lifetime.Start(kSessionControlCapabilitiesMask, 10);
        Expect(!res.precheck_admitted && res.reason == ReadinessReason::MissingMandatoryCapability,
               "T09-D: missing mandatory SessionTeardown blocks before registration");
        Expect(HasCapability(res.missing_mandatory_mask, CapabilityId::SessionTeardown),
               "T09-D: missing_mandatory_mask identifies SessionTeardown");
        Expect(!lifecycle.IsRegistered(), "T09-D: Lifecycle not registered on missing mandatory cap");
    }

    {
        const auto host = *hosts.Next();
        HostBoundary lifecycle(MakeTestLifecycleConfig());
        SessionEndpoint sessions(MakeTestSessionConfig());
        HostComposition comp(host, &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);

        const auto res = lifetime.Start(kSessionControlCapabilitiesMask, 10);
        Expect(res.precheck_admitted, "T09-D: absent optional counters must not block startup");
        Expect(res.unavailable_optional_mask == kOptionalCountersMask,
               "T09-D: all optional counters reported unavailable");

        const auto opened = lifetime.OpenSession(MakeOpenRequest(OwnerTag{1}, 100), 20);
        Expect(opened.Published(), "T09-D: session opens cleanly without optional counters");

        FrameObservationInput obs{};
        obs.engine_frame_token = 1;
        obs.timestamp_ns = 1000000;
        obs.visible_view_count = 1;
        obs.scheduled_render_count = 1;
        Expect(lifecycle.DispatchCompositorPass(obs), "T09-D: frame pass dispatched");
        const auto& samples = comp.FrameCoordinator().LastCounterSamples();
        Expect(!samples.empty() &&
               samples[0].availability == CounterAvailability::Unavailable &&
               !samples[0].value.has_value(),
               "T09-D: missing optional counter reports Unavailable with nullopt value (never 0)");

        lifetime.BeginShutdown(30);
    }
}

// T09-E: Stop during opening, failure after acquisition (LIFO rollback),
// immediate synchronous completion/close, and duplicate late callback.
void TestT09EStopErrorAndLateDuplicate() {
    HostIncarnationSequence hosts;

    {
        const auto host = *hosts.Next();
        std::vector<std::string> teardown_order;
        HostBoundary lifecycle(MakeTestLifecycleConfig());

        SessionEndpointConfig sess_cfg = MakeTestSessionConfig();
        sess_cfg.hooks.release_connection = [&](SessionKey, std::uint64_t) {
            teardown_order.push_back("connection");
            return ReleaseOutcome::Completed;
        };
        sess_cfg.hooks.detach_mutable_registry = [&](SessionKey, std::uint64_t) {
            teardown_order.push_back("registry");
            return ReleaseOutcome::Completed;
        };
        sess_cfg.hooks.subscribe_event_bus = [&](SessionKey, ObligationId, std::uint64_t) {
            return false;
        };
        sess_cfg.hooks.unsubscribe_event_bus = [&](SessionKey, std::uint64_t) {
            teardown_order.push_back("bus_should_not_run");
            return ReleaseOutcome::Completed;
        };
        SessionEndpoint sessions(sess_cfg);
        HostComposition comp(host, &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);

        Expect(lifetime.Start().precheck_admitted, "T09-E1: start");
        const auto res = lifetime.OpenSession(MakeOpenRequest(OwnerTag{1}, 100), 10);
        Expect(res.status == EndpointOpenStatus::AcquisitionFailedRolledBack,
               "T09-E1: failure on bus subscribe returns AcquisitionFailedRolledBack");
        Expect(!comp.Registry().IsReady(res.key), "T09-E1: failed session never published");
        Expect(!sessions.IsSessionBound(res.key) && sessions.ActiveBoundCount() == 0,
               "T09-E1: OwnerBinding rolled back completely");
        Expect(teardown_order.size() == 2 &&
               teardown_order[0] == "registry" &&
               teardown_order[1] == "connection",
               "T09-E1: acquired resources released in strict LIFO order without releasing failed step");
        Expect(comp.Registry().HostObligationBalance().IsPhysicallyClear(),
               "T09-E1: obligation balance physically clear after rollback");
    }

    {
        const auto host = *hosts.Next();
        int conn_releases = 0;
        HostBoundary lifecycle(MakeTestLifecycleConfig());

        HostLifetime* lifetime_ptr = nullptr;
        SessionEndpointConfig sess_cfg = MakeTestSessionConfig();
        sess_cfg.hooks.acquire_connection = [&](SessionKey, ObligationId, std::uint64_t) {
            lifetime_ptr->BeginShutdown(50);
            return true;
        };
        sess_cfg.hooks.release_connection = [&](SessionKey, std::uint64_t) {
            ++conn_releases;
            return ReleaseOutcome::Completed;
        };
        SessionEndpoint sessions(sess_cfg);
        HostComposition comp(host, &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);
        lifetime_ptr = &lifetime;

        Expect(lifetime.Start().precheck_admitted, "T09-E2: start");
        const auto open_res = lifetime.OpenSession(MakeOpenRequest(OwnerTag{2}, 200), 40);
        Expect(open_res.status == EndpointOpenStatus::ClosedSynchronouslyDuringOpen,
               "T09-E2: synchronous shutdown during open detected");
        Expect(conn_releases == 1, "T09-E2: synchronously acquired connection released immediately once");
        Expect(!sessions.IsSessionBound(open_res.key) && sessions.ActiveBoundCount() == 0,
               "T09-E2: synchronous close must notify physical release after the acquisition returns");
        Expect(!comp.Registry().IsReady(open_res.key), "T09-E2: no residual publication");
        Expect(!lifecycle.IsRegistered(), "T09-E2: lifecycle unregistered");

        int mutations = 0;
        comp.FrameCoordinator().SetDeliveryHandler([&](const EventEnvelope&) {
            ++mutations;
            return true;
        });
        int restitution_calls = 0;
        EventEnvelope late{};
        late.target = open_res.key;
        late.order.source = SourceId{1};
        late.order.sequence = 1;
        late.restitution = PayloadRestitution([&]() {
            ++restitution_calls;
            return true;
        });
        const auto enq = sessions.ForwardEvent(comp.Mailbox(), std::move(late));
        Expect(enq.status == EnqueueStatus::RejectedSessionClosingOrClosed ||
                   enq.status == EnqueueStatus::RejectedSessionFaulted,
               "T09-E2: late event for closed session rejected");
        Expect(restitution_calls == 1 && mutations == 0,
               "T09-E2: late event restituted once with zero mutation");
        Expect(comp.Registry().CanCompleteHostShutdown(),
               "T09-E2: host shutdown remains clean");
    }
}

// T09-F: Shared mutable registry between A and B -> reject B while preserving A.
// Shared immutable resource with two leases -> admit both, closing A keeps B's lease.
void TestT09FSharedMutableVsSharedImmutable() {
    HostIncarnationSequence hosts;
    const auto host = *hosts.Next();

    int imm_releases = 0;
    HostBoundary lifecycle(MakeTestLifecycleConfig());

    SessionEndpointConfig sess_cfg = MakeTestSessionConfig();
    sess_cfg.hooks.release_immutable_resource = [&](SessionKey, std::uint64_t) {
        ++imm_releases;
        return ReleaseOutcome::Completed;
    };
    SessionEndpoint sessions(sess_cfg);
    HostComposition comp(host, &lifecycle, &sessions, nullptr);
    HostLifetime lifetime(comp);

    Expect(lifetime.Start().precheck_admitted, "T09-F: start");

    constexpr std::uint64_t kSharedImmutableAsset = 9001;
    auto req_a = MakeOpenRequest(OwnerTag{1}, 1000, {kSharedImmutableAsset});
    const auto open_a = lifetime.OpenSession(req_a, 10);
    Expect(open_a.Published(), "T09-F: session A published");

    auto req_b_bad = MakeOpenRequest(OwnerTag{2}, 2000, {kSharedImmutableAsset});
    req_b_bad.handles.mutable_registry_handle = req_a.handles.mutable_registry_handle;
    const auto open_b_bad = lifetime.OpenSession(req_b_bad, 20);
    Expect(open_b_bad.status == EndpointOpenStatus::SharedMutableServiceRejected,
           "T09-F: B sharing A's mutable registry is rejected");
    Expect(comp.Registry().IsReady(open_a.key) && sessions.IsSessionBound(open_a.key),
           "T09-F: A remains published and bound after B rejection");
    Expect(sessions.ImmutableLeaseCount(kSharedImmutableAsset) == 1,
           "T09-F: A's immutable lease preserved after B rejection");

    auto req_b_ok = MakeOpenRequest(OwnerTag{2}, 3000, {kSharedImmutableAsset});
    const auto open_b_ok = lifetime.OpenSession(req_b_ok, 30);
    Expect(open_b_ok.Published(), "T09-F: B with distinct mutable handles + shared immutable asset published");
    Expect(sessions.ImmutableLeaseCount(kSharedImmutableAsset) == 2,
           "T09-F: two independent immutable leases tracked");

    Expect(lifetime.CloseSession(open_a.key, 40) == CloseStatus::ClosedPhysically, "T09-F: A closed");
    Expect(comp.Registry().IsReady(open_b_ok.key) && sessions.IsSessionBound(open_b_ok.key),
           "T09-F: B survives A's closure");
    Expect(sessions.ImmutableLeaseCount(kSharedImmutableAsset) == 1,
           "T09-F: B still holds its immutable lease after A closes");
    Expect(imm_releases == 1, "T09-F: only A's lease release invoked on A close");

    Expect(lifetime.CloseSession(open_b_ok.key, 50) == CloseStatus::ClosedPhysically, "T09-F: B closed");
    Expect(sessions.ImmutableLeaseCount(kSharedImmutableAsset) == 0 && imm_releases == 2,
           "T09-F: second lease released on B close");

    lifetime.BeginShutdown(60);
    Expect(lifetime.CanCompleteShutdown(), "T09-F: host shutdown clean");
}

void TestHostLifetimeRejectsForeignThreadBeforeProviderAndAudit() {
    HostBoundary lifecycle(MakeTestLifecycleConfig());
    SessionEndpoint sessions(MakeTestSessionConfig());
    HostComposition comp(HostIncarnation{1}, &lifecycle, &sessions, nullptr);
    HostLifetime lifetime(comp);
    Expect(lifetime.Start().precheck_admitted, "Owner starts the host");
    const auto a = lifetime.OpenSession(MakeOpenRequest(OwnerTag{1}, 100));
    Expect(a.Published(), "Owner opens the session");
    const auto audit_size = lifetime.AuditLog().size();
    SessionEndpointOpenResult opened{};
    CloseStatus closed{};
    CapabilityCheckResult started{}, replaced{};
    std::thread worker([&] {
        started = lifetime.Start();
        opened = lifetime.OpenSession(MakeOpenRequest(OwnerTag{2}, 200));
        closed = lifetime.CloseSession(a.key);
        replaced = lifetime.ReplaceProviders(nullptr, nullptr, nullptr);
        lifetime.BeginShutdown();
    });
    worker.join();
    Expect(!started.precheck_admitted && !replaced.precheck_admitted, "Worker cannot reconfigure providers");
    Expect(opened.status == EndpointOpenStatus::WrongThread && closed == CloseStatus::WrongThread,
           "Reject both session operations at the host boundary");
    Expect(lifetime.AuditLog().size() == audit_size, "Worker cannot append to the owner's audit log");
    Expect(lifetime.IsStarted() && lifecycle.IsRegistered() && sessions.IsSessionBound(a.key) &&
           comp.Registry().IsReady(a.key), "Worker shutdown leaves the owning thread in control");
    Expect(lifetime.CloseSession(a.key) == CloseStatus::ClosedPhysically, "Owner still closes normally");
    lifetime.BeginShutdown();
}

// T09-G: Close provider, present equivalent provider (identical rules), then
// present degraded provider missing one mandatory capability (targeted refusal,
// old registration dead).
void TestT09GProviderReplacement() {
    HostIncarnationSequence hosts;
    const auto host = *hosts.Next();

    HostBoundaryConfig lc_cfg1 = MakeTestLifecycleConfig();
    lc_cfg1.provider_revision = "dofus-lifecycle-v1";
    HostBoundary lifecycle_v1(lc_cfg1);

    SessionEndpointConfig sess_cfg1 = MakeTestSessionConfig();
    sess_cfg1.provider_revision = "dofus-sessions-v1";
    SessionEndpoint sessions_v1(sess_cfg1);

    HostComposition comp(host, &lifecycle_v1, &sessions_v1, nullptr);
    HostLifetime lifetime(comp);

    Expect(lifetime.Start().precheck_admitted, "T09-G: v1 started");
    const auto s1 = lifetime.OpenSession(MakeOpenRequest(OwnerTag{1}, 100), 10);
    Expect(s1.Published(), "T09-G: session opened on v1");

    HostBoundaryConfig lc_cfg2 = lc_cfg1;
    lc_cfg2.provider_revision = "dofus-lifecycle-v2";
    HostBoundary lifecycle_v2(lc_cfg2);
    SessionEndpointConfig sess_cfg2 = sess_cfg1;
    sess_cfg2.provider_revision = "dofus-sessions-v2";
    SessionEndpoint sessions_v2(sess_cfg2);

    const auto rep_ok = lifetime.ReplaceProviders(
        &lifecycle_v2, &sessions_v2, nullptr, kSessionControlCapabilitiesMask, 20);
    Expect(rep_ok.precheck_admitted, "T09-G: equivalent replacement provider admitted");
    Expect(!lifecycle_v1.IsRegistered() && lifecycle_v2.IsRegistered(),
           "T09-G: old lifecycle registration is dead and v2 is active");

    FrameObservationInput late_obs{};
    late_obs.engine_frame_token = 1;
    late_obs.timestamp_ns = 1000;
    Expect(!lifecycle_v1.DispatchCompositorPass(late_obs),
           "T09-G: old provider rejects callbacks after replacement");
    Expect(comp.FrameTracker().LogicalFrameCount() == 0,
           "T09-G: old provider callback did not reach tracker");

    const auto s2 = lifetime.OpenSession(MakeOpenRequest(OwnerTag{1}, 200), 30);
    Expect(s2.Published(), "T09-G: identical session rules work with equivalent v2 provider");

    HostBoundaryConfig lc_cfg3 = lc_cfg1;
    lc_cfg3.provider_revision = "dofus-lifecycle-v3-degraded";
    lc_cfg3.available_capabilities_mask =
        kLifecycleCaps & ~static_cast<std::uint32_t>(CapabilityId::HostShutdownHook);
    HostBoundary lifecycle_v3(lc_cfg3);

    const auto rep_bad = lifetime.ReplaceProviders(
        &lifecycle_v3, &sessions_v2, nullptr, kSessionControlCapabilitiesMask, 40);
    Expect(!rep_bad.precheck_admitted &&
           rep_bad.reason == ReadinessReason::MissingMandatoryCapability &&
           HasCapability(rep_bad.missing_mandatory_mask, CapabilityId::HostShutdownHook),
           "T09-G: degraded replacement refused with exact missing capability");
    Expect(!lifecycle_v2.IsRegistered() && !lifecycle_v3.IsRegistered(),
           "T09-G: neither old nor degraded provider remains registered");
    Expect(!lifetime.OpenSession(MakeOpenRequest(OwnerTag{2}, 300), 50).Published(),
           "T09-G: degraded host refuses session publication");
}

// T09-H: Delay physical close past deadline -> expiration visible, ambiguous owner
// reuse blocked; recreate host with new incarnation and deliver old completion ->
// restituted once with zero mutation of the new host.
void TestT09HHostShutdownExpirationAndReopen() {
    HostIncarnationSequence hosts;

    SessionKey old_session_key{};
    ObligationId stalled_obligation{};

    {
        const auto host1 = *hosts.Next();
        HostBoundary lifecycle(MakeTestLifecycleConfig());

        SessionEndpointConfig sess_cfg = MakeTestSessionConfig();
        sess_cfg.hooks.acquire_connection = [&](SessionKey, ObligationId oid, std::uint64_t) {
            stalled_obligation = oid;
            return true;
        };
        sess_cfg.hooks.release_connection = [&](SessionKey, std::uint64_t) {
            return ReleaseOutcome::Pending;
        };
        SessionEndpoint sessions(sess_cfg);
        HostComposition comp(host1, &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);

        Expect(lifetime.Start().precheck_admitted, "T09-H: host1 started");
        const auto opened = lifetime.OpenSession(MakeOpenRequest(OwnerTag{7}, 700, {}, 1000), 100);
        Expect(opened.Published(), "T09-H: session opened on host1");
        old_session_key = opened.key;

        const auto close_st = lifetime.CloseSession(old_session_key, 200);
        Expect(close_st == CloseStatus::ClosedLogicallyPendingDrain,
               "T09-H: close stays logically closed pending async drain");
        Expect(!comp.Registry().IsPhysicallyClosed(old_session_key),
               "T09-H: not physically closed yet");

        const std::size_t expired = lifetime.ExpireDeadlines(1500);
        Expect(expired == 1, "T09-H: stalled release expires visibly at deadline");
        Expect(lifetime.HasIncompleteShutdown(), "T09-H: incomplete shutdown flagged on expiration");
        Expect(!lifetime.CanCompleteShutdown(), "T09-H: cannot claim clean shutdown after expiration");

        const auto reuse_attempt = lifetime.OpenSession(MakeOpenRequest(OwnerTag{7}, 800), 1600);
        Expect(reuse_attempt.status == EndpointOpenStatus::DuplicateOrBlockedOwner,
               "T09-H: ambiguous owner reuse blocked after expiration");

        lifetime.BeginShutdown(1700);
        Expect(lifetime.HasIncompleteShutdown() && !lifetime.CanCompleteShutdown(),
               "T09-H: host shutdown preserves non-zero incomplete balance");
    }

    {
        const auto host2 = *hosts.Next();
        HostBoundary lifecycle(MakeTestLifecycleConfig());
        SessionEndpoint sessions(MakeTestSessionConfig());
        HostComposition comp(host2, &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);

        Expect(lifetime.Start().precheck_admitted, "T09-H: host2 started");
        const auto opened2 = lifetime.OpenSession(MakeOpenRequest(OwnerTag{7}, 900), 2000);
        Expect(opened2.Published(), "T09-H: host2 opens OwnerTag{7} with fresh incarnation");
        Expect(opened2.key.host != old_session_key.host, "T09-H: distinct host incarnations");

        int new_host_mutations = 0;
        comp.FrameCoordinator().SetDeliveryHandler([&](const EventEnvelope&) {
            ++new_host_mutations;
            return true;
        });

        int old_restitution = 0;
        EventEnvelope from_old_host{};
        from_old_host.target = old_session_key;
        from_old_host.order.source = SourceId{1};
        from_old_host.order.sequence = 1;
        from_old_host.restitution = PayloadRestitution([&]() {
            ++old_restitution;
            return true;
        });

        const auto enq = sessions.ForwardEvent(comp.Mailbox(), std::move(from_old_host));
        Expect(enq.status == EnqueueStatus::RejectedWrongHostIncarnation,
               "T09-H: late event from prior host incarnation rejected");
        Expect(old_restitution == 1 && new_host_mutations == 0,
               "T09-H: prior-host completion restituted once without mutating host2");

        Expect(comp.Registry().CompletePendingRelease(old_session_key, stalled_obligation) ==
                   TransitionStatus::WrongHostIncarnation,
               "T09-H: host2 rejects obligation completion from host1");

        lifetime.BeginShutdown(2100);
        Expect(lifetime.CanCompleteShutdown(), "T09-H: host2 shuts down cleanly");
    }
}

// Regression 1 (P1): Production adapters must never admit mandatory capabilities
// or publish a session when their underlying hook implementations are empty.
void TestRegressionEmptyHooksCannotAdmitOrPublish() {
    HostIncarnationSequence hosts;

    {
        const auto host = *hosts.Next();
        HostBoundaryConfig lc_cfg{};
        lc_cfg.readiness = MakeAdmittedReadiness();
        lc_cfg.available_capabilities_mask = kLifecycleCaps;
        HostBoundary lifecycle(lc_cfg);

        SessionEndpointConfig sess_cfg{};
        sess_cfg.available_capabilities_mask = kSessionCaps;
        SessionEndpoint sessions(sess_cfg);

        HostComposition comp(host, &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);

        const auto start = lifetime.Start(kSessionControlCapabilitiesMask, 10);
        Expect(!start.precheck_admitted,
               "Reg1: empty lifecycle/session hooks must not admit readiness precheck");
        Expect(!lifecycle.IsRegistered(),
               "Reg1: lifecycle with empty hooks must never register");

        const auto opened = lifetime.OpenSession(MakeOpenRequest(OwnerTag{1}, 100), 20);
        Expect(!opened.Published(),
               "Reg1: session must never publish without real hook bindings");
    }

    {
        const auto host = *hosts.Next();
        HostBoundary lifecycle(MakeTestLifecycleConfig());

        auto sess_cfg = MakeTestSessionConfig();
        sess_cfg.hooks.release_connection = nullptr;
        SessionEndpoint sessions(sess_cfg);

        HostComposition comp(host, &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);

        const auto start = lifetime.Start(kSessionControlCapabilitiesMask, 10);
        Expect(!start.precheck_admitted &&
                   HasCapability(start.missing_mandatory_mask, CapabilityId::SessionTeardown),
               "Reg1: missing release_connection hook must strip SessionTeardown and block startup");
        Expect(!lifecycle.IsRegistered(), "Reg1: lifecycle must not register when teardown hook missing");
    }

    {
        const auto host = *hosts.Next();
        HostBoundary lifecycle(MakeTestLifecycleConfig());
        SessionEndpointConfig sess_cfg = MakeTestSessionConfig();
        sess_cfg.hooks.acquire_immutable_resource = nullptr;
        sess_cfg.hooks.release_immutable_resource = nullptr;
        SessionEndpoint sessions(sess_cfg);

        HostComposition comp(host, &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);
        Expect(lifetime.Start().precheck_admitted, "Reg1C: start without immutable hooks");
        const auto open_res = lifetime.OpenSession(MakeOpenRequest(OwnerTag{3}, 300, {9999}), 20);
        Expect(open_res.status == EndpointOpenStatus::PrecheckRejected && !open_res.Published(),
               "Reg1C: immutable handles without hooks must be rejected");
        lifetime.BeginShutdown(30);
    }
}

// Regression 2 (P1): Mutable handle exclusivity must be retained until physical
// release is confirmed, including while Pending, Failed, or Expired.
void TestRegressionMutableHandlesStayLockedUntilPhysicalRelease() {
    HostIncarnationSequence hosts;

    {
        const auto host = *hosts.Next();
        ObligationId conn_obligation{};

        HostBoundary lifecycle(MakeTestLifecycleConfig());

        SessionEndpointConfig sess_cfg = MakeTestSessionConfig();
        sess_cfg.hooks.acquire_connection = [&](SessionKey, ObligationId oid, std::uint64_t) {
            conn_obligation = oid;
            return true;
        };
        sess_cfg.hooks.release_connection = [](SessionKey, std::uint64_t) {
            return ReleaseOutcome::Pending;
        };
        SessionEndpoint sessions(sess_cfg);

        HostComposition comp(host, &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);
        Expect(lifetime.Start().precheck_admitted, "Reg2A: host started");

        const auto open_a = lifetime.OpenSession(MakeOpenRequest(OwnerTag{1}, 5000, {}, 1000), 10);
        Expect(open_a.Published(), "Reg2A: A published");

        const auto close_a = lifetime.CloseSession(open_a.key, 20);
        Expect(close_a == CloseStatus::ClosedLogicallyPendingDrain, "Reg2A: A logically closed, pending drain");
        Expect(!comp.Registry().IsPhysicallyClosed(open_a.key), "Reg2A: A not physically closed");

        const auto open_b_blocked = lifetime.OpenSession(MakeOpenRequest(OwnerTag{2}, 5000), 30);
        Expect(open_b_blocked.status == EndpointOpenStatus::SharedMutableServiceRejected,
               "Reg2A: B must be rejected while A's mutable handles are still releasing");
        Expect(!open_b_blocked.Published(), "Reg2A: B must not publish with A's pending handles");

        Expect(comp.Registry().CompletePendingRelease(open_a.key, conn_obligation) ==
                   TransitionStatus::Applied,
               "Reg2A: A's pending release completes");
        Expect(comp.Registry().IsPhysicallyClosed(open_a.key), "Reg2A: A now physically closed");

        const auto open_b_ok = lifetime.OpenSession(MakeOpenRequest(OwnerTag{2}, 5000), 40);
        Expect(open_b_ok.Published(), "Reg2A: B can bind handles once A is physically closed");

        const ObligationId b_conn = conn_obligation;
        lifetime.CloseSession(open_b_ok.key, 50);
        Expect(comp.Registry().CompletePendingRelease(open_b_ok.key, b_conn) == TransitionStatus::Applied,
               "Reg2A: B release completed");
        lifetime.BeginShutdown(60);
    }

    {
        const auto host = *hosts.Next();
        HostBoundary lifecycle(MakeTestLifecycleConfig());

        SessionEndpointConfig sess_cfg = MakeTestSessionConfig();
        sess_cfg.hooks.release_connection = [](SessionKey, std::uint64_t) {
            return ReleaseOutcome::Pending;
        };
        SessionEndpoint sessions(sess_cfg);

        HostComposition comp(host, &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);
        Expect(lifetime.Start().precheck_admitted, "Reg2B: host started");

        const auto open_a = lifetime.OpenSession(MakeOpenRequest(OwnerTag{10}, 6000, {}, 500), 10);
        Expect(open_a.Published(), "Reg2B: A published");
        lifetime.CloseSession(open_a.key, 20);
        Expect(lifetime.ExpireDeadlines(600) == 1, "Reg2B: A's release expired");

        const auto open_b = lifetime.OpenSession(MakeOpenRequest(OwnerTag{11}, 6000), 700);
        Expect(open_b.status == EndpointOpenStatus::SharedMutableServiceRejected && !open_b.Published(),
               "Reg2B: expired release keeps A's mutable handles locked against B");
        lifetime.BeginShutdown(800);
    }

    {
        const auto host = *hosts.Next();
        ObligationId conn_obligation{};
        bool fail_release = true;

        HostBoundary lifecycle(MakeTestLifecycleConfig());
        SessionEndpointConfig sess_cfg = MakeTestSessionConfig();
        sess_cfg.hooks.acquire_connection = [&](SessionKey, ObligationId oid, std::uint64_t) {
            conn_obligation = oid;
            return true;
        };
        sess_cfg.hooks.release_connection = [&](SessionKey, std::uint64_t) {
            return fail_release ? ReleaseOutcome::Failed : ReleaseOutcome::Completed;
        };
        SessionEndpoint sessions(sess_cfg);

        HostComposition comp(host, &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);
        Expect(lifetime.Start().precheck_admitted, "Reg2C: host started");

        const auto open_a = lifetime.OpenSession(MakeOpenRequest(OwnerTag{20}, 6500), 10);
        Expect(open_a.Published(), "Reg2C: A published");
        Expect(lifetime.CloseSession(open_a.key, 20) == CloseStatus::ClosedWithFault,
               "Reg2C: A closed with fault on failed connection release");

        const auto open_b_blocked = lifetime.OpenSession(MakeOpenRequest(OwnerTag{21}, 6500), 30);
        Expect(open_b_blocked.status == EndpointOpenStatus::SharedMutableServiceRejected &&
                   !open_b_blocked.Published(),
               "Reg2C: failed release keeps A's mutable handles locked against B");

        fail_release = false;
        Expect(comp.Registry().RetryFailedObligation(open_a.key, conn_obligation) ==
                   TransitionStatus::Applied,
               "Reg2C: idempotent retry physically releases A's connection");
        Expect(comp.Registry().IsPhysicallyClosed(open_a.key), "Reg2C: A physically closed after retry");

        const auto open_b_ok = lifetime.OpenSession(MakeOpenRequest(OwnerTag{21}, 6500), 40);
        Expect(open_b_ok.Published(), "Reg2C: B admitted once failed release recovers physically");
        lifetime.BeginShutdown(50);
    }
}

// Regression 3 (P2): Session closure counters must be accurate regardless of
// close origin (HostLifetime::BeginShutdown, DispatchClientShutdown, direct registry.Close).
void TestRegressionHostShutdownUpdatesCloseCountersExactlyOnce() {
    HostIncarnationSequence hosts;

    {
        const auto host = *hosts.Next();
        HostBoundary lifecycle(MakeTestLifecycleConfig());
        SessionEndpoint sessions(MakeTestSessionConfig());

        HostComposition comp(host, &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);
        Expect(lifetime.Start().precheck_admitted, "Reg3A: host started");

        const auto open_a = lifetime.OpenSession(MakeOpenRequest(OwnerTag{1}, 7000), 10);
        Expect(open_a.Published(), "Reg3A: A published");
        Expect(comp.FrameTracker().LifecycleCounters().opened == 1 &&
                   comp.FrameTracker().LifecycleCounters().closed == 0,
               "Reg3A: opened=1 closed=0 before shutdown");

        lifetime.BeginShutdown(20);
        Expect(comp.Registry().IsPhysicallyClosed(open_a.key), "Reg3A: A physically closed by shutdown");
        Expect(comp.FrameTracker().LifecycleCounters().opened == 1 &&
                   comp.FrameTracker().LifecycleCounters().closed == 1,
               "Reg3A: host shutdown increments closed counter exactly once");

        lifetime.CloseSession(open_a.key, 30);
        lifetime.BeginShutdown(40);
        Expect(comp.FrameTracker().LifecycleCounters().closed == 1,
               "Reg3A: repeated close/shutdown does not double-count");
    }

    {
        const auto host = *hosts.Next();
        HostBoundary lifecycle(MakeTestLifecycleConfig());
        SessionEndpoint sessions(MakeTestSessionConfig());

        HostComposition comp(host, &lifecycle, &sessions, nullptr);
        HostLifetime lifetime(comp);
        Expect(lifetime.Start().precheck_admitted, "Reg3B: host started");

        const auto open_a = lifetime.OpenSession(MakeOpenRequest(OwnerTag{1}, 8000), 10);
        const auto open_b = lifetime.OpenSession(MakeOpenRequest(OwnerTag{2}, 9000), 15);
        Expect(open_a.Published() && open_b.Published(), "Reg3B: A and B published");

        Expect(lifecycle.DispatchClientShutdown(), "Reg3B: client shutdown dispatched");
        Expect(comp.FrameTracker().LifecycleCounters().opened == 2 &&
                   comp.FrameTracker().LifecycleCounters().closed == 2,
               "Reg3B: client shutdown counts both sessions closed exactly once");
    }
}

}  // namespace

int main() {
    TestReferenceHooksAloneCannotControlSessions();
    TestControlledSessionTransfer();
    TestCloseDuringPublication();
    TestT09ACompatible();
    TestT09BUnknownAndMismatched();
    TestT09CIncompleteAndAmbiguousCatalog();
    TestT09DMissingMandatoryVsOptionalCounter();
    TestT09EStopErrorAndLateDuplicate();
    TestT09FSharedMutableVsSharedImmutable();
    TestHostLifetimeRejectsForeignThreadBeforeProviderAndAudit();
    TestT09GProviderReplacement();
    TestT09HHostShutdownExpirationAndReopen();
    TestRegressionEmptyHooksCannotAdmitOrPublish();
    TestRegressionMutableHandlesStayLockedUntilPhysicalRelease();
    TestRegressionHostShutdownUpdatesCloseCountersExactlyOnce();

    if (g_failures > 0) {
        std::cerr << "T09 adapter/capability suite failed with " << g_failures << " failure(s).\n";
        return 1;
    }
    std::cout << "All T09 adapter/capability + SW-03 regression scenarios passed.\n";
    return 0;
}
