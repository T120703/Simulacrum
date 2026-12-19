#pragma once

#include "emotion-model/emotion_model.hpp"

namespace simulacrum::persona {

using emotion::EmotionModel;
using emotion::EmotionPolicy;
using emotion::EmotionSignal;
using emotion::EmotionState;
using emotion::EmotionStepInput;
using emotion::EmotionStepResult;
using emotion::NullEmotionModel;
using emotion::PlutchikEmotion;
using emotion::PlutchikEmotionModel;
using emotion::PlutchikIntensity;
using emotion::parse_plutchik_emotion;
using emotion::parse_plutchik_intensity;
using emotion::plutchik_are_opposites;
using emotion::plutchik_default_va;
using emotion::plutchik_emotion_name;
using emotion::plutchik_intensity_name;
using emotion::plutchik_neighbors;
using emotion::plutchik_opposite;
using emotion::plutchik_specific_label;
using emotion::plutchik_wheel_distance;

} // namespace simulacrum::persona
