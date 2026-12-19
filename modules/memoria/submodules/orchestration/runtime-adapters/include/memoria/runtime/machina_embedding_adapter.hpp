#pragma once

#include "memoria/embedding/embedding_adapter.hpp"

#include <memory>

namespace simulacrum::memoria {

// Owns a Machina instance and adapts its embedding API to Memoria's contract.
class MachinaEmbeddingAdapter final : public EmbeddingAdapter {
public:
    MachinaEmbeddingAdapter();
    ~MachinaEmbeddingAdapter() override;

    MachinaEmbeddingAdapter(const MachinaEmbeddingAdapter&) = delete;
    MachinaEmbeddingAdapter& operator=(const MachinaEmbeddingAdapter&) = delete;

    bool initialize(const std::string& config_path) override;
    bool ready() const override;
    int32_t dimension() const override;
    EmbeddingIdentityInfo identity() const override;
    std::vector<float> embed(const std::string& raw_text) override;
    std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace simulacrum::memoria
