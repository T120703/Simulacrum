// modules/runtime-engine/include/runtime-engine/runtime_config.hpp
#pragma once

#include <string>
#include <cstdint>

namespace simulacrum::engine {

struct SessionConfig {
    std::string default_session_id = "default";
    size_t max_active_sessions = 3;
    enum class EvictionPolicy { LRU, FIFO, None };
    EvictionPolicy eviction = EvictionPolicy::LRU;
    uint32_t idle_timeout_sec = 0;
};

struct LlmConfig {
    // Native settings for the Rust open_rknpu2 engine. Kept separate from
    // llama.cpp's context and backend settings because their semantics differ.
    struct OpenRknpu2 {
        uint32_t context_tokens = 0; // 0 = fall back to context.n_ctx; both zero use model limit
        uint32_t prefill_chunk_tokens = 128;
        uint32_t prefill_lanes = 1;
        uint32_t compute_threads = 4;
        uint32_t npu_core_mask = 7;
        uint64_t cpu_affinity_mask = 0xf0;
        bool     autotune_enabled = true;
        std::string tuning_cache_path; // empty = cache beside the model
        uint32_t attention_tile_tokens = 512;
    } open_rknpu2;

    struct Backend {
        std::string plugins_path;
        bool        enable_npu = true;
        bool        verbose_logging = false;
    } backend_options;

    std::string backend = "auto";   // "auto" | "llama_cpp" | ...
    bool        pin_in_memory = false; // true = tidak dieviksi LRU, tetap dihitung di kuota

    struct Model {
        std::string path;
        int32_t     n_gpu_layers = 0;
        int32_t     main_gpu = 0;
        bool        check_tensors = false;
        bool        use_extra_bufts = false;
        bool        vocab_only = false;
        bool        no_host = false;
        bool        no_alloc = false;
        bool        load_mtp = false;
    } model;

    std::string system_prompt;
    std::string chat_template = "model";
    std::string thinking_mode = "auto";
    std::string reasoning_format = "none";
    std::string session_id;
    bool persistent_cache = false;

    struct Context {
        uint32_t n_ctx = 4096;
        uint32_t n_batch = 512;
        uint32_t n_ubatch = 512;
        int32_t  n_threads = 4;
        int32_t  n_threads_batch = 4;
        bool     embeddings = false;
        bool     offload_kqv = true;
        bool     op_offload = true;
        bool     swa_full = true;
        bool     kv_unified = true;
        bool     no_perf = false;
        std::string flash_attn = "auto";
        std::string pooling = "unspecified";
        int32_t type_k = -1;
        int32_t type_v = -1;
        std::string ctx_type = "default";
        std::string rope_scaling_type = "unspecified";
        std::string attention_type = "unspecified";
        float rope_freq_base = 0.0f;
        float rope_freq_scale = 0.0f;
        float yarn_ext_factor = -1.0f;
        float yarn_attn_factor = 1.0f;
        float yarn_beta_fast = 32.0f;
        float yarn_beta_slow = 1.0f;
        uint32_t yarn_orig_ctx = 0;
        float defrag_thold = -1.0f;
        uint32_t n_seq_max = 1;
        uint32_t n_rs_seq = 0;
        size_t moe_cache_size = 0;
    } context;

    struct Sampler {
        std::string mode = "standard";
        float    temperature = 0.6f;
        float    top_p = 0.95f;
        float    min_p = 0.0f;
        int32_t  top_k = 20;
        int32_t  penalty_last_n = 64;
        float    penalty_repeat = 1.15f;
        float    penalty_freq = 0.35f;
        float    penalty_present = 0.30f;
        uint32_t seed = 42;
        float    mirostat_tau = 5.0f;
        float    mirostat_eta = 0.1f;
        float    dry_multiplier = 0.8f;
        float    dry_base = 1.75f;
        int32_t  dry_allowed_length = 2;
        int32_t  dry_penalty_last_n = 64;
        float    banned_token_bias = -100.0f;
    } sampler;

    struct Generation {
        int32_t grace_tokens = 100;
        int32_t max_token_repeat_streak = 4;
    } generation;

    uint32_t resolved_open_rknpu2_context_tokens() const noexcept {
        return open_rknpu2.context_tokens != 0
            ? open_rknpu2.context_tokens
            : context.n_ctx;
    }

};

struct EmbeddingConfig {
    std::string backend = "auto";   // "auto" | "llama_cpp" | ...
    bool        pin_in_memory = false;

    struct Model {
        std::string path;
        uint32_t    n_ctx = 2048;
        uint32_t    n_batch = 128;
        std::string n_threads = "auto";
    } model;

    struct Embedding {
        std::string pooling = "auto";
        bool        normalize = true;
        int32_t     dimensions = 0;
    } embedding;

    struct Processing {
        int32_t batch_size = 16;
    } processing;
};

LlmConfig       load_llm_config(const std::string& path);
EmbeddingConfig load_embedding_config(const std::string& path);

} // namespace simulacrum::engine
