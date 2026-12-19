#pragma once

#include "machina/options.hpp"
#include "machina/types.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace simulacrum::machina {

enum class LoadStrategy { Lazy, Sequential, Concurrent, Parallel = Concurrent };
inline const char* load_strategy_name(LoadStrategy s) noexcept {
    switch (s) { case LoadStrategy::Lazy: return "lazy"; case LoadStrategy::Sequential: return "sequential"; case LoadStrategy::Concurrent: return "concurrent"; }
    return "lazy";
}
inline LoadStrategy parse_load_strategy(const std::string& s) noexcept {
    if (s == "sequential") return LoadStrategy::Sequential;
    if (s == "concurrent" || s == "parallel") return LoadStrategy::Concurrent;
    return LoadStrategy::Lazy;
}
enum class ExecutionMode { PerSession, Sequential, Pooled };
inline const char* execution_mode_name(ExecutionMode m) noexcept {
    switch (m) { case ExecutionMode::PerSession: return "per_session"; case ExecutionMode::Sequential: return "sequential"; case ExecutionMode::Pooled: return "pooled"; }
    return "per_session";
}
inline ExecutionMode parse_execution_mode(const std::string& s) noexcept {
    if (s == "sequential") return ExecutionMode::Sequential;
    if (s == "pooled") return ExecutionMode::Pooled;
    return ExecutionMode::PerSession;
}
struct SessionConfig {
    enum class EvictionPolicy { LRU, FIFO, None };
    std::string default_session_id = "default";
    size_t max_active_sessions = 3;
    EvictionPolicy eviction = EvictionPolicy::LRU;
    uint32_t idle_timeout_sec = 0;
};
struct DefaultBackendsConfig {
    std::string llm = "llama_cpp", embedding = "llama_cpp", stt = "sherpa_onnx", tts = "sherpa_onnx";
};
struct BatchPoolConfig {
    bool enabled = false;
    uint32_t embedding_batch_size = 16, embedding_coalesce_ms = 2;
    size_t embedding_cache_size = 256;
    uint32_t llm_max_batch_size = 4, llm_coalesce_ms = 8, llm_max_seq_per_context = 4;
};
struct MachinaConfig {
    LoadStrategy load_strategy = LoadStrategy::Lazy;
    ExecutionMode execution_mode = ExecutionMode::PerSession;
    uint32_t max_concurrency = 0, max_queue_size = 0, queue_timeout_ms = 0, max_loaded_models = 0;
    DefaultBackendsConfig default_backends;
    BatchPoolConfig batch_pool;
    SessionConfig session;
    std::string session_cache_path = ".cache/simulacrum/session-cache";
    bool verbose = false;
    BackendConfigMap backends;
    OptionView backend_options(const std::string& name) const {
        const auto it = backends.find(name);
        return OptionView(it == backends.end() ? nullptr : &it->second);
    }
    BackendOptionMap& backend_options(const std::string& name) { return backends[name]; }
};
struct SamplerParams {
    std::string mode = "standard";
    float temperature = 0.6f, top_p = 0.95f, min_p = 0.0f;
    int32_t top_k = 20, penalty_last_n = 64;
    float penalty_repeat = 1.15f, penalty_freq = 0.35f, penalty_present = 0.30f;
    uint32_t seed = 42;
    float mirostat_tau = 5.0f, mirostat_eta = 0.1f, dry_multiplier = 0.8f, dry_base = 1.75f;
    int32_t dry_allowed_length = 2, dry_penalty_last_n = 64;
    float banned_token_bias = -100.0f;
};
struct LlmParams {
    std::string system_prompt, chat_template = "model", thinking_mode = "auto", reasoning_format = "none";
    int32_t max_token_repeat_streak = 4;
    SamplerParams sampler;
};
struct EmbeddingParams { std::string pooling = "auto"; bool normalize = true; int32_t dimensions = 0, batch_size = 16; };
struct SttParams {
    std::string language = "auto", task = "transcribe", decoding_method = "greedy_search";
    int32_t max_active_paths = 4;
    bool enable_vad = false;
    float vad_threshold = 0.5f;
};
struct TtsParams { int32_t default_speaker_id = 0; float default_speed = 1.0f; };
struct ModelConfig {
    Modality modality = Modality::Auto;
    std::string backend = "auto", path;
    bool pin_in_memory = false;
    int32_t threads = 0;
    uint32_t context_length = 0;
    std::string session_id;
    bool persistent_cache = false;
    std::optional<LlmParams> llm;
    std::optional<EmbeddingParams> embedding;
    std::optional<SttParams> stt;
    std::optional<TtsParams> tts;
    BackendConfigMap backends;
    OptionView backend_options(const std::string& name) const {
        const auto it = backends.find(name);
        return OptionView(it == backends.end() ? nullptr : &it->second);
    }
    BackendOptionMap& backend_options(const std::string& name) { return backends[name]; }
    const LlmParams& llm_params() const { static const LlmParams v{}; return llm ? *llm : v; }
    const EmbeddingParams& embedding_params() const { static const EmbeddingParams v{}; return embedding ? *embedding : v; }
    const SttParams& stt_params() const { static const SttParams v{}; return stt ? *stt : v; }
    const TtsParams& tts_params() const { static const TtsParams v{}; return tts ? *tts : v; }
};
MachinaConfig load_machina_config(const std::string& path);
ModelConfig load_model_config(const std::string& path);

} // namespace simulacrum::machina
