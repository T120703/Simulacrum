#pragma once

#include "cognitive/decision_policy/policy_types.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::cognitive {

enum class ReplyDecisionKind : uint8_t { ReplyNow = 0, DeferReply, NoReply };

inline const char* reply_decision_kind_name(ReplyDecisionKind kind) {
    switch (kind) {
        case ReplyDecisionKind::ReplyNow: return "reply_now";
        case ReplyDecisionKind::DeferReply: return "defer_reply";
        case ReplyDecisionKind::NoReply: return "no_reply";
    }
    return "reply_now";
}

struct ReplyDecision {
    ReplyDecisionKind kind = ReplyDecisionKind::ReplyNow;
    float reply_score = 0.0f;
    float best_competitor_score = 0.0f;
    int64_t competing_intention_id = 0;
    int64_t defer_until_ms = 0;
    int64_t max_defer_ms = 0;
    std::string reason;
};

struct IntentionSelection {
    bool has_selection = false;
    int64_t intention_id = 0;
    float score = 0.0f;
    bool forced_by_timeout = false;
    int64_t earliest_wake_ms = 0;
    std::string reason;
};

class DecisionPolicyEngine {
public:
    explicit DecisionPolicyEngine(PolicyLogSink log_sink = nullptr);
    void set_log_sink(PolicyLogSink log_sink) { log_sink_ = std::move(log_sink); }

    float score_intention(const PolicyIntentionView& intention,
                          const PolicyGoalView* linked_goal,
                          const CognitiveTraits& traits,
                          const AffectContext& affect,
                          int64_t now_ms) const;

    ReplyDecision evaluate_incoming_reply(
        const PolicyIntentionView& reply_candidate,
        const std::vector<PolicyIntentionView>& competing_intentions,
        const std::unordered_map<int64_t, PolicyGoalView>& goals_by_id,
        const CognitiveTraits& traits,
        const AffectContext& affect,
        int64_t now_ms) const;

    IntentionSelection select_next_intention(
        const std::vector<PolicyIntentionView>& intentions,
        const std::unordered_map<int64_t, PolicyGoalView>& goals_by_id,
        const CognitiveTraits& traits,
        const AffectContext& affect,
        int64_t now_ms) const;

private:
    PolicyLogSink log_sink_;
};

} // namespace simulacrum::cognitive
