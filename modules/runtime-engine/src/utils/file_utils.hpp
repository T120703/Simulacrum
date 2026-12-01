#pragma once

#include <cstdint>
#include <cctype>
#include <string>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <filesystem>
#include <sys/stat.h>

#include "config/json_parser.hpp"

namespace simulacrum::engine::utils {

inline int64_t file_mtime(const std::string& path) {
    struct stat st{};
    if (stat(path.c_str(), &st) != 0) return -1;
    return static_cast<int64_t>(st.st_mtime);
}

inline uint64_t file_fingerprint(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return 0;
    uint64_t hash = 14695981039346656037ull;
    char buffer[8192];
    while (file) {
        file.read(buffer, sizeof(buffer));
        const auto count = file.gcount();
        for (std::streamsize i = 0; i < count; ++i) {
            hash ^= static_cast<unsigned char>(buffer[i]);
            hash *= 1099511628211ull;
        }
    }
    return file.bad() ? 0 : hash;
}

inline std::string make_session_key(const std::string& config_path, const std::string& session_id) {
    return config_path + "::" + session_id;
}

// Path relatif/symlink ke file GGUF yang sama dihitung sebagai satu model.
inline std::string canonical_model_key(const std::string& model_path) {
    if (model_path.empty()) return {};
    std::error_code ec;
    auto canon = std::filesystem::weakly_canonical(std::filesystem::path(model_path), ec);
    return ec ? std::filesystem::path(model_path).lexically_normal().string() : canon.string();
}

inline std::string sanitize_cache_component(const std::string& value) {
    std::string out;
    out.reserve(value.size());
    for (char c : value) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (std::isalnum(uc) || c == '-' || c == '_' || c == '.') out.push_back(c);
        else out.push_back('_');
    }
    if (out.empty()) out = "session";
    return out;
}

// Satu sesi = satu file kontainer .llmcache (metadata JSON + payload KV).
inline std::string make_session_cache_file(const std::string& root,
                                           const std::string& model_path,
                                           const std::string& session_id) {
    uint64_t hash = 14695981039346656037ull;
    const std::string identity = model_path + "\n" + session_id;
    for (unsigned char c : identity) {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    std::ostringstream filename;
    filename << sanitize_cache_component(session_id) << "_" << std::hex << std::setfill('0')
             << std::setw(16) << hash << ".llmcache";
    return (std::filesystem::path(root) / filename.str()).string();
}

enum class ConfigType { Llm, Embedding, Stt, Tts, Unknown };

inline ConfigType detect_config_type(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return ConfigType::Unknown;
    std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    try {
        auto parsed = json::parse_file(content);
        if (!parsed.is_object()) return ConfigType::Unknown;
        const auto& root = parsed.as_object();
        if (json::find(root, "synthesis")) return ConfigType::Tts;
        if (json::find(root, "decoding"))  return ConfigType::Stt;
        const auto* model = json::find(root, "model");
        if (!model || !model->is_object()) return ConfigType::Unknown;

        const auto& mobj = model->as_object();
        if (json::find(mobj, "data_dir") || json::find(mobj, "voices_path") ||
            json::find(mobj, "vocoder_path")) {
            return ConfigType::Tts;
        }
        if (json::find(mobj, "model_dir") || json::find(mobj, "encoder_path") ||
            json::find(mobj, "vad_model_path")) {
            return ConfigType::Stt;
        }

        if (json::find(root, "embedding") || json::find(root, "processing")) {
            return ConfigType::Embedding;
        }
        if (json::find(root, "context") || json::find(root, "sampler") ||
            json::find(root, "generation") || json::find(root, "backend") ||
            json::find(root, "system_prompt") || json::find(root, "chat_template") ||
            json::find(root, "thinking_mode") || json::find(root, "reasoning_format") ||
            json::find(root, "session_id") || json::find(root, "persistent_cache")) {
            return ConfigType::Llm;
        }

        if (json::find(mobj, "n_ctx") || json::find(mobj, "n_batch") || json::find(mobj, "n_threads")) {
            return ConfigType::Embedding;
        }
        return ConfigType::Llm;
    } catch (...) {
        return ConfigType::Unknown;
    }
}

} // namespace simulacrum::engine::utils