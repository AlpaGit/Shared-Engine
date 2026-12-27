#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Runtime/Adapters/Compatibility/Dofus/SemanticSymbolKey.h"
#include "Runtime/Core/Diagnostics/CapabilityContract.h"
#include "Runtime/Core/Sessions/OptionsSyncPolicy.h"

namespace single_window::adapters::compatibility::dofus {

// Compiled-client identity observed from disk. Confined exclusively to
// Adapters/Compatibility/Dofus so Core, SharedAssets, and Presentation remain
// independent of binary profiles, SHA-256 fingerprints, and external catalogs.
struct ClientFingerprint {
    std::string client_version{};
    std::string engine_version{};
    std::string assembly_sha256{};
    std::string metadata_sha256{};
    std::string player_sha256{};
    std::string profile_provenance{};
    std::string catalog_revision{};
};

struct CatalogCandidate {
    std::string provenance{};
    std::string catalog_revision{};
    std::string assembly_sha256{};
    std::string metadata_sha256{};
    std::string symbols_digest{};
};

struct SymbolBinding {
    bool present = false;
    SymbolKind kind = SymbolKind::Type;
    std::string target{};
    std::string symbol_namespace{};
    std::string owner_type{};

    std::string_view TargetView() const noexcept { return target; }
    std::string_view NamespaceView() const noexcept { return symbol_namespace; }
    std::string_view OwnerTypeView() const noexcept { return owner_type; }
};

struct StaticIsolationClassSpec {
    std::string symbol_namespace{};
    std::string name{};
    bool include_readonly_collections = false;
    std::vector<std::string> exclude_fields{};
};

struct SharedOptionEntrySpec {
    std::string field{};
    core::sessions::SharedOptionKind kind = core::sessions::SharedOptionKind::Boolean;
};

struct SharedOptionsCatalogSpec {
    std::string container_namespace{};
    std::string container_type{};
    std::string container_base_namespace{};
    std::string container_base_type{};
    std::string slider_value_namespace{};
    std::string slider_value_type{};
    std::string slider_mute_field{};
    std::string slider_value_field{};
    std::string option_base_namespace{};
    std::string option_base_type{};
    std::string option_value_field{};
    std::string option_scope_field{};
    std::string option_is_loaded_method{};
    std::string option_set_method{};
    std::string service_load_all_method{};
    std::string service_account_loaded_method{};
    std::string service_character_entry_method{};
    std::string service_game_stopped_method{};
    std::string service_subscribe_after_load_method{};
    std::vector<SharedOptionEntrySpec> entries{};

    bool Present() const noexcept {
        return !container_type.empty() && !container_base_type.empty() &&
               !slider_value_type.empty() && !slider_mute_field.empty() &&
               !slider_value_field.empty() && !option_base_type.empty() &&
               !option_value_field.empty() && !option_scope_field.empty() &&
               !option_is_loaded_method.empty() && !option_set_method.empty() &&
               !service_load_all_method.empty() && !service_account_loaded_method.empty() &&
               !service_character_entry_method.empty() && !service_game_stopped_method.empty() &&
               !service_subscribe_after_load_method.empty() && !entries.empty();
    }
};

// Immutable typed symbol table built once at startup.
// All runtime lookups are O(1) direct array indexing with zero allocations,
// zero string hashing, and zero filesystem/JSON access.
class ValidatedSymbolCatalog {
public:
    ValidatedSymbolCatalog() = default;
    explicit ValidatedSymbolCatalog(std::array<SymbolBinding, kSemanticSymbolCount> bindings) noexcept;

    const SymbolBinding& Get(SemanticSymbolKey key) const noexcept {
        return bindings_[static_cast<std::size_t>(key)];
    }

    bool Has(SemanticSymbolKey key) const noexcept {
        return bindings_[static_cast<std::size_t>(key)].present;
    }

    std::size_t BoundCount() const noexcept { return bound_count_; }

private:
    std::array<SymbolBinding, kSemanticSymbolCount> bindings_{};
    std::size_t bound_count_ = 0;
};

struct ValidatedProfileData {
    std::uint32_t schema_version = 0;
    std::string client_version{};
    std::string engine_version{};
    std::string assembly_sha256{};
    std::string metadata_sha256{};
    std::string unity_player_sha256{};
    std::string provenance{};
    std::string catalog_revision{};
    std::string symbols_file{};
    std::string symbols_sha256{};
    std::uint32_t declared_capabilities_mask = 0;
    std::uint32_t effective_capabilities_mask = 0;
    std::uint32_t unavailable_optional_mask = 0;
    bool static_only = true;
    ValidatedSymbolCatalog symbols{};
    std::vector<StaticIsolationClassSpec> static_isolation{};
    SharedOptionsCatalogSpec shared_options{};
};

// Immutable validated compatibility profile for one host startup.
// Presence of a valid profile/catalog NEVER proves in-game playability.
class ValidatedCompatibilityProfile {
public:
    explicit ValidatedCompatibilityProfile(ValidatedProfileData data) noexcept;

    std::uint32_t SchemaVersion() const noexcept { return data_.schema_version; }
    std::string_view ClientVersion() const noexcept { return data_.client_version; }
    std::string_view EngineVersion() const noexcept { return data_.engine_version; }
    std::string_view AssemblySha256() const noexcept { return data_.assembly_sha256; }
    std::string_view MetadataSha256() const noexcept { return data_.metadata_sha256; }
    std::string_view UnityPlayerSha256() const noexcept { return data_.unity_player_sha256; }
    std::string_view Provenance() const noexcept { return data_.provenance; }
    std::string_view CatalogRevision() const noexcept { return data_.catalog_revision; }
    std::string_view SymbolsFile() const noexcept { return data_.symbols_file; }
    std::string_view SymbolsSha256() const noexcept { return data_.symbols_sha256; }

    std::uint32_t DeclaredCapabilitiesMask() const noexcept {
        return data_.declared_capabilities_mask;
    }
    std::uint32_t EffectiveCapabilitiesMask() const noexcept {
        return data_.effective_capabilities_mask;
    }
    std::uint32_t UnavailableOptionalMask() const noexcept {
        return data_.unavailable_optional_mask;
    }

    bool StaticOnly() const noexcept { return data_.static_only; }
    bool RuntimePlayabilityVerified() const noexcept { return false; }

    const ValidatedSymbolCatalog& Symbols() const noexcept { return data_.symbols; }
    const std::vector<StaticIsolationClassSpec>& StaticIsolationClasses() const noexcept {
        return data_.static_isolation;
    }
    const SharedOptionsCatalogSpec& SharedOptions() const noexcept {
        return data_.shared_options;
    }

    ClientFingerprint ToClientFingerprint() const;
    CatalogCandidate ToCatalogCandidate() const;

    // Projects only provider-agnostic validation results and capability masks
    // across the boundary to Core/Bootstrap (never binary hashes or catalogs).
    core::diagnostics::CapabilityCheckResult ToReadinessResult() const;

    // Builds an explicit versioned provider revision tag without hardcoded versions.
    std::string MakeProviderRevision(std::string_view adapter_role) const;

private:
    ValidatedProfileData data_{};
};

// Pure portable C++17 SHA-256 helpers used strictly at startup to validate
// symbol catalog integrity and client binary fingerprints on disk.
std::string ComputeSha256Hex(std::string_view bytes);
std::optional<std::string> ComputeFileSha256Hex(const std::filesystem::path& path);
bool IsValidLowercaseSha256Hex(std::string_view text) noexcept;

}  // namespace single_window::adapters::compatibility::dofus
