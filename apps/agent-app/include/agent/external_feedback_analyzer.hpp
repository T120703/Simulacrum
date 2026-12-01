#pragma once

#include "agent/debug_logger.hpp"
#include "agent/persona_store.hpp"
#include "agent/persona_trigger_matcher.hpp"
#include "agent/plutchik_emotion.hpp"
#include "memory/embedding_adapter.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace simulacrum::agent {

struct FeedbackAnalyzerConfig {
    float   repeat_question_cosine_threshold  = 0.88f; // dinaikkan dari 0.78 untuk cosine dense
    float   repeat_question_lexical_min       = 0.25f; // dukungan kata minimal saat pakai cosine
    float   repeat_question_lexical_threshold = 0.65f; // fallback saat tanpa embedding
    float   followup_cosine_min               = 0.74f; // dinaikkan dari 0.35 (hindari false positive)
    float   followup_cosine_max               = 0.90f;
    float   followup_lexical_min              = 0.18f; // fallback saat tanpa embedding
    float   followup_hybrid_lexical_min       = 0.08f; // minimal ada irisan kata topik pada mode cosine
    int64_t quick_reply_max_sec               = 10;
    int64_t idle_decay_sec                    = 1800;
};

struct FeedbackAnalysisInput {
    std::string        user_input;
    std::vector<float> user_embedding; // opsional
    std::string        prev_user_text;
    std::vector<float> prev_user_embedding; // opsional
    std::string        prev_assistant_text;
    std::vector<float> prev_assistant_embedding; // opsional
    int64_t            prev_turn_at_ms = 0;
    int64_t            now_ms          = 0;
    std::string        context_flag; // mis. "first_time", "returning_soon", "returning_after_gap"
};

struct ExternalFeedbackReport {
    // Lapis A: deteksi semantik/frase dari persona_triggers
    PersonaTriggerMatchResult trigger_match;

    // Lapis B: sinyal relasional & permukaan antar-giliran
    bool  is_long_pause         = false;
    bool  is_quick_reply        = false;
    bool  is_repeat_question    = false;
    bool  is_followup_engaged   = false;
    float repeat_similarity     = 0.0f;
    float followup_similarity   = 0.0f;
    float surface_arousal_delta = 0.0f;

    // Hasil terpadu siap pakai oleh EmotionStateMachine & PersonaStore
    std::string            resolved_intent_tag = "casual";
    bool                   is_greeting         = false;
    bool                   is_friction         = false;
    EmotionTransitionInput emotion_input;

    // Estimasi S_delayed [0.0..1.0] (siap dipakai Fase 2 Closed-Loop Satisfaction)
    bool  has_delayed_feedback = false;
    float s_delayed            = 0.65f;
};

// Detektor Respon Luar (100% Non-LLM):
// Menggabungkan Lapis A (persona_triggers) + Lapis B (relasional antar-giliran + surface energy)
// untuk menggerakkan EmotionStateMachine Plutchik & memasok S_delayed.
class ExternalFeedbackAnalyzer {
public:
    ExternalFeedbackAnalyzer(const FeedbackAnalyzerConfig& cfg,
                             PersonaStore* store,
                             PersonaTriggerMatcher* matcher,
                             AgentDebugLogger* logger = nullptr);

    void configure(const FeedbackAnalyzerConfig& cfg,
                   PersonaStore* store,
                   PersonaTriggerMatcher* matcher,
                   AgentDebugLogger* logger = nullptr);

    ExternalFeedbackReport analyze(const FeedbackAnalysisInput& input,
                                   memory::MemoryEmbeddingAdapter* embedder = nullptr) const;

    static bool  is_friction_tag(const std::string& tag, float satisfaction_delta);
    static float compute_surface_arousal_delta(const std::string& text);

private:
    FeedbackAnalyzerConfig cfg_;
    PersonaStore*          store_   = nullptr;
    PersonaTriggerMatcher* matcher_ = nullptr;
    AgentDebugLogger*      logger_  = nullptr;
};

} // namespace simulacrum::agent
