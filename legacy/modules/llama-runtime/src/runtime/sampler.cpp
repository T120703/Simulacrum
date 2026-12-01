#include "runtime/sampler.hpp"
#include <stdexcept>
#include <vector>

namespace agent::runtime {

SamplerPipeline::SamplerPipeline(const SamplerConfig& config) : config_(config) {
    build_chain();
}

SamplerPipeline::~SamplerPipeline() {
    if (smpl_) llama_sampler_free(smpl_);
}

void SamplerPipeline::set_grammar(const llama_vocab* vocab, const std::string& gbnf, const std::string& root) {
    vocab_        = vocab;
    grammar_str_  = gbnf;
    grammar_root_ = root;
    build_chain();
}

void SamplerPipeline::clear_grammar() {
    grammar_str_.clear();
    build_chain();
}

void SamplerPipeline::ban_tokens(const std::vector<llama_token>& tokens) {
    banned_tokens_ = tokens;
    build_chain();
}

void SamplerPipeline::clear_bans() {
    banned_tokens_.clear();
    build_chain();
}

void SamplerPipeline::build_chain() {
    if (smpl_) {
        llama_sampler_free(smpl_);
        smpl_ = nullptr;
    }

    llama_sampler_chain_params sparams = llama_sampler_chain_default_params();
    smpl_ = llama_sampler_chain_init(sparams);
    if (!smpl_) {
        throw std::runtime_error("Gagal menginisialisasi llama_sampler_chain");
    }

    // 1. LOGIT BIAS / BAN TOKENS
    if (!banned_tokens_.empty()) {
        std::vector<llama_logit_bias> biases;
        biases.reserve(banned_tokens_.size());
        for (llama_token t : banned_tokens_) {
            // ✅ FIX: pakai config_.banned_token_bias (bukan hardcoded -100.0f)
            biases.push_back({t, config_.banned_token_bias});
        }
        llama_sampler_chain_add(smpl_, llama_sampler_init_logit_bias(
            0, static_cast<int32_t>(biases.size()), biases.data()));
    }

    // 2. GBNF GRAMMAR
    if (!grammar_str_.empty() && vocab_) {
        auto* g_smpl = llama_sampler_init_grammar(vocab_, grammar_str_.c_str(), grammar_root_.c_str());
        if (g_smpl) llama_sampler_chain_add(smpl_, g_smpl);
    }

    // 3. MODE-SPECIFIC SAMPLING
    switch (config_.mode) {
        case SamplerConfig::Mode::Greedy:
            // ✅ NEW: Greedy (argmax) mode
            llama_sampler_chain_add(smpl_, llama_sampler_init_greedy());
            break;

        case SamplerConfig::Mode::MirostatV2:
            // ✅ NEW: Mirostat v2
            llama_sampler_chain_add(smpl_, llama_sampler_init_mirostat_v2(
                config_.seed, config_.mirostat_tau, config_.mirostat_eta));
            break;

        case SamplerConfig::Mode::Dry:
            // ✅ NEW: DRY (Don't Repeat Yourself)
            llama_sampler_chain_add(smpl_, llama_sampler_init_top_k(config_.top_k));
            llama_sampler_chain_add(smpl_, llama_sampler_init_top_p(config_.top_p, 1));
            if (config_.min_p > 0.0f) {
                llama_sampler_chain_add(smpl_, llama_sampler_init_min_p(config_.min_p, 1));
            }
            llama_sampler_chain_add(smpl_, llama_sampler_init_dry(
                vocab_,
                config_.dry_multiplier,
                config_.dry_base,
                config_.dry_allowed_length,
                config_.dry_penalty_last_n >= 0 ? config_.dry_penalty_last_n : 0,
                nullptr, 0));
            llama_sampler_chain_add(smpl_, llama_sampler_init_dist(config_.seed));
            break;

        case SamplerConfig::Mode::Standard:
        default:
            // Standard pipeline
            llama_sampler_chain_add(smpl_, llama_sampler_init_top_k(config_.top_k));
            llama_sampler_chain_add(smpl_, llama_sampler_init_top_p(config_.top_p, 1));
            if (config_.min_p > 0.0f) {
                llama_sampler_chain_add(smpl_, llama_sampler_init_min_p(config_.min_p, 1));
            }

            // ✅ FIX BUG #3: Penalties LENGKAP (repeat, freq, present)
            if (config_.penalty_repeat > 1.0f ||
                config_.penalty_freq > 0.0f ||
                config_.penalty_present > 0.0f) {
                llama_sampler_chain_add(smpl_, llama_sampler_init_penalties(
                    0,
                    config_.penalty_last_n,
                    config_.penalty_repeat,
                    config_.penalty_freq,       // ← FIX: configurable
                    config_.penalty_present));  // ← FIX: configurable
            }

            llama_sampler_chain_add(smpl_, llama_sampler_init_temp(config_.temperature));
            llama_sampler_chain_add(smpl_, llama_sampler_init_dist(config_.seed));
            break;
    }
}

void SamplerPipeline::reset() {
    if (smpl_) llama_sampler_reset(smpl_);
}

llama_token SamplerPipeline::sample_and_accept(llama_context* ctx, int32_t idx) {
    llama_token token = llama_sampler_sample(smpl_, ctx, idx);
    llama_sampler_accept(smpl_, token);
    return token;
}

void SamplerPipeline::reconfigure(const SamplerConfig& config) {
    config_ = config;
    build_chain();
}

} // namespace agent::runtime