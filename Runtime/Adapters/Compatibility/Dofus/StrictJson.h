#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace single_window::adapters::compatibility::dofus {

struct JsonValue;
using JsonObject = std::map<std::string, JsonValue>;
using JsonArray = std::vector<JsonValue>;

struct JsonValue {
    using Storage = std::variant<std::nullptr_t, bool, std::int64_t, std::string, JsonArray, JsonObject>;
    Storage value = nullptr;

    bool IsBool() const noexcept { return std::holds_alternative<bool>(value); }
    bool IsInt() const noexcept { return std::holds_alternative<std::int64_t>(value); }
    bool IsString() const noexcept { return std::holds_alternative<std::string>(value); }
    bool IsArray() const noexcept { return std::holds_alternative<JsonArray>(value); }
    bool IsObject() const noexcept { return std::holds_alternative<JsonObject>(value); }
};

enum class JsonErrorKind : std::uint8_t {
    None = 0,
    SyntaxError = 1,
    DuplicateKey = 2,
};

struct JsonParseOutcome {
    JsonErrorKind error = JsonErrorKind::None;
    std::string detail{};
    JsonValue root{};

    bool Ok() const noexcept { return error == JsonErrorKind::None; }
};

// Startup-only strict RFC 8259 JSON parser kept minimal and dependency-free so
// duplicate object keys are rejected deterministically without external CMake packages.
JsonParseOutcome ParseStrictJson(std::string_view input);

const JsonValue* FindJsonField(const JsonObject& obj, const std::string& key) noexcept;

}  // namespace single_window::adapters::compatibility::dofus
