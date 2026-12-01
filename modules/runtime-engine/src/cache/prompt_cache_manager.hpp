#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <unordered_map>

namespace simulacrum::engine {

struct CacheKey {
    std::string model_path;
    std::string prompt_prefix;
};

struct PersistentCacheEntry {
    std::vector<int32_t> tokens;
    std::vector<uint8_t> state;
};

struct PersistentCacheMetadata {
    // Identitas Sesi & Model
    std::string session_id;
    std::string model_path;
    uint64_t    model_size = 0;
    int64_t     model_mtime = 0;

    // Prompt & Formatting
    std::string system_prompt;
    std::string chat_template;
    std::string thinking_mode;
    std::string reasoning_format;

    // Spesifikasi Arsitektur KV Cache (mencegah mismatch memori/segfault)
    uint32_t    context_size = 0;     // n_ctx
    int32_t     type_k = -1;          // kuantisasi K
    int32_t     type_v = -1;          // kuantisasi V
    std::string flash_attn = "auto";

    // Anchor
    uint32_t    anchor_turn = 0;
};

class PromptCacheManager {
public:
    static PromptCacheManager& instance();
    bool has(const CacheKey& key) const;
    bool save(const CacheKey& key, const std::vector<uint8_t>& state);
    bool restore(const CacheKey& key, std::vector<uint8_t>& out) const;
    void clear();

    // Menerima path file kontainer tunggal (.llmcache)
    bool load_persistent(const std::string& cache_file_path,
                         const PersistentCacheMetadata& metadata,
                         const std::vector<int32_t>& expected_tokens,
                         PersistentCacheEntry& out) const;

    void save_persistent(const std::string& cache_file_path,
                         const PersistentCacheMetadata& metadata,
                         const PersistentCacheEntry& entry) const;
private:
    PromptCacheManager() = default;
    // minimal in-memory map
    std::unordered_map<std::string, std::vector<uint8_t>> store_;
};

} // namespace simulacrum::engine
