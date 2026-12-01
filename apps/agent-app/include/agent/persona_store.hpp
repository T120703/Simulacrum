#pragma once

#include "agent/debug_logger.hpp"
#include "agent/plutchik_emotion.hpp"
#include "memory/embedding_adapter.hpp"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;

namespace simulacrum::agent {

struct PersonaProfile {
    std::string              persona_id = "lam-default";
    std::string              name       = "LAM";
    std::string              language   = "id";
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
    PlutchikEmotion          baseline_emotion           = PlutchikEmotion::Neutral;
    EmotionIntensity         baseline_intensity         = EmotionIntensity::Low;
    float                    inertia_weight             = 0.45f;
    int                      high_intensity_cooldown    = 2;
    float                    seed_weight_floor          = 0.35f;
    int                      max_exemplars              = 2;
    bool                     enforce_friction_grounding = true;
    int64_t                  updated_at                 = 0;

    EmotionPolicy to_emotion_policy(int64_t idle_decay_sec = 1800) const {
        EmotionPolicy p;
        p.baseline_emotion           = baseline_emotion;
        p.baseline_intensity         = baseline_intensity;
        p.inertia_weight             = inertia_weight;
        p.high_intensity_cooldown    = high_intensity_cooldown;
        p.idle_decay_sec             = idle_decay_sec;
        p.enforce_friction_grounding = enforce_friction_grounding;
        return p;
    }
};

struct PersonaTriggerRule {
    std::string              trigger_id;
    std::string              trigger_kind = "intent"; // "intent" | "reaction" | "system_event"
    std::string              tag;                     // mis. "greeting", "user.praise", "startup_greeting"
    std::string              context_flag;            // opsional: "", "first_time", "returning_after_gap", dll.
    std::vector<std::string> trigger_examples;
    std::vector<std::string> negative_examples;
    PlutchikEmotion          target_emotion     = PlutchikEmotion::Neutral;
    EmotionIntensity         target_intensity   = EmotionIntensity::Low;
    float                    valence_target     = 0.0f;
    float                    arousal_target     = 0.35f;
    float                    satisfaction_delta = 0.0f;
    bool                     block_opposite     = false;
    int                      priority           = 0;
};

struct PersonaExemplar {
    std::string        id;
    std::string        origin     = "seed"; // "seed" | "evolved"
    std::string        intent_tag;
    PlutchikEmotion    emotion    = PlutchikEmotion::Neutral;
    EmotionIntensity   intensity  = EmotionIntensity::Low;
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
    std::string                  intent_tag;
    PlutchikEmotion              emotion   = PlutchikEmotion::Neutral;
    EmotionIntensity             intensity = EmotionIntensity::Low;
    std::vector<PlutchikEmotion> blocked_emotions;
    std::string                  user_input;
    std::vector<float>           user_embedding; // opsional; bila kosong bisa dihitung dari embedder
    int64_t                      current_turn = 0;
    size_t                       max_count    = 2;
    uint64_t                     rng_seed     = 0; // 0 = non-deterministik; > 0 = deterministik (test)
};

struct SelectedExemplar {
    PersonaExemplar exemplar;
    float           selection_score  = 0.0f;
    float           topic_similarity = 0.0f;
    int             fallback_tier    = 0; // 0=exact, 1=intensity, 2=plutchik_neighbor, 3=general_intent, 4=seed_baseline
};

struct PersonaStagingEntry {
    int64_t                  staging_id = 0;
    int64_t                  turn_id    = 0;
    std::string              intent_tag;
    PlutchikEmotion          emotion    = PlutchikEmotion::Neutral;
    EmotionIntensity         intensity  = EmotionIntensity::Low;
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

// Pengelola DB Persona terdedikasi (<storage_dir>/persona.sqlite).
// Skema SQL dirancang bersih agar AI agent eksternal maupun llm_writer internal
// bisa langsung menulis persona_profile, persona_triggers, & persona_exemplars.
class PersonaStore {
public:
    PersonaStore() = default;
    ~PersonaStore();

    PersonaStore(const PersonaStore&) = delete;
    PersonaStore& operator=(const PersonaStore&) = delete;

    bool open(const std::string& db_path, std::string& error_out, AgentDebugLogger* logger = nullptr);
    void close();
    bool is_open() const noexcept { return db_ != nullptr; }

    // Jika persona_profile belum terisi, isi profil default minimal tanpa menimpa data yang sudah ada
    bool ensure_default_profile();

    // Profil Persona (Posisi 1 minimal + policy emosi)
    PersonaProfile load_profile() const;
    bool           save_profile(const PersonaProfile& profile);

    // Pemicu Intent / Reaction / System Event
    bool                            upsert_trigger(const PersonaTriggerRule& rule);
    std::vector<PersonaTriggerRule> list_triggers(const std::string& kind_filter = "") const;
    std::optional<PersonaTriggerRule> find_best_trigger(const std::string& kind,
                                                        const std::string& tag,
                                                        const std::string& context_flag = "") const;
    bool                            remove_trigger(const std::string& trigger_id);

    // Bank Few-Shot Exemplars (seed & evolved)
    bool                         upsert_exemplar(const PersonaExemplar& ex);
    std::optional<PersonaExemplar> get_exemplar(const std::string& id) const;
    std::vector<PersonaExemplar> list_exemplars(const std::string& intent_filter = "") const;
    bool                         remove_exemplar(const std::string& id);

    // Lazy backfill embedding untuk baris yang baru di-INSERT (mis. oleh AI agent eksternal)
    size_t backfill_embeddings(memory::MemoryEmbeddingAdapter* embedder);

    // Orthogonal Weighted Retrieval dengan fallback Roda Plutchik & blokir emosi lawan
    std::vector<SelectedExemplar> select_exemplars(
        const ExemplarQuery& query,
        memory::MemoryEmbeddingAdapter* embedder = nullptr) const;

    // Update metrik pemakaian & peluruhan/pemangkasan
    bool   mark_exemplars_used(const std::vector<std::string>& ids, int64_t turn_counter);
    bool   adjust_exemplar_weight(const std::string& id,
                                  float delta_weight,
                                  float satisfaction_sample = -1.0f);
    size_t prune_weak_evolved(float min_weight = 0.15f);

    // Persistensi EmotionState & key-value runtime
    bool         save_emotion_state(const EmotionState& state);
    EmotionState load_emotion_state(const EmotionPolicy& fallback_policy) const;
    bool         set_runtime_kv(const std::string& key, const std::string& value);
    std::string  get_runtime_kv(const std::string& key, const std::string& default_val = "") const;

    // Staging Buffer (siap Fase 2)
    int64_t                            push_staging(const PersonaStagingEntry& entry);
    std::optional<PersonaStagingEntry> peek_latest_staging() const;
    bool                               clear_staging(int64_t staging_id = 0);

    PersonaStoreStats stats() const;

    static float lexical_jaccard(const std::string& a, const std::string& b);
    static float cosine_similarity(const std::vector<float>& a, const std::vector<float>& b);

private:
    PersonaProfile load_profile_locked() const;
    std::vector<PersonaExemplar> load_all_exemplars_locked() const;
    bool set_runtime_kv_locked(const std::string& key, const std::string& value);
    std::string get_runtime_kv_locked(const std::string& key, const std::string& default_val) const;

    mutable std::mutex mutex_;
    sqlite3*           db_     = nullptr;
    AgentDebugLogger*  logger_ = nullptr;
};

} // namespace simulacrum::agent
