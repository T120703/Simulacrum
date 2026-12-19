#pragma once

#include "backends/llama_cpp/llama_batch_scheduler.hpp"
#include "backends/llama_cpp/llama_model_store.hpp"
#include "machina/config.hpp"

#include "llama.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::machina {

struct LlamaContextConfig {
    uint32_t n_ctx = 4096, n_batch = 512, n_ubatch = 512, n_seq_max = 1, n_rs_seq = 0;
    int32_t n_threads = 4, n_threads_batch = 4;
    bool embeddings = false, offload_kqv = true, op_offload = true, swa_full = true;
    bool kv_unified = true, no_perf = false;
    std::string ctx_type = "default", rope_scaling_type = "unspecified";
    std::string attention_type = "unspecified", flash_attn = "auto", pooling = "unspecified";
    int32_t type_k = -1, type_v = -1;
    float rope_freq_base = 0.0f, rope_freq_scale = 0.0f, yarn_ext_factor = -1.0f;
    float yarn_attn_factor = 1.0f, yarn_beta_fast = 32.0f, yarn_beta_slow = 1.0f;
    uint32_t yarn_orig_ctx = 0;
    size_t moe_cache_size = 0;
};


class LlamaContext {
public:
    LlamaContext(std::shared_ptr<LlamaModel> model, const LlamaContextConfig& cfg);
    ~LlamaContext();
    LlamaContext(const LlamaContext&) = delete;
    LlamaContext& operator=(const LlamaContext&) = delete;
    void clear_kv();
    bool save_state(std::vector<uint8_t>& out) const;
    bool restore_state(const std::vector<uint8_t>& in);
    bool decode_tokens(const std::vector<int32_t>& tokens, int32_t pos0 = 0,
                       const std::atomic<bool>* abort_a = nullptr,
                       const std::atomic<bool>* abort_b = nullptr,
                       const std::atomic<bool>* abort_c = nullptr);
    bool decode_multi_seq(const std::vector<BatchTokenItem>& items);
    bool remove_seq_kv(int32_t seq_id, int32_t p0 = -1, int32_t p1 = -1);
    int32_t decode_embedding(const std::vector<int32_t>& tokens);
    int32_t decode_embedding_batch(const std::vector<std::vector<int32_t>>& token_seqs);
    llama_context* raw_ctx() const noexcept { return ctx_; }
    uint32_t n_ctx() const noexcept { return actual_n_ctx_; }
    uint32_t n_ctx_seq() const noexcept { return actual_n_ctx_seq_; }
    uint32_t n_batch() const noexcept { return actual_n_batch_; }
    uint32_t n_ubatch() const noexcept { return actual_n_ubatch_; }
    uint32_t n_seq_max() const noexcept { return actual_n_seq_max_; }
    bool kv_unified() const noexcept { return cfg_.kv_unified; }
    bool valid() const noexcept { return ctx_ != nullptr && batch_capacity_ > 0; }
private:
    std::shared_ptr<LlamaModel> model_;
    LlamaContextConfig cfg_;
    llama_context* ctx_ = nullptr;
    llama_batch batch_{};
    size_t batch_capacity_ = 0;
    uint32_t actual_n_ctx_ = 0, actual_n_ctx_seq_ = 0, actual_n_batch_ = 0, actual_n_ubatch_ = 0, actual_n_seq_max_ = 1;
};

class LlamaSamplerPipeline {
public:
    LlamaSamplerPipeline(const SamplerParams& cfg, const llama_vocab* vocab,
                         const std::string& grammar_gbnf = {},
                         const std::string& grammar_root = "root",
                         const std::vector<llama_token>& banned_tokens = {});
    ~LlamaSamplerPipeline();
    LlamaSamplerPipeline(const LlamaSamplerPipeline&) = delete;
    LlamaSamplerPipeline& operator=(const LlamaSamplerPipeline&) = delete;
    int32_t sample(llama_context* ctx, int32_t idx = -1);
    void accept_prompt(const std::vector<int32_t>& tokens);
    void reset();
private:
    void build_chain(const llama_vocab* vocab, const std::string& grammar_gbnf,
                     const std::string& grammar_root,
                     const std::vector<llama_token>& banned_tokens);
    SamplerParams cfg_;
    llama_sampler* sampler_ = nullptr;
    std::vector<llama_sampler*> prompt_history_samplers_;
};

} // namespace simulacrum::machina
