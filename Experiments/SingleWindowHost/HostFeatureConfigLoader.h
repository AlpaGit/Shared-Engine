#pragma once

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "Runtime/Core/Sessions/HostFeatureConfig.h"

namespace single_window::experiments::host {

inline core::sessions::HostFeatureConfig LoadHostFeatureConfig(
    const std::filesystem::path& client_root) {
    core::sessions::HostFeatureConfig cfg{};

    // Optional INI file alongside Dofus.exe (never required).
    if (!client_root.empty()) {
        std::error_code ec;
        const auto ini_path = client_root / "shared-engine.ini";
        if (std::filesystem::is_regular_file(ini_path, ec) && !ec) {
            std::ifstream in(ini_path, std::ios::binary);
            if (in.is_open()) {
                std::ostringstream ss;
                ss << in.rdbuf();
                cfg = core::sessions::ParseHostFeatureConfigIni(ss.str(), cfg);
            }
        }
    }

#ifdef _WIN32
    auto apply_env = [&](const char* env_name, const char* key_name) {
        char buf[64]{};
        const DWORD len = GetEnvironmentVariableA(env_name, buf, static_cast<DWORD>(sizeof(buf)));
        if (len > 0u && len < sizeof(buf)) {
            (void)core::sessions::ApplyHostFeatureSetting(
                cfg, key_name, std::string_view(buf, len));
        }
    };
    apply_env("SHARED_ENGINE_OPTIMIZATIONS_ONLY", "optimizations_only");
    apply_env("SHARED_ENGINE_MULTI_SESSION", "enable_multi_session");
    apply_env("SHARED_ENGINE_ANIMATOR2D_PACING", "enable_animator2d_pacing");
    apply_env("SHARED_ENGINE_UI_MEMORY_CLEANUP", "enable_ui_memory_cleanup");
    apply_env("SHARED_ENGINE_RUNTIME_TUNING", "enable_runtime_tuning");
    apply_env("SHARED_ENGINE_LAZY_BACKGROUND_UI", "enable_lazy_background_ui");
    apply_env("SHARED_ENGINE_SHARED_MAP_ENV", "enable_shared_map_environment");
    apply_env("SHARED_ENGINE_MAX_ACCOUNTS_PER_HOST", "max_accounts_per_host");
    apply_env("SHARED_ENGINE_MAX_HOST_SHARDS", "max_host_shards");
#endif

    cfg.max_accounts_per_host = core::sessions::ClampMaxAccountsPerHost(cfg.max_accounts_per_host);
    cfg.max_host_shards = core::sessions::ClampMaxHostShards(cfg.max_host_shards);
    return cfg;
}

}  // namespace single_window::experiments::host
