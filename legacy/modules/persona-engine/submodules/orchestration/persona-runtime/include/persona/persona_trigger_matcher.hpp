#pragma once

#include "intent-recognizer/intent_recognizer.hpp"
#include "persona/embedding_adapter.hpp"
#include "persona/persona_store.hpp"
#include "persona/persona_types.hpp"

#include <memory>
#include <string>
#include <vector>

namespace simulacrum::persona {

struct MatchedTrigger {
    bool               matched    = false;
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

// Matcher dinamis dari tabel persona_triggers di persona.sqlite.
// - Jika EmbeddingAdapter tersedia & ready: memakai IntentRecognizer (centering + negative_examples).
// - Jika tanpa embedding: otomatis fallback ke pencocokan frase batas-kata (word-boundary).
class PersonaTriggerMatcher {
public:
    explicit PersonaTriggerMatcher(PersonaStore* store = nullptr,
                                   PersonaLogSink log_sink = nullptr);

    void configure(PersonaStore* store,
                   EmbeddingAdapter::Ptr embedder,
                   const std::string& proto_cache_path = "",
                   PersonaLogSink log_sink = nullptr);

    bool reload();

    bool is_ready() const noexcept { return loaded_; }
    bool using_embeddings() const noexcept { return recognizer_ != nullptr; }

    PersonaTriggerMatchResult match(const std::string& prompt_text,
                                    const std::string& context_flag = "") const;

private:
    MatchedTrigger fallback_match_kind(const std::string& lower_input,
                                       const std::string& kind,
                                       const std::string& context_flag) const;
    static std::string rules_signature(const std::vector<PersonaTriggerRule>& rules,
                                       const EmbeddingAdapter::Ptr& embedder);

    PersonaStore*                             store_  = nullptr;
    EmbeddingAdapter::Ptr                     embedder_;
    std::string                               proto_cache_path_;
    PersonaLogSink                            log_sink_;
    std::shared_ptr<intent::IntentRecognizer> recognizer_;
    std::vector<PersonaTriggerRule>           cached_rules_;
    bool                                      loaded_ = false;
};

} // namespace simulacrum::persona