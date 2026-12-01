#pragma once

#include "persona/embedding_adapter.hpp"
#include "persona/emotion_model.hpp"
#include "persona/persona_types.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

struct sqlite3;

namespace simulacrum::persona {

struct PersonaProfile {
    std::string              persona_id       = "lam-default";
    std::string              name             = "LAM";
    std::string              language         = "id";
    std::string              emotion_model_id = "plutchik";
    std::string              identity_line =
        "Kamu adalah LAM (Simulacrum Associative Mind), asisten AI lokal berbahasa Indonesia yang natural, ringkas, dan jujur secara epistemik.";
    std::vector<std::string> hard_constraints = {
        "Gaya bicara ekspresif tidak boleh mengubah kebenaran fakta.",
        "Jawab dalam bahasa Indonesia kecuali pengguna memakai bahasa lain."
    };
    std::vector<std::string> forbidden_phrases = {
        "Sebagai model bahasa AI",
        "Tentu saja! Dengan senang hati"
    };
    std::string              baseline_emotion           = "neutral";
    std::string              baseline_intensity         = "low";
    float                    inertia_weight             = 0.45f;
    int                      high_intensity_cooldown    = 2;
    float                    seed_weight_floor          = 0.35f;
    int                      max_exemplars              = 2;
    bool                     enforce_friction_grounding = true;
    int64_t                  updated_at                 = 0;

    // Celah ekstensi fleksibel untuk atribut kepribadian / CognitiveCore di masa depan
    nlohmann::json           extensions                 = nlohmann::json::object();

    EmotionPolicy to_emotion_policy(int64_t idle_decay_sec = 1800) const {
        EmotionPolicy p;
        p.baseline_tag               = baseline_emotion;
        p.baseline_intensity         = baseline_intensity;
        p.inertia_weight             = inertia_weight;
        p.high_intensity_cooldown    = high_intensity_cooldown;
        p.idle_decay_sec             = idle_decay_sec;
        p.enforce_friction_grounding = enforce_friction_grounding;
        if (extensions.is_object() && extensions.contains("emotion_params") &&
            extensions["emotion_params"].is_object()) {
            p.model_params = extensions["emotion_params"];
        }
        return p;
    }
};

struct PersonaTriggerRule {
    std::string                            trigger_id;
    std::string                            trigger_kind = "intent"; // "intent" | "reaction" | "system_event"
    std::string                            tag;
    std::string                            context_flag;
    std::vector<std::string>               trigger_examples;
    std::vector<std::string>               negative_examples;
    std::string                            target_emotion     = "neutral";
    std::string                            target_intensity   = "low";
    float                                  valence_target     = 0.0f;
    float                                  arousal_target     = 0.35f;
    std::unordered_map<std::string, float> target_dimensions; // opsional: dimensi tambahan (mis. dominance)
    float                                  satisfaction_delta = 0.0f;
    bool                                   block_opposite     = false;
    int                                    priority           = 0;

    std::unordered_map<std::string, float> merged_dimensions() const {
        auto dims = target_dimensions;
        if (dims.find("valence") == dims.end()) dims["valence"] = valence_target;
        if (dims.find("arousal") == dims.end()) dims["arousal"] = arousal_target;
        return dims;
    }
};

struct PersonaExemplar {
    std::string        id;
    std::string        origin     = "seed"; // "seed" | "evolved"
    std::string        intent_tag;
    std::string        emotion    = "neutral";
    std::string        intensity  = "low";
    std::string        cue_text;
    std::string        reply_text;
    float              salience_weight  = 0.70f;
    float              satisfaction_avg = 0.70f;
    int64_t            usage_count      = 0;
    int64_t            last_used_turn   = 0;
    int64_t            created_at       = 0;
    int64_t            updated_at       = 0;
    std::vector<float> cue_embedding;
    std::string        embedding_fp;
};

struct ExemplarQuery {
    std::string              intent_tag;
    std::string              emotion_tag = "neutral";
    std::string              intensity   = "low";
    std::vector<std::string> blocked_tags;
    std::string              cue_input;
    std::vector<float>       cue_embedding;
    int64_t                  current_turn = 0;
    size_t                   max_count    = 2;
    uint64_t                 rng_seed     = 0; // 0 = non-deterministik; > 0 = deterministik
};

struct SelectedExemplar {
    PersonaExemplar exemplar;
    float           selection_score  = 0.0f;
    float           topic_similarity = 0.0f;
    int             fallback_tier    = 0; // 0=exact, 1=intensity, 2=emotion_neighbor, 3=general_intent, 4=seed_baseline
};

struct PersonaStagingEntry {
    int64_t                  staging_id = 0;
    std::string              session_id = "default";
    int64_t                  turn_id    = 0;
    std::string              intent_tag;
    std::string              emotion    = "neutral";
    std::string              intensity  = "low";
    std::string              cue_text;
    std::string              reply_text;
    std::vector<std::string> used_exemplar_ids;
    float                    s_instant  = 0.0f;
    int64_t                  created_at = 0;
};

struct PersonaStoreStats {
    size_t total_triggers     = 0;
    size_t intent_triggers    = 0;
    size_t reaction_triggers  = 0;
    size_t system_triggers    = 0;
    size_t seed_exemplars     = 0;
    size_t evolved_exemplars  = 0;
    size_t embedded_exemplars = 0;
    size_t staging_count      = 0;
};

// Pengelola DB Persona (persona.sqlite) yang model-agnostik dan thread-safe.
class PersonaStore {
public:
    PersonaStore() = default;
    ~PersonaStore();

    PersonaStore(const PersonaStore&) = delete;
    PersonaStore& operator=(const PersonaStore&) = delete;

    bool open(const std::string& db_path, std::string& error_out, PersonaLogSink log_sink = nullptr);
    void close();
    bool is_open() const noexcept { return db_ != nullptr; }

    void set_log_sink(PersonaLogSink log_sink);

    bool           ensure_default_profile();
    PersonaProfile load_profile() const;
    bool           save_profile(const PersonaProfile& profile);

    bool                            upsert_trigger(const PersonaTriggerRule& rule);
    std::vector<PersonaTriggerRule> list_triggers(const std::string& kind_filter = "") const;
    std::optional<PersonaTriggerRule> find_best_trigger(const std::string& kind,
                                                        const std::string& tag,
                                                        const std::string& context_flag = "") const;
    bool                            remove_trigger(const std::string& trigger_id);

    bool                           upsert_exemplar(const PersonaExemplar& ex);
    std::optional<PersonaExemplar> get_exemplar(const std::string& id) const;
    std::vector<PersonaExemplar>   list_exemplars(const std::string& intent_filter = "") const;
    bool                           remove_exemplar(const std::string& id);

    size_t backfill_embeddings(EmbeddingAdapter* embedder);

    // Orthogonal Weighted Retrieval generik: memakai emotion_model->tag_similarity()
    // untuk mencari tetangga emosi tanpa terikat ke Plutchik.
    std::vector<SelectedExemplar> select_exemplars(
        const ExemplarQuery& query,
        const EmotionModel* emotion_model = nullptr,
        EmbeddingAdapter* embedder = nullptr) const;

    bool   mark_exemplars_used(const std::vector<std::string>& ids, int64_t turn_counter);
    bool   adjust_exemplar_weight(const std::string& id,
                                  float delta_weight,
                                  float satisfaction_sample = -1.0f);
    size_t prune_weak_evolved(float min_weight = 0.15f);

    // Persistensi EmotionState per session_id (backward-compatible dengan key lama pada "default")
    bool         save_emotion_state(const EmotionState& state,
                                    const std::string& session_id = "default");
    EmotionState load_emotion_state(const EmotionModel& model,
                                    const EmotionPolicy& fallback_policy,
                                    const std::string& session_id = "default") const;

    bool        set_runtime_kv(const std::string& key, const std::string& value);
    std::string get_runtime_kv(const std::string& key, const std::string& default_val = "") const;

    // Staging Buffer per session_id
    int64_t                            push_staging(const PersonaStagingEntry& entry);
    std::optional<PersonaStagingEntry> peek_latest_staging(const std::string& session_id = "default") const;
    bool                               clear_staging(int64_t staging_id = 0,
                                                     const std::string& session_id = "");

    PersonaStoreStats stats() const;

    static float lexical_jaccard(const std::string& a, const std::string& b);
    static float cosine_similarity(const std::vector<float>& a, const std::vector<float>& b);

private:
    bool                         migrate_schema_locked(std::string& error_out);
    bool                         has_column_locked(const char* table, const char* col) const;
    PersonaProfile               load_profile_locked() const;
    std::vector<PersonaExemplar> load_all_exemplars_locked() const;
    bool                         set_runtime_kv_locked(const std::string& key, const std::string& value);
    std::string                  get_runtime_kv_locked(const std::string& key, const std::string& default_val) const;
    void                         emit_log(const std::string& summary, const std::string& detail = "") const;

    mutable std::mutex mutex_;
    sqlite3*           db_ = nullptr;
    PersonaLogSink     log_sink_;
};

} // namespace simulacrum::persona