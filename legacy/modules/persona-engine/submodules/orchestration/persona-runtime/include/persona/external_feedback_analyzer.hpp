#pragma once

#include "persona/embedding_adapter.hpp"
#include "persona/emotion_model.hpp"
#include "persona/persona_store.hpp"
#include "persona/persona_trigger_matcher.hpp"
#include "persona/persona_types.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace simulacrum::persona {

struct FeedbackAnalyzerConfig {
    float   repeat_question_cosine_threshold  = 0.88f;
    float   repeat_question_lexical_min       = 0.25f;
    float   repeat_question_lexical_threshold = 0.65f;
    float   followup_cosine_min               = 0.74f;
    float   followup_cosine_max               = 0.90f;
    float   followup_lexical_min              = 0.18f;
    float   followup_hybrid_lexical_min       = 0.08f;
    int64_t quick_reply_max_sec               = 10;
    int64_t idle_decay_sec                    = 1800;
    size_t  default_window_messages           = 6;
};

struct FeedbackAnalysisInput {
    // Mendukung 1 pesan tunggal ATAU jendela riwayat percakapan (user/assistant/system/tool)
    std::vector<PromptMessage> messages;
    size_t                     max_window_messages = 0; // 0 = pakai config.default_window_messages

    // Shortcut backward-compatible jika caller hanya mengisi 1 teks prompt
    std::string        prompt_text;
    std::string        prompt_role = "user";
    std::vector<float> prompt_embedding;

    // Fallback riwayat stateful (dipakai bila messages hanya berisi 1 pesan)
    std::string        prev_user_text;
    std::vector<float> prev_user_embedding;
    std::string        prev_assistant_text;
    std::vector<float> prev_assistant_embedding;
    int64_t            prev_turn_at_ms = 0;

    int64_t              now_ms = 0;
    std::string          context_flag;
    std::optional<float> explicit_satisfaction;
};

struct ExternalFeedbackReport {
    // Fokus pesan yang dievaluasi dari prompt/jendela
    std::string focus_role;
    std::string focus_text;
    size_t      evaluated_window_size = 0;

    // Lapis A: deteksi semantik/frase dari persona_triggers
    PersonaTriggerMatchResult trigger_match;

    // Lapis B: sinyal relasional antar-giliran & surface energy cues
    bool  is_long_pause         = false;
    bool  is_quick_reply        = false;
    bool  is_repeat_question    = false;
    bool  is_followup_engaged   = false;
    float repeat_similarity     = 0.0f;
    float followup_similarity   = 0.0f;
    float surface_arousal_delta = 0.0f;

    // Hasil terpadu (model-agnostik) untuk EmotionModel & PersonaStore
    std::string      resolved_intent_tag = "casual";
    bool             is_greeting         = false;
    bool             is_friction         = false;
    EmotionStepInput emotion_input;

    // Estimasi S_delayed [0.0..1.0] untuk evaluasi balasan sebelumnya
    bool  has_delayed_feedback = false;
    float s_delayed            = 0.65f;
};

// Detektor Respon Luar (100% Non-LLM, model-agnostik, mendukung single prompt maupun history window).
class ExternalFeedbackAnalyzer {
public:
    ExternalFeedbackAnalyzer() = default;
    ExternalFeedbackAnalyzer(const FeedbackAnalyzerConfig& cfg,
                             PersonaStore* store,
                             PersonaTriggerMatcher* matcher,
                             PersonaLogSink log_sink = nullptr);

    void configure(const FeedbackAnalyzerConfig& cfg,
                   PersonaStore* store,
                   PersonaTriggerMatcher* matcher,
                   PersonaLogSink log_sink = nullptr);

    ExternalFeedbackReport analyze(const FeedbackAnalysisInput& input,
                                   EmbeddingAdapter* embedder = nullptr) const;

    static bool  is_friction_tag(const std::string& tag, float satisfaction_delta);
    static float compute_surface_arousal_delta(const std::string& text);

private:
    FeedbackAnalyzerConfig cfg_;
    PersonaStore*          store_   = nullptr;
    PersonaTriggerMatcher* matcher_ = nullptr;
    PersonaLogSink         log_sink_;
};

} // namespace simulacrum::persona