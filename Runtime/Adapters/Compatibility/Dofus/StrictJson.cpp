#include "Runtime/Adapters/Compatibility/Dofus/StrictJson.h"

#include <cctype>
#include <limits>
#include <utility>

namespace single_window::adapters::compatibility::dofus {

namespace {

constexpr std::size_t kMaxJsonNestingDepth = 32u;

// Raw string bytes and escaped code points must describe the same Unicode scalars.
bool IsValidUtf8(std::string_view input) noexcept {
    std::size_t offset = 0;
    while (offset < input.size()) {
        const auto first = static_cast<unsigned char>(input[offset++]);
        if (first < 0x80u) continue;
        if (first < 0xC2u || first > 0xF4u) return false;
        const unsigned trailing = first < 0xE0u ? 1u : first < 0xF0u ? 2u : 3u;
        if (input.size() - offset < trailing) return false;
        const auto second = static_cast<unsigned char>(input[offset]);
        if ((first == 0xE0u && second < 0xA0u) || (first == 0xEDu && second >= 0xA0u) ||
            (first == 0xF0u && second < 0x90u) || (first == 0xF4u && second >= 0x90u)) return false;
        for (unsigned i = 0; i < trailing; ++i) {
            if ((static_cast<unsigned char>(input[offset++]) & 0xC0u) != 0x80u) return false;
        }
    }
    return true;
}

class StrictJsonParser {
public:
    explicit StrictJsonParser(std::string_view input) noexcept : input_(input) {}

    JsonParseOutcome Parse() {
        JsonParseOutcome out{};
        SkipWhitespace();
        if (!ParseValue(out.root, 0u, out)) {
            return out;
        }
        SkipWhitespace();
        if (pos_ != input_.size()) {
            out.error = JsonErrorKind::SyntaxError;
            out.detail = "Unexpected trailing content after JSON root value.";
            return out;
        }
        return out;
    }

private:
    void SkipWhitespace() noexcept {
        while (pos_ < input_.size()) {
            const char c = input_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool ParseValue(JsonValue& out_val, std::size_t depth, JsonParseOutcome& err) {
        if (depth > kMaxJsonNestingDepth) {
            err.error = JsonErrorKind::SyntaxError;
            err.detail = "JSON nesting depth exceeded.";
            return false;
        }
        SkipWhitespace();
        if (pos_ >= input_.size()) {
            err.error = JsonErrorKind::SyntaxError;
            err.detail = "Unexpected end of JSON input.";
            return false;
        }

        const char c = input_[pos_];
        if (c == '{') {
            return ParseObject(out_val, depth + 1u, err);
        }
        if (c == '[') {
            return ParseArray(out_val, depth + 1u, err);
        }
        if (c == '"') {
            std::string str;
            if (!ParseString(str, err)) {
                return false;
            }
            out_val.value = std::move(str);
            return true;
        }
        if (c == 't') {
            if (input_.substr(pos_, 4u) == "true") {
                pos_ += 4u;
                out_val.value = true;
                return true;
            }
            err.error = JsonErrorKind::SyntaxError;
            err.detail = "Invalid token starting with 't'.";
            return false;
        }
        if (c == 'f') {
            if (input_.substr(pos_, 5u) == "false") {
                pos_ += 5u;
                out_val.value = false;
                return true;
            }
            err.error = JsonErrorKind::SyntaxError;
            err.detail = "Invalid token starting with 'f'.";
            return false;
        }
        if (c == 'n') {
            if (input_.substr(pos_, 4u) == "null") {
                pos_ += 4u;
                out_val.value = nullptr;
                return true;
            }
            err.error = JsonErrorKind::SyntaxError;
            err.detail = "Invalid token starting with 'n'.";
            return false;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return ParseInteger(out_val, err);
        }

        err.error = JsonErrorKind::SyntaxError;
        err.detail = "Unexpected token in JSON input.";
        return false;
    }

    bool ParseObject(JsonValue& out_val, std::size_t depth, JsonParseOutcome& err) {
        ++pos_;
        JsonObject obj;
        SkipWhitespace();
        if (pos_ < input_.size() && input_[pos_] == '}') {
            ++pos_;
            out_val.value = std::move(obj);
            return true;
        }

        while (true) {
            SkipWhitespace();
            if (pos_ >= input_.size() || input_[pos_] != '"') {
                err.error = JsonErrorKind::SyntaxError;
                err.detail = "Expected string key in JSON object.";
                return false;
            }
            std::string key;
            if (!ParseString(key, err)) {
                return false;
            }
            if (obj.find(key) != obj.end()) {
                err.error = JsonErrorKind::DuplicateKey;
                err.detail = "Duplicate JSON key detected.";
                return false;
            }
            SkipWhitespace();
            if (pos_ >= input_.size() || input_[pos_] != ':') {
                err.error = JsonErrorKind::SyntaxError;
                err.detail = "Expected ':' after JSON object key.";
                return false;
            }
            ++pos_;

            JsonValue child;
            if (!ParseValue(child, depth, err)) {
                return false;
            }
            obj.emplace(std::move(key), std::move(child));

            SkipWhitespace();
            if (pos_ >= input_.size()) {
                err.error = JsonErrorKind::SyntaxError;
                err.detail = "Unterminated JSON object.";
                return false;
            }
            if (input_[pos_] == '}') {
                ++pos_;
                out_val.value = std::move(obj);
                return true;
            }
            if (input_[pos_] != ',') {
                err.error = JsonErrorKind::SyntaxError;
                err.detail = "Expected ',' or '}' in JSON object.";
                return false;
            }
            ++pos_;
        }
    }

    bool ParseArray(JsonValue& out_val, std::size_t depth, JsonParseOutcome& err) {
        ++pos_;
        JsonArray arr;
        SkipWhitespace();
        if (pos_ < input_.size() && input_[pos_] == ']') {
            ++pos_;
            out_val.value = std::move(arr);
            return true;
        }

        while (true) {
            JsonValue elem;
            if (!ParseValue(elem, depth, err)) {
                return false;
            }
            arr.push_back(std::move(elem));
            SkipWhitespace();
            if (pos_ >= input_.size()) {
                err.error = JsonErrorKind::SyntaxError;
                err.detail = "Unterminated JSON array.";
                return false;
            }
            if (input_[pos_] == ']') {
                ++pos_;
                out_val.value = std::move(arr);
                return true;
            }
            if (input_[pos_] != ',') {
                err.error = JsonErrorKind::SyntaxError;
                err.detail = "Expected ',' or ']' in JSON array.";
                return false;
            }
            ++pos_;
        }
    }

    bool ParseString(std::string& out_str, JsonParseOutcome& err) {
        ++pos_;
        out_str.clear();
        while (pos_ < input_.size()) {
            const unsigned char ch = static_cast<unsigned char>(input_[pos_++]);
            if (ch == '"') {
                return true;
            }
            if (ch < 0x20u) {
                err.error = JsonErrorKind::SyntaxError;
                err.detail = "Unescaped control character in JSON string.";
                return false;
            }
            if (ch == '\\') {
                if (pos_ >= input_.size()) {
                    err.error = JsonErrorKind::SyntaxError;
                    err.detail = "Unterminated escape sequence in JSON string.";
                    return false;
                }
                const char esc = input_[pos_++];
                switch (esc) {
                    case '"': out_str.push_back('"'); break;
                    case '\\': out_str.push_back('\\'); break;
                    case '/': out_str.push_back('/'); break;
                    case 'b': out_str.push_back('\b'); break;
                    case 'f': out_str.push_back('\f'); break;
                    case 'n': out_str.push_back('\n'); break;
                    case 'r': out_str.push_back('\r'); break;
                    case 't': out_str.push_back('\t'); break;
                    case 'u': {
                        if (pos_ + 4u > input_.size()) {
                            err.error = JsonErrorKind::SyntaxError;
                            err.detail = "Truncated \\uXXXX escape in JSON string.";
                            return false;
                        }
                        std::uint32_t codepoint = 0u;
                        for (std::size_t i = 0; i < 4u; ++i) {
                            const char h = input_[pos_++];
                            codepoint <<= 4u;
                            if (h >= '0' && h <= '9') {
                                codepoint |= static_cast<std::uint32_t>(h - '0');
                            } else if (h >= 'a' && h <= 'f') {
                                codepoint |= static_cast<std::uint32_t>(10 + (h - 'a'));
                            } else if (h >= 'A' && h <= 'F') {
                                codepoint |= static_cast<std::uint32_t>(10 + (h - 'A'));
                            } else {
                                err.error = JsonErrorKind::SyntaxError;
                                err.detail = "Invalid hex digit in \\uXXXX escape.";
                                return false;
                            }
                        }
                        if (codepoint == 0u || (codepoint >= 0xD800u && codepoint <= 0xDFFFu)) {
                            err.error = JsonErrorKind::SyntaxError;
                            err.detail = "Null or surrogate \\uXXXX escape is not permitted in compatibility JSON.";
                            return false;
                        }
                        if (codepoint <= 0x7Fu) {
                            out_str.push_back(static_cast<char>(codepoint));
                        } else if (codepoint <= 0x7FFu) {
                            out_str.push_back(static_cast<char>(0xC0u | (codepoint >> 6u)));
                            out_str.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
                        } else {
                            out_str.push_back(static_cast<char>(0xE0u | (codepoint >> 12u)));
                            out_str.push_back(static_cast<char>(0x80u | ((codepoint >> 6u) & 0x3Fu)));
                            out_str.push_back(static_cast<char>(0x80u | (codepoint & 0x3Fu)));
                        }
                        break;
                    }
                    default:
                        err.error = JsonErrorKind::SyntaxError;
                        err.detail = "Unsupported escape character in JSON string.";
                        return false;
                }
            } else {
                out_str.push_back(static_cast<char>(ch));
            }
        }
        err.error = JsonErrorKind::SyntaxError;
        err.detail = "Unterminated JSON string.";
        return false;
    }

    bool ParseInteger(JsonValue& out_val, JsonParseOutcome& err) {
        const std::size_t start = pos_;
        bool negative = false;
        if (input_[pos_] == '-') {
            negative = true;
            ++pos_;
        }
        if (pos_ >= input_.size() || !std::isdigit(static_cast<unsigned char>(input_[pos_]))) {
            err.error = JsonErrorKind::SyntaxError;
            err.detail = "Invalid JSON number.";
            return false;
        }
        if (input_[pos_] == '0' && pos_ + 1u < input_.size() &&
            std::isdigit(static_cast<unsigned char>(input_[pos_ + 1u]))) {
            err.error = JsonErrorKind::SyntaxError;
            err.detail = "Leading zero is forbidden in JSON number.";
            return false;
        }
        std::uint64_t acc = 0u;
        while (pos_ < input_.size() && std::isdigit(static_cast<unsigned char>(input_[pos_]))) {
            const std::uint64_t digit = static_cast<std::uint64_t>(input_[pos_++] - '0');
            if (acc > (static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) - digit) / 10u) {
                err.error = JsonErrorKind::SyntaxError;
                err.detail = "JSON integer overflow.";
                return false;
            }
            acc = acc * 10u + digit;
        }
        if (pos_ < input_.size() && (input_[pos_] == '.' || input_[pos_] == 'e' || input_[pos_] == 'E')) {
            err.error = JsonErrorKind::SyntaxError;
            err.detail = "Floating-point numbers are not permitted in compatibility schemas.";
            return false;
        }
        if (pos_ == start) {
            err.error = JsonErrorKind::SyntaxError;
            err.detail = "Empty JSON number.";
            return false;
        }
        const std::int64_t signed_val = negative ? -static_cast<std::int64_t>(acc)
                                                 : static_cast<std::int64_t>(acc);
        out_val.value = signed_val;
        return true;
    }

    std::string_view input_{};
    std::size_t pos_ = 0u;
};

}  // namespace

JsonParseOutcome ParseStrictJson(std::string_view input) {
    if (!IsValidUtf8(input)) {
        return {JsonErrorKind::SyntaxError, "Invalid UTF-8 in JSON input.", {}};
    }
    StrictJsonParser parser(input);
    return parser.Parse();
}

const JsonValue* FindJsonField(const JsonObject& obj, const std::string& key) noexcept {
    const auto it = obj.find(key);
    return it == obj.end() ? nullptr : &it->second;
}

}  // namespace single_window::adapters::compatibility::dofus
