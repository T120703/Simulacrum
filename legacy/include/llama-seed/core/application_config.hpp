#pragma once
#include "runtime/config.hpp"
#include <string>
#include "llama-seed/core/instruction_injector.hpp"
#include <vector>

namespace llamaseed {

struct CacheBudgetConfig {
    size_t max_state_bytes = 32ull * 1024ull * 1024ull;
    int32_t type_k = 8;
    int32_t type_v = 8;
    static int32_t parse_quantization(const std::string& s) {
        if (s == "f16" || s == "F16") return 1;
        if (s == "q8_0" || s == "Q8_0") return 8;
        if (s == "q4_0" || s == "Q4_0") return 2;
        if (s == "q4_1" || s == "Q4_1") return 3;
        if (s == "q6_k" || s == "Q6_K") return 18;
        if (s == "auto" || s.empty()) return -1;
        return -1;
    }
    static size_t parse_size(const std::string& s) {
        if (s.empty()) return 32ull * 1024ull * 1024ull;
        size_t i = 0;
        while (i < s.size() && (std::isdigit((unsigned char)s[i]) || s[i] == '.')) i++;
        try {
            double num = std::stod(s.substr(0, i));
            std::string unit = s.substr(i);
            if (unit == "kb" || unit == "KB") return (size_t)(num * 1024);
            if (unit == "mb" || unit == "MB" || unit.empty()) return (size_t)(num * 1024 * 1024);
            if (unit == "gb" || unit == "GB") return (size_t)(num * 1024 * 1024 * 1024);
            return (size_t)num;
        } catch (...) {
            return 32ull * 1024ull * 1024ull;
        }
    }
};

struct ApplicationConfig {
    std::string model_path;
    std::string embedding_model_path;
    std::string perf_mode = "hybrid";
    std::string system_prompt;
    std::vector<int> cpu_prefill;
    std::vector<int> cpu_gen;
    agent::runtime::ContextConfig     context;
    agent::runtime::SamplerConfig     sampler;
    agent::runtime::GenerationConfig  generation;
    agent::runtime::ChatTemplateConfig chat_tmpl;
    
    // BARU: kontrol loading LLM
    agent::runtime::ModelLoadMode llm_load_mode = agent::runtime::ModelLoadMode::Mmap;
    agent::runtime::LazyMode      llm_lazy_mode = agent::runtime::LazyMode::On;
    
    // Metadata (untuk tracking config source)
    size_t ram_headroom_kb = 200 * 1024;
    CacheBudgetConfig cache;
    InjectionConfig injection;
    std::string config_source = "default";
    std::string role_name = "";
    
    static ApplicationConfig default_for_qwen3_0_6b(int n_ctx, int n_threads) {
        ApplicationConfig cfg;
        cfg.context.n_ctx       = static_cast<uint32_t>(n_ctx);
        cfg.context.n_batch     = 128;
        cfg.context.n_threads   = n_threads;
        cfg.context.chat_tmpl_cfg.enable_thinking  = false;
        cfg.context.chat_tmpl_cfg.reasoning_format = "none";
        cfg.sampler.mode            = agent::runtime::SamplerConfig::Mode::Standard;
        cfg.sampler.temperature     = 0.7f;
        cfg.sampler.top_p           = 0.95f;
        cfg.sampler.top_k           = 40;
        cfg.sampler.min_p           = 0.10f;
        cfg.sampler.penalty_last_n  = 128;
        cfg.sampler.penalty_repeat  = 1.50f;
        cfg.sampler.penalty_freq    = 0.60f;
        cfg.sampler.penalty_present = 0.50f;
        cfg.generation.grace_tokens            = 100;
        cfg.generation.max_token_repeat_streak = 4;
        cfg.chat_tmpl.enable_thinking  = false;
        cfg.chat_tmpl.reasoning_format = "none";
        return cfg;
    }
    
    // =========================================================================
    // VALIDATION METHOD (BARU)
    // =========================================================================
    bool validate(std::string& error_out) const {
        // Context validation
        if (context.n_ctx == 0 || context.n_ctx > 1048576) {
            error_out = "n_ctx harus antara 1 - 1048576 (dapat: " + 
                        std::to_string(context.n_ctx) + ")";
            return false;
        }
        if (context.n_batch == 0 || context.n_batch > 65536) {
            error_out = "n_batch harus antara 1 - 65536 (dapat: " + 
                        std::to_string(context.n_batch) + ")";
            return false;
        }
        if (context.n_threads <= 0 || context.n_threads > 64) {
            error_out = "n_threads harus antara 1 - 64 (dapat: " + 
                        std::to_string(context.n_threads) + ")";
            return false;
        }
        
        // Sampler validation
        if (sampler.temperature < 0.0f || sampler.temperature > 5.0f) {
            error_out = "temperature harus antara 0.0 - 5.0 (dapat: " + 
                        std::to_string(sampler.temperature) + ")";
            return false;
        }
        if (sampler.top_p < 0.0f || sampler.top_p > 1.0f) {
            error_out = "top_p harus antara 0.0 - 1.0 (dapat: " + 
                        std::to_string(sampler.top_p) + ")";
            return false;
        }
        if (sampler.top_k < 0 || sampler.top_k > 10000) {
            error_out = "top_k harus antara 0 - 10000 (dapat: " + 
                        std::to_string(sampler.top_k) + ")";
            return false;
        }
        if (sampler.min_p < 0.0f || sampler.min_p > 1.0f) {
            error_out = "min_p harus antara 0.0 - 1.0 (dapat: " + 
                        std::to_string(sampler.min_p) + ")";
            return false;
        }
        
        // Generation validation
        if (generation.grace_tokens < 0 || generation.grace_tokens > 1000) {
            error_out = "grace_tokens harus antara 0 - 1000 (dapat: " + 
                        std::to_string(generation.grace_tokens) + ")";
            return false;
        }
        if (generation.max_token_repeat_streak < 1 || 
            generation.max_token_repeat_streak > 100) {
            error_out = "max_token_repeat_streak harus antara 1 - 100 (dapat: " + 
                        std::to_string(generation.max_token_repeat_streak) + ")";
            return false;
        }
        
        error_out = "";
        return true;
    }
};

} // namespace llamaseed