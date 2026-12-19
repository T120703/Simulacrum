#pragma once

#include "emotion-model/emotion_types.hpp"

#include <cstdint>
#include <string>

namespace simulacrum::emotion {

class NullEmotionModel final : public EmotionModel {
public:
    std::string model_id() const override { return "none"; }
    EmotionState make_baseline(const EmotionPolicy& policy, int64_t now_ms = 0) const override;
    float tag_similarity(const std::string& tag_a, const std::string& tag_b) const override;
    EmotionStepResult step(const EmotionState& current,
                           const EmotionStepInput& input,
                           const EmotionPolicy& policy) const override;
};

} // namespace simulacrum::emotion
