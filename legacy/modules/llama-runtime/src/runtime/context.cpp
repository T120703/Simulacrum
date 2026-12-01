#include "runtime/context.hpp"
#include <algorithm>
#include <stdexcept>
#include <chrono>
#include <cmath>

namespace agent::runtime {

ExecutionContext::ExecutionContext(std::shared_ptr<LlamaModel> model,
                                   const ContextConfig& ctx_cfg,
                                   const SamplerConfig& smp_cfg,
                                   const GenerationConfig& gen_cfg,
                                   const ChatTemplateConfig& chat_tmpl_cfg)
    : model_(std::move(model)),
      ctx_cfg_(ctx_cfg),
      sampler_(smp_cfg),
      gen_cfg_(gen_cfg),
      chat_tmpl_cfg_(chat_tmpl_cfg) {
    if (!model_) {
        throw std::invalid_argument("Model tidak boleh bernilai nullptr");
    }
    init_context();
}

ExecutionContext::~ExecutionContext() {
    cleanup();
}

void ExecutionContext::init_context() {
    llama_context_params cparams = llama_context_default_params();

    // Basic
    cparams.n_ctx           = ctx_cfg_.n_ctx;
    cparams.n_batch         = ctx_cfg_.n_batch;
    cparams.n_ubatch        = ctx_cfg_.n_ubatch;
    cparams.n_seq_max       = ctx_cfg_.n_seq_max;
    cparams.n_threads       = ctx_cfg_.n_threads;
    cparams.n_threads_batch = ctx_cfg_.n_threads_batch;
    cparams.embeddings      = ctx_cfg_.embeddings;

    // Offload & perf
    cparams.offload_kqv     = ctx_cfg_.offload_kqv;
    cparams.op_offload      = ctx_cfg_.op_offload;
    cparams.swa_full        = ctx_cfg_.swa_full;
    cparams.kv_unified      = ctx_cfg_.kv_unified;
    cparams.no_perf         = ctx_cfg_.no_perf;

    // ✅ FIX BUG #1: flash_attn sekarang benar-benar di-apply!
    cparams.flash_attn_type = static_cast<llama_flash_attn_type>(ctx_cfg_.flash_attn_type);

    // Attention, Pooling, Context Type
    if (ctx_cfg_.attention_type != AttentionType::Unspecified) {
        cparams.attention_type = static_cast<enum llama_attention_type>(ctx_cfg_.attention_type);
    }
    if (ctx_cfg_.pooling_type != PoolingType::Unspecified) {
        cparams.pooling_type = static_cast<enum llama_pooling_type>(ctx_cfg_.pooling_type);
    }
    cparams.ctx_type = static_cast<llama_context_type>(ctx_cfg_.ctx_type);

    // RoPE Scaling
    if (ctx_cfg_.rope_scaling_type != RopeScalingType::Unspecified) {
        cparams.rope_scaling_type = static_cast<llama_rope_scaling_type>(ctx_cfg_.rope_scaling_type);
    }
    if (ctx_cfg_.rope_freq_base > 0.0f)  cparams.rope_freq_base  = ctx_cfg_.rope_freq_base;
    if (ctx_cfg_.rope_freq_scale > 0.0f) cparams.rope_freq_scale = ctx_cfg_.rope_freq_scale;

    // YaRN
    if (!std::isnan(ctx_cfg_.yarn_ext_factor))  cparams.yarn_ext_factor  = ctx_cfg_.yarn_ext_factor;
    if (!std::isnan(ctx_cfg_.yarn_attn_factor)) cparams.yarn_attn_factor = ctx_cfg_.yarn_attn_factor;
    if (!std::isnan(ctx_cfg_.yarn_beta_fast))   cparams.yarn_beta_fast   = ctx_cfg_.yarn_beta_fast;
    if (!std::isnan(ctx_cfg_.yarn_beta_slow))   cparams.yarn_beta_slow   = ctx_cfg_.yarn_beta_slow;
    if (ctx_cfg_.yarn_orig_ctx != 0)            cparams.yarn_orig_ctx    = ctx_cfg_.yarn_orig_ctx;

    // KV Cache Quantization (HEMAT RAM!)
    if (ctx_cfg_.type_k >= 0) cparams.type_k = static_cast<ggml_type>(ctx_cfg_.type_k);
    if (ctx_cfg_.type_v >= 0) cparams.type_v = static_cast<ggml_type>(ctx_cfg_.type_v);

    // MoE cache (defrag_thold removed from llama_context_params in newer llama.cpp;
    // KV defragmentation is now internal. ctx_cfg_.defrag_thold stays for config compat.)
    if (ctx_cfg_.moe_cache_size > 0)  cparams.moe_cache_size = ctx_cfg_.moe_cache_size;

    ctx_ = llama_init_from_model(model_->get(), cparams);
    if (!ctx_) {
        throw std::runtime_error("Gagal mengalokasikan llama_context");
    }
    has_logits_ = false;
}

void ExecutionContext::cleanup() {
    if (ctx_) {
        llama_free(ctx_);
        ctx_ = nullptr;
    }
    past_tokens_.clear();
    has_logits_ = false;
}

void ExecutionContext::reconfigure(std::shared_ptr<LlamaModel> new_model,
                                   const ContextConfig& new_ctx_cfg,
                                   const SamplerConfig& new_smp_cfg,
                                   const GenerationConfig& new_gen_cfg,
                                   const ChatTemplateConfig& new_chat_tmpl_cfg) {
    if (!new_model) {
        throw std::invalid_argument("Model baru tidak boleh nullptr");
    }
    cleanup();
    model_         = std::move(new_model);
    ctx_cfg_       = new_ctx_cfg;
    gen_cfg_       = new_gen_cfg;
    chat_tmpl_cfg_ = new_chat_tmpl_cfg;
    sampler_.reconfigure(new_smp_cfg);
    init_context();
}

void ExecutionContext::clear_kv() {
    if (ctx_) {
        llama_memory_clear(llama_get_memory(ctx_), true);
    }
    sampler_.reset();
    past_tokens_.clear();
    has_logits_ = false;
}

bool ExecutionContext::decode_tokens(const std::vector<llama_token>& tokens, int32_t start_pos) {
    if (tokens.empty()) {
        last_decode_time_ms_ = 0.0;
        last_decode_tokens_ = 0;
        return true;
    }
    
    auto t0 = std::chrono::steady_clock::now(); // <-- MULAI TIMER
    
    for (size_t i = 0; i < tokens.size(); i += ctx_cfg_.n_batch) {
        size_t end = std::min(i + static_cast<size_t>(ctx_cfg_.n_batch), tokens.size());
        int32_t batch_size = static_cast<int32_t>(end - i);
        llama_batch batch = llama_batch_init(batch_size, 0, 1);
        for (size_t j = i; j < end; ++j) {
            batch.token[batch.n_tokens]     = tokens[j];
            batch.pos[batch.n_tokens]       = start_pos + static_cast<int32_t>(j);
            batch.n_seq_id[batch.n_tokens]  = 1;
            batch.seq_id[batch.n_tokens][0] = 0;
            batch.logits[batch.n_tokens]    = false;
            batch.n_tokens++;
        }
        batch.logits[batch.n_tokens - 1] = true;
        if (llama_decode(ctx_, batch) != 0) {
            llama_batch_free(batch);
            has_logits_ = false;
            last_decode_time_ms_ = 0.0;
            last_decode_tokens_ = 0;
            return false;
        }
        llama_batch_free(batch);
    }
    
    auto t1 = std::chrono::steady_clock::now(); // <-- SELESAI TIMER
    last_decode_time_ms_ = std::chrono::duration<double, std::milli>(t1 - t0).count();
    last_decode_tokens_ = tokens.size();

    if (start_pos == static_cast<int32_t>(past_tokens_.size())) {
        past_tokens_.insert(past_tokens_.end(), tokens.begin(), tokens.end());
    }
    has_logits_ = true;
    return true;
}

// UBAH: generate() sekarang tidak perlu parameter grace_tokens lagi
std::string ExecutionContext::generate(int32_t max_tokens,
                                       const std::vector<std::string>& stop_strings,
                                       const std::function<void(const std::string& piece)>& on_token,
                                       const std::function<void(const std::string& log)>& on_log,
                                       ExecutionMetrics* metrics,
                                       bool strip_thinking) {
    // 1. PENGAMAN LOGITS
    if (!has_logits_) {
        if (past_tokens_.empty()) {
            throw std::runtime_error("Gagal generate: Konteks kosong dan belum ada prompt yang di-decode.");
        }
        int32_t last_pos = static_cast<int32_t>(past_tokens_.size() - 1);
        llama_batch batch = llama_batch_init(1, 0, 1);
        batch.token[0]     = past_tokens_.back();
        batch.pos[0]       = last_pos;
        batch.n_seq_id[0]  = 1;
        batch.seq_id[0][0] = 0;
        batch.logits[0]    = true;
        batch.n_tokens     = 1;
        if (llama_decode(ctx_, batch) != 0) {
            llama_batch_free(batch);
            throw std::runtime_error("Gagal me-refresh logits token terakhir dari KV cache");
        }
        llama_batch_free(batch);
        has_logits_ = true;
    }

    std::string result;
    auto t_start_gen = std::chrono::steady_clock::now();
    int32_t generated_count = 0;

    // ✅ FIX: Pakai gen_cfg_ internal (bukan parameter)
    int32_t total_budget = max_tokens + gen_cfg_.grace_tokens;
    bool in_grace_period = false;

    llama_token last_sampled_token = -1;
    int token_repeat_streak = 0;

    for (int32_t i = 0; i < total_budget; ++i) {
        if (i == max_tokens) {
            in_grace_period = true;
            if (on_log) on_log("[Context Guard] Kuota " + std::to_string(max_tokens) +
                               " token habis, mengaktifkan bonus +" + std::to_string(gen_cfg_.grace_tokens) +
                               " token toleransi...");
            else std::cout << "\n\033[1;33m[Context Guard] Kuota " << max_tokens
                      << " token habis, mengaktifkan bonus +" << gen_cfg_.grace_tokens
                      << " token toleransi...\033[0m\n";
        }

        llama_token token = sampler_.sample_and_accept(ctx_, -1);

        if (model_->is_eog(token)) break;

        // ✅ FIX: Pakai gen_cfg_.max_token_repeat_streak (bukan hardcoded 4)
        if (token == last_sampled_token) {
            token_repeat_streak++;
            if (token_repeat_streak >= gen_cfg_.max_token_repeat_streak) {
                if (on_log) on_log("[Context Guard] Terdeteksi pengulangan token (" + std::to_string(token) + ")! Memotong generasi darurat.");
                else std::cout << "\n\033[1;31m[Context Guard] Terdeteksi pengulangan token (" 
                          << token << ")! Memotong generasi darurat.\033[0m\n";
                break;
            }
        } else {
            last_sampled_token = token;
            token_repeat_streak = 0;
        }

        std::string piece = model_->token_to_piece(token);
        result += piece;
        generated_count++;

        if (on_token) on_token(piece);

        // Stop strings guard
        bool should_stop = false;
        for (const auto& s : stop_strings) {
            if (s.empty()) continue;
            if (result.find(s) != std::string::npos) {
                should_stop = true;
                break;
            }
        }
        if (should_stop) {
            if (in_grace_period) {
                if (on_log) on_log("[Context Guard] Pemikiran berhasil ditutup rapi di fase toleransi!");
                else std::cout << "\033[1;32m[Context Guard] Pemikiran berhasil ditutup rapi di fase toleransi!\033[0m\n";
            }
            break;
        }

        // Decode token untuk langkah berikutnya
        int32_t pos = static_cast<int32_t>(past_tokens_.size());
        llama_batch batch = llama_batch_init(1, 0, 1);
        batch.token[0]     = token;
        batch.pos[0]       = pos;
        batch.n_seq_id[0]  = 1;
        batch.seq_id[0][0] = 0;
        batch.logits[0]    = true;
        batch.n_tokens     = 1;
        if (llama_decode(ctx_, batch) != 0) {
            llama_batch_free(batch);
            has_logits_ = false;
            break;
        }
        llama_batch_free(batch);
        past_tokens_.push_back(token);
        has_logits_ = true;
    }

    if (generated_count >= total_budget) {
        if (on_log) on_log("[Context Guard Warning] Batas toleransi maksimal (" + std::to_string(total_budget) + " token) terlampaui. Menghentikan generasi paksa!");
        else std::cerr << "\n\033[1;31m[Context Guard Warning] Batas toleransi maksimal ("
                  << total_budget << " token) terlampaui. Menghentikan generasi paksa!\033[0m\n";
    }

    auto t_end_gen = std::chrono::steady_clock::now();
    if (metrics) {
        double elapsed_sec = std::chrono::duration<double>(t_end_gen - t_start_gen).count();
        metrics->gen_tokens     = generated_count;
        metrics->gen_time_ms    = elapsed_sec * 1000.0;
        metrics->generation_tps = elapsed_sec > 0 ? (generated_count / elapsed_sec) : 0.0;
    }

    // ✅ STRIP THINKING MODE TAGS dari hasil akhir ( Qwen3 )
    // Thinking mode Qwen3 menghasilkan format:
    //   <think> [reasoning] </think> [response]
    // Tokenizer merender <think> sebagai invisible dan </think> sebagai <>
    // Jadi output visible: [reasoning] <> [response]
    //
    // Kita perlu membuang:
    //   - content thinking (di depan <>)
    //   - tag <> itu sendiri
    // Hanya simpan response (di belakang >)
    //
    // Format yang dihasilkan:
    //   [reasoning] <> [response]
    //
    // Langkah:
    // 1. Cari <think> (start thinking tag)
    // 2. Cari <> (end thinking tag) setelah <think>
    // 3. Hapus dari <think> sampai <> (inclusive)
    // 4. Simpan yang ada setelah <>
    if (strip_thinking) {
        static const std::string start_thinking_tag = "<think>";
        static const std::string end_thinking_tag = "</think>";
        size_t start_tk = result.find(start_thinking_tag);
        if (start_tk != std::string::npos) {
            size_t end_tk = result.find(end_thinking_tag, start_tk);
            if (end_tk != std::string::npos) {
                size_t strip_pos = end_tk + end_thinking_tag.size();
                result = result.substr(strip_pos);
            }
        }
    }

    return result;
}

size_t ExecutionContext::get_state_size() const {
    return ctx_ ? llama_state_seq_get_size(ctx_, 0) : 0;
}

size_t ExecutionContext::save_state(uint8_t* dst, size_t max_size) const {
    if (!ctx_ || !dst) return 0;
    return llama_state_seq_get_data(ctx_, dst, max_size, 0);
}

size_t ExecutionContext::restore_state(const uint8_t* src, size_t size) {
    if (!ctx_ || !src) return 0;
    clear_kv();
    has_logits_ = false;
    return llama_state_seq_set_data(ctx_, src, size, 0);
}

// Constraint Layer API
void ExecutionContext::set_grammar(const std::string& gbnf, const std::string& root) {
    sampler_.set_grammar(model_->vocab(), gbnf, root);
}
void ExecutionContext::clear_grammar() { sampler_.clear_grammar(); }
void ExecutionContext::ban_tokens(const std::vector<std::string>& tokens) {
    std::vector<llama_token> token_ids;
    for (const auto& t : tokens) {
        auto toks = model_->tokenize(t, false, true);
        token_ids.insert(token_ids.end(), toks.begin(), toks.end());
    }
    sampler_.ban_tokens(token_ids);
}
void ExecutionContext::clear_bans() { sampler_.clear_bans(); }

} // namespace agent::runtime