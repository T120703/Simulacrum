#pragma once
#include "llama-seed/core/application_config.hpp"
#include <string>

namespace llamaseed {

// =============================================================================
// CONFIG LOADER (Unified API)
// =============================================================================

// Load config dari JSON file (backward compatible)
ApplicationConfig load_config_from_json(
    const std::string& path, 
    int n_ctx_override = 0, 
    int n_threads_override = 0);

// Load config dari hierarchy (llama-runtime native)
ApplicationConfig load_config_from_hierarchy(
    const std::string& config_root,
    const std::string& role_name = "",
    int n_ctx_override = 0,
    int n_threads_override = 0);

// Auto-detect: coba hierarchy dulu, fallback ke JSON
ApplicationConfig load_config_auto(
    const std::string& config_path,
    const std::string& config_root = "config",
    int n_ctx_override = 0,
    int n_threads_override = 0);

} // namespace llamaseed