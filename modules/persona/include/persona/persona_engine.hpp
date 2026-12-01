#pragma once

#include "persona/embedding_adapter.hpp"
#include "persona/emotion_model.hpp"
#include "persona/external_feedback_analyzer.hpp"
#include "persona/greeting_manager.hpp"
#include "persona/persona_prompt_formatter.hpp"
#include "persona/persona_store.hpp"
#include "persona/persona_trigger_matcher.hpp"
#include "persona/persona_types.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::persona {

struct PersonaStimulus {
    StimulusKind                                 kind                = StimulusKind::Prompt;
    std::string                                  session_id          = "default";
    std::vector<PromptMessage>                   messages;
    std::string                                  event_name;
    int64_t                                      now_ms              = 0;
    size_t                                       max_window_messages = 0; // 0 = default config
    std::unordered_map<std::string, std::string> context;                 // mis. {"topic": "Proyek/LAM"}

    bool                        evaluate_pending_feedback = true;
    std::optional<float>        explicit_satisfaction;
    std::optional<EmotionState> state_override; // jika diisi, hitung dari state eksternal ini
    bool                        persist_state             = true; // false = dry-run / simulasi

    static PersonaStimulus from_prompt(std::string content,
                                       std::string role = "user",
                                       int64_t now_ms = 0,
                                       std::string session_id = "default") {
        PersonaStimulus s;
        s.kind       = StimulusKind::Prompt;
        s.session_id = std::move(session_id);
        s.now_ms     = now_ms;
        s.messages.push_back({std::move(role), std::move(content), now_ms});
        return s;
    }

    static PersonaStimulus from_history(std::vector<PromptMessage> history,
                                        int64_t now_ms = 0,
                                        std::string session_id = "default") {
        PersonaStimulus s;
        s.kind       = StimulusKind::Prompt;
        s.session_id = std::move(session_id);
        s.now_ms     = now_ms;
        s.messages   = std::move(history);
        return s;
    }

    static PersonaStimulus system_event(std::string event_name,
                                        int64_t now_ms = 0,
                                        std::string session_id = "default") {
        PersonaStimulus s;
        s.kind       = StimulusKind::SystemEvent;
        s.session_id = std::move(session_id);
        s.event_name = std::move(event_name);
        s.now_ms     = now_ms;
        return s;
    }
};

struct AppraisalResult {
    std::string                        session_id;
    StimulusKind                       stimulus_kind       = StimulusKind::Prompt;
    ExternalFeedbackReport             feedback;
    GreetingContext                    greeting;
    std::optional<StartupGreetingPlan> startup_plan;
    EmotionStepResult                  emotion_transition;
    std::string                        resolved_intent_tag = "casual";
    bool                               closed_loop_applied = false;
    float                              closed_loop_delta_w = 0.0f;
    size_t                             closed_loop_pruned  = 0;
};

struct GuidanceQuery {
    std::string                 session_id    = "default";
    std::string                 intent_tag    = "casual";
    std::string                 cue_text;
    std::optional<EmotionState> emotion_override;
    std::vector<std::string>    blocked_tags;
    std::vector<std::string>    tags;
    std::vector<std::string>    header_notes;
    size_t                      max_exemplars = 0; // 0 = pakai profile.max_exemplars
    bool                        mark_used     = true;
    uint64_t                    rng_seed      = 0;

    static GuidanceQuery from_appraisal(const AppraisalResult& app,
                                        const std::string& cue_override = "") {
        GuidanceQuery q;
        q.session_id       = app.session_id;
        q.intent_tag       = app.resolved_intent_tag;
        q.cue_text         = !cue_override.empty() ? cue_override : app.feedback.focus_text;
        q.emotion_override = app.emotion_transition.current;
        q.blocked_tags     = app.emotion_transition.blocked_tags;

        if (app.startup_plan.has_value()) {
            q.tags.push_back("startup");
            if (!app.startup_plan->situation_block.empty()) {
                q.header_notes.push_back(app.startup_plan->situation_block);
            }
        } else {
            if (app.feedback.is_greeting) {
                q.tags.push_back("sapaan");
                q.header_notes.push_back(GreetingManager::render_turn_greeting_context(app.greeting));
            }
            if (app.feedback.is_friction)        q.tags.push_back("friksi");
            if (app.feedback.is_repeat_question) q.tags.push_back("pertanyaan berulang");
        }
        return q;
    }
};

struct PersonaGuidance {
    PersonaProfile                profile;
    EmotionState                  emotion_state;
    std::string                   display_label;
    std::vector<SelectedExemplar> exemplars;
    std::vector<std::string>      used_exemplar_ids;
    std::vector<std::string>      tags;
    std::vector<std::string>      header_notes;

    GuidanceFormatInput to_format_input() const {
        GuidanceFormatInput in;
        in.display_label = display_label;
        in.emotion_state = emotion_state;
        in.tags          = tags;
        in.header_notes  = header_notes;
        in.exemplars     = exemplars;
        return in;
    }
};

struct ResponseRecord {
    std::string              session_id                 = "default";
    std::string              stimulus_role              = "user";
    std::string              stimulus_text;
    std::string              response_role              = "assistant";
    std::string              response_text;
    std::string              intent_tag                 = "casual";
    std::vector<std::string> used_exemplar_ids;
    float                    s_instant                  = 0.0f;
    int64_t                  now_ms                     = 0;
    bool                     stage_for_feedback         = true;  // false untuk proactive/startup
    bool                     remember_as_proactive_note = false; // true untuk startup greeting
    nlohmann::json           extra                      = nlohmann::json::object();
};

struct PersonaSnapshot {
    std::string       session_id       = "default";
    PersonaProfile    profile;
    EmotionState      emotion_state;
    std::string       display_label;
    PersonaStoreStats stats;
    bool              using_embeddings = false;
    std::string       db_path;
};

struct PersonaReloadReport {
    PersonaProfile    profile;
    PersonaStoreStats stats;
    size_t            backfilled_embeddings = 0;
    bool              using_embeddings      = false;
};

// Celah Extension Hooks (opsional)
using PreEmotionHook = std::function<void(
    const PersonaStimulus& stimulus,
    ExternalFeedbackReport& report,
    EmotionStepInput& emotion_in)>;

using GuidanceFilterHook = std::function<void(
    const GuidanceQuery& query,
    PersonaGuidance& guidance)>;

using PostFeedbackHook = std::function<void(
    const std::string& session_id,
    float satisfaction_score,
    const std::vector<std::string>& exemplar_ids,
    size_t pruned_count)>;

// Facade utama modul persona (thread-safe, model emosi pluggable, multi-session ready).
class PersonaEngine {
public:
    PersonaEngine() = default;
    ~PersonaEngine();

    PersonaEngine(const PersonaEngine&) = delete;
    PersonaEngine& operator=(const PersonaEngine&) = delete;

    // 1. Lifecycle & Model Emosi Pluggable
    PersonaResult<bool> open(const PersonaConfig& cfg,
                             EmbeddingAdapter::Ptr embedder = nullptr,
                             PersonaLogSink log_sink = nullptr,
                             EmotionModel::Ptr emotion_model = nullptr);
    void close();
    bool is_open() const noexcept;

    void              set_emotion_model(EmotionModel::Ptr model);
    EmotionModel::Ptr emotion_model() const;

    // Pulihkan pasangan interaksi terakhir setelah restart (opsional)
    void seed_history(const std::string& last_stimulus_text,
                      const std::string& last_response_text,
                      int64_t last_event_ms = 0,
                      const std::string& session_id = "default");

    // 2. Empat Primitif Inti
    PersonaResult<AppraisalResult> appraise(const PersonaStimulus& stimulus);
    PersonaResult<PersonaGuidance> select_guidance(const GuidanceQuery& query);
    PersonaResult<bool>            record_response(const ResponseRecord& record);
    PersonaResult<bool>            apply_feedback(float satisfaction_score,
                                                  const std::vector<std::string>& exemplar_ids = {},
                                                  const std::string& session_id = "default");

    // 3. State Terstruktur & Manajemen
    PersonaSnapshot                    snapshot(const std::string& session_id = "default") const;
    PersonaProfile                     profile() const;
    EmotionState                       emotion_state(const std::string& session_id = "default") const;
    PersonaResult<PersonaReloadReport> reload();
    PersonaResult<EmotionState>        reset_emotion(int64_t now_ms = 0,
                                                     const std::string& session_id = "default");

    // 4. Celah Ekstensi (Hooks & Akses Sub-Komponen)
    void set_pre_emotion_hook(PreEmotionHook hook);
    void set_guidance_filter_hook(GuidanceFilterHook hook);
    void set_post_feedback_hook(PostFeedbackHook hook);

    PersonaStore&             store()             { return store_; }
    const PersonaStore&       store() const       { return store_; }
    PersonaTriggerMatcher&    trigger_matcher()   { return matcher_; }
    ExternalFeedbackAnalyzer& feedback_analyzer() { return feedback_analyzer_; }
    GreetingManager&          greeting_manager()  { return greeting_mgr_; }

private:
    struct SessionRuntime {
        EmotionState       emotion_state;
        std::string        prev_user_text;
        std::vector<float> prev_user_embedding;
        std::string        prev_assistant_text;
        std::vector<float> prev_assistant_embedding;
        int64_t            prev_turn_at_ms = 0;
        std::string        pending_proactive_note;
        bool               loaded = false;
    };

    static EmotionModel::Ptr make_builtin_model(const std::string& model_id);
    static std::string       norm_session_id(const std::string& sid);
    SessionRuntime&          ensure_session_locked(const std::string& sid);
    EmotionState             current_emotion_locked(const std::string& sid) const;
    bool                     apply_closed_loop_locked(const std::string& sid,
                                                      float satisfaction_score,
                                                      const std::vector<std::string>& explicit_ids,
                                                      float& delta_w_out,
                                                      size_t& pruned_out,
                                                      std::vector<std::string>& affected_ids_out);
    void                     emit_log(const std::string& tag,
                                      const std::string& summary,
                                      const std::string& detail = "") const;

    mutable std::mutex                             mutex_;
    bool                                           open_ = false;
    PersonaConfig                                  cfg_;
    PersonaProfile                                 profile_;
    EmotionPolicy                                  policy_;
    EmbeddingAdapter::Ptr                          embedder_;
    EmotionModel::Ptr                              emotion_model_;
    PersonaLogSink                                 log_sink_;

    PersonaStore                                   store_;
    PersonaTriggerMatcher                          matcher_;
    ExternalFeedbackAnalyzer                       feedback_analyzer_;
    GreetingManager                                greeting_mgr_;
    std::unordered_map<std::string, SessionRuntime> sessions_;

    PreEmotionHook                                 pre_emotion_hook_;
    GuidanceFilterHook                             guidance_filter_hook_;
    PostFeedbackHook                               post_feedback_hook_;
};

} // namespace simulacrum::persona