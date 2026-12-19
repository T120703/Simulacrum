#pragma once

#include "intent-recognizer/embedding_adapter.hpp"
#include "memory/embedding_adapter.hpp"

#include <algorithm>
#include <list>
#include <mutex>
#include <utility>

namespace simulacrum::agent {

// One model and one LRU shared by intent classification, persona and memory recall.
class CachedEmbeddingAdapter final : public memory::MemoryEmbeddingAdapter, public intent::EmbeddingAdapter {
public:
    explicit CachedEmbeddingAdapter(memory::MemoryEmbeddingAdapter::Ptr backend)
        : backend_(std::move(backend)) {}

    bool initialize(const std::string& path) override {
        std::lock_guard<std::mutex> lock(mutex_);
        entries_.clear();
        return backend_->initialize(path);
    }
    bool ready() const override { return backend_->ready(); }
    int dimension() const override { return backend_->dimension(); }
    memory::EmbeddingIdentityInfo identity() const override { return backend_->identity(); }
    std::string identity_fingerprint() const override { return identity().canonical_string(); }

    std::vector<float> embed(const std::string& text) override {
        if (text.empty()) return {};
        std::lock_guard<std::mutex> lock(mutex_);
        if (const auto* hit = lookup(text)) return *hit;
        auto result = backend_->embed(text);
        remember(text, result);
        return result;
    }

    void clear_cache() {
        std::lock_guard<std::mutex> lock(mutex_);
        entries_.clear();
    }

    std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts) override {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<std::vector<float>> result(texts.size());
        std::vector<std::string> missing;
        std::vector<std::pair<size_t, size_t>> destinations;
        for (size_t i = 0; i < texts.size(); ++i) {
            if (texts[i].empty()) continue;
            if (const auto* hit = lookup(texts[i])) {
                result[i] = *hit;
                continue;
            }
            auto it = std::find(missing.begin(), missing.end(), texts[i]);
            size_t index = static_cast<size_t>(it - missing.begin());
            if (it == missing.end()) missing.push_back(texts[i]);
            destinations.emplace_back(i, index);
        }
        if (!missing.empty()) {
            auto computed = backend_->embed_batch(missing);
            if (computed.size() != missing.size()) return {};
            for (auto [dest, src] : destinations) result[dest] = computed[src];
        }
        // Apply touches in input order, including repeated entries within a batch.
        for (size_t i = 0; i < texts.size(); ++i)
            if (!lookup(texts[i])) remember(texts[i], result[i]);
        return result;
    }

private:
    const std::vector<float>* lookup(const std::string& text) {
        auto it = std::find_if(entries_.begin(), entries_.end(),
                               [&](const auto& entry) { return entry.first == text; });
        if (it == entries_.end()) return nullptr;
        entries_.splice(entries_.begin(), entries_, it);
        return &it->second;
    }
    void remember(const std::string& text, const std::vector<float>& values) {
        if (values.empty()) return;
        entries_.emplace_front(text, values);
        if (entries_.size() > 32) entries_.pop_back();
    }

    memory::MemoryEmbeddingAdapter::Ptr backend_;
    std::mutex mutex_;
    std::list<std::pair<std::string, std::vector<float>>> entries_;
};
}
