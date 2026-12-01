#pragma once
#include "config/global_config.hpp"
#include "config/role_profile.hpp"
#include "runtime/config.hpp"
#include "cache/cache_manager.hpp"
#include <string>
#include <vector>
#include <unordered_map>

namespace agent::config {

// =========================================================================
// GLOBAL CONFIG (Lengkap - semua domain)
// =========================================================================
struct FullGlobalConfig {
    // General
    size_t      max_active_roles = 3;
    std::string models_dir       = "models/";
    std::string config_dir       = "config";
    std::string cache_dir        = ".cache/prompt_cache";

    // Runtime defaults (akan di-inherit oleh semua role)
    runtime::BackendConfig       backend;
    runtime::ModelConfig         model_defaults;
    runtime::ContextConfig       context_defaults;
    runtime::SamplerConfig       sampler_defaults;
    runtime::GenerationConfig    generation_defaults;
    runtime::ChatTemplateConfig  chat_tmpl_defaults;

    // Cache
    cache::CacheConfig           cache;

    // Sandbox & Telemetry (tetap sama seperti GlobalConfig lama)
    GlobalConfig::Sandbox    sandbox;
    GlobalConfig::Telemetry  telemetry;
};

// =========================================================================
// CONFIG HIERARCHY MANAGER
// =========================================================================
// Hierarki (rendah → tinggi):
//   Level 0: Hardcoded defaults di struct C++
//   Level 1: config/global.json
//   Level 2: config/runtime.json (override field runtime)
//   Level 3: config/<role>/models.json (override per-role)
//
// Field yang TIDAK ADA di level tinggi akan di-INHERIT dari level bawahnya.
// =========================================================================
class ConfigHierarchy {
public:
    // Load seluruh hierarki dari direktori config root
    bool load_from_directory(const std::string& config_root);

    // Getters
    const FullGlobalConfig& global() const { return global_; }
    const RoleProfile& role(const std::string& name) const;
    bool has_role(const std::string& name) const;
    std::vector<std::string> list_roles() const;

private:
    // =========================================================================
    // LOAD STEPS
    // =========================================================================
    bool load_global(const std::string& path);
    bool load_runtime(const std::string& path);
    bool load_role_folder(const std::string& role_dir);

    // =========================================================================
    // PARSING HELPERS (JSON sub-object -> struct)
    // =========================================================================
    static runtime::ModelConfig       parse_model_config(const std::string& json);
    static runtime::ContextConfig     parse_context_config(const std::string& json);
    static runtime::SamplerConfig     parse_sampler_config(const std::string& json);
    static runtime::GenerationConfig  parse_generation_config(const std::string& json);
    static runtime::ChatTemplateConfig parse_chat_template_config(const std::string& json);
    static cache::CacheConfig         parse_cache_config(const std::string& json);

    // =========================================================================
    // MERGE HELPERS (override dst dengan field yang EKSPLISIT di src)
    // =========================================================================
    // Menggunakan sentinel values untuk deteksi "field tidak di-set":
    //   - int/uint: 0 atau -1 (tergantung semantic)
    //   - float: NaN sebagai sentinel
    //   - string: empty
    //   - enum: Unspecified / Auto
    // =========================================================================
    static void merge_model_config(runtime::ModelConfig&       dst,
                                   const runtime::ModelConfig& src);
    static void merge_context_config(runtime::ContextConfig&       dst,
                                     const runtime::ContextConfig& src);
    static void merge_sampler_config(runtime::SamplerConfig&       dst,
                                     const runtime::SamplerConfig& src);
    static void merge_generation_config(runtime::GenerationConfig&       dst,
                                        const runtime::GenerationConfig& src);
    static void merge_chat_template_config(runtime::ChatTemplateConfig&       dst,
                                           const runtime::ChatTemplateConfig& src);

    FullGlobalConfig global_;
    std::unordered_map<std::string, RoleProfile> roles_;
};

} // namespace agent::config