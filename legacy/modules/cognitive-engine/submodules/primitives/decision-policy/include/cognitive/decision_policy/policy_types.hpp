#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>

namespace simulacrum::cognitive {

using PolicyLogSink = std::function<void(const std::string&, const std::string&, const std::string&)>;

enum class IntentionKind : uint8_t { ReplyUser = 0, AdvanceGoal, AskUser, NotifyUser, MaintainMemory, Curiosity };
enum class IntentionStatus : uint8_t { Active = 0, Deferred, Executing, Fulfilled, Dropped };

inline const char* intention_kind_name(IntentionKind kind) {
    switch (kind) {
        case IntentionKind::ReplyUser: return "reply_user";
        case IntentionKind::AdvanceGoal: return "advance_goal";
        case IntentionKind::AskUser: return "ask_user";
        case IntentionKind::NotifyUser: return "notify_user";
        case IntentionKind::MaintainMemory: return "maintain_memory";
        case IntentionKind::Curiosity: return "curiosity";
    }
    return "reply_user";
}

inline bool parse_intention_kind(const std::string& text, IntentionKind& out) {
    if (text == "reply_user") { out = IntentionKind::ReplyUser; return true; }
    if (text == "advance_goal") { out = IntentionKind::AdvanceGoal; return true; }
    if (text == "ask_user") { out = IntentionKind::AskUser; return true; }
    if (text == "notify_user") { out = IntentionKind::NotifyUser; return true; }
    if (text == "maintain_memory") { out = IntentionKind::MaintainMemory; return true; }
    if (text == "curiosity") { out = IntentionKind::Curiosity; return true; }
    return false;
}

inline const char* intention_status_name(IntentionStatus status) {
    switch (status) {
        case IntentionStatus::Active: return "active";
        case IntentionStatus::Deferred: return "deferred";
        case IntentionStatus::Executing: return "executing";
        case IntentionStatus::Fulfilled: return "fulfilled";
        case IntentionStatus::Dropped: return "dropped";
    }
    return "active";
}

inline bool parse_intention_status(const std::string& text, IntentionStatus& out) {
    if (text == "active") { out = IntentionStatus::Active; return true; }
    if (text == "deferred") { out = IntentionStatus::Deferred; return true; }
    if (text == "executing") { out = IntentionStatus::Executing; return true; }
    if (text == "fulfilled") { out = IntentionStatus::Fulfilled; return true; }
    if (text == "dropped") { out = IntentionStatus::Dropped; return true; }
    return false;
}

struct CognitiveTraits {
    float priority_discipline = 0.60f;
    float quick_win_bias = 0.45f;
    float social_responsiveness = 0.70f;
    float emotional_volatility = 0.50f;
    float silence_threshold = 0.28f;
    int64_t default_reply_max_defer_ms = 25000;
    int64_t default_task_max_defer_ms = 120000;
    bool allow_deferred_reply = true;
    bool allow_silence = true;

    static CognitiveTraits from_json(const nlohmann::json& json) {
        CognitiveTraits traits;
        if (!json.is_object()) return traits;
        traits.priority_discipline = json.value("priority_discipline", traits.priority_discipline);
        traits.quick_win_bias = json.value("quick_win_bias", traits.quick_win_bias);
        traits.social_responsiveness = json.value("social_responsiveness", traits.social_responsiveness);
        traits.emotional_volatility = json.value("emotional_volatility", traits.emotional_volatility);
        traits.silence_threshold = json.value("silence_threshold", traits.silence_threshold);
        traits.default_reply_max_defer_ms = json.value("default_reply_max_defer_ms", traits.default_reply_max_defer_ms);
        traits.default_task_max_defer_ms = json.value("default_task_max_defer_ms", traits.default_task_max_defer_ms);
        traits.allow_deferred_reply = json.value("allow_deferred_reply", traits.allow_deferred_reply);
        traits.allow_silence = json.value("allow_silence", traits.allow_silence);
        return traits;
    }
};

struct AffectContext {
    std::string model_id = "plutchik";
    std::string primary_tag = "neutral";
    std::string intensity = "low";
    std::string display_label = "neutral";
    std::unordered_map<std::string, float> dimensions;
    bool is_friction = false;
    bool is_repeat_question = false;

    float dimension(const std::string& key, float fallback = 0.0f) const {
        const auto found = dimensions.find(key);
        return found == dimensions.end() ? fallback : found->second;
    }
};

struct PolicyGoalView {
    int64_t goal_id = 0;
    float importance = 0.55f;
    float ease = 0.50f;
    int64_t deadline_ms = 0;
    bool is_terminal = false;
    bool is_runnable = true;
    std::string difficulty_label = "medium";
};

struct PolicyIntentionView {
    int64_t intention_id = 0;
    IntentionKind kind = IntentionKind::ReplyUser;
    IntentionStatus status = IntentionStatus::Active;
    int64_t linked_goal_id = 0;
    float urgency = 0.50f;
    float social_expectation = 0.50f;
    float ease_snapshot = 0.50f;
    int64_t defer_started_at_ms = 0;
    int64_t defer_until_ms = 0;
    int64_t max_defer_ms = 0;

    bool has_defer_deadline() const noexcept {
        return status == IntentionStatus::Deferred && defer_started_at_ms > 0 && max_defer_ms > 0;
    }
    int64_t defer_deadline_ms() const noexcept {
        return has_defer_deadline() ? defer_started_at_ms + max_defer_ms : 0;
    }
    bool is_defer_expired(int64_t now_ms) const noexcept {
        return has_defer_deadline() && now_ms >= defer_deadline_ms();
    }
};

} // namespace simulacrum::cognitive
