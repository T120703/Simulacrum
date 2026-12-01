#pragma once

#include <memory>
#include <string>
#include <vector>

namespace llamaseed {

class EmbeddingProvider {
public:
    using Ptr = std::shared_ptr<EmbeddingProvider>;
    virtual ~EmbeddingProvider() = default;
    virtual bool initialize(const std::string& model_path) = 0;
    virtual std::vector<float> embed(const std::string& text) = 0;
    virtual std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts) {
        std::vector<std::vector<float>> results;
        results.reserve(texts.size());
        for (const auto& text : texts) results.push_back(embed(text));
        return results;
    }
    virtual int embedding_dimension() const = 0;
    virtual bool is_ready() const = 0;
};

} // namespace llamaseed

// Backward-compat alias until all modules migrate namespace.
namespace rag {
using EmbeddingProvider = llamaseed::EmbeddingProvider;
}
