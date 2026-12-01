#include "runtime/config_loader.hpp"

#include <cctype>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
#include <variant>
#include <vector>

namespace agent::runtime {
namespace {

struct JsonValue {
    using Object = std::map<std::string, JsonValue>;
    using Array = std::vector<JsonValue>;
    std::variant<std::nullptr_t, bool, double, std::string, Object, Array> value;
};

class JsonParser {
public:
    explicit JsonParser(const std::string& input) : input_(input) {}

    JsonValue parse() {
        JsonValue result = parse_value();
        skip_ws();
        if (pos_ != input_.size()) fail("unexpected trailing data");
        return result;
    }

private:
    const std::string& input_;
    size_t pos_ = 0;

    [[noreturn]] void fail(const char* message) const {
        throw std::runtime_error(std::string("invalid config JSON at byte ") +
                                 std::to_string(pos_) + ": " + message);
    }

    void skip_ws() {
        while (pos_ < input_.size() &&
               std::isspace(static_cast<unsigned char>(input_[pos_]))) ++pos_;
    }

    bool consume(char c) {
        skip_ws();
        if (pos_ < input_.size() && input_[pos_] == c) { ++pos_; return true; }
        return false;
    }

    void expect(char c) {
        if (!consume(c)) fail("unexpected token");
    }

    static void append_utf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7f) out.push_back(static_cast<char>(cp));
        else if (cp <= 0x7ff) {
            out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
        } else if (cp <= 0xffff) {
            out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
        } else {
            out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
        }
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
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t cp = hex4();
                    if (cp >= 0xd800 && cp <= 0xdbff) {
                        if (pos_ + 2 > input_.size() || input_[pos_] != '\\' || input_[pos_ + 1] != 'u')
                            fail("missing low surrogate");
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

    JsonValue parse_number() {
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
        double n = std::stod(input_.substr(start, pos_ - start));
        if (!std::isfinite(n)) fail("number out of range");
        return JsonValue{n};
    }

    JsonValue parse_value() {
        skip_ws();
        if (pos_ >= input_.size()) fail("expected value");
        char c = input_[pos_];
        if (c == '"') return JsonValue{parse_string()};
        if (c == '{') {
            ++pos_;
            JsonValue::Object object;
            if (consume('}')) return JsonValue{std::move(object)};
            while (true) {
                skip_ws();
                if (pos_ >= input_.size() || input_[pos_] != '"') fail("expected object key");
                std::string key = parse_string();
                expect(':');
                JsonValue value = parse_value();
                if (!object.emplace(std::move(key), std::move(value)).second) fail("duplicate object key");
                if (consume('}')) break;
                expect(',');
            }
            return JsonValue{std::move(object)};
        }
        if (c == '[') {
            ++pos_;
            JsonValue::Array array;
            if (consume(']')) return JsonValue{std::move(array)};
            while (true) {
                array.push_back(parse_value());
                if (consume(']')) break;
                expect(',');
            }
            return JsonValue{std::move(array)};
        }
        if (input_.compare(pos_, 4, "true") == 0) { pos_ += 4; return JsonValue{true}; }
        if (input_.compare(pos_, 5, "false") == 0) { pos_ += 5; return JsonValue{false}; }
        if (input_.compare(pos_, 4, "null") == 0) { pos_ += 4; return JsonValue{nullptr}; }
        if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) return parse_number();
        fail("invalid value");
    }
};

using Object = JsonValue::Object;
const Object& as_object(const JsonValue& value, const std::string& path) {
    auto p = std::get_if<Object>(&value.value);
    if (!p) throw std::runtime_error("config field '" + path + "' must be an object");
    return *p;
}
const JsonValue* find(const Object& object, const char* key) {
    auto it = object.find(key);
    return it == object.end() ? nullptr : &it->second;
}
const Object* section(const Object& root, const char* key) {
    const JsonValue* value = find(root, key);
    return value ? &as_object(*value, key) : nullptr;
}
std::string string_value(const JsonValue& value, const std::string& path) {
    auto p = std::get_if<std::string>(&value.value);
    if (!p) throw std::runtime_error("config field '" + path + "' must be a string");
    return *p;
}
bool bool_value(const JsonValue& value, const std::string& path) {
    auto p = std::get_if<bool>(&value.value);
    if (!p) throw std::runtime_error("config field '" + path + "' must be a boolean");
    return *p;
}
double number_value(const JsonValue& value, const std::string& path) {
    auto p = std::get_if<double>(&value.value);
    if (!p) throw std::runtime_error("config field '" + path + "' must be a number");
    return *p;
}
template<class T> void set_unsigned(const Object& obj, const char* key, const std::string& prefix, T& target) {
    if (const auto* v = find(obj, key)) {
        double n = number_value(*v, prefix + key);
        if (n < 0 || std::floor(n) != n || n > static_cast<double>(std::numeric_limits<T>::max()))
            throw std::runtime_error("config field '" + prefix + key + "' is outside its valid range");
        target = static_cast<T>(n);
    }
}
template<class T> void set_signed(const Object& obj, const char* key, const std::string& prefix, T& target) {
    if (const auto* v = find(obj, key)) {
        double n = number_value(*v, prefix + key);
        if (std::floor(n) != n || n < static_cast<double>(std::numeric_limits<T>::min()) ||
            n > static_cast<double>(std::numeric_limits<T>::max()))
            throw std::runtime_error("config field '" + prefix + key + "' is outside its valid range");
        target = static_cast<T>(n);
    }
}
void set_float(const Object& obj, const char* key, const std::string& prefix, float& target) {
    if (const auto* v = find(obj, key)) {
        double n = number_value(*v, prefix + key);
        if (n < -std::numeric_limits<float>::max() || n > std::numeric_limits<float>::max())
            throw std::runtime_error("config field '" + prefix + key + "' is outside its valid range");
        target = static_cast<float>(n);
    }
}
void set_bool(const Object& obj, const char* key, const std::string& prefix, bool& target) {
    if (const auto* v = find(obj, key)) target = bool_value(*v, prefix + key);
}
void set_string(const Object& obj, const char* key, const std::string& prefix, std::string& target) {
    if (const auto* v = find(obj, key)) target = string_value(*v, prefix + key);
}

} // namespace

RuntimeConfig load_runtime_config(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot open runtime config: " + path);
    std::ostringstream buffer;
    buffer << file.rdbuf();
    if (!file.good() && !file.eof()) throw std::runtime_error("cannot read runtime config: " + path);
    JsonValue parsed = JsonParser(buffer.str()).parse();
    const Object& root = as_object(parsed, "<root>");

    RuntimeConfig config;
    if (const auto* obj = section(root, "backend")) {
        set_string(*obj, "backend_plugins_path", "backend.", config.backend.backend_plugins_path);
        set_bool(*obj, "enable_npu", "backend.", config.backend.enable_npu);
        set_bool(*obj, "verbose_logging", "backend.", config.backend.verbose_logging);
    }
    if (const auto* obj = section(root, "model")) {
        set_string(*obj, "model_path", "model.", config.model.model_path);
        set_signed(*obj, "n_gpu_layers", "model.", config.model.n_gpu_layers);
        set_bool(*obj, "check_tensors", "model.", config.model.check_tensors);
        if (const auto* v = find(*obj, "load_mode")) {
            const std::string mode = string_value(*v, "model.load_mode");
            if (mode == "auto") config.model.load_mode = ModelLoadMode::Auto;
            else if (mode == "none") config.model.load_mode = ModelLoadMode::None;
            else if (mode == "mmap") config.model.load_mode = ModelLoadMode::Mmap;
            else if (mode == "mlock") config.model.load_mode = ModelLoadMode::Mlock;
            else if (mode == "mmap_mlock") config.model.load_mode = ModelLoadMode::MmapMlock;
            else if (mode == "direct_io") config.model.load_mode = ModelLoadMode::DirectIO;
            else throw std::runtime_error("config field 'model.load_mode' has an unknown value");
        }
    }

    if (const auto* obj = section(root, "context")) {
        set_unsigned(*obj, "n_ctx", "context.", config.context.n_ctx);
        set_unsigned(*obj, "n_batch", "context.", config.context.n_batch);
        set_unsigned(*obj, "n_ubatch", "context.", config.context.n_ubatch);
        set_signed(*obj, "n_threads", "context.", config.context.n_threads);
        set_signed(*obj, "n_threads_batch", "context.", config.context.n_threads_batch);
        set_bool(*obj, "embeddings", "context.", config.context.embeddings);
        
        // ✅ FIX: flash_attn sekarang string -> enum, bukan bool
        if (const auto* v = find(*obj, "flash_attn")) {
            const std::string fa_str = string_value(*v, "context.flash_attn");
            if (fa_str == "auto") {
                config.context.flash_attn_type = FlashAttnType::Auto;
            } else if (fa_str == "enabled" || fa_str == "true") {
                config.context.flash_attn_type = FlashAttnType::Enabled;
            } else if (fa_str == "disabled" || fa_str == "false") {
                config.context.flash_attn_type = FlashAttnType::Disabled;
            } else {
                throw std::runtime_error("config field 'context.flash_attn' has an unknown value");
            }
        }
    }
    if (const auto* obj = section(root, "sampler")) {
        set_float(*obj, "temperature", "sampler.", config.sampler.temperature);
        set_float(*obj, "top_p", "sampler.", config.sampler.top_p);
        set_float(*obj, "min_p", "sampler.", config.sampler.min_p);
        set_signed(*obj, "top_k", "sampler.", config.sampler.top_k);
        set_signed(*obj, "penalty_last_n", "sampler.", config.sampler.penalty_last_n);
        set_float(*obj, "penalty_repeat", "sampler.", config.sampler.penalty_repeat);
        set_unsigned(*obj, "seed", "sampler.", config.sampler.seed);
    }
    return config;
}

} // namespace agent::runtime
