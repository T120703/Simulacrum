#pragma once
#include "intent-recognizer/embedding_adapter.hpp"
#include "intent-recognizer/intent_definition.hpp"
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::intent {

// Klasifikasi teks: prototype embedding per intent + cosine similarity.
// Hanya menangani intent yang punya `examples` (text/hybrid).
class IntentClassifier {
public:
    struct ClassificationOutput {
        std::vector<IntentMatch> matches;
        std::unordered_map<std::string, std::vector<float>> per_clause_scores;
        std::unordered_map<std::string, std::vector<float>> per_clause_raw_scores;
        std::vector<std::vector<ClauseAttentionLink>>       clause_attentions;
    };

    IntentClassifier(EmbeddingAdapter::Ptr adapter,
                     std::shared_ptr<const IntentDefinitionSet> defs);

    // Embed semua examples → prototype (rata-rata, L2-normalized).
    bool build_prototypes(std::string* error_out = nullptr);

    // Top-K kandidat, sorted desc by score. {} bila adapter belum siap /
    // embedding gagal / tidak ada prototype.
    std::vector<IntentMatch> classify(const std::string& text, int top_k) const;
    ClassificationOutput     classify_clauses(const std::vector<ClauseInfo>& clauses, int top_k) const;

    bool   has_prototypes() const { return !prototypes_.empty(); }
    size_t prototype_count() const { return prototypes_.size(); }

    // Persistensi binary dengan validasi fingerprint identitas embedding.
    bool save_prototypes(const std::string& path) const;
    bool load_prototypes(const std::string& path);

    const IntentDefinitionSet& definitions() const { return *defs_; }

private:
    EmbeddingAdapter::Ptr adapter_;
    std::shared_ptr<const IntentDefinitionSet> defs_;
    std::unordered_map<std::string, std::vector<float>> prototypes_;
    std::unordered_map<std::string, std::vector<float>> centered_prototypes_;
    std::unordered_map<std::string, std::vector<float>> negative_prototypes_;
    std::vector<float> center_vector_;

    static float cosine(const std::vector<float>& a, const std::vector<float>& b);
};

} // namespace simulacrum::intent