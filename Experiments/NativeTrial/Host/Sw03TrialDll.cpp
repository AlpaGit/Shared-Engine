#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>

#include "Runtime/Adapters/Compatibility/Dofus/CompatibilityProfile.h"
#include "Runtime/Adapters/Compatibility/Dofus/StrictJson.h"
#include "Experiments/NativeTrial/Host/Sw03NativeHost.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#define SW03_TRIAL_EXPORT extern "C" __declspec(dllexport)
#else
#define SW03_TRIAL_EXPORT extern "C"
#endif

namespace {

std::mutex g_trial_mutex;
std::unique_ptr<single_window::bootstrap::host::Sw03NativeHost> g_trial_host;
#ifdef _WIN32
HANDLE g_stop_event = nullptr;
HANDLE g_done_event = nullptr;

void CloseTrialEventsLocked() noexcept {
    if (g_stop_event != nullptr) {
        CloseHandle(g_stop_event);
        g_stop_event = nullptr;
    }
    if (g_done_event != nullptr) {
        CloseHandle(g_done_event);
        g_done_event = nullptr;
    }
}

std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), needed);
    return wide;
}
#endif

}  // namespace

struct Sw03TrialAttachParams {
    void* game_assembly_module;
    const wchar_t* profiles_root;
    const wchar_t* summary_output_path;
    const char* client_version;
    const char* engine_version;
    const char* assembly_sha256;
    const char* metadata_sha256;
    const char* unity_player_sha256;
    const char* profile_provenance;
    std::uint32_t enable_process_counters;
};

struct Sw03TrialSnapshotC {
    std::uint32_t attached;
    std::uint32_t runtime_playability_verified;
    std::uint32_t session_control_supported;
    std::uint32_t main_thread_identity_status;
    std::uint32_t main_thread_proof_source;
    std::uint32_t available_capabilities_mask;
    std::uint32_t unavailable_optional_mask;
    std::uint64_t logical_frames;
    std::uint64_t compositor_passes;
    std::uint64_t sequence_gaps;
    std::uint64_t dropped_records;
    std::uint64_t dropped_wall_durations;
    std::uint64_t sessions_opened;
    std::uint64_t sessions_closed;
    std::uint64_t observed_compositors_seen;
    // Signed counts use -1 to represent unmeasured/unavailable observations.
    std::int32_t last_process_count;
    std::int32_t last_window_count;
    std::int32_t last_hidden_window_count;
    std::int32_t last_unity_instance_count;
};

SW03_TRIAL_EXPORT std::int32_t SingleWindowTrialAttach(const Sw03TrialAttachParams* params) {
    if (params == nullptr || params->profiles_root == nullptr ||
        params->client_version == nullptr || params->engine_version == nullptr ||
        params->assembly_sha256 == nullptr || params->metadata_sha256 == nullptr) {
        return -1;
    }

    std::lock_guard<std::mutex> lock(g_trial_mutex);
    if (g_trial_host != nullptr && g_trial_host->IsAttached()) {
        return -2;
    }

    single_window::bootstrap::host::Sw03AttachConfig cfg{};
    cfg.game_assembly_module = params->game_assembly_module;
    cfg.profiles_root = std::filesystem::path(params->profiles_root);
    if (params->summary_output_path != nullptr && params->summary_output_path[0] != L'\0') {
        cfg.summary_output_path = std::filesystem::path(params->summary_output_path);
    }
    cfg.observed.client_version = params->client_version;
    cfg.observed.engine_version = params->engine_version;
    cfg.observed.assembly_sha256 = params->assembly_sha256;
    cfg.observed.metadata_sha256 = params->metadata_sha256;
    if (params->unity_player_sha256 != nullptr) {
        cfg.observed.player_sha256 = params->unity_player_sha256;
    }
    if (params->profile_provenance != nullptr) {
        cfg.observed.profile_provenance = params->profile_provenance;
    }
    cfg.enable_process_counters = params->enable_process_counters != 0u;

    auto host = std::make_unique<single_window::bootstrap::host::Sw03NativeHost>();
    const auto res = host->Attach(cfg);
    if (!res.precheck_admitted) {
        return static_cast<std::int32_t>(res.reason);
    }

    g_trial_host = std::move(host);
    return 0;
}

SW03_TRIAL_EXPORT std::int32_t SingleWindowTrialAttachFromJsonFile(const wchar_t* params_json_path) {
    using namespace single_window::adapters::compatibility::dofus;
    if (params_json_path == nullptr || params_json_path[0] == L'\0') {
        return -1;
    }

    constexpr std::size_t kMaxParamsJsonBytes = 256u * 1024u;
    const std::filesystem::path file_path(params_json_path);
    std::error_code ec;
    const auto sz = std::filesystem::file_size(file_path, ec);
    if (!ec && sz > kMaxParamsJsonBytes) {
        return -4;
    }
    std::ifstream in(file_path, std::ios::binary);
    if (!in.is_open()) {
        return -3;
    }
    std::string raw;
    char chunk[4096]{};
    while (in.good()) {
        in.read(chunk, static_cast<std::streamsize>(sizeof(chunk)));
        const std::streamsize got = in.gcount();
        if (got <= 0) {
            break;
        }
        if (raw.size() + static_cast<std::size_t>(got) > kMaxParamsJsonBytes) {
            return -4;
        }
        raw.append(chunk, static_cast<std::size_t>(got));
    }
    if (in.bad()) {
        return -3;
    }

    const JsonParseOutcome parsed = ParseStrictJson(raw);
    if (!parsed.Ok() || !parsed.root.IsObject()) {
        return -4;
    }
    const auto& obj = std::get<JsonObject>(parsed.root.value);

    auto get_str = [&](const char* key) -> std::string {
        if (const JsonValue* v = FindJsonField(obj, key); v != nullptr && v->IsString()) {
            return std::get<std::string>(v->value);
        }
        return {};
    };
    auto get_bool = [&](const char* key, bool fallback) -> bool {
        if (const JsonValue* v = FindJsonField(obj, key); v != nullptr && v->IsBool()) {
            return std::get<bool>(v->value);
        }
        return fallback;
    };
    auto get_u32 = [&](const char* key, std::uint32_t fallback) -> std::uint32_t {
        if (const JsonValue* v = FindJsonField(obj, key); v != nullptr && v->IsInt()) {
            const std::int64_t val = std::get<std::int64_t>(v->value);
            if (val >= 0 && val <= 0xFFFFFFFFLL) {
                return static_cast<std::uint32_t>(val);
            }
        }
        return fallback;
    };

    const std::string profiles_root = get_str("profiles_root");
    const std::string summary_output_path = get_str("summary_output_path");
    const std::string module_name = get_str("game_assembly_module_name");
    const std::string client_version = get_str("client_version");
    const std::string engine_version = get_str("engine_version");
    const std::string assembly_sha256 = get_str("assembly_sha256");
    const std::string metadata_sha256 = get_str("metadata_sha256");
    const std::string unity_player_sha256 = get_str("unity_player_sha256");
    const std::string profile_provenance = get_str("profile_provenance");
    const std::string stop_event_name = get_str("stop_event_name");
    const std::string done_event_name = get_str("done_event_name");

    if (profiles_root.empty() || module_name.empty() || client_version.empty() ||
        engine_version.empty() || assembly_sha256.empty() || metadata_sha256.empty()) {
        return -5;
    }

    std::lock_guard<std::mutex> lock(g_trial_mutex);
    if (g_trial_host != nullptr && g_trial_host->IsAttached()) {
        return -2;
    }

#ifdef _WIN32
    CloseTrialEventsLocked();
    const std::wstring wide_mod = Utf8ToWide(module_name);
    HMODULE mod = GetModuleHandleW(wide_mod.c_str());
    if (mod == nullptr) {
        return -6;
    }

    if (!stop_event_name.empty()) {
        const std::wstring wide_stop = Utf8ToWide(stop_event_name);
        g_stop_event = OpenEventW(SYNCHRONIZE, FALSE, wide_stop.c_str());
    }
    if (!done_event_name.empty()) {
        const std::wstring wide_done = Utf8ToWide(done_event_name);
        g_done_event = OpenEventW(EVENT_MODIFY_STATE, FALSE, wide_done.c_str());
    }
#else
    void* mod = nullptr;
#endif

    single_window::bootstrap::host::Sw03AttachConfig cfg{};
    cfg.game_assembly_module = reinterpret_cast<void*>(mod);
#ifdef _WIN32
    cfg.profiles_root = std::filesystem::path(Utf8ToWide(profiles_root));
    if (!summary_output_path.empty()) {
        cfg.summary_output_path = std::filesystem::path(Utf8ToWide(summary_output_path));
    }
#else
    cfg.profiles_root = std::filesystem::path(profiles_root);
    if (!summary_output_path.empty()) {
        cfg.summary_output_path = std::filesystem::path(summary_output_path);
    }
#endif
    cfg.observed.client_version = client_version;
    cfg.observed.engine_version = engine_version;
    cfg.observed.assembly_sha256 = assembly_sha256;
    cfg.observed.metadata_sha256 = metadata_sha256;
    cfg.observed.player_sha256 = unity_player_sha256;
    cfg.observed.profile_provenance = profile_provenance;
    cfg.enable_process_counters = get_bool("enable_process_counters", true);
    cfg.defer_host_init_to_engine_thread = get_bool("defer_host_init_to_engine_thread", true);
    cfg.warmup_seconds = get_u32("warmup_seconds", 0u);

    const std::string c2_action = get_str("c2_trial_action");
    if (c2_action == "verify_save_only") {
        cfg.mode = single_window::bootstrap::host::Sw03AttachMode::C2LiveProbe;
        cfg.c2_probe_action = single_window::bootstrap::host::C2LiveProbeAction::VerifySaveOnly;
    } else if (c2_action == "full_close_and_drain") {
        cfg.mode = single_window::bootstrap::host::Sw03AttachMode::C2LiveProbe;
        cfg.c2_probe_action = single_window::bootstrap::host::C2LiveProbeAction::FullCloseAndDrain;
    } else if (c2_action == "verify_projection_only") {
        cfg.mode = single_window::bootstrap::host::Sw03AttachMode::C2LiveProbe;
        cfg.c2_probe_action = single_window::bootstrap::host::C2LiveProbeAction::VerifyProjectionOnly;
    }

#ifdef _WIN32
    if (g_stop_event != nullptr) {
        HANDLE stop_handle = g_stop_event;
        cfg.should_stop_callback = [stop_handle]() noexcept {
            return WaitForSingleObject(stop_handle, 0u) == WAIT_OBJECT_0;
        };
    }
    if (g_done_event != nullptr) {
        HANDLE done_handle = g_done_event;
        cfg.on_detached_callback = [done_handle]() noexcept {
            SetEvent(done_handle);
        };
    }
#endif

    auto host = std::make_unique<single_window::bootstrap::host::Sw03NativeHost>();
    const auto res = host->Attach(cfg);
    if (!res.precheck_admitted) {
#ifdef _WIN32
        CloseTrialEventsLocked();
#endif
        return static_cast<std::int32_t>(res.reason);
    }

    g_trial_host = std::move(host);
    return 0;
}

SW03_TRIAL_EXPORT void SingleWindowTrialDetach() {
    std::lock_guard<std::mutex> lock(g_trial_mutex);
    if (g_trial_host != nullptr) {
        g_trial_host->Detach();
        g_trial_host.reset();
    }
#ifdef _WIN32
    CloseTrialEventsLocked();
#endif
}

SW03_TRIAL_EXPORT std::int32_t SingleWindowTrialGetSnapshot(Sw03TrialSnapshotC* out_snap) {
    if (out_snap == nullptr) {
        return -1;
    }
    std::lock_guard<std::mutex> lock(g_trial_mutex);
    if (g_trial_host == nullptr) {
        *out_snap = Sw03TrialSnapshotC{};
        out_snap->last_process_count = -1;
        out_snap->last_window_count = -1;
        out_snap->last_hidden_window_count = -1;
        out_snap->last_unity_instance_count = -1;
        return 0;
    }
    const auto snap = g_trial_host->Snapshot();
    out_snap->attached = snap.attached ? 1u : 0u;
    out_snap->runtime_playability_verified = snap.runtime_playability_verified ? 1u : 0u;
    out_snap->session_control_supported = snap.session_control_supported ? 1u : 0u;
    out_snap->main_thread_identity_status = static_cast<std::uint32_t>(snap.main_thread_identity_status);
    out_snap->main_thread_proof_source = static_cast<std::uint32_t>(snap.main_thread_proof_source);
    out_snap->available_capabilities_mask = snap.available_capabilities_mask;
    out_snap->unavailable_optional_mask = snap.unavailable_optional_mask;
    out_snap->logical_frames = snap.logical_frames;
    out_snap->compositor_passes = snap.compositor_passes;
    out_snap->sequence_gaps = snap.sequence_gaps;
    out_snap->dropped_records = snap.dropped_records;
    out_snap->dropped_wall_durations = snap.dropped_wall_durations;
    out_snap->sessions_opened = snap.sessions_opened;
    out_snap->sessions_closed = snap.sessions_closed;
    out_snap->observed_compositors_seen = snap.observed_compositors_seen;
    out_snap->last_process_count =
        snap.last_process_count.has_value() ? static_cast<std::int32_t>(*snap.last_process_count) : -1;
    out_snap->last_window_count =
        snap.last_window_count.has_value() ? static_cast<std::int32_t>(*snap.last_window_count) : -1;
    out_snap->last_hidden_window_count =
        snap.last_hidden_window_count.has_value() ? static_cast<std::int32_t>(*snap.last_hidden_window_count) : -1;
    out_snap->last_unity_instance_count =
        snap.last_unity_instance_count.has_value() ? static_cast<std::int32_t>(*snap.last_unity_instance_count) : -1;
    return 1;
}

#ifdef _WIN32
BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        // Keep DllMain minimal to avoid Windows loader-lock hazards.
    }
    return TRUE;
}
#endif
