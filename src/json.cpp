// SPDX-License-Identifier: Apache-2.0
#include "folio/json.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <sstream>

namespace folio {

namespace {

void append_utf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

class JsonParser {
public:
    JsonParser(std::string_view src, int max_depth) : src_(src), max_depth_(max_depth) {}

    Result<JsonValue> parse() {
        skip_ws();
        auto val = parse_value(0);
        if (!val) return val;
        skip_ws();
        if (pos_ != src_.size()) {
            return Result<JsonValue>::failure("JSON_TRAILING", "Unexpected trailing characters after JSON value");
        }
        return val;
    }

private:
    void skip_ws() {
        while (pos_ < src_.size()) {
            char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    Result<JsonValue> parse_value(int depth) {
        if (depth > max_depth_) {
            return Result<JsonValue>::failure("JSON_DEPTH", "JSON nesting depth exceeds limit");
        }
        skip_ws();
        if (pos_ >= src_.size()) {
            return Result<JsonValue>::failure("JSON_EOF", "Unexpected end of JSON input");
        }
        char c = src_[pos_];
        if (c == '{') return parse_object(depth + 1);
        if (c == '[') return parse_array(depth + 1);
        if (c == '"') {
            auto s = parse_string();
            if (!s) return Result<JsonValue>::failure(s.error().code, s.error().message);
            return Result<JsonValue>::success(JsonValue(std::move(s.value())));
        }
        if (c == 't') return parse_literal("true", JsonValue(true));
        if (c == 'f') return parse_literal("false", JsonValue(false));
        if (c == 'n') return parse_literal("null", JsonValue(nullptr));
        if (c == '-' || (c >= '0' && c <= '9')) return parse_number();
        return Result<JsonValue>::failure("JSON_SYNTAX", "Unexpected character in JSON");
    }

    Result<JsonValue> parse_literal(std::string_view lit, JsonValue val) {
        if (src_.substr(pos_, lit.size()) != lit) {
            return Result<JsonValue>::failure("JSON_SYNTAX", "Invalid JSON literal");
        }
        pos_ += lit.size();
        return Result<JsonValue>::success(std::move(val));
    }

    Result<uint32_t> parse_hex4() {
        if (pos_ + 4 > src_.size()) {
            return Result<uint32_t>::failure("JSON_UNICODE", "Truncated \\uXXXX escape");
        }
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = src_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= uint32_t(c - '0');
            else if (c >= 'a' && c <= 'f') v |= uint32_t(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') v |= uint32_t(10 + c - 'A');
            else return Result<uint32_t>::failure("JSON_UNICODE", "Invalid hex digit in \\uXXXX");
        }
        return Result<uint32_t>::success(v);
    }

    Result<std::string> parse_string() {
        if (pos_ >= src_.size() || src_[pos_] != '"') {
            return Result<std::string>::failure("JSON_STRING", "Expected '\"'");
        }
        ++pos_;
        std::string out;
        while (pos_ < src_.size()) {
            unsigned char c = static_cast<unsigned char>(src_[pos_++]);
            if (c == '"') return Result<std::string>::success(std::move(out));
            if (c < 0x20) {
                return Result<std::string>::failure("JSON_STRING", "Unescaped control character in string");
            }
            if (c == '\\') {
                if (pos_ >= src_.size()) {
                    return Result<std::string>::failure("JSON_STRING", "Truncated escape sequence");
                }
                char e = src_[pos_++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        auto h1 = parse_hex4();
                        if (!h1) return Result<std::string>::failure(h1.error().code, h1.error().message);
                        uint32_t cp = h1.value();
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            if (pos_ + 2 > src_.size() || src_[pos_] != '\\' || src_[pos_ + 1] != 'u') {
                                return Result<std::string>::failure("JSON_UNICODE", "Missing low surrogate");
                            }
                            pos_ += 2;
                            auto h2 = parse_hex4();
                            if (!h2) return Result<std::string>::failure(h2.error().code, h2.error().message);
                            if (h2.value() < 0xDC00 || h2.value() > 0xDFFF) {
                                return Result<std::string>::failure("JSON_UNICODE", "Invalid low surrogate");
                            }
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (h2.value() - 0xDC00));
                        }
                        append_utf8(out, cp);
                        break;
                    }
                    default:
                        return Result<std::string>::failure("JSON_STRING", "Invalid escape sequence");
                }
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
        return Result<std::string>::failure("JSON_STRING", "Unterminated JSON string");
    }

    Result<JsonValue> parse_number() {
        size_t start = pos_;
        if (src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size()) {
            return Result<JsonValue>::failure("JSON_NUMBER", "Invalid JSON number");
        }
        if (src_[pos_] == '0') {
            ++pos_;
        } else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        } else {
            return Result<JsonValue>::failure("JSON_NUMBER", "Invalid JSON number");
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') {
                return Result<JsonValue>::failure("JSON_NUMBER", "Invalid fractional number");
            }
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') {
                return Result<JsonValue>::failure("JSON_NUMBER", "Invalid exponent");
            }
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        std::string token(src_.substr(start, pos_ - start));
        char* endptr = nullptr;
        double d = std::strtod(token.c_str(), &endptr);
        if (!std::isfinite(d) || endptr != token.c_str() + token.size()) {
            return Result<JsonValue>::failure("JSON_NUMBER", "Non-finite or malformed number");
        }
        return Result<JsonValue>::success(JsonValue(d));
    }

    Result<JsonValue> parse_array(int depth) {
        ++pos_;  // '['
        JsonValue::Array arr;
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            return Result<JsonValue>::success(JsonValue(std::move(arr)));
        }
        while (true) {
            auto elem = parse_value(depth);
            if (!elem) return elem;
            arr.push_back(std::move(elem.value()));
            skip_ws();
            if (pos_ >= src_.size()) {
                return Result<JsonValue>::failure("JSON_ARRAY", "Unterminated array");
            }
            if (src_[pos_] == ']') {
                ++pos_;
                return Result<JsonValue>::success(JsonValue(std::move(arr)));
            }
            if (src_[pos_] != ',') {
                return Result<JsonValue>::failure("JSON_ARRAY", "Expected ',' or ']'");
            }
            ++pos_;
        }
    }

    Result<JsonValue> parse_object(int depth) {
        ++pos_;  // '{'
        JsonValue::Object obj;
        skip_ws();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return Result<JsonValue>::success(JsonValue(std::move(obj)));
        }
        while (true) {
            skip_ws();
            auto key = parse_string();
            if (!key) return Result<JsonValue>::failure(key.error().code, key.error().message);
            if (obj.find(key.value()) != obj.end()) {
                return Result<JsonValue>::failure("JSON_DUP_KEY", "Duplicate key in JSON object: " + key.value());
            }
            skip_ws();
            if (pos_ >= src_.size() || src_[pos_] != ':') {
                return Result<JsonValue>::failure("JSON_OBJECT", "Expected ':' after object key");
            }
            ++pos_;
            auto val = parse_value(depth);
            if (!val) return val;
            obj.emplace(std::move(key.value()), std::move(val.value()));
            skip_ws();
            if (pos_ >= src_.size()) {
                return Result<JsonValue>::failure("JSON_OBJECT", "Unterminated object");
            }
            if (src_[pos_] == '}') {
                ++pos_;
                return Result<JsonValue>::success(JsonValue(std::move(obj)));
            }
            if (src_[pos_] != ',') {
                return Result<JsonValue>::failure("JSON_OBJECT", "Expected ',' or '}'");
            }
            ++pos_;
        }
    }

    std::string_view src_;
    size_t pos_ = 0;
    int max_depth_;
};

std::string format_number(double d) {
    if (d == 0.0) return "0";  // normalize -0.0 -> 0 (RFC 8785)
    double intpart = 0.0;
    if (std::modf(d, &intpart) == 0.0 && std::fabs(d) < 9007199254740992.0) {
        return std::to_string(static_cast<int64_t>(intpart));
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.15g", d);
    return std::string(buf);
}

void dump_impl(const JsonValue& v, std::string& out, int indent, int level) {
    if (v.is_null()) {
        out += "null";
    } else if (v.is_bool()) {
        out += v.as_bool() ? "true" : "false";
    } else if (v.is_number()) {
        out += format_number(v.as_number());
    } else if (v.is_string()) {
        out += json_escape_string(v.as_string());
    } else if (v.is_array()) {
        const auto& arr = v.as_array();
        out.push_back('[');
        for (size_t i = 0; i < arr.size(); ++i) {
            if (i > 0) out.push_back(',');
            if (indent > 0) {
                out.push_back('\n');
                out.append(size_t((level + 1) * indent), ' ');
            }
            dump_impl(arr[i], out, indent, level + 1);
        }
        if (indent > 0 && !arr.empty()) {
            out.push_back('\n');
            out.append(size_t(level * indent), ' ');
        }
        out.push_back(']');
    } else if (v.is_object()) {
        const auto& obj = v.as_object();
        out.push_back('{');
        bool first = true;
        for (const auto& [k, val] : obj) {
            if (!first) out.push_back(',');
            first = false;
            if (indent > 0) {
                out.push_back('\n');
                out.append(size_t((level + 1) * indent), ' ');
            }
            out += json_escape_string(k);
            out.push_back(':');
            if (indent > 0) out.push_back(' ');
            dump_impl(val, out, indent, level + 1);
        }
        if (indent > 0 && !obj.empty()) {
            out.push_back('\n');
            out.append(size_t(level * indent), ' ');
        }
        out.push_back('}');
    }
}

}  // namespace

std::string json_escape_string(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
    return out;
}

Result<JsonValue> JsonValue::parse(std::string_view input, int max_depth) {
    JsonParser p(input, max_depth);
    return p.parse();
}

std::string JsonValue::dump_canonical() const {
    std::string out;
    dump_impl(*this, out, 0, 0);
    return out;
}

std::string JsonValue::dump_pretty(int indent) const {
    std::string out;
    dump_impl(*this, out, indent, 0);
    return out;
}

}  // namespace folio
