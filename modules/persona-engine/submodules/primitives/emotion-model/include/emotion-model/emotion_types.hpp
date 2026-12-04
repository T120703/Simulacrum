#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::emotion {

struct EmotionState {
    std::string model_id = "plutchik";
    std::string primary_tag = "neutral";
    std::string intensity = "low";
    std::unordered_map<std::string, float> dimensions;
    nlohmann::json model_data = nlohmann::json::object();
    int64_t turn_counter = 0;
    int64_t last_updated_at_ms = 0;

    float dimension(const std::string& key, float default_val = 0.0f) const {
        auto it = dimensions.find(key);
        return it != dimensions.end() ? it->second : default_val;
    }

    void set_dimension(const std::string& key, float val) {
        dimensions[key] = val;
    }
};

struct EmotionPolicy {
    std::string baseline_tag = "neutral";
    std::string baseline_intensity = "low";
    float inertia_weight = 0.45f;
    int high_intensity_cooldown = 2;
    int64_t idle_decay_sec = 1800;
    bool enforce_friction_grounding = true;
    nlohmann::json model_params = nlohmann::json::object();
};

struct EmotionSignal {
    bool active = false;
    std::string source_tag;
    std::string target_tag;
    std::string target_intensity = "low";
    std::unordered_map<std::string, float> target_dimensions;
    bool block_opposite = false;
    bool is_friction = false;
    nlohmann::json extra = nlohmann::json::object();
};

struct EmotionStepInput {
    EmotionSignal reaction;
    EmotionSignal intent;
    float surface_arousal_delta = 0.0f;
    bool force_idle_decay = false;
    int64_t now_ms = 0;
    nlohmann::json extra = nlohmann::json::object();
};

struct EmotionStepResult {
    EmotionState previous;
    EmotionState current;
    std::string display_label;
    std::vector<std::string> blocked_tags;
    bool idle_decayed = false;
    bool opposite_jump_damped = false;
    bool high_cooldown_clamped = false;
    bool friction_grounded = false;
    std::string reason;
    nlohmann::json diagnostics = nlohmann::json::object();
};

class EmotionModel {
public:
    using Ptr = std::shared_ptr<EmotionModel>;
    virtual ~EmotionModel() = default;
    virtual std::string model_id() const = 0;
    virtual std::string display_label(const EmotionState& state) const {
        return state.primary_tag;
    }
    virtual EmotionState make_baseline(const EmotionPolicy& policy, int64_t now_ms = 0) const = 0;
    virtual float tag_similarity(const std::string& tag_a, const std::string& tag_b) const = 0;
    virtual EmotionStepResult step(const EmotionState& current,
                                   const EmotionStepInput& input,
                                   const EmotionPolicy& policy) const = 0;
};

} // namespace simulacrum::emotion
