#pragma once
#include "runtime/model.hpp"
#include "runtime/sampler.hpp"
#include "runtime/config.hpp"
#include <functional>
#include <iostream> 
#include <memory>
#include <vector>

namespace agent::runtime {

struct ExecutionMetrics {
    int32_t prompt_tokens    = 0;
    double  prompt_time_ms   = 0.0;
    double  prefill_tps      = 0.0;
    int32_t gen_tokens       = 0;
    double  gen_time_ms      = 0.0;
    double  generation_tps   = 0.0;
};

class ExecutionContext {
public:
    // UBAH: Terima semua config domain
    ExecutionContext(std::shared_ptr<LlamaModel> model,
                     const ContextConfig& ctx_cfg,
                     const SamplerConfig& smp_cfg,
                     const GenerationConfig& gen_cfg = {},
                     const ChatTemplateConfig& chat_tmpl_cfg = {});
    ~ExecutionContext();

    ExecutionContext(const ExecutionContext&) = delete;
    ExecutionContext& operator=(const ExecutionContext&) = delete;

    void reconfigure(std::shared_ptr<LlamaModel> new_model,
                     const ContextConfig& new_ctx_cfg,
                     const SamplerConfig& new_smp_cfg,
                     const GenerationConfig& new_gen_cfg = {},
                     const ChatTemplateConfig& new_chat_tmpl_cfg = {});

    void clear_kv();
    bool decode_tokens(const std::vector<llama_token>& tokens, int32_t start_pos);

    // UBAH: generate() sekarang pakai GenerationConfig internal (bukan parameter)
    std::string generate(int32_t max_tokens,
                         const std::vector<std::string>& stop_strings,
                         const std::function<void(const std::string& piece)>& on_token = nullptr,
                         const std::function<void(const std::string& log)>& on_log = nullptr,
                         ExecutionMetrics* metrics = nullptr,
                         bool strip_thinking = true);

    size_t get_state_size() const;
    size_t save_state(uint8_t* dst, size_t max_size) const;
    size_t restore_state(const uint8_t* src, size_t size);

    void append_past_token(llama_token tok) { past_tokens_.push_back(tok); }
    void append_past_tokens(const std::vector<llama_token>& toks) {
        past_tokens_.insert(past_tokens_.end(), toks.begin(), toks.end());
    }

    std::shared_ptr<LlamaModel> model() const { return model_; }
    const std::vector<llama_token>& past_tokens() const { return past_tokens_; }
    size_t token_count() const { return past_tokens_.size(); }
    llama_context* raw_ctx() const { return ctx_; }
    bool has_active_logits() const { return has_logits_; }

    // Constraint Layer API
    void set_grammar(const std::string& gbnf, const std::string& root = "root");
    void clear_grammar();
    void ban_tokens(const std::vector<std::string>& tokens);
    void clear_bans();

// Metrik decode terakhir (untuk prefill prompt)
    double get_last_decode_time_ms() const { return last_decode_time_ms_; }
    size_t get_last_decode_tokens() const { return last_decode_tokens_; }


private:
    void init_context();
    void cleanup();

    std::shared_ptr<LlamaModel> model_;
    ContextConfig               ctx_cfg_;
    SamplerPipeline             sampler_;
    GenerationConfig            gen_cfg_;          // ← BARU
    ChatTemplateConfig          chat_tmpl_cfg_;    // ← BARU
    llama_context*              ctx_ = nullptr;
    std::vector<llama_token>    past_tokens_;
    bool                        has_logits_ = false;
double last_decode_time_ms_ = 0.0;
    size_t last_decode_tokens_ = 0;
};

} // namespace agent::runtime