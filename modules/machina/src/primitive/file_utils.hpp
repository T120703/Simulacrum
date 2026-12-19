#pragma once

#include "machina/options.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <type_traits>
#include <vector>

namespace simulacrum::machina::utils {

inline int64_t file_mtime(const std::string& path) {
    struct stat st{};
    return stat(path.c_str(), &st) == 0 ? static_cast<int64_t>(st.st_mtime) : -1;
}
inline uint64_t file_fingerprint(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return 0;
    uint64_t hash = 14695981039346656037ull;
    char buffer[8192];
    while (file) {
        file.read(buffer, sizeof(buffer));
        for (std::streamsize i = 0; i < file.gcount(); ++i) {
            hash ^= static_cast<unsigned char>(buffer[i]);
            hash *= 1099511628211ull;
        }
    }
    return file.bad() ? 0 : hash;
}
inline std::string canonical_model_key(const std::string& model_path) {
    if (model_path.empty()) return {};
    std::error_code ec;
    const auto canon = std::filesystem::weakly_canonical(std::filesystem::path(model_path), ec);
    return ec ? std::filesystem::path(model_path).lexically_normal().string() : canon.string();
}
inline std::string fnv1a_hex(const std::string& s) {
    uint64_t h = 14695981039346656037ull;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    std::ostringstream out;
    out << std::hex << std::setw(16) << std::setfill('0') << h;
    return out.str();
}
inline uint64_t hash_option_map(const BackendOptionMap* opts) {
    uint64_t hash = 14695981039346656037ull;
    if (!opts || opts->empty()) return hash;
    std::vector<std::string> keys;
    keys.reserve(opts->size());
    for (const auto& kv : *opts) keys.push_back(kv.first);
    std::sort(keys.begin(), keys.end());
    const auto feed = [&hash](const void* data, size_t len) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < len; ++i) { hash ^= bytes[i]; hash *= 1099511628211ull; }
    };
    for (const auto& key : keys) {
        feed(key.data(), key.size());
        const unsigned char sep = 0x1f;
        feed(&sep, 1);
        const auto& val = opts->at(key);
        const size_t idx = val.index();
        feed(&idx, sizeof(idx));
        std::visit([&](const auto& v) {
            using V = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<V, std::string>) feed(v.data(), v.size());
            else if constexpr (std::is_same_v<V, bool>) { const unsigned char b = v ? 1 : 0; feed(&b, 1); }
            else if constexpr (std::is_same_v<V, int64_t>) feed(&v, sizeof(v));
            else if constexpr (std::is_same_v<V, double>) { uint64_t bits = 0; std::memcpy(&bits, &v, sizeof(bits)); feed(&bits, sizeof(bits)); }
        }, val);
    }
    return hash;
}
inline std::string sanitize_cache_component(const std::string& value) {
    std::string out;
    out.reserve(value.size());
    for (char c : value) {
        const auto uc = static_cast<unsigned char>(c);
        out.push_back(std::isalnum(uc) || c == '-' || c == '_' || c == '.' ? c : '_');
    }
    if (out.empty()) out = "session";
    return out;
}
inline std::string make_session_cache_file(const std::string& root, const std::string& model_path,
                                           const std::string& session_id) {
    const std::string id_hash = fnv1a_hex(model_path + "\n" + session_id);
    const std::string filename = sanitize_cache_component(session_id) + "_" + id_hash + ".llmcache";
    return (std::filesystem::path(root) / filename).string();
}

} // namespace simulacrum::machina::utils
