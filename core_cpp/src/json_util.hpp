#pragma once
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace gdpm {

struct JsonValue {
    using Object = std::map<std::string, JsonValue>;
    using Array = std::vector<JsonValue>;
    using Variant = std::variant<std::nullptr_t, bool, int64_t, double, std::string, Array, Object>;

    Variant data = nullptr;

    JsonValue() : data(nullptr) {}
    JsonValue(std::nullptr_t) : data(nullptr) {}
    JsonValue(bool b) : data(b) {}
    JsonValue(int v) : data(static_cast<int64_t>(v)) {}
    JsonValue(int64_t v) : data(v) {}
    JsonValue(uint64_t v)
        : data(v <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max())
                   ? Variant(static_cast<int64_t>(v))
                   : Variant(static_cast<double>(v))) {}
    JsonValue(double d) : data(d) {}
    JsonValue(const char* s) : data(std::string(s)) {}
    JsonValue(std::string s) : data(std::move(s)) {}
    JsonValue(Array a) : data(std::move(a)) {}
    JsonValue(Object o) : data(std::move(o)) {}

    bool is_null() const { return std::holds_alternative<std::nullptr_t>(data); }
    bool is_bool() const { return std::holds_alternative<bool>(data); }
    bool is_int() const { return std::holds_alternative<int64_t>(data); }
    bool is_double() const { return std::holds_alternative<double>(data); }
    bool is_number() const { return is_int() || is_double(); }
    bool is_exact_integer() const {
        if (is_int()) return true;
        if (!is_double()) return false;
        double d = std::get<double>(data);
        return std::isfinite(d) && std::trunc(d) == d &&
               d >= -9007199254740992.0 && d <= 9007199254740992.0;
    }
    bool is_string() const { return std::holds_alternative<std::string>(data); }
    bool is_array() const { return std::holds_alternative<Array>(data); }
    bool is_object() const { return std::holds_alternative<Object>(data); }

    bool as_bool(bool def = false) const { return is_bool() ? std::get<bool>(data) : def; }
    int64_t as_int(int64_t def = 0) const {
        if (is_int()) return std::get<int64_t>(data);
        if (is_double()) {
            double d = std::get<double>(data);
            if (!std::isfinite(d) || d < -9223372036854775808.0 || d >= 9223372036854775808.0) {
                return def;
            }
            return static_cast<int64_t>(d);
        }
        return def;
    }
    double as_double(double def = 0.0) const {
        if (is_double()) return std::get<double>(data);
        if (is_int()) return static_cast<double>(std::get<int64_t>(data));
        return def;
    }
    const std::string& as_string() const {
        static const std::string empty;
        return is_string() ? std::get<std::string>(data) : empty;
    }
    const Array& as_array() const {
        static const Array empty;
        return is_array() ? std::get<Array>(data) : empty;
    }
    Array& as_array_mut() { return std::get<Array>(data); }
    const Object& as_object() const {
        static const Object empty;
        return is_object() ? std::get<Object>(data) : empty;
    }
    Object& as_object_mut() { return std::get<Object>(data); }

    bool contains(const std::string& k) const {
        return is_object() && std::get<Object>(data).count(k) > 0;
    }
    const JsonValue& at_or_null(const std::string& k) const {
        static const JsonValue null_val;
        if (!is_object()) return null_val;
        const auto& obj = std::get<Object>(data);
        auto it = obj.find(k);
        return it != obj.end() ? it->second : null_val;
    }
    std::string get_string(const std::string& k, const std::string& def = "") const {
        const auto& v = at_or_null(k);
        return v.is_string() ? v.as_string() : def;
    }
    bool get_bool(const std::string& k, bool def = false) const {
        const auto& v = at_or_null(k);
        return v.is_bool() ? v.as_bool() : def;
    }
    int64_t get_int(const std::string& k, int64_t def = 0) const {
        const auto& v = at_or_null(k);
        return v.is_number() ? v.as_int(def) : def;
    }

    static JsonValue object() { return JsonValue(Object{}); }
    static JsonValue array() { return JsonValue(Array{}); }
};

class JsonParser {
    const std::string& s_;
    size_t pos_ = 0;

    static unsigned int parse_hex4(const std::string& str, size_t offset) {
        if (offset + 4 > str.size()) throw std::runtime_error("Invalid \\u escape");
        unsigned int value = 0;
        for (size_t i = 0; i < 4; ++i) {
            unsigned char ch = static_cast<unsigned char>(str[offset + i]);
            value <<= 4;
            if (ch >= '0' && ch <= '9') value |= static_cast<unsigned int>(ch - '0');
            else if (ch >= 'a' && ch <= 'f') value |= static_cast<unsigned int>(ch - 'a' + 10);
            else if (ch >= 'A' && ch <= 'F') value |= static_cast<unsigned int>(ch - 'A' + 10);
            else throw std::runtime_error("Invalid hex digit in \\u escape");
        }
        return value;
    }

    void skip_ws() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n'))
            ++pos_;
    }
    char peek() {
        skip_ws();
        return pos_ < s_.size() ? s_[pos_] : '\0';
    }
    std::string parse_string() {
        if (pos_ >= s_.size() || s_[pos_] != '"') throw std::runtime_error("Expected '\"'");
        ++pos_;
        std::string out;
        while (pos_ < s_.size()) {
            unsigned char uc = static_cast<unsigned char>(s_[pos_++]);
            if (uc == '"') return out;
            if (uc < 0x20) throw std::runtime_error("Unescaped control character in JSON string");
            if (uc == '\\') {
                if (pos_ >= s_.size()) throw std::runtime_error("Unterminated escape");
                char e = s_[pos_++];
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
                        unsigned int cp = parse_hex4(s_, pos_);
                        pos_ += 4;
                        if (cp >= 0xDC00 && cp <= 0xDFFF) {
                            throw std::runtime_error("Unpaired low UTF-16 surrogate in JSON string");
                        }
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            if (pos_ + 2 > s_.size() || s_[pos_] != '\\' || s_[pos_ + 1] != 'u') {
                                throw std::runtime_error("Unpaired high UTF-16 surrogate in JSON string");
                            }
                            unsigned int low = parse_hex4(s_, pos_ + 2);
                            if (low < 0xDC00 || low > 0xDFFF) {
                                throw std::runtime_error("Invalid low UTF-16 surrogate in JSON string");
                            }
                            pos_ += 6;
                            cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                        }
                        if (cp < 0x80) out.push_back(static_cast<char>(cp));
                        else if (cp < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        } else if (cp < 0x10000) {
                            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
                            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default: throw std::runtime_error("Unknown escape");
                }
            } else {
                if (uc < 0x80) {
                    out.push_back(static_cast<char>(uc));
                } else if (uc >= 0xC2 && uc <= 0xDF) {
                    if (pos_ >= s_.size()) throw std::runtime_error("Invalid UTF-8 sequence in JSON string");
                    unsigned char c1 = static_cast<unsigned char>(s_[pos_++]);
                    if ((c1 & 0xC0) != 0x80) throw std::runtime_error("Invalid UTF-8 sequence in JSON string");
                    out.push_back(static_cast<char>(uc));
                    out.push_back(static_cast<char>(c1));
                } else if (uc >= 0xE0 && uc <= 0xEF) {
                    if (pos_ + 2 > s_.size()) throw std::runtime_error("Invalid UTF-8 sequence in JSON string");
                    unsigned char c1 = static_cast<unsigned char>(s_[pos_++]);
                    unsigned char c2 = static_cast<unsigned char>(s_[pos_++]);
                    if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) {
                        throw std::runtime_error("Invalid UTF-8 sequence in JSON string");
                    }
                    if (uc == 0xE0 && c1 < 0xA0) throw std::runtime_error("Overlong UTF-8 sequence in JSON string");
                    if (uc == 0xED && c1 >= 0xA0) throw std::runtime_error("UTF-8 surrogate code point forbidden in JSON string");
                    out.push_back(static_cast<char>(uc));
                    out.push_back(static_cast<char>(c1));
                    out.push_back(static_cast<char>(c2));
                } else if (uc >= 0xF0 && uc <= 0xF4) {
                    if (pos_ + 3 > s_.size()) throw std::runtime_error("Invalid UTF-8 sequence in JSON string");
                    unsigned char c1 = static_cast<unsigned char>(s_[pos_++]);
                    unsigned char c2 = static_cast<unsigned char>(s_[pos_++]);
                    unsigned char c3 = static_cast<unsigned char>(s_[pos_++]);
                    if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80) {
                        throw std::runtime_error("Invalid UTF-8 sequence in JSON string");
                    }
                    if (uc == 0xF0 && c1 < 0x90) throw std::runtime_error("Overlong UTF-8 sequence in JSON string");
                    if (uc == 0xF4 && c1 > 0x8F) throw std::runtime_error("UTF-8 code point out of range in JSON string");
                    out.push_back(static_cast<char>(uc));
                    out.push_back(static_cast<char>(c1));
                    out.push_back(static_cast<char>(c2));
                    out.push_back(static_cast<char>(c3));
                } else {
                    throw std::runtime_error("Invalid UTF-8 byte in JSON string");
                }
            }
        }
        throw std::runtime_error("Unterminated string");
    }
    JsonValue parse_number() {
        size_t start = pos_;
        bool is_float = false;
        if (s_[pos_] == '-') ++pos_;
        if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
            throw std::runtime_error("Invalid JSON number");
        }
        if (s_[pos_] == '0') {
            ++pos_;
            if (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                throw std::runtime_error("Leading zero forbidden in JSON number");
            }
        } else {
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        if (pos_ < s_.size() && s_[pos_] == '.') {
            is_float = true;
            ++pos_;
            if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                throw std::runtime_error("Invalid fractional part in JSON number");
            }
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            is_float = true;
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (pos_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                throw std::runtime_error("Invalid exponent in JSON number");
            }
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) ++pos_;
        }
        std::string tok = s_.substr(start, pos_ - start);
        if (!is_float) {
            try {
                size_t consumed = 0;
                long long iv = std::stoll(tok, &consumed, 10);
                if (consumed == tok.size()) {
                    return JsonValue(static_cast<int64_t>(iv));
                }
            } catch (const std::out_of_range&) {
            }
        }
        errno = 0;
        char* endptr = nullptr;
        double dv = std::strtod(tok.c_str(), &endptr);
        if (endptr != tok.c_str() + tok.size() || !std::isfinite(dv) || (errno == ERANGE && dv != 0.0)) {
            throw std::runtime_error("JSON number out of range");
        }
        if (dv == 0.0) dv = std::signbit(dv) ? -0.0 : 0.0;
        return JsonValue(dv);
    }
    static constexpr int kMaxDepth = 128;
    JsonValue parse_value(int depth = 0) {
        if (depth >= kMaxDepth) throw std::runtime_error("JSON nesting depth limit exceeded");
        char c = peek();
        if (c == '"') return JsonValue(parse_string());
        if (c == '{') {
            ++pos_;
            JsonValue::Object obj;
            if (peek() == '}') { ++pos_; return JsonValue(std::move(obj)); }
            while (true) {
                skip_ws();
                std::string k = parse_string();
                if (peek() != ':') throw std::runtime_error("Expected ':'");
                ++pos_;
                obj[std::move(k)] = parse_value(depth + 1);
                char sep = peek();
                if (sep == '}') { ++pos_; break; }
                if (sep != ',') throw std::runtime_error("Expected ',' or '}'");
                ++pos_;
            }
            return JsonValue(std::move(obj));
        }
        if (c == '[') {
            ++pos_;
            JsonValue::Array arr;
            if (peek() == ']') { ++pos_; return JsonValue(std::move(arr)); }
            while (true) {
                arr.push_back(parse_value(depth + 1));
                char sep = peek();
                if (sep == ']') { ++pos_; break; }
                if (sep != ',') throw std::runtime_error("Expected ',' or ']'");
                ++pos_;
            }
            return JsonValue(std::move(arr));
        }
        if (c == 't' && s_.compare(pos_, 4, "true") == 0) { pos_ += 4; return JsonValue(true); }
        if (c == 'f' && s_.compare(pos_, 5, "false") == 0) { pos_ += 5; return JsonValue(false); }
        if (c == 'n' && s_.compare(pos_, 4, "null") == 0) { pos_ += 4; return JsonValue(nullptr); }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) return parse_number();
        throw std::runtime_error(std::string("Unexpected JSON char at pos ") + std::to_string(pos_));
    }
public:
    explicit JsonParser(const std::string& s) : s_(s) {}
    JsonValue parse() {
        auto v = parse_value();
        skip_ws();
        if (pos_ != s_.size()) throw std::runtime_error("Trailing characters in JSON");
        return v;
    }
};

inline JsonValue parse_json(const std::string& text) {
    return JsonParser(text).parse();
}

inline void escape_json_string(const std::string& s, std::string& out) {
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
}

inline void dump_json_impl(const JsonValue& v, std::string& out, int indent, int depth) {
    if (depth >= 128) throw std::runtime_error("JSON nesting depth limit exceeded");
    if (v.is_null()) { out += "null"; return; }
    if (v.is_bool()) { out += (v.as_bool() ? "true" : "false"); return; }
    if (v.is_int()) { out += std::to_string(v.as_int()); return; }
    if (v.is_double()) {
        double d = v.as_double();
        if (!std::isfinite(d)) { out += "null"; return; }
        std::ostringstream oss;
        oss.imbue(std::locale::classic());
        oss << std::setprecision(std::numeric_limits<double>::max_digits10) << d;
        out += oss.str();
        return;
    }
    if (v.is_string()) { escape_json_string(v.as_string(), out); return; }
    if (v.is_array()) {
        const auto& arr = v.as_array();
        if (arr.empty()) { out += "[]"; return; }
        out.push_back('[');
        for (size_t i = 0; i < arr.size(); ++i) {
            if (i > 0) out.push_back(',');
            if (indent > 0 && depth >= 0) {
                const size_t next_pad = static_cast<size_t>(depth + 1) * static_cast<size_t>(indent);
                out.push_back('\n');
                out.append(next_pad, ' ');
            }
            dump_json_impl(arr[i], out, indent, depth + 1);
        }
        if (indent > 0 && depth >= 0) {
            const size_t current_pad = static_cast<size_t>(depth) * static_cast<size_t>(indent);
            out.push_back('\n');
            out.append(current_pad, ' ');
        }
        out.push_back(']');
        return;
    }
    const auto& obj = v.as_object();
    if (obj.empty()) { out += "{}"; return; }
    out.push_back('{');
    bool first = true;
    for (const auto& [k, val] : obj) {
        if (!first) out.push_back(',');
        first = false;
        if (indent > 0 && depth >= 0) {
            const size_t next_pad = static_cast<size_t>(depth + 1) * static_cast<size_t>(indent);
            out.push_back('\n');
            out.append(next_pad, ' ');
        }
        escape_json_string(k, out);
        out += (indent > 0 ? ": " : ":");
        dump_json_impl(val, out, indent, depth + 1);
    }
    if (indent > 0 && depth >= 0) {
        const size_t current_pad = static_cast<size_t>(depth) * static_cast<size_t>(indent);
        out.push_back('\n');
        out.append(current_pad, ' ');
    }
    out.push_back('}');
}

inline std::string dump_json(const JsonValue& v, int indent = 2, bool trailing_lf = true) {
    std::string out;
    dump_json_impl(v, out, indent, 0);
    if (trailing_lf) out.push_back('\n');
    return out;
}

inline std::string dump_json_compact(const JsonValue& v) {
    return dump_json(v, 0, false);
}

}
