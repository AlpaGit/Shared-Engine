#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "Runtime/Adapters/Compatibility/Dofus/CompatibilityProfile.h"
#include "Runtime/Adapters/Compatibility/Dofus/ProfileLoader.h"
#include "Runtime/Adapters/Compatibility/Dofus/SemanticSymbolKey.h"
#include "Runtime/Adapters/Compatibility/Dofus/StrictJson.h"

namespace single_window::adapters::compatibility::dofus {

struct ParsedProfileHeader {
    std::filesystem::path directory{};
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
    std::uint32_t declared_mandatory_mask = 0;
    std::uint32_t declared_optional_mask = 0;
    bool static_only = true;
    bool runtime_playability_verified = false;
};

ProfileLoadStatus ValidateProfileJson(
    const JsonValue& root,
    const std::filesystem::path& directory,
    ParsedProfileHeader& out,
    std::string& detail);

ProfileLoadStatus ValidateSymbolsJson(
    const JsonValue& root,
    const ParsedProfileHeader& expected,
    std::array<SymbolBinding, kSemanticSymbolCount>& out_bindings,
    std::vector<StaticIsolationClassSpec>& out_static_isolation,
    SharedOptionsCatalogSpec& out_shared_options,
    std::string& detail);

// Strips any declared capability whose required semantic symbol bindings are missing.
std::uint32_t ComputeStaticCompatibleCapabilities(
    std::uint32_t declared_mask,
    const ValidatedSymbolCatalog& catalog) noexcept;

}  // namespace single_window::adapters::compatibility::dofus
