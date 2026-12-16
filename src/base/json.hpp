#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "base/result.hpp"

namespace rdm {

class JsonValue;
using JsonArray = std::vector<JsonValue>;
using JsonObject = std::map<std::string, JsonValue, std::less<>>;

class JsonValue {
public:
    using Storage = std::variant<std::nullptr_t, bool, std::int64_t, double, std::string,
                                 JsonArray, JsonObject>;

    static constexpr int kDefaultMaxDepth = 64;

    JsonValue() noexcept : data_(nullptr) {}
    JsonValue(std::nullptr_t) noexcept : data_(nullptr) {}
    JsonValue(bool v) noexcept : data_(v) {}
    JsonValue(int v) noexcept : data_(static_cast<std::int64_t>(v)) {}
    JsonValue(std::int64_t v) noexcept : data_(v) {}
    JsonValue(double v) noexcept : data_(v) {}
    JsonValue(const char* v) : data_(std::string(v)) {}
    JsonValue(std::string_view v) : data_(std::string(v)) {}
    JsonValue(std::string v) noexcept : data_(std::move(v)) {}
    JsonValue(JsonArray v) noexcept : data_(std::move(v)) {}
    JsonValue(JsonObject v) noexcept : data_(std::move(v)) {}

    [[nodiscard]] bool IsNull() const noexcept { return std::holds_alternative<std::nullptr_t>(data_); }
    [[nodiscard]] bool IsBool() const noexcept { return std::holds_alternative<bool>(data_); }
    [[nodiscard]] bool IsInt() const noexcept { return std::holds_alternative<std::int64_t>(data_); }
    [[nodiscard]] bool IsDouble() const noexcept { return std::holds_alternative<double>(data_); }
    [[nodiscard]] bool IsNumber() const noexcept { return IsInt() || IsDouble(); }
    [[nodiscard]] bool IsString() const noexcept { return std::holds_alternative<std::string>(data_); }
    [[nodiscard]] bool IsArray() const noexcept { return std::holds_alternative<JsonArray>(data_); }
    [[nodiscard]] bool IsObject() const noexcept { return std::holds_alternative<JsonObject>(data_); }

    [[nodiscard]] bool AsBool(bool fallback = false) const noexcept;
    [[nodiscard]] std::int64_t AsInt(std::int64_t fallback = 0) const noexcept;
    [[nodiscard]] double AsDouble(double fallback = 0.0) const noexcept;
    [[nodiscard]] const std::string& AsString() const;
    [[nodiscard]] const JsonArray& AsArray() const;
    [[nodiscard]] const JsonObject& AsObject() const;
    [[nodiscard]] JsonArray& AsArray();
    [[nodiscard]] JsonObject& AsObject();

    [[nodiscard]] const JsonValue* Find(std::string_view key) const noexcept;

    [[nodiscard]] std::string Dump(int indent = -1) const;

    [[nodiscard]] static Result<JsonValue> Parse(std::string_view input,
                                                 int max_depth = kDefaultMaxDepth);

private:
    Storage data_;
};

} // namespace rdm
