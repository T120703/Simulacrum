#pragma once

#include "model/model_manager.hpp"
#include "model/tokenizer.hpp"

#include "llama.h"

#include <atomic>
#include <memory>
#include <string>
#include <vector>

struct llama_context;

namespace simulacrum::engine {

struct ContextConfig {
    uint32_t n_ctx = 4096;
    uint32_t n_batch = 512;
    uint32_t n_ubatch = 512;
    uint32_t n_seq_max = 1;
    int32_t  n_threads = 4;
    int32_t  n_threads_batch = 4;
    bool     embeddings = false;
    bool     offload_kqv = true;
    bool     op_offload = true;
    bool     swa_full = true;
    bool     kv_unified = true;
    bool     no_perf = false;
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
    uint32_t n_rs_seq = 0;
    size_t moe_cache_size = 0;
    std::string flash_attn = "auto";
    std::string pooling = "unspecified";
    std::string type_k = "";
    std::string type_v = "";
};

struct SamplerConfig {
    std::string mode = "standard";
    float temperature = 0.6f;
    int32_t top_k = 20;
    float top_p = 0.95f;
    float min_p = 0.0f;
    uint32_t seed = 42;
    float penalty_repeat = 1.0f;
    float penalty_freq = 0.0f;
    float penalty_present = 0.0f;
    int32_t penalty_last_n = 64;
    float mirostat_tau = 5.0f;
    float mirostat_eta = 0.1f;
    float dry_multiplier = 0.8f;
    float dry_base = 1.75f;
    int32_t dry_allowed_length = 2;
    int32_t dry_penalty_last_n = 64;
    float banned_token_bias = -100.0f;
};

struct GenerationConfig {
    int32_t max_tokens = 256;
};

// Satu token per-sequence untuk 1 panggilan llama_decode pada multi-sequence batch.
struct BatchTokenItem {
    int32_t token = 0;
    int32_t pos = 0;
    int32_t seq_id = 0;
    bool    want_logits = false;
};

class ExecutionContext {
public:
    ExecutionContext(std::shared_ptr<Model> model, const ContextConfig& cfg,
                     const SamplerConfig& scfg, const GenerationConfig& gcfg);
    ~ExecutionContext();

    // KV Cache & State Management
    void clear_kv();
    void reset();
    bool save_state(std::vector<uint8_t>& out) const;
    bool restore_state(const std::vector<uint8_t>& in);

    // LLM Decoding (mendukung auto-chunking jika tokens > n_batch)
    bool decode_tokens(const std::vector<int32_t>& tokens, int32_t pos0 = 0,
                       const std::atomic<bool>* abort_signal = nullptr,
                       const std::atomic<bool>* secondary_abort = nullptr);
    bool prefill(const std::vector<int32_t>& tokens);

    // Multi-sequence batch: satu llama_decode untuk banyak sequence sekaligus.
    bool decode_multi_seq(const std::vector<BatchTokenItem>& items);
    bool remove_seq_kv(int32_t seq_id, int32_t p0 = -1, int32_t p1 = -1);

    // Embedding Decoding (non-chunked, 1 forward pass sequence)
    // Embedding Batch Decoding (multi-sequence dalam 1 forward pass llama_decode)
    int32_t decode_embedding_batch(const std::vector<std::vector<int32_t>>& token_seqs);

    int32_t decode_embedding(const std::vector<int32_t>& tokens);

    // Accessors
    llama_context* raw_ctx() const { return ctx_; }
    llama_context* raw() const { return ctx_; }
    uint32_t n_batch() const { return cfg_.n_batch; }
    uint32_t n_ctx() const { return cfg_.n_ctx; }
    uint32_t n_seq_max() const { return cfg_.n_seq_max; }
    bool kv_unified() const { return cfg_.kv_unified; }

private:
    std::shared_ptr<Model> model_;
    ContextConfig cfg_;
    llama_context* ctx_ = nullptr;
    llama_batch batch_{};
    size_t batch_capacity_ = 0;
};

class SamplerPipeline {
public:
    SamplerPipeline(const SamplerConfig& cfg, const llama_vocab* vocab,
                    const std::string& grammar_gbnf = {}, const std::string& grammar_root = "root",
                    const std::vector<llama_token>& banned_tokens = {});
    ~SamplerPipeline();

    int32_t sample(llama_context* ctx, int32_t idx = -1);
    void accept_prompt(const std::vector<int32_t>& tokens);
    void reset();

private:
    void build_chain(const llama_vocab* vocab, const std::string& grammar_gbnf,
                     const std::string& grammar_root, const std::vector<llama_token>& banned_tokens);
    SamplerConfig cfg_;
    llama_sampler* sampler_ = nullptr;
    std::vector<llama_sampler*> prompt_history_samplers_;
};

} // namespace simulacrum::engine
