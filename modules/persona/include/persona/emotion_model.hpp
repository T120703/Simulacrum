#pragma once

#include "persona/persona_types.hpp"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace simulacrum::persona {

// Representasi state emosi generik (model-agnostik: mendukung label kategori maupun dimensi kontinu)
struct EmotionState {
    std::string                            model_id           = "plutchik";
    std::string                            primary_tag        = "neutral";
    std::string                            intensity          = "low";
    std::unordered_map<std::string, float> dimensions; // mis. {"valence": 0.0f, "arousal": 0.3f}
    nlohmann::json                         model_data         = nlohmann::json::object();
    int64_t                                turn_counter       = 0;
    int64_t                                last_updated_at_ms = 0;

    float dimension(const std::string& key, float default_val = 0.0f) const {
        auto it = dimensions.find(key);
        return (it != dimensions.end()) ? it->second : default_val;
    }

    void set_dimension(const std::string& key, float val) {
        dimensions[key] = val;
    }
};

struct EmotionPolicy {
    std::string    baseline_tag               = "neutral";
    std::string    baseline_intensity         = "low";
    float          inertia_weight             = 0.45f; // [0.0, 0.9]
    int            high_intensity_cooldown    = 2;
    int64_t        idle_decay_sec             = 1800;
    bool           enforce_friction_grounding = true;
    nlohmann::json model_params               = nlohmann::json::object();
};

struct EmotionSignal {
    bool                                   active = false;
    std::string                            source_tag;
    std::string                            target_tag;
    std::string                            target_intensity = "low";
    std::unordered_map<std::string, float> target_dimensions;
    bool                                   block_opposite = false;
    bool                                   is_friction    = false;
    nlohmann::json                         extra          = nlohmann::json::object();
};

struct EmotionStepInput {
    EmotionSignal  reaction;                    // prioritas atas arah emosi & valence
    EmotionSignal  intent;                      // arousal & fallback bila reaction kosong
    float          surface_arousal_delta = 0.0f;
    bool           force_idle_decay      = false;
    int64_t        now_ms                = 0;
    nlohmann::json extra                 = nlohmann::json::object();
};

struct EmotionStepResult {
    EmotionState             previous;
    EmotionState             current;
    std::string              display_label;
    std::vector<std::string> blocked_tags;
    bool                     idle_decayed          = false;
    bool                     opposite_jump_damped  = false;
    bool                     high_cooldown_clamped = false;
    bool                     friction_grounded     = false;
    std::string              reason;
    nlohmann::json           diagnostics           = nlohmann::json::object();
};

// Antarmuka Strategy Pluggable: bisa diisi Plutchik, PAD/VAD, Ekman, Null, atau model custom apa pun.
class EmotionModel {
public:
    using Ptr = std::shared_ptr<EmotionModel>;
    virtual ~EmotionModel() = default;

    virtual std::string model_id() const = 0;

    // Label tampilan ramah manusia (mis. untuk Plutchik: joy+low -> "serenity")
    virtual std::string display_label(const EmotionState& state) const {
        return state.primary_tag;
    }

    virtual EmotionState make_baseline(const EmotionPolicy& policy, int64_t now_ms = 0) const = 0;

    // Kemiripan antar 2 label emosi:
    //   1.0       = identik
    //   0.0..1.0  = tetangga / berkerabat (dipakai PersonaStore untuk fallback exemplar)
    //   < 0.0     = berlawanan / tidak kompatibel
    virtual float tag_similarity(const std::string& tag_a, const std::string& tag_b) const = 0;

    // Transisi murni stateless: terima state saat ini + input -> kembalikan state baru
    virtual EmotionStepResult step(const EmotionState& current,
                                   const EmotionStepInput& input,
                                   const EmotionPolicy& policy) const = 0;
};

// ============================================================================
// Implementasi Bawaan 1: Model Roda Robert Plutchik (8 emosi x 3 intensitas)
// ============================================================================
enum class PlutchikEmotion : uint8_t {
    Neutral      = 0,
    Joy          = 1,
    Trust        = 2,
    Fear         = 3,
    Surprise     = 4,
    Sadness      = 5,
    Disgust      = 6,
    Anger        = 7,
    Anticipation = 8
};

enum class PlutchikIntensity : uint8_t {
    Low    = 0,
    Medium = 1,
    High   = 2
};

const char* plutchik_emotion_name(PlutchikEmotion e);
bool        parse_plutchik_emotion(const std::string& s, PlutchikEmotion& out);
const char* plutchik_intensity_name(PlutchikIntensity i);
bool        parse_plutchik_intensity(const std::string& s, PlutchikIntensity& out);
const char* plutchik_specific_label(PlutchikEmotion e, PlutchikIntensity i);
PlutchikEmotion plutchik_opposite(PlutchikEmotion e);
bool            plutchik_are_opposites(PlutchikEmotion a, PlutchikEmotion b);
std::pair<PlutchikEmotion, PlutchikEmotion> plutchik_neighbors(PlutchikEmotion e);
int             plutchik_wheel_distance(PlutchikEmotion a, PlutchikEmotion b);
void            plutchik_default_va(PlutchikEmotion e, PlutchikIntensity i,
                                    float& valence_out, float& arousal_out);

class PlutchikEmotionModel final : public EmotionModel {
public:
    std::string model_id() const override { return "plutchik"; }
    std::string display_label(const EmotionState& state) const override;

    EmotionState make_baseline(const EmotionPolicy& policy, int64_t now_ms = 0) const override;
    float        tag_similarity(const std::string& tag_a, const std::string& tag_b) const override;

    EmotionStepResult step(const EmotionState& current,
                           const EmotionStepInput& input,
                           const EmotionPolicy& policy) const override;
};

// ============================================================================
// Implementasi Bawaan 2: NullEmotionModel (persona statis tanpa dinamika emosi)
// ============================================================================
class NullEmotionModel final : public EmotionModel {
public:
    std::string  model_id() const override { return "none"; }
    EmotionState make_baseline(const EmotionPolicy& policy, int64_t now_ms = 0) const override;
    float        tag_similarity(const std::string& tag_a, const std::string& tag_b) const override;
    EmotionStepResult step(const EmotionState& current,
                           const EmotionStepInput& input,
                           const EmotionPolicy& policy) const override;
};

} // namespace simulacrum::persona