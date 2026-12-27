#include "Runtime/Adapters/Compatibility/Dofus/ProfileSchemaValidator.h"

#include <cctype>
#include <optional>
#include <set>
#include <string_view>
#include <utility>

namespace single_window::adapters::compatibility::dofus {

namespace {

constexpr std::uint32_t kSupportedSchemaVersion = 1u;

bool IsValidDottedVersion(std::string_view text) noexcept {
    if (text.empty()) {
        return false;
    }
    std::size_t parts = 0u;
    std::size_t pos = 0u;
    while (pos < text.size()) {
        const std::size_t start = pos;
        while (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos]))) {
            ++pos;
        }
        if (pos == start) {
            return false;
        }
        ++parts;
        if (pos == text.size()) {
            break;
        }
        if (text[pos] != '.') {
            return false;
        }
        ++pos;
        if (pos == text.size()) {
            return false;
        }
    }
    return parts >= 3u && parts <= 4u;
}

bool IsValidEngineVersion(std::string_view text) noexcept {
    if (text.empty()) {
        return false;
    }
    std::size_t pos = 0u;
    for (int part = 0; part < 3; ++part) {
        const std::size_t start = pos;
        while (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos]))) {
            ++pos;
        }
        if (pos == start) {
            return false;
        }
        if (part < 2) {
            if (pos >= text.size() || text[pos] != '.') {
                return false;
            }
            ++pos;
        }
    }
    while (pos < text.size()) {
        const unsigned char ch = static_cast<unsigned char>(text[pos]);
        if (!std::isalnum(ch) && ch != '.' && ch != '_' && ch != '-') {
            return false;
        }
        ++pos;
    }
    return true;
}

bool IsSafeRelativeJsonFilename(std::string_view name) noexcept {
    if (name.size() < 6u || name.substr(name.size() - 5u) != ".json") {
        return false;
    }
    if (name.find("..") != std::string_view::npos) {
        return false;
    }
    for (char ch : name) {
        const unsigned char u = static_cast<unsigned char>(ch);
        if (!std::isalnum(u) && ch != '.' && ch != '_' && ch != '-') {
            return false;
        }
    }
    return true;
}

std::optional<core::diagnostics::CapabilityId> ParseMandatoryCapability(std::string_view name) noexcept {
    using core::diagnostics::CapabilityId;
    if (name == "MainThreadIdentity") return CapabilityId::MainThreadIdentity;
    if (name == "StableFrameBoundary") return CapabilityId::StableFrameBoundary;
    if (name == "HostShutdownHook") return CapabilityId::HostShutdownHook;
    if (name == "SessionFactory") return CapabilityId::SessionFactory;
    if (name == "SessionTeardown") return CapabilityId::SessionTeardown;
    if (name == "ExclusiveOwnerBinding") return CapabilityId::ExclusiveOwnerBinding;
    if (name == "SessionObservation") return CapabilityId::SessionObservation;
    if (name == "SecondaryCompositorIsolation") return CapabilityId::SecondaryCompositorIsolation;
    return std::nullopt;
}

std::optional<core::diagnostics::CapabilityId> ParseOptionalCounterCapability(std::string_view name) noexcept {
    using core::diagnostics::CapabilityId;
    if (name == "ProfilerRecorderCounters") return CapabilityId::ProfilerRecorderCounters;
    if (name == "PresentMonDisplay") return CapabilityId::PresentMonDisplay;
    if (name == "GpuMemoryCounters") return CapabilityId::GpuMemoryCounters;
    if (name == "ProcessMemoryCounters") return CapabilityId::ProcessMemoryCounters;
    return std::nullopt;
}

bool HasOnlyAllowedKeys(const JsonObject& obj, const std::set<std::string>& allowed) {
    for (const auto& kv : obj) {
        if (allowed.find(kv.first) == allowed.end()) {
            return false;
        }
    }
    return true;
}

}  // namespace

ProfileLoadStatus ValidateProfileJson(
    const JsonValue& root,
    const std::filesystem::path& directory,
    ParsedProfileHeader& out,
    std::string& detail) {
    if (!root.IsObject()) {
        detail = "profile.json root must be a JSON object.";
        return ProfileLoadStatus::InvalidProfileField;
    }
    const auto& obj = std::get<JsonObject>(root.value);
    const std::set<std::string> allowed_keys = {
        "schema_version",
        "client_version",
        "engine_version",
        "assembly_sha256",
        "metadata_sha256",
        "unity_player_sha256",
        "provenance",
        "catalog_revision",
        "symbols_file",
        "symbols_sha256",
        "capabilities",
        "verification",
    };
    if (!HasOnlyAllowedKeys(obj, allowed_keys)) {
        detail = "profile.json contains unexpected unknown field(s).";
        return ProfileLoadStatus::InvalidProfileField;
    }

    const JsonValue* schema_v = FindJsonField(obj, "schema_version");
    if (schema_v == nullptr || !schema_v->IsInt()) {
        detail = "profile.json missing integer schema_version.";
        return ProfileLoadStatus::InvalidProfileField;
    }
    if (std::get<std::int64_t>(schema_v->value) != static_cast<std::int64_t>(kSupportedSchemaVersion)) {
        detail = "Unsupported profile.json schema_version.";
        return ProfileLoadStatus::UnsupportedSchemaVersion;
    }
    out.schema_version = kSupportedSchemaVersion;
    out.directory = directory;

    auto read_required_str = [&](const std::string& key, std::string& target) -> bool {
        const JsonValue* v = FindJsonField(obj, key);
        if (v == nullptr || !v->IsString() || std::get<std::string>(v->value).empty()) {
            detail = "profile.json missing or empty required string field '" + key + "'.";
            return false;
        }
        target = std::get<std::string>(v->value);
        return true;
    };

    if (!read_required_str("client_version", out.client_version) ||
        !read_required_str("engine_version", out.engine_version) ||
        !read_required_str("assembly_sha256", out.assembly_sha256) ||
        !read_required_str("metadata_sha256", out.metadata_sha256) ||
        !read_required_str("provenance", out.provenance) ||
        !read_required_str("catalog_revision", out.catalog_revision) ||
        !read_required_str("symbols_file", out.symbols_file) ||
        !read_required_str("symbols_sha256", out.symbols_sha256)) {
        return ProfileLoadStatus::InvalidProfileField;
    }

    for (const auto* label : {&out.provenance, &out.catalog_revision}) {
        for (unsigned char ch : *label) {
            if (ch < 0x20u || ch == 0x7Fu) {
                detail = "Control character in profile provenance or catalog revision.";
                return ProfileLoadStatus::InvalidProfileField;
            }
        }
    }
    if (!IsValidDottedVersion(out.client_version)) {
        detail = "profile.json client_version has invalid format.";
        return ProfileLoadStatus::InvalidProfileField;
    }
    if (!IsValidEngineVersion(out.engine_version)) {
        detail = "profile.json engine_version has invalid format.";
        return ProfileLoadStatus::InvalidProfileField;
    }
    if (!IsValidLowercaseSha256Hex(out.assembly_sha256) ||
        !IsValidLowercaseSha256Hex(out.metadata_sha256) ||
        !IsValidLowercaseSha256Hex(out.symbols_sha256)) {
        detail = "profile.json SHA-256 field must be 64 lowercase hexadecimal characters.";
        return ProfileLoadStatus::InvalidProfileField;
    }
    if (!IsSafeRelativeJsonFilename(out.symbols_file)) {
        detail = "profile.json symbols_file must be a safe relative .json filename.";
        return ProfileLoadStatus::InvalidProfileField;
    }

    if (const JsonValue* player_v = FindJsonField(obj, "unity_player_sha256"); player_v != nullptr) {
        if (!player_v->IsString() || !IsValidLowercaseSha256Hex(std::get<std::string>(player_v->value))) {
            detail = "profile.json unity_player_sha256 must be 64 lowercase hexadecimal characters.";
            return ProfileLoadStatus::InvalidProfileField;
        }
        out.unity_player_sha256 = std::get<std::string>(player_v->value);
    }

    const JsonValue* caps_v = FindJsonField(obj, "capabilities");
    if (caps_v == nullptr || !caps_v->IsObject()) {
        detail = "profile.json missing capabilities object.";
        return ProfileLoadStatus::InvalidProfileField;
    }
    const auto& caps_obj = std::get<JsonObject>(caps_v->value);
    if (!HasOnlyAllowedKeys(caps_obj, {"mandatory", "optional_counters"})) {
        detail = "profile.json capabilities contains unexpected field(s).";
        return ProfileLoadStatus::InvalidProfileField;
    }
    const JsonValue* mand_v = FindJsonField(caps_obj, "mandatory");
    const JsonValue* opt_v = FindJsonField(caps_obj, "optional_counters");
    if (mand_v == nullptr || !mand_v->IsArray() || opt_v == nullptr || !opt_v->IsArray()) {
        detail = "profile.json capabilities.mandatory and optional_counters must be arrays.";
        return ProfileLoadStatus::InvalidProfileField;
    }

    out.declared_mandatory_mask = 0u;
    for (const auto& item : std::get<JsonArray>(mand_v->value)) {
        if (!item.IsString()) {
            detail = "profile.json capabilities.mandatory entries must be strings.";
            return ProfileLoadStatus::InvalidProfileField;
        }
        const auto parsed_cap = ParseMandatoryCapability(std::get<std::string>(item.value));
        if (!parsed_cap.has_value()) {
            detail = "profile.json contains unknown mandatory capability.";
            return ProfileLoadStatus::InvalidProfileField;
        }
        const std::uint32_t bit = static_cast<std::uint32_t>(*parsed_cap);
        if ((out.declared_mandatory_mask & bit) != 0u) {
            detail = "profile.json capabilities.mandatory contains duplicate capability.";
            return ProfileLoadStatus::InvalidProfileField;
        }
        out.declared_mandatory_mask |= bit;
    }

    out.declared_optional_mask = 0u;
    for (const auto& item : std::get<JsonArray>(opt_v->value)) {
        if (!item.IsString()) {
            detail = "profile.json capabilities.optional_counters entries must be strings.";
            return ProfileLoadStatus::InvalidProfileField;
        }
        const auto parsed_cap = ParseOptionalCounterCapability(std::get<std::string>(item.value));
        if (!parsed_cap.has_value()) {
            detail = "profile.json contains unknown optional counter capability.";
            return ProfileLoadStatus::InvalidProfileField;
        }
        const std::uint32_t bit = static_cast<std::uint32_t>(*parsed_cap);
        if ((out.declared_optional_mask & bit) != 0u) {
            detail = "profile.json capabilities.optional_counters contains duplicate capability.";
            return ProfileLoadStatus::InvalidProfileField;
        }
        out.declared_optional_mask |= bit;
    }

    const JsonValue* ver_v = FindJsonField(obj, "verification");
    if (ver_v == nullptr || !ver_v->IsObject()) {
        detail = "profile.json missing verification object.";
        return ProfileLoadStatus::InvalidProfileField;
    }
    const auto& ver_obj = std::get<JsonObject>(ver_v->value);
    if (!HasOnlyAllowedKeys(ver_obj, {"static_only", "runtime_playability_verified"})) {
        detail = "profile.json verification contains unexpected field(s).";
        return ProfileLoadStatus::InvalidProfileField;
    }
    const JsonValue* static_only_v = FindJsonField(ver_obj, "static_only");
    const JsonValue* playability_v = FindJsonField(ver_obj, "runtime_playability_verified");
    if (static_only_v == nullptr || !static_only_v->IsBool() ||
        playability_v == nullptr || !playability_v->IsBool()) {
        detail = "profile.json verification fields must be booleans.";
        return ProfileLoadStatus::InvalidProfileField;
    }
    out.static_only = std::get<bool>(static_only_v->value);
    out.runtime_playability_verified = std::get<bool>(playability_v->value);
    if (out.runtime_playability_verified) {
        detail = "Static profile JSON must never claim runtime_playability_verified=true.";
        return ProfileLoadStatus::RuntimePlayabilityClaimRejected;
    }

    return ProfileLoadStatus::Loaded;
}

ProfileLoadStatus ValidateSymbolsJson(
    const JsonValue& root,
    const ParsedProfileHeader& expected,
    std::array<SymbolBinding, kSemanticSymbolCount>& out_bindings,
    std::vector<StaticIsolationClassSpec>& out_static_isolation,
    SharedOptionsCatalogSpec& out_shared_options,
    std::string& detail) {
    out_static_isolation.clear();
    out_shared_options = {};
    if (!root.IsObject()) {
        detail = "symbols.json root must be a JSON object.";
        return ProfileLoadStatus::InvalidSymbolCatalog;
    }
    const auto& obj = std::get<JsonObject>(root.value);
    const std::set<std::string> allowed_root = {
        "schema_version",
        "client_version",
        "provenance",
        "catalog_revision",
        "metadata_sha256",
        "symbols",
        "static_isolation",
        "shared_options",
    };
    if (!HasOnlyAllowedKeys(obj, allowed_root)) {
        detail = "symbols.json contains unexpected unknown root field(s).";
        return ProfileLoadStatus::InvalidSymbolCatalog;
    }

    const JsonValue* schema_v = FindJsonField(obj, "schema_version");
    if (schema_v == nullptr || !schema_v->IsInt()) {
        detail = "symbols.json missing integer schema_version.";
        return ProfileLoadStatus::InvalidSymbolCatalog;
    }
    if (std::get<std::int64_t>(schema_v->value) != static_cast<std::int64_t>(kSupportedSchemaVersion)) {
        detail = "Unsupported symbols.json schema_version.";
        return ProfileLoadStatus::UnsupportedSchemaVersion;
    }

    auto read_str = [&](const std::string& key, std::string& out_str) -> bool {
        const JsonValue* v = FindJsonField(obj, key);
        if (v == nullptr || !v->IsString() || std::get<std::string>(v->value).empty()) {
            detail = "symbols.json missing required string field '" + key + "'.";
            return false;
        }
        out_str = std::get<std::string>(v->value);
        return true;
    };

    std::string sym_client_version;
    std::string sym_provenance;
    std::string sym_revision;
    std::string sym_metadata_sha256;
    if (!read_str("client_version", sym_client_version) ||
        !read_str("provenance", sym_provenance) ||
        !read_str("catalog_revision", sym_revision) ||
        !read_str("metadata_sha256", sym_metadata_sha256)) {
        return ProfileLoadStatus::InvalidSymbolCatalog;
    }

    if (sym_client_version != expected.client_version ||
        sym_provenance != expected.provenance ||
        sym_revision != expected.catalog_revision ||
        sym_metadata_sha256 != expected.metadata_sha256) {
        detail = "symbols.json header metadata does not match profile.json.";
        return ProfileLoadStatus::CatalogMetadataMismatch;
    }

    const JsonValue* symbols_v = FindJsonField(obj, "symbols");
    if (symbols_v == nullptr || !symbols_v->IsObject()) {
        detail = "symbols.json missing symbols object.";
        return ProfileLoadStatus::InvalidSymbolCatalog;
    }
    const auto& symbols_obj = std::get<JsonObject>(symbols_v->value);
    const std::set<std::string> allowed_entry_keys = {"target", "kind", "namespace", "owner_type"};

    for (const auto& kv : symbols_obj) {
        const auto sem_key = FindSemanticSymbolKey(kv.first);
        if (!sem_key.has_value()) {
            detail = "symbols.json contains an unknown semantic key.";
            return ProfileLoadStatus::InvalidSymbolCatalog;
        }
        if (!kv.second.IsObject()) {
            detail = "symbols.json entry '" + kv.first + "' must be an object.";
            return ProfileLoadStatus::InvalidSymbolCatalog;
        }
        const auto& entry_obj = std::get<JsonObject>(kv.second.value);
        if (!HasOnlyAllowedKeys(entry_obj, allowed_entry_keys)) {
            detail = "symbols.json entry '" + kv.first + "' contains unexpected field(s).";
            return ProfileLoadStatus::InvalidSymbolCatalog;
        }

        const JsonValue* target_v = FindJsonField(entry_obj, "target");
        const JsonValue* kind_v = FindJsonField(entry_obj, "kind");
        if (target_v == nullptr || !target_v->IsString() || std::get<std::string>(target_v->value).empty() ||
            kind_v == nullptr || !kind_v->IsString()) {
            detail = "symbols.json entry '" + kv.first + "' requires non-empty target and kind.";
            return ProfileLoadStatus::InvalidSymbolCatalog;
        }
        const auto parsed_kind = ParseSymbolKind(std::get<std::string>(kind_v->value));
        const auto& spec = GetSemanticSymbolSpec(*sem_key);
        if (!parsed_kind.has_value() || *parsed_kind != spec.expected_kind) {
            detail = "symbols.json entry '" + kv.first + "' has invalid or mismatched symbol kind.";
            return ProfileLoadStatus::InvalidSymbolCatalog;
        }

        SymbolBinding binding{};
        binding.present = true;
        binding.kind = *parsed_kind;
        binding.target = std::get<std::string>(target_v->value);
        if (binding.kind == SymbolKind::Element &&
            (entry_obj.size() != 2u || binding.target.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") != std::string::npos)) {
            detail = "Invalid document selector for '" + kv.first + "'.";
            return ProfileLoadStatus::InvalidSymbolCatalog;
        }

        if (const JsonValue* ns_v = FindJsonField(entry_obj, "namespace"); ns_v != nullptr) {
            if (!ns_v->IsString()) {
                detail = "symbols.json entry '" + kv.first + "' namespace must be a string.";
                return ProfileLoadStatus::InvalidSymbolCatalog;
            }
            binding.symbol_namespace = std::get<std::string>(ns_v->value);
        }
        if (const JsonValue* owner_v = FindJsonField(entry_obj, "owner_type"); owner_v != nullptr) {
            if (!owner_v->IsString()) {
                detail = "symbols.json entry '" + kv.first + "' owner_type must be a string.";
                return ProfileLoadStatus::InvalidSymbolCatalog;
            }
            binding.owner_type = std::get<std::string>(owner_v->value);
        }

        out_bindings[static_cast<std::size_t>(*sem_key)] = std::move(binding);
    }

    // Validate declaring types once, after reading the complete unordered catalog.
    for (const auto& spec : kSemanticSymbolSpecs) {
        const auto& member = out_bindings[static_cast<std::size_t>(spec.key)];
        if (!member.present || spec.canonical_name.substr(0, 3) != "ui." ||
            (spec.expected_kind != SymbolKind::Method && spec.expected_kind != SymbolKind::Field)) continue;
        const auto prefix = spec.canonical_name.substr(0, spec.canonical_name.rfind('.'));
        const auto type_key = FindSemanticSymbolKey(std::string(prefix) + ".type");
        if (!type_key) {
            detail = "Unknown UI declaring type.";
            return ProfileLoadStatus::InvalidSymbolCatalog;
        }
        const auto& type = out_bindings[static_cast<std::size_t>(*type_key)];
        if (!type.present || type.target != member.owner_type || type.symbol_namespace != member.symbol_namespace) {
            detail = "Unexpected declaring type for '" + std::string(spec.canonical_name) + "'.";
            return ProfileLoadStatus::InvalidSymbolCatalog;
        }
    }

    if (const JsonValue* static_iso_v = FindJsonField(obj, "static_isolation"); static_iso_v != nullptr) {
        if (!static_iso_v->IsArray()) {
            detail = "symbols.json 'static_isolation' must be an array.";
            return ProfileLoadStatus::InvalidSymbolCatalog;
        }
        const auto& items = std::get<JsonArray>(static_iso_v->value);
        const std::set<std::string> allowed_iso_keys = {"namespace", "name", "mode", "exclude_fields"};
        std::set<std::pair<std::string, std::string>> seen_classes;
        out_static_isolation.reserve(items.size());

        for (const auto& item : items) {
            if (!item.IsObject()) {
                detail = "symbols.json 'static_isolation' entry must be an object.";
                return ProfileLoadStatus::InvalidSymbolCatalog;
            }
            const auto& entry_obj = std::get<JsonObject>(item.value);
            if (!HasOnlyAllowedKeys(entry_obj, allowed_iso_keys)) {
                detail = "symbols.json 'static_isolation' entry contains unexpected field(s).";
                return ProfileLoadStatus::InvalidSymbolCatalog;
            }
            const JsonValue* ns_v = FindJsonField(entry_obj, "namespace");
            const JsonValue* name_v = FindJsonField(entry_obj, "name");
            const JsonValue* mode_v = FindJsonField(entry_obj, "mode");
            if (ns_v == nullptr || !ns_v->IsString() ||
                name_v == nullptr || !name_v->IsString() || std::get<std::string>(name_v->value).empty() ||
                mode_v == nullptr || !mode_v->IsString()) {
                detail = "symbols.json 'static_isolation' entry requires namespace, non-empty name, and mode.";
                return ProfileLoadStatus::InvalidSymbolCatalog;
            }
            const std::string& mode_str = std::get<std::string>(mode_v->value);
            bool include_readonly = false;
            if (mode_str == "mutable") {
                include_readonly = false;
            } else if (mode_str == "mutable_and_readonly_collections") {
                include_readonly = true;
            } else {
                detail = "symbols.json 'static_isolation' entry has invalid mode.";
                return ProfileLoadStatus::InvalidSymbolCatalog;
            }
            std::vector<std::string> exclude_fields;
            if (const JsonValue* excl_v = FindJsonField(entry_obj, "exclude_fields"); excl_v != nullptr) {
                if (!excl_v->IsArray()) {
                    detail = "symbols.json 'static_isolation' exclude_fields must be an array.";
                    return ProfileLoadStatus::InvalidSymbolCatalog;
                }
                std::set<std::string> seen_excl;
                const auto& excl_items = std::get<JsonArray>(excl_v->value);
                exclude_fields.reserve(excl_items.size());
                for (const auto& ef : excl_items) {
                    if (!ef.IsString() || std::get<std::string>(ef.value).empty()) {
                        detail = "symbols.json 'static_isolation' exclude_fields entries must be non-empty strings.";
                        return ProfileLoadStatus::InvalidSymbolCatalog;
                    }
                    const auto& fname = std::get<std::string>(ef.value);
                    if (!seen_excl.insert(fname).second) {
                        detail = "symbols.json 'static_isolation' exclude_fields contains a duplicate field.";
                        return ProfileLoadStatus::InvalidSymbolCatalog;
                    }
                    exclude_fields.push_back(fname);
                }
            }
            const std::string& ns_str = std::get<std::string>(ns_v->value);
            const std::string& name_str = std::get<std::string>(name_v->value);
            if (!seen_classes.emplace(ns_str, name_str).second) {
                detail = "symbols.json 'static_isolation' contains a duplicate class.";
                return ProfileLoadStatus::InvalidSymbolCatalog;
            }
            StaticIsolationClassSpec spec{};
            spec.symbol_namespace = ns_str;
            spec.name = name_str;
            spec.include_readonly_collections = include_readonly;
            spec.exclude_fields = std::move(exclude_fields);
            out_static_isolation.push_back(std::move(spec));
        }
    }

    if (const JsonValue* shared_opt_v = FindJsonField(obj, "shared_options"); shared_opt_v != nullptr) {
        if (!shared_opt_v->IsObject()) {
            detail = "symbols.json 'shared_options' must be an object.";
            return ProfileLoadStatus::InvalidSymbolCatalog;
        }
        const auto& so_obj = std::get<JsonObject>(shared_opt_v->value);
        const std::set<std::string> allowed_so_keys = {
            "container_namespace",
            "container_type",
            "container_base_namespace",
            "container_base_type",
            "slider_value_namespace",
            "slider_value_type",
            "slider_mute_field",
            "slider_value_field",
            "option_base_namespace",
            "option_base_type",
            "option_value_field",
            "option_scope_field",
            "option_is_loaded_method",
            "option_set_method",
            "service_load_all_method",
            "service_account_loaded_method",
            "service_character_entry_method",
            "service_game_stopped_method",
            "service_subscribe_after_load_method",
            "entries",
        };
        if (!HasOnlyAllowedKeys(so_obj, allowed_so_keys)) {
            detail = "symbols.json 'shared_options' contains unexpected field(s).";
            return ProfileLoadStatus::InvalidSymbolCatalog;
        }
        auto read_so_str = [&](const char* key, bool allow_empty, std::string& dst) -> bool {
            const JsonValue* v = FindJsonField(so_obj, key);
            if (v == nullptr || !v->IsString()) return false;
            const auto& s = std::get<std::string>(v->value);
            if (!allow_empty && s.empty()) return false;
            dst = s;
            return true;
        };
        SharedOptionsCatalogSpec so{};
        if (!read_so_str("container_namespace", true, so.container_namespace) ||
            !read_so_str("container_type", false, so.container_type) ||
            !read_so_str("container_base_namespace", true, so.container_base_namespace) ||
            !read_so_str("container_base_type", false, so.container_base_type) ||
            !read_so_str("slider_value_namespace", true, so.slider_value_namespace) ||
            !read_so_str("slider_value_type", false, so.slider_value_type) ||
            !read_so_str("slider_mute_field", false, so.slider_mute_field) ||
            !read_so_str("slider_value_field", false, so.slider_value_field) ||
            !read_so_str("option_base_namespace", true, so.option_base_namespace) ||
            !read_so_str("option_base_type", false, so.option_base_type) ||
            !read_so_str("option_value_field", false, so.option_value_field) ||
            !read_so_str("option_scope_field", false, so.option_scope_field) ||
            !read_so_str("option_is_loaded_method", false, so.option_is_loaded_method) ||
            !read_so_str("option_set_method", false, so.option_set_method) ||
            !read_so_str("service_load_all_method", false, so.service_load_all_method) ||
            !read_so_str("service_account_loaded_method", false, so.service_account_loaded_method) ||
            !read_so_str("service_character_entry_method", false, so.service_character_entry_method) ||
            !read_so_str("service_game_stopped_method", false, so.service_game_stopped_method) ||
            !read_so_str("service_subscribe_after_load_method", false, so.service_subscribe_after_load_method)) {
            detail = "symbols.json 'shared_options' missing or invalid required symbol fields.";
            return ProfileLoadStatus::InvalidSymbolCatalog;
        }
        const JsonValue* entries_v = FindJsonField(so_obj, "entries");
        if (entries_v == nullptr || !entries_v->IsArray()) {
            detail = "symbols.json 'shared_options.entries' must be an array.";
            return ProfileLoadStatus::InvalidSymbolCatalog;
        }
        const std::set<std::string> allowed_entry_so_keys = {"field", "kind"};
        std::set<std::string> seen_fields;
        const auto& entries_arr = std::get<JsonArray>(entries_v->value);
        if (entries_arr.empty()) {
            detail = "symbols.json 'shared_options.entries' must be a non-empty array.";
            return ProfileLoadStatus::InvalidSymbolCatalog;
        }
        so.entries.reserve(entries_arr.size());
        for (const auto& entry_v : entries_arr) {
            if (!entry_v.IsObject()) {
                detail = "symbols.json 'shared_options.entries' item must be an object.";
                return ProfileLoadStatus::InvalidSymbolCatalog;
            }
            const auto& eobj = std::get<JsonObject>(entry_v.value);
            if (!HasOnlyAllowedKeys(eobj, allowed_entry_so_keys)) {
                detail = "symbols.json 'shared_options.entries' item contains unexpected field(s).";
                return ProfileLoadStatus::InvalidSymbolCatalog;
            }
            const JsonValue* f_v = FindJsonField(eobj, "field");
            const JsonValue* k_v = FindJsonField(eobj, "kind");
            if (f_v == nullptr || !f_v->IsString() || std::get<std::string>(f_v->value).empty() ||
                k_v == nullptr || !k_v->IsString()) {
                detail = "symbols.json 'shared_options.entries' item requires non-empty field and kind.";
                return ProfileLoadStatus::InvalidSymbolCatalog;
            }
            const std::string& field_name = std::get<std::string>(f_v->value);
            const std::string& kind_str = std::get<std::string>(k_v->value);
            core::sessions::SharedOptionKind kind{};
            if (kind_str == "boolean") {
                kind = core::sessions::SharedOptionKind::Boolean;
            } else if (kind_str == "integer") {
                kind = core::sessions::SharedOptionKind::Integer;
            } else if (kind_str == "slider") {
                kind = core::sessions::SharedOptionKind::Slider;
            } else {
                detail = "symbols.json 'shared_options.entries' has invalid kind.";
                return ProfileLoadStatus::InvalidSymbolCatalog;
            }
            if (!seen_fields.insert(field_name).second) {
                detail = "symbols.json 'shared_options.entries' contains a duplicate field.";
                return ProfileLoadStatus::InvalidSymbolCatalog;
            }
            so.entries.push_back({field_name, kind});
        }
        out_shared_options = std::move(so);
    }

    return ProfileLoadStatus::Loaded;
}

std::uint32_t ComputeStaticCompatibleCapabilities(
    std::uint32_t declared_mask,
    const ValidatedSymbolCatalog& catalog) noexcept {
    std::uint32_t effective = declared_mask;
    for (const auto& spec : kSemanticSymbolSpecs) {
        const std::uint32_t cap_bit = static_cast<std::uint32_t>(spec.capability);
        if ((effective & cap_bit) != 0u && !catalog.Has(spec.key)) {
            effective &= ~cap_bit;
        }
    }
    const bool has_session_types =
        catalog.Has(SemanticSymbolKey::SessionEventBusType) &&
        catalog.Has(SemanticSymbolKey::SessionConnectionType);
    if (!has_session_types) {
        effective &= ~static_cast<std::uint32_t>(core::diagnostics::CapabilityId::SessionTeardown);
    }
    const bool has_observation_symbols =
        catalog.Has(SemanticSymbolKey::LifecycleCompositorType) &&
        catalog.Has(SemanticSymbolKey::SessionCompositorBusField) &&
        catalog.Has(SemanticSymbolKey::SessionCompositorRegistryField);
    if (!has_observation_symbols) {
        effective &= ~static_cast<std::uint32_t>(core::diagnostics::CapabilityId::SessionObservation);
    }
    return effective;
}

}  // namespace single_window::adapters::compatibility::dofus
