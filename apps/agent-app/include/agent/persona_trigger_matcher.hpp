#pragma once

#include "agent/debug_logger.hpp"
#include "agent/persona_store.hpp"
#include "intent-injector/embedding_adapter.hpp"
#include "intent-injector/intent_recognizer.hpp"

#include <memory>
#include <optional>
#include <string>

namespace simulacrum::agent {

struct MatchedTrigger {
    bool               matched = false;
    std::string        tag;
    float              confidence = 0.0f;
    PersonaTriggerRule rule;
};

struct PersonaTriggerMatchResult {
    MatchedTrigger intent;
    MatchedTrigger reaction;
    bool           used_embeddings = false;
    double         elapsed_ms      = 0.0;
};

// Membangun matcher dinamis langsung dari tabel persona_triggers di persona.sqlite.
// - Jika EmbeddingAdapter tersedia & ready: memakai IntentRecognizer (centering + negative_examples).
// - Jika tanpa embedding: otomatis fallback ke pencocokan frase batas-kata (word-boundary).
class PersonaTriggerMatcher {
public:
    explicit PersonaTriggerMatcher(PersonaStore* store = nullptr,
                                   AgentDebugLogger* logger = nullptr);

    void configure(PersonaStore* store,
                   intent::EmbeddingAdapter::Ptr embedder,
                   const std::string& proto_cache_path = "",
                   AgentDebugLogger* logger = nullptr);

    // Muat ulang seluruh aturan dari persona_triggers & bangun/muat cache prototype
    bool reload();

    bool is_ready() const noexcept { return loaded_; }
    bool using_embeddings() const noexcept { return recognizer_ != nullptr; }

    // Cocokkan input user ke 1 intent terbaik + 1 reaction terbaik (berdasarkan context_flag)
    PersonaTriggerMatchResult match(const std::string& user_input,
                                    const std::string& context_flag = "") const;

private:
    MatchedTrigger fallback_match_kind(const std::string& lower_input,
                                       const std::string& kind,
                                       const std::string& context_flag) const;
    static std::string rules_signature(const std::vector<PersonaTriggerRule>& rules,
                                       const intent::EmbeddingAdapter::Ptr& embedder);

    PersonaStore*                             store_  = nullptr;
    intent::EmbeddingAdapter::Ptr             embedder_;
    std::string                               proto_cache_path_;
    AgentDebugLogger*                         logger_ = nullptr;
    std::shared_ptr<intent::IntentRecognizer> recognizer_;
    std::vector<PersonaTriggerRule>           cached_rules_;
    bool                                      loaded_ = false;
};

} // namespace simulacrum::agent
