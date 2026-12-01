#include "llama-seed/core/application_config.hpp"
#include "llama-seed/core/config_loader.hpp"
#include <nlohmann/json.hpp>
#include <fstream>
#include <iostream>

using json = nlohmann::json;

namespace llamaseed {

// =============================================================================
// FROM JSON (Backward Compatible)
// =============================================================================
ApplicationConfig ApplicationConfig::from_json(const std::string& json_path,
                                                int n_ctx_override,
                                                int n_threads_override) {
    ApplicationConfig cfg = create_default(2048, 4);
    cfg.config_source = "json";
    
    std::ifstream f(json_path);
    if (!f.is_open()) {
        std::cerr << "[Config] File tidak ditemukan: " << json_path 
                  << ", menggunakan default.\n";
        return cfg;
    }
    
    try {
        json j;
        f >> j;
        
        // Model path
        if (j.contains("model")) {
            auto& m = j["model"];
            if (m.contains("path")) {
                cfg.model_path = m["path"].get<std::string>();
            }
            if (m.contains("model_path")) {
                cfg.model_path = m["model_path"].get<std::string>();
            }
            if (m.contains("n_ctx")) {
                cfg.context.n_ctx = m["n_ctx"].get<uint32_t>();
            }
            if (m.contains("n_batch")) {
                cfg.context.n_batch = m["n_batch"].get<uint32_t>();
            }
            if (m.contains("n_threads")) {
                if (m["n_threads"].is_string() && m["n_threads"] == "auto") {
                    cfg.context.n_threads = 4; // Will be resolved by PerformanceController
                } else {
                    cfg.context.n_threads = m["n_threads"].get<int>();
                }
            }
        }
        
        // Sampler
        if (j.contains("sampler")) {
            auto& s = j["sampler"];
            if (s.contains("temperature")) 
                cfg.sampler.temperature = s["temperature"].get<float>();
            if (s.contains("top_p")) 
                cfg.sampler.top_p = s["top_p"].get<float>();
            if (s.contains("top_k")) 
                cfg.sampler.top_k = s["top_k"].get<int>();
            if (s.contains("min_p")) 
                cfg.sampler.min_p = s["min_p"].get<float>();
            if (s.contains("penalty_repeat")) 
                cfg.sampler.penalty_repeat = s["penalty_repeat"].get<float>();
            if (s.contains("penalty_freq")) 
                cfg.sampler.penalty_freq = s["penalty_freq"].get<float>();
            if (s.contains("penalty_present")) 
                cfg.sampler.penalty_present = s["penalty_present"].get<float>();
            if (s.contains("penalty_last_n")) 
                cfg.sampler.penalty_last_n = s["penalty_last_n"].get<int>();
            if (s.contains("mode")) {
                std::string mode_str = s["mode"].get<std::string>();
                if (mode_str == "greedy") 
                    cfg.sampler.mode = agent::runtime::SamplerConfig::Mode::Greedy;
                else if (mode_str == "mirostat_v2") 
                    cfg.sampler.mode = agent::runtime::SamplerConfig::Mode::MirostatV2;
                else if (mode_str == "dry") 
                    cfg.sampler.mode = agent::runtime::SamplerConfig::Mode::Dry;
                else 
                    cfg.sampler.mode = agent::runtime::SamplerConfig::Mode::Standard;
            }
        }
        
        // Generation
        if (j.contains("generation")) {
            auto& g = j["generation"];
            if (g.contains("grace_tokens")) 
                cfg.generation.grace_tokens = g["grace_tokens"].get<int>();
            if (g.contains("max_token_repeat_streak")) 
                cfg.generation.max_token_repeat_streak = g["max_token_repeat_streak"].get<int>();
        }
        
        // Chat Template
        if (j.contains("chat")) {
            auto& c = j["chat"];
            if (c.contains("enable_thinking")) {
                bool thinking = c["enable_thinking"].get<bool>();
                cfg.context.chat_tmpl_cfg.enable_thinking = thinking;
                cfg.chat_tmpl.enable_thinking = thinking;
                
                // ✅ FIX: Configurable reasoning_format (tidak hardcode deepseek)
                std::string format = "none";
                if (c.contains("reasoning_format")) {
                    format = c["reasoning_format"].get<std::string>();
                } else if (thinking) {
                    format = "deepseek"; // Fallback untuk backward compatibility
                }
                cfg.context.chat_tmpl_cfg.reasoning_format = format;
                cfg.chat_tmpl.reasoning_format = format;
            }
        }
        
    } catch (const std::exception& e) {
        std::cerr << "[Config] Error parsing " << json_path << ": " << e.what() << "\n";
    }
    
    // Apply CLI overrides (highest priority)
    if (n_ctx_override > 0) cfg.context.n_ctx = n_ctx_override;
    if (n_threads_override > 0) cfg.context.n_threads = n_threads_override;
    
    return cfg;
}

// =============================================================================
// FROM HIERARCHY (Llama-Runtime Native)
// =============================================================================
ApplicationConfig ApplicationConfig::from_hierarchy(
    const std::string& config_root,
    const std::string& role_name,
    int n_ctx_override,
    int n_threads_override) {
    
    ApplicationConfig cfg = create_default(2048, 4);
    cfg.config_source = "hierarchy";
    cfg.role_name = role_name;
    
    // Load ConfigHierarchy dari llama-runtime
    #include "config/config_hierarchy.hpp"
    
    auto hierarchy = std::make_shared<agent::config::ConfigHierarchy>();
    if (!hierarchy->load_from_directory(config_root)) {
        std::cerr << "[Config] Gagal load hierarchy dari " << config_root 
                  << ", menggunakan default.\n";
        return cfg;
    }
    
    // Merge global defaults
    const auto& global = hierarchy->global();
    cfg.context.n_ctx       = global.context_defaults.n_ctx;
    cfg.context.n_batch     = global.context_defaults.n_batch;
    cfg.context.n_threads   = global.context_defaults.n_threads;
    cfg.sampler.temperature = global.sampler_defaults.temperature;
    cfg.sampler.top_p       = global.sampler_defaults.top_p;
    cfg.sampler.top_k       = global.sampler_defaults.top_k;
    cfg.generation          = global.generation_defaults;
    cfg.chat_tmpl           = global.chat_tmpl_defaults;
    cfg.context.chat_tmpl_cfg = global.chat_tmpl_defaults;
    
    // Override dengan role-specific config jika ada
    if (!role_name.empty() && hierarchy->has_role(role_name)) {
        const auto& profile = hierarchy->role(role_name);
        const auto& mf = profile.manifest;
        
        cfg.model_path = mf.model_cfg.model_path;
        cfg.context    = mf.ctx_cfg;
        cfg.sampler    = mf.smp_cfg;
        cfg.generation = mf.gen_cfg;
        cfg.chat_tmpl  = mf.chat_tmpl_cfg;
        cfg.context.chat_tmpl_cfg = mf.chat_tmpl_cfg;
        
        cfg.config_source = "hierarchy_role";
    }
    
    // Apply CLI overrides
    if (n_ctx_override > 0) cfg.context.n_ctx = n_ctx_override;
    if (n_threads_override > 0) cfg.context.n_threads = n_threads_override;
    
    return cfg;
}

} // namespace llamaseed