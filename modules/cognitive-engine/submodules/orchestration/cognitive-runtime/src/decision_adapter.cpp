#include "cognitive/runtime/decision_adapter.hpp"

namespace simulacrum::cognitive {

namespace {

PolicyIntentionView to_intention_view(const AgendaIntention& intention) {
    PolicyIntentionView view;
    view.intention_id = intention.intention_id;
    view.kind = intention.kind;
    view.status = intention.status;
    view.linked_goal_id = intention.linked_goal_id;
    view.urgency = intention.urgency;
    view.social_expectation = intention.social_expectation;
    view.ease_snapshot = intention.ease_snapshot;
    view.defer_started_at_ms = intention.defer_started_at_ms;
    view.defer_until_ms = intention.defer_until_ms;
    view.max_defer_ms = intention.max_defer_ms;
    return view;
}

PolicyGoalView to_goal_view(const GoalTask& goal, bool runnable) {
    PolicyGoalView view;
    view.goal_id = goal.goal_id;
    view.importance = goal.importance;
    view.ease = goal.ease;
    view.deadline_ms = goal.deadline_ms;
    view.is_terminal = goal.is_terminal();
    view.is_runnable = runnable;
    view.difficulty_label = difficulty_class_name(goal.difficulty);
    return view;
}

} // namespace

PersonalityDecisionPolicy::PersonalityDecisionPolicy(CognitiveLogSink log_sink)
    : engine_(std::move(log_sink)) {}

bool PersonalityDecisionPolicy::is_goal_runnable(
        const GoalTask* goal,
        const std::unordered_map<int64_t, GoalTask>& goals) {
    if (!goal) return false;

    const GoalTask* ancestor = goal;
    for (size_t depth = 0; ancestor; ++depth) {
        if (depth > goals.size() || ancestor->metadata.value("work_paused", false)) return false;
        if (!ancestor->parent_goal_id) break;
        const auto parent = goals.find(ancestor->parent_goal_id);
        if (parent == goals.end()) return false;
        ancestor = &parent->second;
    }

    for (const int64_t dependency : goal->depends_on) {
        const auto found = goals.find(dependency);
        if (found == goals.end() || found->second.status != GoalStatus::Achieved) return false;
    }
    return goal->status == GoalStatus::Open || goal->status == GoalStatus::InProgress;
}

float PersonalityDecisionPolicy::score_intention(const AgendaIntention& intention,
                                                 const GoalTask* linked_goal,
                                                 const CognitiveTraits& traits,
                                                 const AffectContext& affect,
                                                 int64_t now_ms) const {
    if (!linked_goal) {
        return engine_.score_intention(to_intention_view(intention), nullptr, traits, affect, now_ms);
    }
    const PolicyGoalView goal = to_goal_view(*linked_goal, true);
    return engine_.score_intention(to_intention_view(intention), &goal, traits, affect, now_ms);
}

ReplyDecision PersonalityDecisionPolicy::evaluate_incoming_reply(
        const AgendaIntention& reply_candidate,
        const std::vector<AgendaIntention>& competing_intentions,
        const std::unordered_map<int64_t, GoalTask>& goals_by_id,
        const CognitiveTraits& traits,
        const AffectContext& affect,
        int64_t now_ms) const {
    std::vector<PolicyIntentionView> competitors;
    competitors.reserve(competing_intentions.size());
    for (const auto& competitor : competing_intentions) {
        competitors.push_back(to_intention_view(competitor));
    }

    std::unordered_map<int64_t, PolicyGoalView> goal_views;
    goal_views.reserve(goals_by_id.size());
    for (const auto& [goal_id, goal] : goals_by_id) {
        goal_views.emplace(goal_id, to_goal_view(goal, is_goal_runnable(&goal, goals_by_id)));
    }

    return engine_.evaluate_incoming_reply(to_intention_view(reply_candidate), competitors,
                                           goal_views, traits, affect, now_ms);
}

IntentionSelection PersonalityDecisionPolicy::select_next_intention(
        const std::vector<AgendaIntention>& intentions,
        const std::unordered_map<int64_t, GoalTask>& goals_by_id,
        const CognitiveTraits& traits,
        const AffectContext& affect,
        int64_t now_ms) const {
    std::vector<PolicyIntentionView> intention_views;
    intention_views.reserve(intentions.size());
    for (const auto& intention : intentions) {
        intention_views.push_back(to_intention_view(intention));
    }

    std::unordered_map<int64_t, PolicyGoalView> goal_views;
    goal_views.reserve(goals_by_id.size());
    for (const auto& [goal_id, goal] : goals_by_id) {
        goal_views.emplace(goal_id, to_goal_view(goal, is_goal_runnable(&goal, goals_by_id)));
    }

    return engine_.select_next_intention(intention_views, goal_views, traits, affect, now_ms);
}

} // namespace simulacrum::cognitive
