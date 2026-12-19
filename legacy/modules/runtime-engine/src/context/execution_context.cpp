#include "context/execution_context.hpp"

#include "llama.h"

#include <algorithm>
#include <stdexcept>
#include <vector>

namespace simulacrum::engine {

ExecutionContext::ExecutionContext(std::shared_ptr<Model> model, const ContextConfig& cfg,
                                 const SamplerConfig& /*scfg*/, const GenerationConfig& /*gcfg*/)
    : model_(std::move(model)), cfg_(cfg) {
    if (!model_ || !model_->raw()) return;
    llama_context_params cparams = llama_context_default_params();
    cparams.n_ctx = cfg.n_ctx;
    cparams.n_batch = cfg.n_batch;
    cparams.n_ubatch = cfg.n_ubatch;
    cparams.n_seq_max = cfg.n_seq_max;
    cparams.n_rs_seq = cfg.n_rs_seq;
    cparams.n_threads = cfg.n_threads;
    cparams.n_threads_batch = cfg.n_threads_batch;
    cparams.embeddings = cfg.embeddings;
    if (cfg.flash_attn == "auto") cparams.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_AUTO;
    else if (cfg.flash_attn == "enabled") cparams.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_ENABLED;
    else if (cfg.flash_attn == "disabled") cparams.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_DISABLED;
    else throw std::runtime_error("unknown flash_attn value: " + cfg.flash_attn);
    if (cfg.pooling == "unspecified") cparams.pooling_type = LLAMA_POOLING_TYPE_UNSPECIFIED;
    else if (cfg.pooling == "none") cparams.pooling_type = LLAMA_POOLING_TYPE_NONE;
    else if (cfg.pooling == "mean") cparams.pooling_type = LLAMA_POOLING_TYPE_MEAN;
    else if (cfg.pooling == "cls") cparams.pooling_type = LLAMA_POOLING_TYPE_CLS;
    else if (cfg.pooling == "last") cparams.pooling_type = LLAMA_POOLING_TYPE_LAST;
    else if (cfg.pooling == "rank") cparams.pooling_type = LLAMA_POOLING_TYPE_RANK;
    else throw std::runtime_error("unknown pooling value: " + cfg.pooling);
    if (cfg.ctx_type == "default") cparams.ctx_type = LLAMA_CONTEXT_TYPE_DEFAULT;
    else if (cfg.ctx_type == "mtp") cparams.ctx_type = LLAMA_CONTEXT_TYPE_MTP;
    else throw std::runtime_error("unknown ctx_type value: " + cfg.ctx_type);
    if (cfg.rope_scaling_type == "unspecified") cparams.rope_scaling_type = LLAMA_ROPE_SCALING_TYPE_UNSPECIFIED;
    else if (cfg.rope_scaling_type == "none") cparams.rope_scaling_type = LLAMA_ROPE_SCALING_TYPE_NONE;
    else if (cfg.rope_scaling_type == "linear") cparams.rope_scaling_type = LLAMA_ROPE_SCALING_TYPE_LINEAR;
    else if (cfg.rope_scaling_type == "yarn") cparams.rope_scaling_type = LLAMA_ROPE_SCALING_TYPE_YARN;
    else if (cfg.rope_scaling_type == "longrope") cparams.rope_scaling_type = LLAMA_ROPE_SCALING_TYPE_LONGROPE;
    else throw std::runtime_error("unknown rope_scaling_type value: " + cfg.rope_scaling_type);
    if (cfg.attention_type == "unspecified") cparams.attention_type = LLAMA_ATTENTION_TYPE_UNSPECIFIED;
    else if (cfg.attention_type == "causal") cparams.attention_type = LLAMA_ATTENTION_TYPE_CAUSAL;
    else if (cfg.attention_type == "non_causal") cparams.attention_type = LLAMA_ATTENTION_TYPE_NON_CAUSAL;
    else throw std::runtime_error("unknown attention_type value: " + cfg.attention_type);
    cparams.rope_freq_base = cfg.rope_freq_base;
    cparams.rope_freq_scale = cfg.rope_freq_scale;
    cparams.yarn_ext_factor = cfg.yarn_ext_factor;
    cparams.yarn_attn_factor = cfg.yarn_attn_factor;
    cparams.yarn_beta_fast = cfg.yarn_beta_fast;
    cparams.yarn_beta_slow = cfg.yarn_beta_slow;
    cparams.yarn_orig_ctx = cfg.yarn_orig_ctx;
    // defrag_thold was removed from llama_context_params in newer llama.cpp;
    // KV cache defragmentation is now handled internally. cfg.defrag_thold is
    // still parsed for config-file backward compatibility but is not applied.
    cparams.moe_cache_size = cfg.moe_cache_size;
    if (!cfg.type_k.empty()) cparams.type_k = static_cast<ggml_type>(std::stoi(cfg.type_k));
    if (!cfg.type_v.empty()) cparams.type_v = static_cast<ggml_type>(std::stoi(cfg.type_v));
    cparams.offload_kqv = cfg.offload_kqv;
    cparams.op_offload = cfg.op_offload;
    cparams.swa_full = cfg.swa_full;
    cparams.kv_unified = cfg.kv_unified;
    cparams.no_perf = cfg.no_perf;

    ctx_ = llama_init_from_model(model_->raw(), cparams);
    if (ctx_) {
        const size_t cap = cfg_.n_batch > 0 ? static_cast<size_t>(cfg_.n_batch) : 512;
        batch_ = llama_batch_init(static_cast<int32_t>(cap), 0, 1);
        if (batch_.token && batch_.pos && batch_.n_seq_id && batch_.seq_id && batch_.logits) {
            batch_capacity_ = cap;
        } else {
            llama_batch_free(batch_);
            batch_ = {};
            batch_capacity_ = 0;
        }
    }
}

ExecutionContext::~ExecutionContext() {
    if (batch_capacity_ > 0) {
        llama_batch_free(batch_);
        batch_ = {};
        batch_capacity_ = 0;
    }
    if (ctx_) {
        llama_free(ctx_);
        ctx_ = nullptr;
    }
}

void ExecutionContext::clear_kv() {
    if (ctx_) {
        llama_memory_clear(llama_get_memory(ctx_), true);
    }
}

void ExecutionContext::reset() {
    clear_kv();
}

bool ExecutionContext::save_state(std::vector<uint8_t>& out) const {
    if (!ctx_) return false;
    size_t sz = llama_state_get_size(ctx_);
    out.resize(sz);
    return llama_state_get_data(ctx_, out.data(), out.size()) == out.size();
}

bool ExecutionContext::restore_state(const std::vector<uint8_t>& in) {
    if (!ctx_ || in.empty()) return false;
    return llama_state_set_data(ctx_, in.data(), in.size()) == in.size();
}

bool ExecutionContext::decode_tokens(const std::vector<int32_t>& tokens, int32_t pos0,
                                     const std::atomic<bool>* abort_signal,
                                     const std::atomic<bool>* secondary_abort) {
    if (!ctx_ || tokens.empty()) return false;

    const size_t max_batch = cfg_.n_batch > 0 ? static_cast<size_t>(cfg_.n_batch) : tokens.size();
    const size_t alloc_size = std::min(tokens.size(), max_batch);

    bool use_local = (alloc_size > batch_capacity_);
    llama_batch local_batch{};
    llama_batch* active_batch = &batch_;

    if (use_local) {
        local_batch = llama_batch_init(static_cast<int32_t>(alloc_size), 0, 1);
        if (!local_batch.token || !local_batch.pos || !local_batch.n_seq_id ||
            !local_batch.seq_id || !local_batch.logits) {
            llama_batch_free(local_batch);
            return false;
        }
        active_batch = &local_batch;
    }

    size_t offset = 0;
    bool ok = true;

    while (offset < tokens.size()) {
        if ((abort_signal && abort_signal->load(std::memory_order_relaxed)) ||
            (secondary_abort && secondary_abort->load(std::memory_order_relaxed))) {
            ok = false;
            break;
        }

        const size_t chunk_size = std::min(tokens.size() - offset, max_batch);

        for (size_t i = 0; i < chunk_size; ++i) {
            const size_t global_idx = offset + i;
            active_batch->token[i]     = static_cast<llama_token>(tokens[global_idx]);
            active_batch->pos[i]       = pos0 + static_cast<int32_t>(global_idx);
            active_batch->n_seq_id[i]  = 1;
            active_batch->seq_id[i][0] = 0;
            active_batch->logits[i]    = (global_idx + 1 == tokens.size());
        }
        active_batch->n_tokens = static_cast<int32_t>(chunk_size);

        if (llama_decode(ctx_, *active_batch) != 0) {
            ok = false;
            break;
        }

        offset += chunk_size;
    }

    if (use_local) {
        llama_batch_free(local_batch);
    }

    return ok;
}

bool ExecutionContext::prefill(const std::vector<int32_t>& tokens) {
    return decode_tokens(tokens, 0);
}

bool ExecutionContext::remove_seq_kv(int32_t seq_id, int32_t p0, int32_t p1) {
    if (!ctx_) return false;
    return llama_memory_seq_rm(
        llama_get_memory(ctx_),
        static_cast<llama_seq_id>(seq_id),
        static_cast<llama_pos>(p0),
        static_cast<llama_pos>(p1));
}

bool ExecutionContext::decode_multi_seq(const std::vector<BatchTokenItem>& items) {
    if (!ctx_ || items.empty()) return false;
    if (items.size() > static_cast<size_t>(std::max<uint32_t>(1, cfg_.n_batch))) return false;

    bool use_local = (items.size() > batch_capacity_);
    llama_batch local_batch{};
    llama_batch* active_batch = &batch_;

    if (use_local) {
        local_batch = llama_batch_init(static_cast<int32_t>(items.size()), 0, 1);
        if (!local_batch.token || !local_batch.pos || !local_batch.n_seq_id ||
            !local_batch.seq_id || !local_batch.logits) {
            llama_batch_free(local_batch);
            return false;
        }
        active_batch = &local_batch;
    }

    for (size_t i = 0; i < items.size(); ++i) {
        active_batch->token[i]     = static_cast<llama_token>(items[i].token);
        active_batch->pos[i]       = static_cast<llama_pos>(items[i].pos);
        active_batch->n_seq_id[i]  = 1;
        active_batch->seq_id[i][0] = static_cast<llama_seq_id>(items[i].seq_id);
        active_batch->logits[i]    = items[i].want_logits ? 1 : 0;
    }
    active_batch->n_tokens = static_cast<int32_t>(items.size());

    const bool ok = (llama_decode(ctx_, *active_batch) == 0);
    if (use_local) llama_batch_free(local_batch);
    return ok;
}

int32_t ExecutionContext::decode_embedding_batch(
        const std::vector<std::vector<int32_t>>& token_seqs) {
    if (!ctx_ || token_seqs.empty()) return -1;
    const uint32_t max_seq = std::max<uint32_t>(1, cfg_.n_seq_max);
    if (token_seqs.size() > max_seq) return -3;

    size_t total_tokens = 0;
    for (const auto& seq : token_seqs) {
        if (seq.empty()) return -1;
        total_tokens += seq.size();
    }
    if (total_tokens == 0 || total_tokens > batch_capacity_ || total_tokens > cfg_.n_ctx) {
        return -2;
    }

    clear_kv();

    const bool use_local = (total_tokens > batch_capacity_);
    llama_batch local_batch{};
    llama_batch* active_batch = &batch_;

    if (use_local) {
        local_batch = llama_batch_init(static_cast<int32_t>(total_tokens), 0, 1);
        if (!local_batch.token || !local_batch.pos || !local_batch.n_seq_id ||
            !local_batch.seq_id || !local_batch.logits) {
            llama_batch_free(local_batch);
            return -1;
        }
        active_batch = &local_batch;
    }

    size_t idx = 0;
    for (size_t s = 0; s < token_seqs.size(); ++s) {
        const auto& seq = token_seqs[s];
        for (size_t p = 0; p < seq.size(); ++p) {
            active_batch->token[idx]     = static_cast<llama_token>(seq[p]);
            active_batch->pos[idx]       = static_cast<llama_pos>(p);
            active_batch->n_seq_id[idx]  = 1;
            active_batch->seq_id[idx][0] = static_cast<llama_seq_id>(s);
            active_batch->logits[idx]    = 1;
            ++idx;
        }
    }
    active_batch->n_tokens = static_cast<int32_t>(total_tokens);

    const int32_t decode_status = llama_decode(ctx_, *active_batch);

    if (use_local) {
        llama_batch_free(local_batch);
    }

    return decode_status;
}

int32_t ExecutionContext::decode_embedding(const std::vector<int32_t>& tokens) {
    if (!ctx_ || tokens.empty()) return -1;
    if (tokens.size() > cfg_.n_batch) return -2;

    clear_kv();

    bool use_local = (tokens.size() > batch_capacity_);
    llama_batch local_batch{};
    llama_batch* active_batch = &batch_;

    if (use_local) {
        local_batch = llama_batch_init(static_cast<int32_t>(tokens.size()), 0, 1);
        if (!local_batch.token || !local_batch.pos || !local_batch.n_seq_id ||
            !local_batch.seq_id || !local_batch.logits) {
            llama_batch_free(local_batch);
            return -1;
        }
        active_batch = &local_batch;
    }

    for (size_t i = 0; i < tokens.size(); ++i) {
        active_batch->token[i]     = static_cast<llama_token>(tokens[i]);
        active_batch->pos[i]       = static_cast<int32_t>(i);
        active_batch->n_seq_id[i]  = 1;
        active_batch->seq_id[i][0] = 0;
        active_batch->logits[i]    = 1;
    }
    active_batch->n_tokens = static_cast<int32_t>(tokens.size());

    const int32_t decode_status = llama_decode(ctx_, *active_batch);

    if (use_local) {
        llama_batch_free(local_batch);
    }

    return decode_status;
}

// ======================== SamplerPipeline ========================

SamplerPipeline::SamplerPipeline(const SamplerConfig& cfg, const llama_vocab* vocab,
                                 const std::string& grammar_gbnf, const std::string& grammar_root,
                                 const std::vector<llama_token>& banned_tokens)
    : cfg_(cfg) {
    try {
        build_chain(vocab, grammar_gbnf, grammar_root, banned_tokens);
    } catch (...) {
        if (sampler_) {
            llama_sampler_free(sampler_);
            sampler_ = nullptr;
        }
        throw;
    }
}

SamplerPipeline::~SamplerPipeline() {
    if (sampler_) llama_sampler_free(sampler_);
}

void SamplerPipeline::build_chain(const llama_vocab* vocab, const std::string& grammar_gbnf,
                                  const std::string& grammar_root,
                                  const std::vector<llama_token>& banned_tokens) {
    auto params = llama_sampler_chain_default_params();
    sampler_ = llama_sampler_chain_init(params);
    if (!sampler_) throw std::runtime_error("failed to initialize sampler chain");

    auto add = [this](llama_sampler* sampler) {
        if (!sampler) throw std::runtime_error("failed to initialize a sampler component");
        llama_sampler_chain_add(sampler_, sampler);
    };

    if (!banned_tokens.empty()) {
        if (!vocab) throw std::runtime_error("token bans require a model vocabulary");
        std::vector<llama_logit_bias> biases;
        biases.reserve(banned_tokens.size());
        for (const auto token : banned_tokens) biases.push_back({token, cfg_.banned_token_bias});
        add(llama_sampler_init_logit_bias(llama_vocab_n_tokens(vocab),
            static_cast<int32_t>(biases.size()), biases.data()));
    }

    if (cfg_.mode == "standard" &&
        (cfg_.penalty_repeat != 1.0f || cfg_.penalty_freq != 0.0f || cfg_.penalty_present != 0.0f)) {
        auto* penalties = llama_sampler_init_penalties(llama_vocab_n_tokens(vocab), cfg_.penalty_last_n,
            cfg_.penalty_repeat, cfg_.penalty_freq, cfg_.penalty_present);
        add(penalties);
        prompt_history_samplers_.push_back(penalties);
    }

    if (!grammar_gbnf.empty()) {
        if (!vocab) throw std::runtime_error("grammar requires a model vocabulary");
        if (grammar_root.empty()) throw std::runtime_error("grammar_root must not be empty");
        add(llama_sampler_init_grammar(vocab, grammar_gbnf.c_str(), grammar_root.c_str()));
    }

    if (cfg_.mode == "greedy") {
        add(llama_sampler_init_greedy());
    } else if (cfg_.mode == "mirostat_v2") {
        add(llama_sampler_init_mirostat_v2(cfg_.seed, cfg_.mirostat_tau, cfg_.mirostat_eta));
    } else if (cfg_.mode == "dry") {
        add(llama_sampler_init_top_k(cfg_.top_k));
        add(llama_sampler_init_top_p(cfg_.top_p, 1));
        if (cfg_.min_p > 0.0f) add(llama_sampler_init_min_p(cfg_.min_p, 1));
        auto* dry = llama_sampler_init_dry(vocab, cfg_.dry_multiplier, cfg_.dry_base,
            cfg_.dry_allowed_length, cfg_.dry_penalty_last_n < 0 ? 0 : cfg_.dry_penalty_last_n,
            nullptr, 0);
        add(dry);
        prompt_history_samplers_.push_back(dry);
        add(llama_sampler_init_dist(cfg_.seed));
    } else if (cfg_.mode == "standard") {
        add(llama_sampler_init_top_k(cfg_.top_k));
        add(llama_sampler_init_top_p(cfg_.top_p, 1));
        if (cfg_.min_p > 0.0f) add(llama_sampler_init_min_p(cfg_.min_p, 1));
        add(llama_sampler_init_temp(cfg_.temperature));
        add(llama_sampler_init_dist(cfg_.seed));
    } else {
        throw std::runtime_error("unknown sampler mode: " + cfg_.mode);
    }
}

int32_t SamplerPipeline::sample(llama_context* ctx, int32_t idx) {
    if (!ctx || !sampler_) return -1;
    const llama_token token = llama_sampler_sample(sampler_, ctx, idx);
    return token;
}

void SamplerPipeline::accept_prompt(const std::vector<int32_t>& tokens) {
    for (const auto token : tokens) {
        for (auto* sampler : prompt_history_samplers_) {
            llama_sampler_accept(sampler, static_cast<llama_token>(token));
        }
    }
}

void SamplerPipeline::reset() {
    if (sampler_) llama_sampler_reset(sampler_);
}

} // namespace simulacrum::engine
