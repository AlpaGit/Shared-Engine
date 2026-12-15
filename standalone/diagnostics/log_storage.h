#pragma once

#include <cstdint>
#include <string_view>

namespace shared_engine::standalone {

enum class DiagnosticFile { Unrelated, Raw, Archive };

// Compression and accounting must agree on which files belong to the engine.
constexpr DiagnosticFile ClassifyDiagnosticFile(std::wstring_view name) noexcept {
    constexpr std::wstring_view prefix = L"shared-engine-";
    if (name.substr(0, prefix.size()) != prefix) return DiagnosticFile::Unrelated;
    name.remove_prefix(prefix.size());
    bool crash = false;
    if (name.substr(0, 5) == L"perf-") {
        name.remove_prefix(5);
    } else if (name.substr(0, 6) == L"crash-") {
        name.remove_prefix(6);
        crash = true;
    }
    const auto separator = name.find(L'-');
    if (separator == std::wstring_view::npos || separator == 0 || separator > 10
        || name.substr(0, separator).find_first_not_of(L"0123456789") != std::wstring_view::npos) {
        return DiagnosticFile::Unrelated;
    }
    name.remove_prefix(separator + 1);
    const bool archived = name.size() == 24 && name.substr(20) == L".cab";
    if (archived) name.remove_suffix(4);
    if (name.size() != 20 || name.substr(0, 16).find_first_not_of(L"0123456789abcdef") != std::wstring_view::npos) {
        return DiagnosticFile::Unrelated;
    }
    const auto extension = name.substr(16);
    if (extension != L".log" && !(crash && extension == L".dmp")) return DiagnosticFile::Unrelated;
    return archived ? DiagnosticFile::Archive : DiagnosticFile::Raw;
}

struct LogStorage {
    static constexpr std::uint64_t WarningBytes = 512ull * 1024 * 1024;
    std::uint64_t rawBytes{};
    std::uint64_t archiveBytes{};
    std::uint64_t files{};

    constexpr std::uint64_t TotalBytes() const noexcept { return rawBytes + archiveBytes; }
    constexpr bool Warning() const noexcept { return TotalBytes() >= WarningBytes; }

    constexpr bool Count(DiagnosticFile type, std::uint64_t bytes) noexcept {
        if (type == DiagnosticFile::Unrelated) return true;
        if (bytes > UINT64_MAX - TotalBytes()) return false;
        if (type == DiagnosticFile::Archive) archiveBytes += bytes;
        else rawBytes += bytes;
        ++files;
        return true;
    }
};

} // namespace shared_engine::standalone
