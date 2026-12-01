#pragma once
#include "runtime/config.hpp"
#include <string>
#include <unordered_map>

namespace agent::config {

struct ModelManifest {
    std::string                       name;
    runtime::ModelConfig              model_cfg;
    runtime::ContextConfig            ctx_cfg;
    runtime::SamplerConfig            smp_cfg;
    runtime::GenerationConfig         gen_cfg;        // ← BARU
    runtime::ChatTemplateConfig       chat_tmpl_cfg;  // ← BARU
    bool                              is_lazy = true;
};

struct RolePrompts {
    std::unordered_map<std::string, std::string> entries;

    std::string get(const std::string& key = "system", const std::string& def = "") const {
        auto it = entries.find(key);
        return it != entries.end() ? it->second : def;
    }
};

// Satu Paket Peran Lengkap
struct RoleProfile {
    std::string   role_name;
    std::string   folder_path;
    ModelManifest manifest;
    RolePrompts   prompts;
};

} // namespace agent::config