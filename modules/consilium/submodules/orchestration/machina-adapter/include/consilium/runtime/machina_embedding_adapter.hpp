#pragma once

#include "consilium/intentio/recognizer/embedding_adapter.hpp"
#include "machina/machina.hpp"

#include <memory>
#include <string>
#include <vector>

namespace simulacrum::consilium::runtime {

class MachinaEmbeddingAdapter final : public intentio::EmbeddingAdapter {
public:
    MachinaEmbeddingAdapter();
    ~MachinaEmbeddingAdapter() override;
    MachinaEmbeddingAdapter(const MachinaEmbeddingAdapter&) = delete;
    MachinaEmbeddingAdapter& operator=(const MachinaEmbeddingAdapter&) = delete;

    bool initialize(const std::string& config_or_model_path) override;
    bool initialize(const machina::ModelConfig& model_cfg,
                    const machina::MachinaConfig& env_cfg = {});
    bool initialize_shared(std::shared_ptr<machina::Machina> shared_machina,
                           const machina::ModelConfig& model_cfg);
    void shutdown();

    bool ready() const override;
    int dimension() const override;
    std::string identity_fingerprint() const override;
    std::vector<float> embed(const std::string& text) override;
    std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace simulacrum::consilium::runtime
