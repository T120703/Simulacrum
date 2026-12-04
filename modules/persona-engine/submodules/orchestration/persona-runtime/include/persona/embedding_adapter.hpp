#pragma once

#include "intent-recognizer/embedding_adapter.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace simulacrum::persona {

// Antarmuka embedding netral untuk PersonaStore & ExternalFeedbackAnalyzer.
// Bisa diimplementasikan langsung (mis. untuk unit test) atau memakai bridge ke intent::EmbeddingAdapter.
class EmbeddingAdapter {
public:
    using Ptr = std::shared_ptr<EmbeddingAdapter>;
    virtual ~EmbeddingAdapter() = default;

    virtual bool        ready() const                = 0;
    virtual int         dimension() const            = 0;
    virtual std::string identity_fingerprint() const = 0;

    virtual std::vector<float>              embed(const std::string& text) = 0;
    virtual std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts) {
        std::vector<std::vector<float>> out;
        out.reserve(texts.size());
        for (const auto& t : texts) out.push_back(embed(t));
        return out;
    }

    // Opsional: kembalikan adapter intent-injector jika kompatibel agar tidak perlu adapter ganda
    virtual intent::EmbeddingAdapter::Ptr as_intent_adapter() const { return nullptr; }
};

// Bridge dari intent::EmbeddingAdapter (sudah dipakai IntentRecognizer / RuntimeEmbeddingAdapter)
// sehingga aplikasi cukup membuat 1 adapter embedding untuk Intent & Persona sekaligus.
class IntentEmbeddingBridge final : public EmbeddingAdapter {
public:
    explicit IntentEmbeddingBridge(intent::EmbeddingAdapter::Ptr inner)
        : inner_(std::move(inner)) {}

    bool ready() const override {
        return inner_ && inner_->ready();
    }
    int dimension() const override {
        return inner_ ? inner_->dimension() : 0;
    }
    std::string identity_fingerprint() const override {
        return inner_ ? inner_->identity_fingerprint() : std::string();
    }
    std::vector<float> embed(const std::string& text) override {
        return inner_ ? inner_->embed(text) : std::vector<float>{};
    }
    std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts) override {
        return inner_ ? inner_->embed_batch(texts) : std::vector<std::vector<float>>{};
    }
    intent::EmbeddingAdapter::Ptr as_intent_adapter() const override {
        return inner_;
    }

private:
    intent::EmbeddingAdapter::Ptr inner_;
};

// Bridge terbalik: agar mock persona::EmbeddingAdapter di unit test bisa langsung
// dipakai oleh PersonaTriggerMatcher (IntentRecognizer) tanpa duplikasi class mock!
class PersonaToIntentAdapterBridge final : public intent::EmbeddingAdapter {
public:
    explicit PersonaToIntentAdapterBridge(std::shared_ptr<persona::EmbeddingAdapter> inner)
        : inner_(std::move(inner)) {}

    bool initialize(const std::string&) override { return ready(); }
    bool ready() const override { return inner_ && inner_->ready(); }
    int  dimension() const override { return inner_ ? inner_->dimension() : 0; }
    std::string identity_fingerprint() const override {
        return inner_ ? inner_->identity_fingerprint() : std::string();
    }
    std::vector<float> embed(const std::string& text) override {
        return inner_ ? inner_->embed(text) : std::vector<float>{};
    }
    std::vector<std::vector<float>> embed_batch(const std::vector<std::string>& texts) override {
        return inner_ ? inner_->embed_batch(texts) : std::vector<std::vector<float>>{};
    }

private:
    std::shared_ptr<persona::EmbeddingAdapter> inner_;
};

inline EmbeddingAdapter::Ptr wrap_intent_adapter(intent::EmbeddingAdapter::Ptr adapter) {
    if (!adapter) return nullptr;
    return std::make_shared<IntentEmbeddingBridge>(std::move(adapter));
}

inline intent::EmbeddingAdapter::Ptr unwrap_or_wrap_intent_adapter(const EmbeddingAdapter::Ptr& adapter) {
    if (!adapter) return nullptr;
    if (auto direct = adapter->as_intent_adapter()) return direct;
    return std::make_shared<PersonaToIntentAdapterBridge>(adapter);
}

} // namespace simulacrum::persona