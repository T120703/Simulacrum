#pragma once

#include <cstdint>
#include <limits>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>

namespace simulacrum::machina {

using OptionValue = std::variant<bool, int64_t, double, std::string>;
using BackendOptionMap = std::unordered_map<std::string, OptionValue>;
using BackendConfigMap = std::unordered_map<std::string, BackendOptionMap>;

class OptionView {
public:
    explicit OptionView(const BackendOptionMap* map = nullptr) noexcept : map_(map) {}
    bool empty() const noexcept { return !map_ || map_->empty(); }
    bool has(const std::string& key) const { return find(key) != nullptr; }
    const OptionValue* find(const std::string& key) const {
        if (!map_) return nullptr;
        const auto it = map_->find(key);
        return it == map_->end() ? nullptr : &it->second;
    }
    bool get_bool(const std::string& key, bool fallback = false) const {
        const auto* v = find(key);
        if (const auto* p = v ? std::get_if<bool>(v) : nullptr) return *p;
        return fallback;
    }
    int64_t get_int(const std::string& key, int64_t fallback = 0) const {
        const auto* v = find(key);
        if (const auto* p = v ? std::get_if<int64_t>(v) : nullptr) return *p;
        if (const auto* p = v ? std::get_if<double>(v) : nullptr) {
            if (*p >= static_cast<double>(std::numeric_limits<int64_t>::min()) &&
                *p < -static_cast<double>(std::numeric_limits<int64_t>::min()))
                return static_cast<int64_t>(*p);
        }
        return fallback;
    }
    uint32_t get_uint32(const std::string& key, uint32_t fallback = 0) const {
        const auto* p = find(key);
        const auto* v = p ? std::get_if<int64_t>(p) : nullptr;
        return v && *v >= 0 && static_cast<uint64_t>(*v) <= std::numeric_limits<uint32_t>::max()
            ? static_cast<uint32_t>(*v) : fallback;
    }
    uint64_t get_uint64(const std::string& key, uint64_t fallback = 0) const {
        const auto* p = find(key);
        const auto* v = p ? std::get_if<int64_t>(p) : nullptr;
        return v && *v >= 0 ? static_cast<uint64_t>(*v) : fallback;
    }
    double get_double(const std::string& key, double fallback = 0.0) const {
        const auto* p = find(key);
        if (const auto* v = p ? std::get_if<double>(p) : nullptr) return *v;
        if (const auto* v = p ? std::get_if<int64_t>(p) : nullptr) return static_cast<double>(*v);
        return fallback;
    }
    std::string get_string(const std::string& key, const std::string& fallback = {}) const {
        const auto* p = find(key);
        if (const auto* v = p ? std::get_if<std::string>(p) : nullptr) return *v;
        return fallback;
    }
    const BackendOptionMap* raw() const noexcept { return map_; }
private:
    const BackendOptionMap* map_ = nullptr;
};

template <typename T>
class ConfigSource {
public:
    ConfigSource() : data_(T{}) {}
    ConfigSource(T config) : data_(std::move(config)) {}
    ConfigSource(std::string path) : data_(std::move(path)) {}
    ConfigSource(const char* path) : data_(std::string(path ? path : "")) {}
    bool is_path() const noexcept { return std::holds_alternative<std::string>(data_); }
    bool is_inline() const noexcept { return std::holds_alternative<T>(data_); }
    const std::string& path() const { return std::get<std::string>(data_); }
    const T& config() const { return std::get<T>(data_); }
private:
    std::variant<T, std::string> data_;
};

} // namespace simulacrum::machina
