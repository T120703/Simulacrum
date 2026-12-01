#pragma once

#include "agent/debug_logger.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace simulacrum::agent {

// 8 emosi dasar Robert Plutchik (melingkar 45° searah jarum jam) + Neutral
enum class PlutchikEmotion : uint8_t {
    Neutral      = 0,
    Joy          = 1, //   0° — lawan: Sadness
    Trust        = 2, //  45° — lawan: Disgust
    Fear         = 3, //  90° — lawan: Anger
    Surprise     = 4, // 135° — lawan: Anticipation
    Sadness      = 5, // 180° — lawan: Joy
    Disgust      = 6, // 225° — lawan: Trust
    Anger        = 7, // 270° — lawan: Fear
    Anticipation = 8  // 315° — lawan: Surprise
};

enum class EmotionIntensity : uint8_t {
    Low    = 0,
    Medium = 1,
    High   = 2
};

// Konversi & Geometri Roda Plutchik
const char* plutchik_emotion_name(PlutchikEmotion e);
bool        parse_plutchik_emotion(const std::string& s, PlutchikEmotion& out);

const char* emotion_intensity_name(EmotionIntensity i);
bool        parse_emotion_intensity(const std::string& s, EmotionIntensity& out);

// Label 24 emosi spesifik Plutchik + neutral (mis. Joy+Low="serenity", Anticipation+Low="interest")
const char* plutchik_specific_label(PlutchikEmotion e, EmotionIntensity i);

PlutchikEmotion plutchik_opposite(PlutchikEmotion e);
bool            plutchik_are_opposites(PlutchikEmotion a, PlutchikEmotion b);
std::pair<PlutchikEmotion, PlutchikEmotion> plutchik_neighbors(PlutchikEmotion e);
int             plutchik_wheel_distance(PlutchikEmotion a, PlutchikEmotion b);
void            plutchik_default_va(PlutchikEmotion e, EmotionIntensity i,
                                    float& valence_out, float& arousal_out);

struct EmotionState {
    PlutchikEmotion  emotion                 = PlutchikEmotion::Neutral;
    EmotionIntensity intensity               = EmotionIntensity::Low;
    float            valence                 = 0.0f;  // [-1.0, 1.0]
    float            arousal                 = 0.30f; // [ 0.0, 1.0]
    int              high_cooldown_remaining = 0;
    int64_t          turn_counter            = 0;
    int64_t          last_updated_at_ms      = 0;

    std::string specific_label() const {
        return plutchik_specific_label(emotion, intensity);
    }
};

struct EmotionPolicy {
    PlutchikEmotion  baseline_emotion           = PlutchikEmotion::Neutral;
    EmotionIntensity baseline_intensity         = EmotionIntensity::Low;
    float            inertia_weight             = 0.45f; // [0.0, 0.9]
    int              high_intensity_cooldown    = 2;
    int64_t          idle_decay_sec             = 1800;
    bool             enforce_friction_grounding = true;
};

struct EmotionSignalTarget {
    bool             active         = false;
    std::string      tag;
    PlutchikEmotion  emotion        = PlutchikEmotion::Neutral;
    EmotionIntensity intensity      = EmotionIntensity::Low;
    float            valence_target = 0.0f;
    float            arousal_target = 0.35f;
    bool             block_opposite = false;
    bool             is_friction    = false;
};

struct EmotionTransitionInput {
    EmotionSignalTarget reaction; // Prioritas atas arah emosi & valence
    EmotionSignalTarget intent;   // Menyumbang arousal & fallback jika reaction kosong
    float               surface_arousal_delta = 0.0f; // [-0.25, +0.25]
    bool                force_idle_decay      = false;
    int64_t             now_ms                = 0;
};

struct EmotionTransitionResult {
    EmotionState                 previous;
    EmotionState                 current;
    bool                         idle_decayed          = false;
    bool                         opposite_jump_damped  = false;
    bool                         high_cooldown_clamped = false;
    bool                         friction_grounded     = false;
    std::vector<PlutchikEmotion> blocked_emotions;
    std::string                  reason;
};

// External Emotion State Machine (100% Non-LLM, berbasis Roda Robert Plutchik)
class EmotionStateMachine {
public:
    explicit EmotionStateMachine(const EmotionPolicy& policy = {},
                                 AgentDebugLogger* logger = nullptr);

    void configure(const EmotionPolicy& policy, AgentDebugLogger* logger = nullptr);
    void restore(const EmotionState& state);
    void reset_to_baseline(int64_t now_ms = 0);

    const EmotionPolicy& policy() const noexcept { return policy_; }
    const EmotionState&  state()  const noexcept { return state_; }

    EmotionTransitionResult step(const EmotionTransitionInput& input);

private:
    EmotionPolicy     policy_;
    EmotionState      state_;
    AgentDebugLogger* logger_ = nullptr;
};

} // namespace simulacrum::agent
