#pragma once

#include "cognitive/store/domain_types.hpp"
#include "cognitive/decision_policy/decision_policy.hpp"

#include <utility>

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace simulacrum::cognitive {

class PersonalityDecisionPolicy {
public:
    explicit PersonalityDecisionPolicy(CognitiveLogSink log_sink = nullptr);

    void set_log_sink(CognitiveLogSink log_sink) {
        engine_.set_log_sink(std::move(log_sink));
    }

    float score_intention(const AgendaIntention& intention,
                          const GoalTask* linked_goal,
                          const CognitiveTraits& traits,
                          const AffectContext& affect,
                          int64_t now_ms) const;

    ReplyDecision evaluate_incoming_reply(
        const AgendaIntention& reply_candidate,
        const std::vector<AgendaIntention>& competing_intentions,
        const std::unordered_map<int64_t, GoalTask>& goals_by_id,
        const CognitiveTraits& traits,
        const AffectContext& affect,
        int64_t now_ms) const;

    IntentionSelection select_next_intention(
        const std::vector<AgendaIntention>& intentions,
        const std::unordered_map<int64_t, GoalTask>& goals_by_id,
        const CognitiveTraits& traits,
        const AffectContext& affect,
        int64_t now_ms) const;

private:
    static bool is_goal_runnable(const GoalTask* goal,
                                 const std::unordered_map<int64_t, GoalTask>& goals);
    DecisionPolicyEngine engine_;
};

} // namespace simulacrum::cognitive
