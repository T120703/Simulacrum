#include "backends/llama_cpp/llama_context.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace simulacrum::machina {
LlamaContext::LlamaContext(std::shared_ptr<LlamaModel> model, const LlamaContextConfig& cfg)
    : model_(std::move(model)), cfg_(cfg) {
    if (!model_ || !model_->raw()) return;
    auto params = llama_context_default_params();
    params.n_ctx = cfg.n_ctx; params.n_batch = cfg.n_batch; params.n_ubatch = cfg.n_ubatch;
    params.n_seq_max = cfg.n_seq_max; params.n_rs_seq = cfg.n_rs_seq;
    params.n_threads = cfg.n_threads; params.n_threads_batch = cfg.n_threads_batch;
    params.embeddings = cfg.embeddings;
    if (cfg.flash_attn == "auto") params.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_AUTO;
    else if (cfg.flash_attn == "enabled") params.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_ENABLED;
    else if (cfg.flash_attn == "disabled") params.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_DISABLED;
    else throw std::runtime_error("unknown flash_attn value: " + cfg.flash_attn);
    if (cfg.pooling == "unspecified" || cfg.pooling == "auto") params.pooling_type = LLAMA_POOLING_TYPE_UNSPECIFIED;
    else if (cfg.pooling == "none") params.pooling_type = LLAMA_POOLING_TYPE_NONE;
    else if (cfg.pooling == "mean") params.pooling_type = LLAMA_POOLING_TYPE_MEAN;
    else if (cfg.pooling == "cls") params.pooling_type = LLAMA_POOLING_TYPE_CLS;
    else if (cfg.pooling == "last") params.pooling_type = LLAMA_POOLING_TYPE_LAST;
    else if (cfg.pooling == "rank") params.pooling_type = LLAMA_POOLING_TYPE_RANK;
    else throw std::runtime_error("unknown pooling value: " + cfg.pooling);
    if (cfg.ctx_type == "default") params.ctx_type = LLAMA_CONTEXT_TYPE_DEFAULT;
    else if (cfg.ctx_type == "mtp") params.ctx_type = LLAMA_CONTEXT_TYPE_MTP;
    else throw std::runtime_error("unknown ctx_type value: " + cfg.ctx_type);
    if (cfg.rope_scaling_type == "unspecified") params.rope_scaling_type = LLAMA_ROPE_SCALING_TYPE_UNSPECIFIED;
    else if (cfg.rope_scaling_type == "none") params.rope_scaling_type = LLAMA_ROPE_SCALING_TYPE_NONE;
    else if (cfg.rope_scaling_type == "linear") params.rope_scaling_type = LLAMA_ROPE_SCALING_TYPE_LINEAR;
    else if (cfg.rope_scaling_type == "yarn") params.rope_scaling_type = LLAMA_ROPE_SCALING_TYPE_YARN;
    else if (cfg.rope_scaling_type == "longrope") params.rope_scaling_type = LLAMA_ROPE_SCALING_TYPE_LONGROPE;
    else throw std::runtime_error("unknown rope_scaling_type value: " + cfg.rope_scaling_type);
    if (cfg.attention_type == "unspecified") params.attention_type = LLAMA_ATTENTION_TYPE_UNSPECIFIED;
    else if (cfg.attention_type == "causal") params.attention_type = LLAMA_ATTENTION_TYPE_CAUSAL;
    else if (cfg.attention_type == "non_causal") params.attention_type = LLAMA_ATTENTION_TYPE_NON_CAUSAL;
    else throw std::runtime_error("unknown attention_type value: " + cfg.attention_type);
    params.rope_freq_base = cfg.rope_freq_base; params.rope_freq_scale = cfg.rope_freq_scale;
    params.yarn_ext_factor = cfg.yarn_ext_factor; params.yarn_attn_factor = cfg.yarn_attn_factor;
    params.yarn_beta_fast = cfg.yarn_beta_fast; params.yarn_beta_slow = cfg.yarn_beta_slow;
    params.yarn_orig_ctx = cfg.yarn_orig_ctx; params.moe_cache_size = cfg.moe_cache_size;
    if (cfg.type_k >= 0) params.type_k = static_cast<ggml_type>(cfg.type_k);
    if (cfg.type_v >= 0) params.type_v = static_cast<ggml_type>(cfg.type_v);
    params.offload_kqv = cfg.offload_kqv; params.op_offload = cfg.op_offload;
    params.swa_full = cfg.swa_full; params.kv_unified = cfg.kv_unified; params.no_perf = cfg.no_perf;
    ctx_ = llama_init_from_model(model_->raw(), params);
    if (!ctx_) return;
    actual_n_ctx_ = std::max(1u, llama_n_ctx(ctx_));
    const uint32_t seq_ctx = llama_n_ctx_seq(ctx_);
    actual_n_ctx_seq_ = seq_ctx > 0 ? seq_ctx : actual_n_ctx_;
    actual_n_batch_ = std::max(1u, llama_n_batch(ctx_));
    actual_n_ubatch_ = std::max(1u, llama_n_ubatch(ctx_));
    actual_n_seq_max_ = std::max(1u, llama_n_seq_max(ctx_));
    batch_ = llama_batch_init(static_cast<int32_t>(actual_n_batch_), 0, static_cast<int32_t>(actual_n_seq_max_));
    if (batch_.token && batch_.pos && batch_.n_seq_id && batch_.seq_id && batch_.logits) batch_capacity_ = actual_n_batch_;
    else { llama_batch_free(batch_); batch_ = {}; llama_free(ctx_); ctx_ = nullptr; }
}
LlamaContext::~LlamaContext() { if (batch_capacity_) llama_batch_free(batch_); if (ctx_) llama_free(ctx_); }
void LlamaContext::clear_kv() { if (ctx_) llama_memory_clear(llama_get_memory(ctx_), true); }
bool LlamaContext::save_state(std::vector<uint8_t>& out) const {
    if (!ctx_) return false;
    const size_t max_size = llama_state_get_size(ctx_);
    if (max_size == 0) { out.clear(); return false; }
    out.resize(max_size);
    const size_t written = llama_state_get_data(ctx_, out.data(), out.size());
    if (written == 0 || written > max_size) { out.clear(); return false; }
    out.resize(written);
    return true;
}
bool LlamaContext::restore_state(const std::vector<uint8_t>& in) {
    return ctx_ && !in.empty() && llama_state_set_data(ctx_, in.data(), in.size()) == in.size();
}
bool LlamaContext::decode_tokens(const std::vector<int32_t>& tokens, int32_t pos0,
    const std::atomic<bool>* a, const std::atomic<bool>* b, const std::atomic<bool>* c) {
    if (!ctx_ || !batch_capacity_ || tokens.empty()) return false;
    for (size_t offset = 0; offset < tokens.size();) {
        if ((a && a->load(std::memory_order_relaxed)) || (b && b->load(std::memory_order_relaxed)) || (c && c->load(std::memory_order_relaxed))) return false;
        const size_t count = std::min(tokens.size() - offset, batch_capacity_);
        for (size_t i = 0; i < count; ++i) {
            const size_t index = offset + i; batch_.token[i] = static_cast<llama_token>(tokens[index]);
            batch_.pos[i] = pos0 + static_cast<int32_t>(index); batch_.n_seq_id[i] = 1;
            batch_.seq_id[i][0] = 0; batch_.logits[i] = index + 1 == tokens.size();
        }
        batch_.n_tokens = static_cast<int32_t>(count); if (llama_decode(ctx_, batch_) != 0) return false; offset += count;
    }
    return true;
}
bool LlamaContext::decode_multi_seq(const std::vector<BatchTokenItem>& items) {
    if (!ctx_ || items.empty() || items.size() > batch_capacity_) return false;
    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i].seq_id < 0 || static_cast<uint32_t>(items[i].seq_id) >= actual_n_seq_max_) return false;
        batch_.token[i] = static_cast<llama_token>(items[i].token); batch_.pos[i] = items[i].pos;
        batch_.n_seq_id[i] = 1; batch_.seq_id[i][0] = items[i].seq_id; batch_.logits[i] = items[i].want_logits;
    }
    batch_.n_tokens = static_cast<int32_t>(items.size()); return llama_decode(ctx_, batch_) == 0;
}
bool LlamaContext::remove_seq_kv(int32_t seq, int32_t p0, int32_t p1) {
    return ctx_ && llama_memory_seq_rm(llama_get_memory(ctx_), static_cast<llama_seq_id>(seq), static_cast<llama_pos>(p0), static_cast<llama_pos>(p1));
}
int32_t LlamaContext::decode_embedding(const std::vector<int32_t>& tokens) {
    if (!ctx_ || !batch_capacity_ || tokens.empty()) return -1;
    const size_t limit = llama_get_causal_attn(ctx_) ? actual_n_batch_ : std::min(actual_n_batch_, actual_n_ubatch_);
    if (tokens.size() > limit || tokens.size() > actual_n_ctx_seq_ || tokens.size() > actual_n_ctx_) return -2;
    clear_kv();
    for (size_t i = 0; i < tokens.size(); ++i) { batch_.token[i] = tokens[i]; batch_.pos[i] = static_cast<llama_pos>(i); batch_.n_seq_id[i] = 1; batch_.seq_id[i][0] = 0; batch_.logits[i] = 1; }
    batch_.n_tokens = static_cast<int32_t>(tokens.size());
    const bool encoder_only = llama_model_has_encoder(model_->raw()) && !llama_model_has_decoder(model_->raw());
    return encoder_only ? llama_encode(ctx_, batch_) : llama_decode(ctx_, batch_);
}
int32_t LlamaContext::decode_embedding_batch(const std::vector<std::vector<int32_t>>& seqs) {
    if (!ctx_ || !batch_capacity_ || seqs.empty()) return -1;
    if (seqs.size() > actual_n_seq_max_) return -3;
    size_t total = 0;
    for (const auto& seq : seqs) { if (seq.empty()) return -1; if (seq.size() > actual_n_ctx_seq_ || seq.size() > actual_n_ctx_ - std::min<size_t>(total, actual_n_ctx_)) return -2; total += seq.size(); }
    const size_t limit = llama_get_causal_attn(ctx_) ? actual_n_batch_ : std::min(actual_n_batch_, actual_n_ubatch_);
    if (total > limit || total > batch_capacity_ || total > actual_n_ctx_) return -2;
    clear_kv(); size_t index = 0;
    for (size_t s = 0; s < seqs.size(); ++s) for (size_t p = 0; p < seqs[s].size(); ++p) {
        batch_.token[index] = seqs[s][p]; batch_.pos[index] = static_cast<llama_pos>(p);
        batch_.n_seq_id[index] = 1; batch_.seq_id[index][0] = static_cast<llama_seq_id>(s); batch_.logits[index] = 1; ++index;
    }
    batch_.n_tokens = static_cast<int32_t>(total);
    const bool encoder_only = llama_model_has_encoder(model_->raw()) && !llama_model_has_decoder(model_->raw());
    return encoder_only ? llama_encode(ctx_, batch_) : llama_decode(ctx_, batch_);
}

LlamaSamplerPipeline::LlamaSamplerPipeline(const SamplerParams& cfg, const llama_vocab* vocab,
    const std::string& grammar, const std::string& root, const std::vector<llama_token>& banned)
    : cfg_(cfg) { try { build_chain(vocab, grammar, root, banned); } catch (...) { if (sampler_) llama_sampler_free(sampler_); sampler_ = nullptr; throw; } }
LlamaSamplerPipeline::~LlamaSamplerPipeline() { if (sampler_) llama_sampler_free(sampler_); }
void LlamaSamplerPipeline::build_chain(const llama_vocab* vocab, const std::string& grammar,
    const std::string& root, const std::vector<llama_token>& banned) {
    sampler_ = llama_sampler_chain_init(llama_sampler_chain_default_params());
    if (!sampler_) throw std::runtime_error("failed to initialize sampler chain");
    auto add = [this](llama_sampler* sampler) { if (!sampler) throw std::runtime_error("failed to initialize sampler component"); llama_sampler_chain_add(sampler_, sampler); };
    if (!banned.empty()) { if (!vocab) throw std::runtime_error("token bans require vocabulary"); std::vector<llama_logit_bias> biases; for (auto token : banned) biases.push_back({token, cfg_.banned_token_bias}); add(llama_sampler_init_logit_bias(llama_vocab_n_tokens(vocab), static_cast<int32_t>(biases.size()), biases.data())); }
    if (cfg_.mode == "standard" && (cfg_.penalty_repeat != 1 || cfg_.penalty_freq != 0 || cfg_.penalty_present != 0)) { auto* p = llama_sampler_init_penalties(llama_vocab_n_tokens(vocab), cfg_.penalty_last_n, cfg_.penalty_repeat, cfg_.penalty_freq, cfg_.penalty_present); add(p); prompt_history_samplers_.push_back(p); }
    if (!grammar.empty()) { if (!vocab || root.empty()) throw std::runtime_error("grammar requires vocabulary and root"); add(llama_sampler_init_grammar(vocab, grammar.c_str(), root.c_str())); }
    if (cfg_.mode == "greedy") add(llama_sampler_init_greedy());
    else if (cfg_.mode == "mirostat_v2") add(llama_sampler_init_mirostat_v2(cfg_.seed, cfg_.mirostat_tau, cfg_.mirostat_eta));
    else if (cfg_.mode == "dry") { add(llama_sampler_init_top_k(cfg_.top_k)); add(llama_sampler_init_top_p(cfg_.top_p, 1)); if (cfg_.min_p > 0) add(llama_sampler_init_min_p(cfg_.min_p, 1)); auto* dry = llama_sampler_init_dry(vocab, cfg_.dry_multiplier, cfg_.dry_base, cfg_.dry_allowed_length, std::max(0, cfg_.dry_penalty_last_n), nullptr, 0); add(dry); prompt_history_samplers_.push_back(dry); add(llama_sampler_init_dist(cfg_.seed)); }
    else if (cfg_.mode == "standard") { add(llama_sampler_init_top_k(cfg_.top_k)); add(llama_sampler_init_top_p(cfg_.top_p, 1)); if (cfg_.min_p > 0) add(llama_sampler_init_min_p(cfg_.min_p, 1)); add(llama_sampler_init_temp(cfg_.temperature)); add(llama_sampler_init_dist(cfg_.seed)); }
    else throw std::runtime_error("unknown sampler mode: " + cfg_.mode);
}
int32_t LlamaSamplerPipeline::sample(llama_context* ctx, int32_t idx) { return ctx && sampler_ ? llama_sampler_sample(sampler_, ctx, idx) : -1; }
void LlamaSamplerPipeline::accept_prompt(const std::vector<int32_t>& tokens) { for (auto token : tokens) for (auto* sampler : prompt_history_samplers_) llama_sampler_accept(sampler, static_cast<llama_token>(token)); }
void LlamaSamplerPipeline::reset() { if (sampler_) llama_sampler_reset(sampler_); }
} // namespace simulacrum::machina
