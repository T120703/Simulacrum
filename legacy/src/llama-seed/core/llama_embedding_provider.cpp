#include "llama-seed/core/llama_embedding_provider.hpp"
#include "runtime/model.hpp"
#include "runtime/context.hpp"
#include "runtime/config.hpp"
#include "llama.h"
#include <algorithm>
#include <cmath>

namespace llamaseed {

bool LlamaEmbeddingProvider::initialize(const std::string& model_path) {
    agent::runtime::ModelConfig mcfg;
    mcfg.model_path = model_path;
    mcfg.n_gpu_layers = 0;
    model_ = agent::runtime::LlamaModel::load_from_file(mcfg);
    if (!model_) return false;

    agent::runtime::ContextConfig ccfg;
    ccfg.n_ctx = 512;
    ccfg.n_batch = 512;
    ccfg.n_ubatch = 512;
    ccfg.embeddings = true;
    ccfg.pooling_type = agent::runtime::PoolingType::Mean;
    ccfg.kv_unified = true;

    ctx_ = std::make_unique<agent::runtime::ExecutionContext>(
        model_, ccfg, agent::runtime::SamplerConfig{}, agent::runtime::GenerationConfig{}, agent::runtime::ChatTemplateConfig{});
    n_embd_ = llama_model_n_embd(model_->get());
    ready_ = true;
    return true;
}

std::vector<float> LlamaEmbeddingProvider::embed(const std::string& text) {
    if (!ready_) return {};
    llama_context* raw = ctx_->raw_ctx();
    auto toks = model_->tokenize(text, true, true);
    if (toks.empty()) return {};
    llama_memory_clear(llama_get_memory(raw), true);
    llama_batch batch = llama_batch_init(toks.size(), 0, 1);
    for (size_t i = 0; i < toks.size(); i++) {
        batch.token[i] = toks[i];
        batch.pos[i] = i;
        batch.n_seq_id[i] = 1;
        batch.seq_id[i][0] = 0;
        batch.logits[i] = 1;
    }
    batch.n_tokens = toks.size();
    if (llama_decode(raw, batch) < 0) { llama_batch_free(batch); return {}; }
    const float* embd = llama_get_embeddings_seq(raw, 0);
    if (!embd) embd = llama_get_embeddings(raw);
    if (!embd) { llama_batch_free(batch); return {}; }
    std::vector<float> out(embd, embd + n_embd_);
    float norm = 0.0f;
    for (float v : out) norm += v*v;
    norm = std::sqrt(norm);
    if (norm > 0) for (float& v : out) v /= norm;
    llama_batch_free(batch);
    return out;
}

std::vector<std::vector<float>> LlamaEmbeddingProvider::embed_batch(const std::vector<std::string>& texts) {
    std::vector<std::vector<float>> r;
    for (auto& t : texts) r.push_back(embed(t));
    return r;
}

} // namespace llamaseed