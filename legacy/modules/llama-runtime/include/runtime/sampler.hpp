#pragma once
#include "runtime/config.hpp"
#include "llama.h"
#include <string>
#include <vector>

namespace agent::runtime {

class SamplerPipeline {
public:
    explicit SamplerPipeline(const SamplerConfig& config);
    ~SamplerPipeline();

    SamplerPipeline(const SamplerPipeline&) = delete;
    SamplerPipeline& operator=(const SamplerPipeline&) = delete;

    void reset();
    llama_token sample_and_accept(llama_context* ctx, int32_t idx = -1);
    void reconfigure(const SamplerConfig& config);

    // =========================================================================
    // CONSTRAINT LAYER API
    // =========================================================================
    void set_grammar(const llama_vocab* vocab, const std::string& gbnf, const std::string& root = "root");
    void clear_grammar();

    void ban_tokens(const std::vector<llama_token>& tokens);
    void clear_bans();

    llama_sampler* get() const { return smpl_; }

private:
    void build_chain();

    SamplerConfig            config_;
    llama_sampler*           smpl_ = nullptr;
    const llama_vocab*       vocab_ = nullptr;
    std::string              grammar_str_;
    std::string              grammar_root_ = "root";
    std::vector<llama_token> banned_tokens_;
};

} // namespace agent::runtime