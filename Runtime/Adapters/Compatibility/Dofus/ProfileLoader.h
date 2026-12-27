#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Runtime/Adapters/Compatibility/Dofus/CompatibilityProfile.h"
#include "Runtime/Core/Diagnostics/CapabilityContract.h"

namespace single_window::adapters::compatibility::dofus {

struct ParsedProfileHeader;

inline constexpr unsigned kEmbeddedProfileResourceId = 401u;
inline constexpr unsigned kEmbeddedSymbolsResourceId = 402u;

struct EmbeddedProfilePayload {
    std::string_view profile_json{};
    std::string_view symbols_json{};
};

// Reads the optional build-time RCDATA compatibility profile embedded in the current module.
// Returns std::nullopt when the binary was built without embedded profile resources.
std::optional<EmbeddedProfilePayload> LoadEmbeddedProfileFromCurrentModule() noexcept;

enum class ProfileLoadStatus : std::uint8_t {
    Loaded = 0,
    MissingRequiredObservation = 1,
    ProfileDirectoryNotFound = 2,
    ProfileMissing = 3,
    InvalidJson = 4,
    DuplicateJsonKey = 5,
    UnsupportedSchemaVersion = 6,
    InvalidProfileField = 7,
    UnknownClientVersion = 8,
    AssemblyHashMismatch = 9,
    MetadataHashMismatch = 10,
    EngineVersionMismatch = 11,
    PlayerHashMismatch = 12,
    AmbiguousProfile = 13,
    ProvenanceMismatch = 14,
    RevisionMismatch = 15,
    CatalogMissing = 16,
    CatalogHashMismatch = 17,
    CatalogMetadataMismatch = 18,
    InvalidSymbolCatalog = 19,
    MissingMandatoryCapability = 20,
    RuntimePlayabilityClaimRejected = 21,
    AlreadyLoadedDifferentClient = 22,
};

struct ProfileLoadRequest {
    std::filesystem::path profiles_root{};
    ClientFingerprint observed{};
    std::uint32_t required_mandatory_mask = core::diagnostics::kSessionControlCapabilitiesMask;
    // Optional build-time embedded profile used only when profiles_root does not exist on disk.
    std::optional<EmbeddedProfilePayload> embedded_profile{};
};

struct InstalledClientLoadRequest {
    std::filesystem::path client_root{};
    std::filesystem::path profiles_root{};
    std::uint32_t required_mandatory_mask = core::diagnostics::kSessionControlCapabilitiesMask;
    // Optional build-time embedded profile used only when profiles_root does not exist on disk.
    std::optional<EmbeddedProfilePayload> embedded_profile{};
};

struct ProfileLoadResult {
    ProfileLoadStatus status = ProfileLoadStatus::ProfileMissing;
    std::string detail{};
    std::shared_ptr<const ValidatedCompatibilityProfile> profile{};
    std::uint32_t declared_mask = 0;
    std::uint32_t available_mask = 0;
    std::uint32_t missing_mandatory_mask = 0;
    std::uint32_t unavailable_optional_mask = 0;
    std::vector<CatalogCandidate> discovered_candidates{};
    // Static compatibility loading NEVER proves in-game playability.
    bool runtime_playability_verified = false;
    bool loaded_from_embedded = false;

    bool Succeeded() const noexcept {
        return status == ProfileLoadStatus::Loaded && profile != nullptr;
    }

    // Translates this adapter-local load result into a provider-agnostic Core
    // readiness result (no hashes, versions, or catalogs cross into Core).
    core::diagnostics::CapabilityCheckResult ToReadinessResult() const;
};

// Startup-only loader for external versioned compatibility profiles.
// Loads and validates profile.json + symbols.json at most once per host startup,
// caches the immutable ValidatedCompatibilityProfile, and guarantees zero
// repeated filesystem reads or JSON parsing during runtime execution.
class ProfileLoader {
public:
    ProfileLoader() = default;

    ProfileLoader(const ProfileLoader&) = delete;
    ProfileLoader& operator=(const ProfileLoader&) = delete;

    // Loads and validates once for the host lifetime.
    // Subsequent calls with the same observed client fingerprint return the
    // cached immutable profile without touching disk or parsing JSON again.
    ProfileLoadResult LoadOnce(const ProfileLoadRequest& request);

    // Discovers the installed client's binary fingerprints under client_root,
    // selects the unique matching profile under profiles_root, and validates once
    // per host lifetime (subsequent matching calls return the cached profile with
    // zero file hashing, disk reads, or JSON parsing).
    ProfileLoadResult LoadInstalledClientOnce(const InstalledClientLoadRequest& request);

    bool IsLoaded() const noexcept { return cached_profile_ != nullptr; }
    std::shared_ptr<const ValidatedCompatibilityProfile> CachedProfile() const noexcept {
        return cached_profile_;
    }

    // These counters cover startup only.
    std::uint64_t FileReadCount() const noexcept { return file_read_count_; }
    std::uint64_t JsonParseCount() const noexcept { return json_parse_count_; }
    std::uint64_t ClientFingerprintCount() const noexcept { return client_fingerprint_count_; }

private:
    ProfileLoadResult LoadAndValidateFromDisk(const ProfileLoadRequest& request);
    ProfileLoadResult LoadAndValidateEmbedded(
        const ProfileLoadRequest& request,
        const EmbeddedProfilePayload& embedded);
    ProfileLoadResult ValidateChosenProfileAndSymbols(
        const ProfileLoadRequest& request,
        const ParsedProfileHeader& chosen,
        std::string_view symbols_bytes,
        bool loaded_from_embedded,
        ProfileLoadResult out);
    std::optional<std::string> ReadFileBytes(const std::filesystem::path& path);

    std::shared_ptr<const ValidatedCompatibilityProfile> cached_profile_{};
    std::vector<CatalogCandidate> cached_candidates_{};
    std::filesystem::path cached_profiles_root_{};
    std::filesystem::path cached_client_root_{};
    bool cached_from_installed_client_ = false;
    bool cached_from_embedded_ = false;
    ClientFingerprint cached_observed_{};
    std::uint32_t cached_required_mask_ = 0;
    std::uint64_t file_read_count_ = 0;
    std::uint64_t json_parse_count_ = 0;
    std::uint64_t client_fingerprint_count_ = 0;
};

}  // namespace single_window::adapters::compatibility::dofus
