#include "base/json.hpp"

#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <stdexcept>

namespace rdm {

namespace {

void AppendUtf8Codepoint(std::uint32_t cp, std::string& out) {
    if (cp <= 0x7FU) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFU) {
        out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else if (cp <= 0xFFFFU) {
        out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    } else {
        out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
        out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
    }
}

class JsonParser {
public:
    JsonParser(std::string_view input, int max_depth) noexcept
        : input_(input), max_depth_(max_depth) {}

    [[nodiscard]] Result<JsonValue> ParseRoot() {
        SkipWhitespace();
        auto val = ParseValue(0);
        if (!val.has_value()) {
            return val;
        }
        SkipWhitespace();
        if (pos_ != input_.size()) {
            return MakeError(ErrorCode::ParseError, "Trailing characters after JSON root");
        }
        return val;
    }

private:
    void SkipWhitespace() noexcept {
        while (pos_ < input_.size()) {
            const char c = input_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    [[nodiscard]] bool Peek(char& out) const noexcept {
        if (pos_ >= input_.size()) {
            return false;
        }
        out = input_[pos_];
        return true;
    }

    [[nodiscard]] Result<JsonValue> ParseValue(int depth) {
        if (depth > max_depth_) {
            return MakeError(ErrorCode::ParseError, "JSON nesting exceeds maximum depth");
        }
        SkipWhitespace();
        char c = '\0';
        if (!Peek(c)) {
            return MakeError(ErrorCode::ParseError, "Unexpected end of JSON input");
        }
        switch (c) {
        case 'n':
            return ParseLiteral("null", JsonValue(nullptr));
        case 't':
            return ParseLiteral("true", JsonValue(true));
        case 'f':
            return ParseLiteral("false", JsonValue(false));
        case '"':
            return ParseString().transform([](std::string s) { return JsonValue(std::move(s)); });
        case '[':
            return ParseArray(depth + 1);
        case '{':
            return ParseObject(depth + 1);
        default:
            if (c == '-' || (c >= '0' && c <= '9')) {
                return ParseNumber();
            }
            return MakeError(ErrorCode::ParseError, "Unexpected token in JSON value");
        }
    }

    [[nodiscard]] Result<JsonValue> ParseLiteral(std::string_view lit, JsonValue value) {
        if (input_.substr(pos_, lit.size()) != lit) {
            return MakeError(ErrorCode::ParseError, "Invalid JSON literal");
        }
        pos_ += lit.size();
        return value;
    }

    [[nodiscard]] Result<std::uint16_t> ParseHex4() {
        if (pos_ + 4 > input_.size()) {
            return MakeError(ErrorCode::ParseError, "Truncated \\uXXXX escape");
        }
        std::uint16_t value = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = input_[pos_++];
            std::uint16_t digit = 0;
            if (c >= '0' && c <= '9') {
                digit = static_cast<std::uint16_t>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                digit = static_cast<std::uint16_t>(10 + (c - 'a'));
            } else if (c >= 'A' && c <= 'F') {
                digit = static_cast<std::uint16_t>(10 + (c - 'A'));
            } else {
                return MakeError(ErrorCode::ParseError, "Invalid hex digit in \\uXXXX escape");
            }
            value = static_cast<std::uint16_t>((value << 4U) | digit);
        }
        return value;
    }

    [[nodiscard]] Result<std::string> ParseString() {
        if (pos_ >= input_.size() || input_[pos_] != '"') {
            return MakeError(ErrorCode::ParseError, "Expected '\"'");
        }
        ++pos_;
        std::string out;
        while (pos_ < input_.size()) {
            const char c = input_[pos_++];
            if (c == '"') {
                return out;
            }
            if (static_cast<unsigned char>(c) < 0x20U) {
                return MakeError(ErrorCode::ParseError, "Unescaped control character in JSON string");
            }
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (pos_ >= input_.size()) {
                return MakeError(ErrorCode::ParseError, "Truncated escape sequence");
            }
            const char esc = input_[pos_++];
            switch (esc) {
            case '"':
            case '\\':
            case '/':
                out.push_back(esc);
                break;
            case 'b':
                out.push_back('\b');
                break;
            case 'f':
                out.push_back('\f');
                break;
            case 'n':
                out.push_back('\n');
                break;
            case 'r':
                out.push_back('\r');
                break;
            case 't':
                out.push_back('\t');
                break;
            case 'u': {
                auto u1 = ParseHex4();
                if (!u1.has_value()) {
                    return std::unexpected(u1.error());
                }
                std::uint32_t cp = *u1;
                if (cp >= 0xD800U && cp <= 0xDBFFU) {
                    if (pos_ + 2 > input_.size() || input_[pos_] != '\\' ||
                        input_[pos_ + 1] != 'u') {
                        return MakeError(ErrorCode::ParseError, "Missing low surrogate");
                    }
                    pos_ += 2;
                    auto u2 = ParseHex4();
                    if (!u2.has_value()) {
                        return std::unexpected(u2.error());
                    }
                    if (*u2 < 0xDC00U || *u2 > 0xDFFFU) {
                        return MakeError(ErrorCode::ParseError, "Invalid low surrogate");
                    }
                    cp = 0x10000U + (((cp - 0xD800U) << 10U) | (*u2 - 0xDC00U));
                } else if (cp >= 0xDC00U && cp <= 0xDFFFU) {
                    return MakeError(ErrorCode::ParseError, "Unpaired low surrogate");
                }
                AppendUtf8Codepoint(cp, out);
                break;
            }
            default:
                return MakeError(ErrorCode::ParseError, "Unsupported JSON escape sequence");
            }
        }
        return MakeError(ErrorCode::ParseError, "Unterminated JSON string");
    }

    [[nodiscard]] Result<JsonValue> ParseNumber() {
        const std::size_t start = pos_;
        if (input_[pos_] == '-') {
            ++pos_;
        }
        if (pos_ >= input_.size()) {
            return MakeError(ErrorCode::ParseError, "Incomplete JSON number");
        }
        if (input_[pos_] == '0') {
            ++pos_;
            if (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') {
                return MakeError(ErrorCode::ParseError, "Leading zeros not allowed in JSON");
            }
        } else if (input_[pos_] >= '1' && input_[pos_] <= '9') {
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') {
                ++pos_;
            }
        } else {
            return MakeError(ErrorCode::ParseError, "Invalid JSON number");
        }

        bool is_float = false;
        if (pos_ < input_.size() && input_[pos_] == '.') {
            is_float = true;
            ++pos_;
            if (pos_ >= input_.size() || input_[pos_] < '0' || input_[pos_] > '9') {
                return MakeError(ErrorCode::ParseError, "Expected digit after decimal point");
            }
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') {
                ++pos_;
            }
        }
        if (pos_ < input_.size() && (input_[pos_] == 'e' || input_[pos_] == 'E')) {
            is_float = true;
            ++pos_;
            if (pos_ < input_.size() && (input_[pos_] == '+' || input_[pos_] == '-')) {
                ++pos_;
            }
            if (pos_ >= input_.size() || input_[pos_] < '0' || input_[pos_] > '9') {
                return MakeError(ErrorCode::ParseError, "Expected digit in exponent");
            }
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') {
                ++pos_;
            }
        }

        const std::string_view slice = input_.substr(start, pos_ - start);
        if (!is_float) {
            std::int64_t iv = 0;
            const auto [ptr, ec] = std::from_chars(slice.data(), slice.data() + slice.size(), iv);
            if (ec == std::errc{} && ptr == slice.data() + slice.size()) {
                return JsonValue(iv);
            }
        }
        double dv = 0.0;
        const auto [ptr, ec] = std::from_chars(slice.data(), slice.data() + slice.size(), dv);
        if (ec != std::errc{} || ptr != slice.data() + slice.size() || !std::isfinite(dv)) {
            return MakeError(ErrorCode::ParseError, "JSON number out of range");
        }
        return JsonValue(dv);
    }

    [[nodiscard]] Result<JsonValue> ParseArray(int depth) {
        ++pos_;
        JsonArray arr;
        SkipWhitespace();
        char c = '\0';
        if (!Peek(c)) {
            return MakeError(ErrorCode::ParseError, "Unterminated JSON array");
        }
        if (c == ']') {
            ++pos_;
            return JsonValue(std::move(arr));
        }
        while (true) {
            auto item = ParseValue(depth);
            if (!item.has_value()) {
                return item;
            }
            arr.push_back(std::move(*item));
            SkipWhitespace();
            if (!Peek(c)) {
                return MakeError(ErrorCode::ParseError, "Unterminated JSON array");
            }
            if (c == ']') {
                ++pos_;
                return JsonValue(std::move(arr));
            }
            if (c != ',') {
                return MakeError(ErrorCode::ParseError, "Expected ',' or ']' in JSON array");
            }
            ++pos_;
        }
    }

    [[nodiscard]] Result<JsonValue> ParseObject(int depth) {
        ++pos_;
        JsonObject obj;
        SkipWhitespace();
        char c = '\0';
        if (!Peek(c)) {
            return MakeError(ErrorCode::ParseError, "Unterminated JSON object");
        }
        if (c == '}') {
            ++pos_;
            return JsonValue(std::move(obj));
        }
        while (true) {
            SkipWhitespace();
            auto key = ParseString();
            if (!key.has_value()) {
                return std::unexpected(key.error());
            }
            SkipWhitespace();
            if (!Peek(c) || c != ':') {
                return MakeError(ErrorCode::ParseError, "Expected ':' after JSON object key");
            }
            ++pos_;
            auto val = ParseValue(depth);
            if (!val.has_value()) {
                return val;
            }
            obj.insert_or_assign(std::move(*key), std::move(*val));
            SkipWhitespace();
            if (!Peek(c)) {
                return MakeError(ErrorCode::ParseError, "Unterminated JSON object");
            }
            if (c == '}') {
                ++pos_;
                return JsonValue(std::move(obj));
            }
            if (c != ',') {
                return MakeError(ErrorCode::ParseError, "Expected ',' or '}' in JSON object");
            }
            ++pos_;
        }
    }

    std::string_view input_;
    std::size_t pos_{0};
    int max_depth_{JsonValue::kDefaultMaxDepth};
};

void EscapeString(std::string_view s, std::string& out) {
    out.push_back('"');
    for (const unsigned char uc : s) {
        switch (uc) {
        case '"':
            out.append("\\\"");
            break;
        case '\\':
            out.append("\\\\");
            break;
        case '\b':
            out.append("\\b");
            break;
        case '\f':
            out.append("\\f");
            break;
        case '\n':
            out.append("\\n");
            break;
        case '\r':
            out.append("\\r");
            break;
        case '\t':
            out.append("\\t");
            break;
        default:
            if (uc < 0x20U) {
                out.append(std::format("\\u{:04x}", uc));
            } else {
                out.push_back(static_cast<char>(uc));
            }
            break;
        }
    }
    out.push_back('"');
}

void DumpImpl(const JsonValue& v, int indent, int level, std::string& out) {
    if (v.IsNull()) {
        out.append("null");
        return;
    }
    if (v.IsBool()) {
        out.append(v.AsBool() ? "true" : "false");
        return;
    }
    if (v.IsInt()) {
        out.append(std::to_string(v.AsInt()));
        return;
    }
    if (v.IsDouble()) {
        const double d = v.AsDouble();
        if (!std::isfinite(d)) {
            out.append("null");
        } else {
            out.append(std::format("{}", d));
        }
        return;
    }
    if (v.IsString()) {
        EscapeString(v.AsString(), out);
        return;
    }
    if (v.IsArray()) {
        const auto& arr = v.AsArray();
        if (arr.empty()) {
            out.append("[]");
            return;
        }
        out.push_back('[');
        for (std::size_t i = 0; i < arr.size(); ++i) {
            if (i > 0) {
                out.push_back(',');
            }
            if (indent >= 0) {
                out.push_back('\n');
                out.append(static_cast<std::size_t>((level + 1) * indent), ' ');
            }
            DumpImpl(arr[i], indent, level + 1, out);
        }
        if (indent >= 0) {
            out.push_back('\n');
            out.append(static_cast<std::size_t>(level * indent), ' ');
        }
        out.push_back(']');
        return;
    }
    const auto& obj = v.AsObject();
    if (obj.empty()) {
        out.append("{}");
        return;
    }
    out.push_back('{');
    bool first = true;
    for (const auto& [k, val] : obj) {
        if (!first) {
            out.push_back(',');
        }
        first = false;
        if (indent >= 0) {
            out.push_back('\n');
            out.append(static_cast<std::size_t>((level + 1) * indent), ' ');
        }
        EscapeString(k, out);
        out.push_back(':');
        if (indent >= 0) {
            out.push_back(' ');
        }
        DumpImpl(val, indent, level + 1, out);
    }
    if (indent >= 0) {
        out.push_back('\n');
        out.append(static_cast<std::size_t>(level * indent), ' ');
    }
    out.push_back('}');
}

} // namespace

bool JsonValue::AsBool(bool fallback) const noexcept {
    if (const auto* p = std::get_if<bool>(&data_)) {
        return *p;
    }
    return fallback;
}

std::int64_t JsonValue::AsInt(std::int64_t fallback) const noexcept {
    if (const auto* p = std::get_if<std::int64_t>(&data_)) {
        return *p;
    }
    if (const auto* p = std::get_if<double>(&data_)) {
        return static_cast<std::int64_t>(*p);
    }
    return fallback;
}

double JsonValue::AsDouble(double fallback) const noexcept {
    if (const auto* p = std::get_if<double>(&data_)) {
        return *p;
    }
    if (const auto* p = std::get_if<std::int64_t>(&data_)) {
        return static_cast<double>(*p);
    }
    return fallback;
}

const std::string& JsonValue::AsString() const {
    if (const auto* p = std::get_if<std::string>(&data_)) {
        return *p;
    }
    throw std::runtime_error("JsonValue is not a string");
}

const JsonArray& JsonValue::AsArray() const {
    if (const auto* p = std::get_if<JsonArray>(&data_)) {
        return *p;
    }
    throw std::runtime_error("JsonValue is not an array");
}

const JsonObject& JsonValue::AsObject() const {
    if (const auto* p = std::get_if<JsonObject>(&data_)) {
        return *p;
    }
    throw std::runtime_error("JsonValue is not an object");
}

JsonArray& JsonValue::AsArray() {
    if (auto* p = std::get_if<JsonArray>(&data_)) {
        return *p;
    }
    throw std::runtime_error("JsonValue is not an array");
}

JsonObject& JsonValue::AsObject() {
    if (auto* p = std::get_if<JsonObject>(&data_)) {
        return *p;
    }
    throw std::runtime_error("JsonValue is not an object");
}

const JsonValue* JsonValue::Find(std::string_view key) const noexcept {
    const auto* obj = std::get_if<JsonObject>(&data_);
    if (obj == nullptr) {
        return nullptr;
    }
    const auto it = obj->find(key);
    return it == obj->end() ? nullptr : &it->second;
}

std::string JsonValue::Dump(int indent) const {
    std::string out;
    DumpImpl(*this, indent, 0, out);
    return out;
}

Result<JsonValue> JsonValue::Parse(std::string_view input, int max_depth) {
    JsonParser parser(input, max_depth);
    return parser.ParseRoot();
}

} // namespace rdm
