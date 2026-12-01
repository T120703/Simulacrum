#pragma once
#include "llama-seed/core/embedding_provider.hpp"
#include <string>
#include <vector>
#include <unordered_map>
#include <memory>

namespace llamaseed {

struct IntentMatch {
    std::string key;
    float score;
    bool operator>(const IntentMatch& other) const { return score > other.score; }
};

class IntentClassifier {
public:
    explicit IntentClassifier(std::shared_ptr<EmbeddingProvider> provider);
    void register_intent(const std::string& key, const std::vector<std::string>& examples);
    void unregister_intent(const std::string& key);
    void clear_intents();
    std::vector<std::string> list_intents() const;
    bool has_intent(const std::string& key) const;
    std::vector<IntentMatch> search(const std::string& query, int top_k = 3);
    bool save(const std::string& path) const;
    bool load(const std::string& path);
    size_t intent_count() const;
    bool empty() const;
private:
    std::shared_ptr<EmbeddingProvider> provider_;
    std::unordered_map<std::string, std::vector<float>> intent_prototypes_;
    std::vector<float> compute_prototype(const std::vector<std::string>& examples);
    float cosine_similarity(const std::vector<float>& a, const std::vector<float>& b) const;
};

} // namespace llamaseed
