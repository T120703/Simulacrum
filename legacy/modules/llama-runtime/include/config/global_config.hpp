#pragma once
#include "runtime/config.hpp"
#include "cache/cache_manager.hpp"
#include <string>
#include <vector>

namespace agent::config {

struct GlobalConfig {
    // =========================================================================
    // DOMAIN: General
    // =========================================================================
    size_t      max_active_roles = 3;
    std::string models_dir       = "models/";
    std::string config_dir       = "config";      // ← Generalisasi dari hardcoded "config"
    std::string cache_dir        = ".cache/prompt_cache";

    // =========================================================================
    // DOMAIN: Runtime (default untuk SEMUA role kecuali di-override)
    // =========================================================================
    runtime::BackendConfig      backend;
    runtime::ModelConfig        model_defaults;     // ← BARU: default model config
    runtime::ContextConfig      context_defaults;   // ← BARU: default context config
    runtime::SamplerConfig      sampler_defaults;   // ← BARU: default sampler config
    runtime::GenerationConfig   generation_defaults;// ← BARU: default generation config
    runtime::ChatTemplateConfig chat_tmpl_defaults; // ← BARU: default chat template

    // =========================================================================
    // DOMAIN: Cache
    // =========================================================================
    cache::CacheConfig cache;

    // =========================================================================
    // DOMAIN: Sandbox
    // =========================================================================
    struct Sandbox {
        bool                     enabled   = true;
        std::string              workspace = "~/llama-agent-workspace";
        std::vector<std::string> shell_allowed;
        std::vector<std::string> read_denied;
        std::vector<std::string> write_paths;
    } sandbox;

    // =========================================================================
    // DOMAIN: Telemetry
    // =========================================================================
    struct Telemetry {
        bool        enabled   = true;
        std::string dir       = ".llama-agent/log";
        std::string level     = "info";
        int         retention = 30;
    } telemetry;
};

} // namespace agent::config