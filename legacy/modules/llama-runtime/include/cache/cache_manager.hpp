// modules/llama-runtime/include/cache/cache_manager.hpp

#pragma once
#include "runtime/context.hpp"
#include "runtime/model.hpp"
#include "cache/cache_format.hpp"
#include <string>
#include <vector>
#include <filesystem>

namespace agent::cache {

struct CacheConfig {
    size_t      max_string_length = 8192;
    size_t      max_state_bytes   = 32ull * 1024ull * 1024ull;
    std::string default_cache_dir = ".cache/prompt_cache";
};

struct CacheStatus {
    bool        loaded_from_disk   = false;
    bool        loaded_from_memory = false;
    bool        newly_prefilled    = false;
    size_t      prefix_tokens      = 0;
    size_t      state_bytes        = 0;
    std::string cache_path;
    std::string note;
};

struct CacheResult {
    bool        success     = false;
    bool        is_hit      = false;
    size_t      tokens      = 0;
    size_t      bytes       = 0;
    double      elapsed_ms  = 0.0;
    std::string source;
    std::string message;
    std::string summary() const {
        return "[" + source + "] " + std::to_string(tokens) + " tokens in " +
               std::to_string(elapsed_ms) + " ms (" + message + ")";
    }
};

class PromptCacheManager {
public:
    explicit PromptCacheManager(const CacheConfig& cfg = {});

    // =========================================================================
    // API LAMA (backward compatible)
    // =========================================================================
    CacheResult apply(agent::runtime::ExecutionContext& ctx,
                      const std::string& system_prompt,
                      const std::string& context_name = "main_context");
    CacheResult apply(agent::runtime::ExecutionContext& ctx,
                      const common_chat_msg& system_message,
                      const std::vector<common_chat_tool>& tools,
                      const std::string& context_name = "tool_context");

    // =========================================================================
    // ✅ API BARU — dengan ChatTemplateConfig eksplisit
    // =========================================================================
    CacheResult apply(agent::runtime::ExecutionContext& ctx,
                      const std::string& system_prompt,
                      const agent::runtime::ChatTemplateConfig& tmpl_cfg,
                      const std::string& context_name = "main_context");
    CacheResult apply(agent::runtime::ExecutionContext& ctx,
                      const common_chat_msg& system_message,
                      const std::vector<common_chat_tool>& tools,
                      const agent::runtime::ChatTemplateConfig& tmpl_cfg,
                      const std::string& context_name = "tool_context");

    // =========================================================================
    // Method inti (existing)
    // =========================================================================
    bool setup_prefix_cache(agent::runtime::ExecutionContext& ctx,
                            const std::string& context_name,
                            const common_chat_msg& system_message,
                            const std::vector<common_chat_tool>& tools,
                            const std::string& schema_key,
                            CacheStatus* status_out = nullptr);

    // ✅ Overload baru dengan tmpl_cfg
    bool setup_prefix_cache(agent::runtime::ExecutionContext& ctx,
                            const std::string& context_name,
                            const common_chat_msg& system_message,
                            const std::vector<common_chat_tool>& tools,
                            const agent::runtime::ChatTemplateConfig& tmpl_cfg,
                            const std::string& schema_key,
                            CacheStatus* status_out = nullptr);

    bool save_to_disk(const agent::runtime::ExecutionContext& ctx,
                      const std::string& context_name,
                      const std::string& file_path);
    bool load_from_disk(agent::runtime::ExecutionContext& ctx,
                        const std::string& context_name,
                        const std::string& file_path,
                        const std::vector<llama_token>& expected_tokens);
    void clear_memory();
    bool has_memory_cache() const { return !cached_state_.empty(); }
    const std::vector<llama_token>& cached_tokens() const { return cached_tokens_; }
    static std::string hash_tools_schema(const std::vector<common_chat_tool>& tools);

private:
    CacheConfig cache_cfg_;

    // ✅ OVERLOAD LAMA (tetap ada)
    std::vector<llama_token> detect_static_prefix(agent::runtime::ExecutionContext& ctx,
                                                  const common_chat_msg& system_message,
                                                  const std::vector<common_chat_tool>& tools);

    // ✅ OVERLOAD BARU dengan tmpl_cfg
    std::vector<llama_token> detect_static_prefix(agent::runtime::ExecutionContext& ctx,
                                                  const common_chat_msg& system_message,
                                                  const std::vector<common_chat_tool>& tools,
                                                  const agent::runtime::ChatTemplateConfig& tmpl_cfg);

    std::string get_cache_file_path(const std::string& context_name, const std::string& schema_key) const;
    std::filesystem::path    cache_dir_;
    std::string              current_identity_;
    std::string              current_file_path_;
    std::vector<llama_token> cached_tokens_;
    std::vector<uint8_t>     cached_state_;
};

} // namespace agent::cache