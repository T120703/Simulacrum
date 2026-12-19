#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace simulacrum::machina {

struct PersistentCacheEntry {
    std::vector<int32_t> tokens;
    std::vector<uint8_t> state;
};
struct PersistentCacheMetadata {
    std::string session_id, model_path;
    uint64_t model_size = 0;
    int64_t model_mtime = 0;
    std::string system_prompt, chat_template, thinking_mode, reasoning_format;
    uint32_t context_size = 0;
    int32_t type_k = -1, type_v = -1;
    std::string flash_attn = "auto";
    uint32_t anchor_turn = 0;
};

class PromptCache {
public:
    static bool load(const std::string& cache_file_path,
                     const PersistentCacheMetadata& expected,
                     const std::vector<int32_t>& expected_tokens,
                     PersistentCacheEntry& out);
    static void save(const std::string& cache_file_path,
                     const PersistentCacheMetadata& metadata,
                     const PersistentCacheEntry& entry);
};

} // namespace simulacrum::machina
