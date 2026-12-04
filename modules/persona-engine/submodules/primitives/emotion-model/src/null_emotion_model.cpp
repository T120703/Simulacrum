#include "emotion-model/null_emotion_model.hpp"

#include <cctype>

namespace simulacrum::emotion {

namespace {

std::string ascii_lower(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 'A' && uc <= 'Z') c = static_cast<char>(uc + ('a' - 'A'));
    }
    return out;
}

} // namespace

EmotionState NullEmotionModel::make_baseline(const EmotionPolicy& policy, int64_t now_ms) const {
    EmotionState st;
    st.model_id           = "none";
    st.primary_tag        = policy.baseline_tag.empty() ? "neutral" : ascii_lower(policy.baseline_tag);
    st.intensity          = policy.baseline_intensity.empty() ? "low" : ascii_lower(policy.baseline_intensity);
    st.dimensions         = {{"valence", 0.0f}, {"arousal", 0.30f}};
    st.last_updated_at_ms = now_ms;
    return st;
}

float NullEmotionModel::tag_similarity(const std::string& tag_a, const std::string& tag_b) const {
    return ascii_lower(tag_a) == ascii_lower(tag_b) ? 1.0f : 0.0f;
}

EmotionStepResult NullEmotionModel::step(const EmotionState& current,
                                         const EmotionStepInput& input,
                                         const EmotionPolicy& policy) const {
    EmotionStepResult res;
    res.previous = current;
    res.current  = current.primary_tag.empty() ? make_baseline(policy, input.now_ms) : current;
    res.current.model_id     = "none";
    res.current.turn_counter = current.turn_counter + 1;
    if (input.now_ms > 0) res.current.last_updated_at_ms = input.now_ms;
    res.display_label = res.current.primary_tag;
    res.reason        = "static_null_emotion_model";
    return res;
}

} // namespace simulacrum::emotion