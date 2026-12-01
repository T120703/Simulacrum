#pragma once
#include "llama-seed/core/embedding_provider.hpp"
#include "runtime/model.hpp"
#include "runtime/context.hpp"
#include "runtime/config.hpp"
#include <memory>

namespace llamaseed {

class LlamaEmbeddingProvider : public EmbeddingProvider {
public:
    bool initialize(const std::string& model_path) override;
    std::vector<float> embed(const std::string& text) override;
    std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts) override;
    int embedding_dimension() const override { return n_embd_; }
    bool is_ready() const override { return ready_; }
private:
    std::shared_ptr<agent::runtime::LlamaModel> model_;
    std::unique_ptr<agent::runtime::ExecutionContext> ctx_;
    int n_embd_ = 0;
    bool ready_ = false;
};

} // namespace llamaseed
