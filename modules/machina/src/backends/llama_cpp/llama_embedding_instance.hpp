#pragma once

#include "backends/llama_cpp/llama_context.hpp"
#include "backends/llama_cpp/llama_model_store.hpp"
#include "primitive/driver_spi.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::machina {

class LlamaEmbeddingInstance final : public IModelInstance {
public:
    LlamaEmbeddingInstance(std::shared_ptr<LlamaModel> model,
                          std::unique_ptr<LlamaContext> context,
                          std::string model_id, std::string model_version,
                          int32_t dimension, EmbeddingPooling pooling);
    ~LlamaEmbeddingInstance() override = default;
    Modality modality() const override { return Modality::Embedding; }
    std::string backend_name() const override { return "llama_cpp"; }
    ModelCapabilities capabilities() const override;
    std::string model_id() const override { return model_id_; }
    std::string model_version() const override { return model_version_; }
    int32_t embedding_dimension() const override { return dimension_; }
    EmbeddingPooling embedding_pooling() const override { return pooling_; }
    uint32_t context_size() const override { return context_ ? context_->n_ctx() : 0; }
    OperationStatus execute(const PreparedRequest& req, IEventSink& sink,
                            std::string& err_out) override;
    OperationStatus execute_batch(const std::vector<PreparedSlot>& slots, bool fail_fast,
                                  std::vector<OperationStatus>& item_statuses,
                                  std::vector<std::string>& item_errors) override;
private:
    std::shared_ptr<LlamaModel> model_;
    std::unique_ptr<LlamaContext> context_;
    std::string model_id_;
    std::string model_version_;
    int32_t dimension_ = 0;
    EmbeddingPooling pooling_ = EmbeddingPooling::Unspecified;
};

Result<std::unique_ptr<IModelInstance>> create_llama_embedding_instance(
    std::shared_ptr<LlamaModel> model, const ModelConfig& cfg,
    const LlamaContextConfig& ctx_cfg);

} // namespace simulacrum::machina
