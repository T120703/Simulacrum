#include "llama-seed/core/config_loader.hpp"
#include "llama-seed/core/application_config.hpp"
#include <nlohmann/json.hpp>
#include <fstream>
#include <iostream>
#include <filesystem>  // ← FIX: Pindah ke top-level, BUKAN di dalam fungsi

using json = nlohmann::json;
namespace fs = std::filesystem;

namespace llamaseed {

// =============================================================================
// LOAD FROM JSON (Backward Compatible)
// =============================================================================
ApplicationConfig load_config_from_json(const std::string& path, 
                                         int n_ctx_override, 
                                         int n_threads_override) {
    ApplicationConfig cfg = ApplicationConfig::default_for_qwen3_0_6b(2048, 4);
    
    std::ifstream f(path);
    if (f.is_open()) {
        try {
            json j;
            f >> j;
            
            if (j.contains("model")) {
                auto& m = j["model"];
                if (m.contains("path") || m.contains("model_path")) {
                    std::string p = m.contains("model_path") 
                        ? m["model_path"].get<std::string>() 
                        : m["path"].get<std::string>();
                    cfg.model_path = p;
                }
                if (m.contains("embedding_model") || m.contains("embedding_model_path")) {
                    std::string ep = m.contains("embedding_model_path")
                        ? m["embedding_model_path"].get<std::string>()
                        : m["embedding_model"].get<std::string>();
                    cfg.embedding_model_path = ep;
                }
                if (m.contains("n_ctx")) 
                    cfg.context.n_ctx = m["n_ctx"].get<uint32_t>();
                if (m.contains("n_batch")) 
                    cfg.context.n_batch = m["n_batch"].get<int>();
                if (m.contains("n_threads")) {
                    if (m["n_threads"].is_string() && m["n_threads"] == "auto") {
                        cfg.context.n_threads = 4;
                    } else {
                        cfg.context.n_threads = m["n_threads"].get<int>();
                    }
                }
            }
            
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
            }
            
            if (j.contains("generation")) {
                auto& g = j["generation"];
                if (g.contains("grace_tokens")) 
                    cfg.generation.grace_tokens = g["grace_tokens"].get<int>();
                if (g.contains("max_token_repeat_streak")) 
                    cfg.generation.max_token_repeat_streak = g["max_token_repeat_streak"].get<int>();
            }
            
            if (j.contains("performance")) {
                auto& p = j["performance"];
                if (p.contains("mode")) cfg.perf_mode = p["mode"].get<std::string>();
                if (p.contains("cpu_prefill")) {
                    for (auto& v : p["cpu_prefill"]) cfg.cpu_prefill.push_back(v.get<int>());
                }
                if (p.contains("cpu_gen")) {
                    for (auto& v : p["cpu_gen"]) cfg.cpu_gen.push_back(v.get<int>());
                }
            }
            if (j.contains("chat")) {
                auto& c = j["chat"];
                if (c.contains("enable_thinking")) {
                    cfg.context.chat_tmpl_cfg.enable_thinking = c["enable_thinking"].get<bool>();
                    cfg.chat_tmpl.enable_thinking = c["enable_thinking"].get<bool>();
                    if (c.contains("system_prompt")) {
                        cfg.system_prompt = c["system_prompt"].get<std::string>();
                    }
                    
                    // FIX: Configurable reasoning_format (tidak hardcode deepseek)
                    std::string format = "none";
                    if (c.contains("reasoning_format")) {
                        format = c["reasoning_format"].get<std::string>();
                    } else if (c["enable_thinking"].get<bool>()) {
                        format = "deepseek";
                    }
                    cfg.context.chat_tmpl_cfg.reasoning_format = format;
                    cfg.chat_tmpl.reasoning_format = format;
                }
            }
        if (j.contains("cache")) {
            auto& c = j["cache"];
            if (c.contains("max_state_bytes")) {
                if (c["max_state_bytes"].is_string()) {
                    cfg.cache.max_state_bytes = CacheBudgetConfig::parse_size(c["max_state_bytes"].get<std::string>());
                } else if (c["max_state_bytes"].is_number()) {
                    cfg.cache.max_state_bytes = c["max_state_bytes"].get<size_t>();
                }
            }
            if (c.contains("quantization")) {
                std::string q = c["quantization"].get<std::string>();
                cfg.cache.type_k = CacheBudgetConfig::parse_quantization(q);
                cfg.cache.type_v = cfg.cache.type_k;
            }
            if (c.contains("type_k")) {
                if (c["type_k"].is_string()) cfg.cache.type_k = CacheBudgetConfig::parse_quantization(c["type_k"].get<std::string>());
                else if (c["type_k"].is_number()) cfg.cache.type_k = c["type_k"].get<int32_t>();
            }
            if (c.contains("type_v")) {
                if (c["type_v"].is_string()) cfg.cache.type_v = CacheBudgetConfig::parse_quantization(c["type_v"].get<std::string>());
                else if (c["type_v"].is_number()) cfg.cache.type_v = c["type_v"].get<int32_t>();
            }
        }
            
        } catch (const std::exception& e) {
            std::cerr << "[Config] Error parsing " << path << ": " << e.what() << "\n";
        }
    }
    
    // Apply overrides
    if (n_ctx_override > 0) cfg.context.n_ctx = n_ctx_override;
    if (n_threads_override > 0) cfg.context.n_threads = n_threads_override;
    
    return cfg;
}

// =============================================================================
// LOAD FROM HIERARCHY (Llama-Runtime Native)
// =============================================================================
ApplicationConfig load_config_auto(
    const std::string& config_path,
    const std::string& config_root,
    int n_ctx_override,
    int n_threads_override) {
    
    // FIX: filesystem sudah di-include di top-level, bukan di sini
    if (fs::exists(config_path) && fs::is_regular_file(config_path)) {
        // File → gunakan JSON
        return load_config_from_json(config_path, n_ctx_override, n_threads_override);
    } else {
        // Fallback ke default
        std::cerr << "[Config] Path tidak ditemukan: " << config_path 
                  << ", menggunakan default.\n";
        return ApplicationConfig::default_for_qwen3_0_6b(2048, 4);
    }
}

} // namespace llamaseed