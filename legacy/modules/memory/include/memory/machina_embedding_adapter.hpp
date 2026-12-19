#pragma once

#include "memory/embedding_adapter.hpp"

#include <memory>

namespace simulacrum::machina {
class Machina;
struct ModelConfig;
}

namespace simulacrum::memory {

// Owns a Machina instance and adapts its embedding API to MemoryEmbeddingAdapter.
class MachinaEmbeddingAdapter final : public MemoryEmbeddingAdapter {
public:
    MachinaEmbeddingAdapter();
    ~MachinaEmbeddingAdapter() override;

    MachinaEmbeddingAdapter(const MachinaEmbeddingAdapter&) = delete;
    MachinaEmbeddingAdapter& operator=(const MachinaEmbeddingAdapter&) = delete;

    bool initialize(const std::string& embedding_config_path) override;
    bool ready() const override;
    int32_t dimension() const override;
    EmbeddingIdentityInfo identity() const override;
    std::vector<float> embed(const std::string& text) override;
    std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace simulacrum::memory