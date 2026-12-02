#pragma once

#include <string>
#include <cstdint>
#include "runtime-engine/runtime_config.hpp"

namespace simulacrum::engine {

enum class LoadStrategy {
    Lazy,
    Sequential,
    Parallel
};

inline const char* load_strategy_name(LoadStrategy s) {
    switch (s) {
        case LoadStrategy::Lazy:       return "lazy";
        case LoadStrategy::Sequential: return "sequential";
        case LoadStrategy::Parallel:   return "parallel";
    }
    return "unknown";
}

inline LoadStrategy parse_load_strategy(const std::string& s) {
    if (s == "sequential") return LoadStrategy::Sequential;
    if (s == "parallel")   return LoadStrategy::Parallel;
    return LoadStrategy::Lazy;
}

enum class ExecutionMode {
    PerSession,  // Paralel antar sesi, serial per sesi (default)
    Sequential,  // 1-per-1 global untuk seluruh engine (hemat RAM/CPU)
    Pooled       // Dibatasi maksimal N slot konkruensi
};

inline const char* execution_mode_name(ExecutionMode m) {
    switch (m) {
        case ExecutionMode::PerSession: return "per_session";
        case ExecutionMode::Sequential: return "sequential";
        case ExecutionMode::Pooled:     return "pooled";
    }
    return "per_session";
}

inline ExecutionMode parse_execution_mode(const std::string& s) {
    if (s == "sequential") return ExecutionMode::Sequential;
    if (s == "pooled")     return ExecutionMode::Pooled;
    return ExecutionMode::PerSession;
}

struct DefaultBackendsConfig {
    std::string llm       = "llama_cpp";
    std::string embedding = "llama_cpp";
    std::string stt       = "sherpa_onnx";
    std::string tts       = "sherpa_onnx";
};

struct BatchPoolConfig {
    bool     enabled                 = false;
    uint32_t embedding_batch_size    = 16;
    uint32_t embedding_coalesce_ms   = 2;
    size_t   embedding_cache_size    = 256;
    uint32_t llm_max_batch_size      = 4;
    uint32_t llm_coalesce_ms         = 8;
    uint32_t llm_max_seq_per_context = 4;
};

struct EngineConfig {
    LoadStrategy load_strategy = LoadStrategy::Lazy;
    ExecutionMode execution_mode = ExecutionMode::PerSession;
    uint32_t max_concurrency = 0;
    uint32_t max_queue_size = 0;
    uint32_t queue_timeout_ms = 0;
    uint32_t max_loaded_models = 0;

    DefaultBackendsConfig default_backends;
    BatchPoolConfig batch_pool;

    std::string load_mode = "auto";
    std::string lazy_mode = "auto";
    std::string session_cache_path = ".cache/simulacrum/session-cache";
    SessionConfig session;
    bool verbose = false;
    std::string backend_plugins_path;
    bool enable_npu = true;
};

EngineConfig load_engine_config(const std::string& path);

} // namespace simulacrum::engine
