#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace single_window::core::sessions {

inline constexpr std::size_t kMinAccountsPerHost = 1u;
inline constexpr std::size_t kMaxAccountsPerHost = 8u;
inline constexpr std::size_t kMinHostShards = 1u;
inline constexpr std::size_t kMaxHostShards = 8u;

// Pure provider-agnostic feature toggles and host sharding configuration.
// Controls which engine modules are enabled and how accounts are partitioned
// across single-window Unity host shards (e.g. 4 accounts per host for 2x4).
struct HostFeatureConfig {
    bool enable_multi_session = true;
    bool enable_animator2d_pacing = true;
    bool enable_ui_memory_cleanup = true;
    bool enable_runtime_tuning = true;
    bool enable_lazy_background_ui = true;
    bool enable_shared_map_environment = true;
    std::size_t max_accounts_per_host = kMaxAccountsPerHost;
    std::size_t max_host_shards = 4u;
};

constexpr std::size_t ClampMaxAccountsPerHost(std::size_t value) noexcept {
    return std::clamp(value, kMinAccountsPerHost, kMaxAccountsPerHost);
}

constexpr std::size_t ClampMaxHostShards(std::size_t value) noexcept {
    return std::clamp(value, kMinHostShards, kMaxHostShards);
}

namespace detail {

constexpr std::string_view TrimAscii(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1u);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1u);
    }
    return s;
}

constexpr char ToLowerAscii(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

constexpr bool EqualsIgnoreCaseAscii(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0u; i < a.size(); ++i) {
        if (ToLowerAscii(a[i]) != ToLowerAscii(b[i])) return false;
    }
    return true;
}

constexpr std::optional<bool> ParseConfigBool(std::string_view raw) noexcept {
    const std::string_view v = TrimAscii(raw);
    if (EqualsIgnoreCaseAscii(v, "1") || EqualsIgnoreCaseAscii(v, "true") ||
        EqualsIgnoreCaseAscii(v, "yes") || EqualsIgnoreCaseAscii(v, "on")) {
        return true;
    }
    if (EqualsIgnoreCaseAscii(v, "0") || EqualsIgnoreCaseAscii(v, "false") ||
        EqualsIgnoreCaseAscii(v, "no") || EqualsIgnoreCaseAscii(v, "off")) {
        return false;
    }
    return std::nullopt;
}

constexpr std::optional<std::size_t> ParseConfigSize(std::string_view raw) noexcept {
    const std::string_view v = TrimAscii(raw);
    if (v.empty() || v.size() > 6u) return std::nullopt;
    std::size_t acc = 0u;
    for (char c : v) {
        if (c < '0' || c > '9') return std::nullopt;
        acc = acc * 10u + static_cast<std::size_t>(c - '0');
    }
    return acc;
}

}  // namespace detail

// Applies one key=value pair (INI or environment override) to cfg.
// Returns true when the key was recognized and its value parsed cleanly.
constexpr bool ApplyHostFeatureSetting(
    HostFeatureConfig& cfg,
    std::string_view raw_key,
    std::string_view raw_value) noexcept {
    const std::string_view key = detail::TrimAscii(raw_key);
    if (key.empty()) return false;

    if (detail::EqualsIgnoreCaseAscii(key, "enable_multi_session") ||
        detail::EqualsIgnoreCaseAscii(key, "multi_session")) {
        if (const auto b = detail::ParseConfigBool(raw_value)) {
            cfg.enable_multi_session = *b;
            return true;
        }
        return false;
    }
    if (detail::EqualsIgnoreCaseAscii(key, "optimizations_only")) {
        if (const auto b = detail::ParseConfigBool(raw_value)) {
            cfg.enable_multi_session = !*b;
            return true;
        }
        return false;
    }
    if (detail::EqualsIgnoreCaseAscii(key, "enable_animator2d_pacing") ||
        detail::EqualsIgnoreCaseAscii(key, "animator2d_pacing")) {
        if (const auto b = detail::ParseConfigBool(raw_value)) {
            cfg.enable_animator2d_pacing = *b;
            return true;
        }
        return false;
    }
    if (detail::EqualsIgnoreCaseAscii(key, "enable_ui_memory_cleanup") ||
        detail::EqualsIgnoreCaseAscii(key, "ui_memory_cleanup")) {
        if (const auto b = detail::ParseConfigBool(raw_value)) {
            cfg.enable_ui_memory_cleanup = *b;
            return true;
        }
        return false;
    }
    if (detail::EqualsIgnoreCaseAscii(key, "enable_runtime_tuning") ||
        detail::EqualsIgnoreCaseAscii(key, "runtime_tuning")) {
        if (const auto b = detail::ParseConfigBool(raw_value)) {
            cfg.enable_runtime_tuning = *b;
            return true;
        }
        return false;
    }
    if (detail::EqualsIgnoreCaseAscii(key, "enable_lazy_background_ui") ||
        detail::EqualsIgnoreCaseAscii(key, "lazy_background_ui")) {
        if (const auto b = detail::ParseConfigBool(raw_value)) {
            cfg.enable_lazy_background_ui = *b;
            return true;
        }
        return false;
    }
    if (detail::EqualsIgnoreCaseAscii(key, "enable_shared_map_environment") ||
        detail::EqualsIgnoreCaseAscii(key, "shared_map_environment")) {
        if (const auto b = detail::ParseConfigBool(raw_value)) {
            cfg.enable_shared_map_environment = *b;
            return true;
        }
        return false;
    }
    if (detail::EqualsIgnoreCaseAscii(key, "max_accounts_per_host")) {
        if (const auto n = detail::ParseConfigSize(raw_value)) {
            cfg.max_accounts_per_host = ClampMaxAccountsPerHost(*n);
            return true;
        }
        return false;
    }
    if (detail::EqualsIgnoreCaseAscii(key, "max_host_shards")) {
        if (const auto n = detail::ParseConfigSize(raw_value)) {
            cfg.max_host_shards = ClampMaxHostShards(*n);
            return true;
        }
        return false;
    }
    return false;
}

// Parses a simple key=value INI document (ignoring blank lines, [sections], and #/; comments).
constexpr HostFeatureConfig ParseHostFeatureConfigIni(
    std::string_view text,
    HostFeatureConfig base = {}) noexcept {
    HostFeatureConfig out = base;
    std::size_t pos = 0u;
    while (pos < text.size()) {
        const std::size_t nl = text.find('\n', pos);
        const std::string_view line = detail::TrimAscii(
            nl == std::string_view::npos ? text.substr(pos) : text.substr(pos, nl - pos));
        pos = (nl == std::string_view::npos) ? text.size() : (nl + 1u);
        if (line.empty() || line.front() == '#' || line.front() == ';' || line.front() == '[') {
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) {
            continue;
        }
        std::string_view val = line.substr(eq + 1u);
        // Strip inline comments starting with # or ;
        const std::size_t c1 = val.find('#');
        const std::size_t c2 = val.find(';');
        const std::size_t comment = (c1 < c2) ? c1 : c2;
        if (comment != std::string_view::npos) {
            val = val.substr(0u, comment);
        }
        (void)ApplyHostFeatureSetting(out, line.substr(0u, eq), val);
    }
    out.max_accounts_per_host = ClampMaxAccountsPerHost(out.max_accounts_per_host);
    out.max_host_shards = ClampMaxHostShards(out.max_host_shards);
    return out;
}

}  // namespace single_window::core::sessions
