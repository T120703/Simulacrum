#pragma once
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::intent {

// Abstraksi embedding. Implementasi utama: RuntimeEmbeddingAdapter.
// Test bisa memakai mock tanpa model nyata.
class EmbeddingAdapter {
public:
    using Ptr = std::shared_ptr<EmbeddingAdapter>;
    virtual ~EmbeddingAdapter() = default;

    virtual bool initialize(const std::string& config_path) = 0;
    virtual bool ready() const = 0;
    virtual int  dimension() const = 0;

    // Fingerprint identitas embedding (model, dimensi, pooling, normalisasi).
    // Dipakai untuk validasi cache prototype.
    virtual std::string identity_fingerprint() const = 0;

    // Mengembalikan {} bila gagal.
    virtual std::vector<float> embed(const std::string& text) = 0;

    virtual std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts) {
        std::vector<std::vector<float>> out;
        out.reserve(texts.size());
        for (const auto& t : texts) out.push_back(embed(t));
        return out;
    }
};

} // namespace simulacrum::intent