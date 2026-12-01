#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::memory {

struct EmbeddingIdentityInfo {
    std::string model_id;
    std::string model_version;
    int32_t     dimension = 0;
    std::string pooling   = "unspecified";
    bool        normalize = true;
    std::string preprocessing_version;

    // Fingerprint deterministik yang dipakai FingerprintGuard
    std::string canonical_string() const {
        return model_id + "|" + model_version + "|" + std::to_string(dimension) +
               "|" + pooling + "|" + (normalize ? "1" : "0") + "|" + preprocessing_version;
    }
};

// Antarmuka abstrak embedding (mendukung RuntimeEmbeddingAdapter & mock test).
class MemoryEmbeddingAdapter {
public:
    using Ptr = std::shared_ptr<MemoryEmbeddingAdapter>;
    virtual ~MemoryEmbeddingAdapter() = default;

    virtual bool initialize(const std::string& config_path) = 0;
    virtual bool ready() const = 0;
    virtual int32_t dimension() const = 0;
    virtual EmbeddingIdentityInfo identity() const = 0;

    // Mengembalikan {} bila gagal.
    virtual std::vector<float> embed(const std::string& text) = 0;

    virtual std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts) {
        std::vector<std::vector<float>> out;
        out.reserve(texts.size());
        for (const auto& t : texts) out.push_back(embed(t));
        return out;
    }
};

} // namespace simulacrum::memory
