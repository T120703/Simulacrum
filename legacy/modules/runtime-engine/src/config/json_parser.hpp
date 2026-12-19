// modules/runtime-engine/src/config/json_parser.hpp
#pragma once

#include <cctype>
#include <cmath>
#include <cstdint>
#include <limits>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace simulacrum::engine::json {

struct Value {
    using Object = std::map<std::string, Value>;
    using Array  = std::vector<Value>;
    std::variant<std::nullptr_t, bool, double, std::string, Object, Array> data;

    bool is_null()   const { return std::holds_alternative<std::nullptr_t>(data); }
    bool is_bool()   const { return std::holds_alternative<bool>(data); }
    bool is_number() const { return std::holds_alternative<double>(data); }
    bool is_string() const { return std::holds_alternative<std::string>(data); }
    bool is_object() const { return std::holds_alternative<Object>(data); }
    bool is_array()  const { return std::holds_alternative<Array>(data); }

    bool         as_bool()   const { return std::get<bool>(data); }
    double       as_number() const { return std::get<double>(data); }
    const std::string& as_string() const { return std::get<std::string>(data); }
    const Object&      as_object() const { return std::get<Object>(data); }
    const Array&       as_array()  const { return std::get<Array>(data); }
};

class Parser {
public:
    explicit Parser(const std::string& input) : input_(input) {}
    Value parse() {
        Value result = parse_value();
        skip_ws();
        if (pos_ != input_.size()) fail("unexpected trailing data after JSON value");
        return result;
    }
private:
    const std::string& input_;
    size_t pos_ = 0;
    [[noreturn]] void fail(const char* message) const {
        throw std::runtime_error(std::string("JSON parse error at byte ") + std::to_string(pos_) + ": " + message);
    }
    void skip_ws() {
        while (pos_ < input_.size() && std::isspace(static_cast<unsigned char>(input_[pos_]))) ++pos_;
    }
    bool consume(char c) {
        skip_ws();
        if (pos_ < input_.size() && input_[pos_] == c) { ++pos_; return true; }
        return false;
    }
    void expect(char c) { if (!consume(c)) fail("unexpected token"); }

    static void append_utf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7f) out.push_back(static_cast<char>(cp));
        else if (cp <= 0x7ff) { out.push_back(static_cast<char>(0xc0 | (cp >> 6))); out.push_back(static_cast<char>(0x80 | (cp & 0x3f))); }
        else if (cp <= 0xffff) { out.push_back(static_cast<char>(0xe0 | (cp >> 12))); out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f))); out.push_back(static_cast<char>(0x80 | (cp & 0x3f))); }
        else { out.push_back(static_cast<char>(0xf0 | (cp >> 18))); out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f))); out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f))); out.push_back(static_cast<char>(0x80 | (cp & 0x3f))); }
    }
    uint32_t hex4() {
        if (pos_ + 4 > input_.size()) fail("incomplete unicode escape");
        uint32_t cp = 0;
        for (int i = 0; i < 4; ++i) {
            char c = input_[pos_++];
            cp <<= 4;
            if (c >= '0' && c <= '9') cp |= c - '0';
            else if (c >= 'a' && c <= 'f') cp |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') cp |= c - 'A' + 10;
            else fail("invalid unicode escape");
        }
        return cp;
    }
    std::string parse_string() {
        expect('"');
        std::string out;
        while (pos_ < input_.size()) {
            unsigned char c = static_cast<unsigned char>(input_[pos_++]);
            if (c == '"') return out;
            if (c < 0x20) fail("control character in string");
            if (c != '\\') { out.push_back(static_cast<char>(c)); continue; }
            if (pos_ >= input_.size()) fail("incomplete escape");
            char esc = input_[pos_++];
            switch (esc) {
                case '"':  out.push_back('"');  break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/');  break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u': {
                    uint32_t cp = hex4();
                    if (cp >= 0xd800 && cp <= 0xdbff) {
                        if (pos_ + 2 > input_.size() || input_[pos_] != '\\' || input_[pos_ + 1] != 'u') fail("missing low surrogate");
                        pos_ += 2;
                        uint32_t low = hex4();
                        if (low < 0xdc00 || low > 0xdfff) fail("invalid low surrogate");
                        cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
                    } else if (cp >= 0xdc00 && cp <= 0xdfff) fail("unexpected low surrogate");
                    append_utf8(out, cp);
                    break;
                }
                default: fail("invalid string escape");
            }
        }
        fail("unterminated string");
    }
    Value parse_number() {
        size_t start = pos_;
        if (pos_ < input_.size() && input_[pos_] == '-') ++pos_;
        if (pos_ >= input_.size()) fail("invalid number");
        if (input_[pos_] == '0') ++pos_;
        else {
            if (!std::isdigit(static_cast<unsigned char>(input_[pos_]))) fail("invalid number");
            while (pos_ < input_.size() && std::isdigit(static_cast<unsigned char>(input_[pos_]))) ++pos_;
        }
        if (pos_ < input_.size() && input_[pos_] == '.') {
            ++pos_;
            size_t digits = pos_;
            while (pos_ < input_.size() && std::isdigit(static_cast<unsigned char>(input_[pos_]))) ++pos_;
            if (digits == pos_) fail("invalid fraction");
        }
        if (pos_ < input_.size() && (input_[pos_] == 'e' || input_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < input_.size() && (input_[pos_] == '+' || input_[pos_] == '-')) ++pos_;
            size_t digits = pos_;
            while (pos_ < input_.size() && std::isdigit(static_cast<unsigned char>(input_[pos_]))) ++pos_;
            if (digits == pos_) fail("invalid exponent");
        }
        std::istringstream iss(input_.substr(start, pos_ - start));
        iss.imbue(std::locale::classic());
        double n = 0.0;
        if (!(iss >> n) || !iss.eof() || !std::isfinite(n)) {
            fail("number out of range");
        }
        return Value{n};
    }
    Value parse_value() {
        skip_ws();
        if (pos_ >= input_.size()) fail("expected value");
        char c = input_[pos_];
        if (c == '"') return Value{parse_string()};
        if (c == '{') {
            ++pos_;
            Value::Object object;
            if (consume('}')) return Value{std::move(object)};
            while (true) {
                skip_ws();
                if (pos_ >= input_.size() || input_[pos_] != '"') fail("expected object key");
                std::string key = parse_string();
                expect(':');
                Value value = parse_value();
                if (!object.emplace(std::move(key), std::move(value)).second) fail("duplicate object key");
                if (consume('}')) break;
                expect(',');
            }
            return Value{std::move(object)};
        }
        if (c == '[') {
            ++pos_;
            Value::Array array;
            if (consume(']')) return Value{std::move(array)};
            while (true) {
                array.push_back(parse_value());
                if (consume(']')) break;
                expect(',');
            }
            return Value{std::move(array)};
        }
        if (input_.compare(pos_, 4, "true") == 0) { pos_ += 4; return Value{true}; }
        if (input_.compare(pos_, 5, "false") == 0) { pos_ += 5; return Value{false}; }
        if (input_.compare(pos_, 4, "null") == 0) { pos_ += 4; return Value{nullptr}; }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) return parse_number();
        fail("invalid value");
    }
};

inline const Value::Object& as_object(const Value& v, const std::string& path) {
    if (!v.is_object()) throw std::runtime_error("config field '" + path + "' must be an object");
    return v.as_object();
}
inline const Value* find(const Value::Object& obj, const char* key) {
    auto it = obj.find(key);
    return it == obj.end() ? nullptr : &it->second;
}
inline const Value::Object* section(const Value::Object& root, const char* key) {
    const Value* v = find(root, key);
    return v ? &as_object(*v, key) : nullptr;
}
inline std::string string_value(const Value& v, const std::string& path) {
    if (!v.is_string()) throw std::runtime_error("config field '" + path + "' must be a string");
    return v.as_string();
}
inline bool bool_value(const Value& v, const std::string& path) {
    if (!v.is_bool()) throw std::runtime_error("config field '" + path + "' must be a boolean");
    return v.as_bool();
}
inline double number_value(const Value& v, const std::string& path) {
    if (!v.is_number()) throw std::runtime_error("config field '" + path + "' must be a number");
    return v.as_number();
}

template<class T>
void set_unsigned(const Value::Object& obj, const char* key, const std::string& prefix, T& target) {
    if (const auto* v = find(obj, key)) {
        double n = number_value(*v, prefix + key);
        constexpr double max_val = static_cast<double>(std::numeric_limits<T>::max());
        const bool overflow = (sizeof(T) >= 8) ? (n >= max_val) : (n > max_val);
        if (!std::isfinite(n) || n < 0 || std::floor(n) != n || overflow) {
            throw std::runtime_error("config field '" + prefix + key + "' is outside valid range");
        }
        target = static_cast<T>(n);
    }
}
template<class T>
void set_signed(const Value::Object& obj, const char* key, const std::string& prefix, T& target) {
    if (const auto* v = find(obj, key)) {
        double n = number_value(*v, prefix + key);
        constexpr double min_val = static_cast<double>(std::numeric_limits<T>::min());
        constexpr double max_val = static_cast<double>(std::numeric_limits<T>::max());
        const bool overflow = (sizeof(T) >= 8) ? (n >= max_val) : (n > max_val);
        if (!std::isfinite(n) || std::floor(n) != n || n < min_val || overflow) {
            throw std::runtime_error("config field '" + prefix + key + "' is outside valid range");
        }
        target = static_cast<T>(n);
    }
}
inline void set_float(const Value::Object& obj, const char* key, const std::string& prefix, float& target) {
    if (const auto* v = find(obj, key)) {
        double n = number_value(*v, prefix + key);
        if (n < -std::numeric_limits<float>::max() || n > std::numeric_limits<float>::max()) {
            throw std::runtime_error("config field '" + prefix + key + "' is outside valid range");
        }
        target = static_cast<float>(n);
    }
}
inline void set_bool(const Value::Object& obj, const char* key, const std::string& prefix, bool& target) {
    if (const auto* v = find(obj, key)) target = bool_value(*v, prefix + key);
}
inline void set_string(const Value::Object& obj, const char* key, const std::string& prefix, std::string& target) {
    if (const auto* v = find(obj, key)) target = string_value(*v, prefix + key);
}

inline Value parse_file(const std::string& content) { return Parser(content).parse(); }

} // namespace simulacrum::engine::json