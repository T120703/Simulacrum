#pragma once

#include "emotion-model/emotion_types.hpp"

#include <cstdint>
#include <string>
#include <utility>

namespace simulacrum::emotion {

enum class PlutchikEmotion : uint8_t {
    Neutral = 0, Joy = 1, Trust = 2, Fear = 3, Surprise = 4,
    Sadness = 5, Disgust = 6, Anger = 7, Anticipation = 8
};

enum class PlutchikIntensity : uint8_t { Low = 0, Medium = 1, High = 2 };

const char* plutchik_emotion_name(PlutchikEmotion e);
bool parse_plutchik_emotion(const std::string& s, PlutchikEmotion& out);
const char* plutchik_intensity_name(PlutchikIntensity i);
bool parse_plutchik_intensity(const std::string& s, PlutchikIntensity& out);
const char* plutchik_specific_label(PlutchikEmotion e, PlutchikIntensity i);
PlutchikEmotion plutchik_opposite(PlutchikEmotion e);
bool plutchik_are_opposites(PlutchikEmotion a, PlutchikEmotion b);
std::pair<PlutchikEmotion, PlutchikEmotion> plutchik_neighbors(PlutchikEmotion e);
int plutchik_wheel_distance(PlutchikEmotion a, PlutchikEmotion b);
void plutchik_default_va(PlutchikEmotion e, PlutchikIntensity i,
                        float& valence_out, float& arousal_out);

class PlutchikEmotionModel final : public EmotionModel {
public:
    std::string model_id() const override { return "plutchik"; }
    std::string display_label(const EmotionState& state) const override;
    EmotionState make_baseline(const EmotionPolicy& policy, int64_t now_ms = 0) const override;
    float tag_similarity(const std::string& tag_a, const std::string& tag_b) const override;
    EmotionStepResult step(const EmotionState& current,
                           const EmotionStepInput& input,
                           const EmotionPolicy& policy) const override;
};

} // namespace simulacrum::emotion
