// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "folio/types.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace folio {

class JsonValue {
public:
    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue>;  // std::map keeps UTF-8 lexicographical key order (RFC 8785 JCS)

    JsonValue() : data_(nullptr) {}
    JsonValue(std::nullptr_t) : data_(nullptr) {}
    JsonValue(bool b) : data_(b) {}
    JsonValue(int i) : data_(static_cast<double>(i)) {}
    JsonValue(int64_t i) : data_(static_cast<double>(i)) {}
    JsonValue(double d) : data_(d) {}
    JsonValue(const char* s) : data_(std::string(s)) {}
    JsonValue(std::string s) : data_(std::move(s)) {}
    JsonValue(Array a) : data_(std::move(a)) {}
    JsonValue(Object o) : data_(std::move(o)) {}

    bool is_null() const { return std::holds_alternative<std::nullptr_t>(data_); }
    bool is_bool() const { return std::holds_alternative<bool>(data_); }
    bool is_number() const { return std::holds_alternative<double>(data_); }
    bool is_string() const { return std::holds_alternative<std::string>(data_); }
    bool is_array() const { return std::holds_alternative<Array>(data_); }
    bool is_object() const { return std::holds_alternative<Object>(data_); }

    bool as_bool() const { return std::get<bool>(data_); }
    double as_number() const { return std::get<double>(data_); }
    int as_int() const { return static_cast<int>(std::get<double>(data_)); }
    const std::string& as_string() const { return std::get<std::string>(data_); }
    const Array& as_array() const { return std::get<Array>(data_); }
    Array& as_array() { return std::get<Array>(data_); }
    const Object& as_object() const { return std::get<Object>(data_); }
    Object& as_object() { return std::get<Object>(data_); }

    const JsonValue* get(const std::string& key) const {
        if (!is_object()) return nullptr;
        const auto& obj = as_object();
        auto it = obj.find(key);
        return it == obj.end() ? nullptr : &it->second;
    }

    // Strict RFC 8259 parser enforcing max nesting depth (default 64) and no duplicate keys.
    static Result<JsonValue> parse(std::string_view input, int max_depth = kMaxJsonDepth);

    // Canonical RFC 8785 (JCS) deterministic UTF-8 JSON serializer.
    std::string dump_canonical() const;

    // Human-readable pretty JSON serializer.
    std::string dump_pretty(int indent = 2) const;

private:
    std::variant<std::nullptr_t, bool, double, std::string, Array, Object> data_;
};

std::string json_escape_string(std::string_view s);

}  // namespace folio
