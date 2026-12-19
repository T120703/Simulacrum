#include "cognitive/runtime/goal_planner.hpp"

namespace simulacrum::cognitive {

int64_t GoalPlanner::materialize_plan(const ParsedGoalPlan& plan,
                                      CognitiveStore& store,
                                      DifficultyEstimator& estimator,
                                      GoalTask base,
                                      const std::string& session,
                                      int64_t* root_intention_id) {
    int64_t root_id = 0;
    int64_t work_id = 0;

    const bool ok = store.transaction([&] {
        base.title = plan.title;
        base.success_criteria = plan.success;
        base.required_capability = plan.capability;
        base.importance = plan.importance;
        base.ease = estimator.estimate_initial(base.title, base.description, base.topic_id).ease;

        if (!plan.subgoals.empty()) {
            estimator.escalate_on_branch(base, static_cast<int>(plan.subgoals.size()));
            base.status = GoalStatus::WaitingChildren;
        }

        auto persist = [&](GoalTask& goal) {
            goal.goal_id = store.create_goal(goal);
            if (!goal.goal_id) return false;

            TaskHandoff handoff;
            handoff.goal_id = goal.goal_id;
            handoff.from_agent = "planner";
            handoff.to_capability = goal.required_capability;
            handoff.objective = goal.title;
            handoff.success_criteria = goal.success_criteria;
            handoff.created_at_ms = handoff.updated_at_ms = goal.created_at_ms;

            AgendaIntention work;
            work.kind = IntentionKind::AdvanceGoal;
            work.session_id = session;
            work.linked_goal_id = goal.goal_id;
            work.cue_text = goal.title;
            work.ease_snapshot = goal.ease;
            work.created_at_ms = work.updated_at_ms = goal.created_at_ms;

            if (!store.create_handoff(handoff)) return false;
            const int64_t intention_id = store.create_intention(work);
            if (!goal.parent_goal_id) work_id = intention_id;
            return intention_id > 0;
        };

        if (!persist(base)) return false;
        root_id = base.goal_id;

        std::vector<int64_t> child_ids;
        for (const auto& step : plan.subgoals) {
            GoalTask child;
            child.parent_goal_id = root_id;
            child.description = base.description.empty() ? base.title : base.description;
            child.importance = base.importance;
            child.source = GoalSource::SubGoal;
            child.title = child.success_criteria = step.title;
            child.workspace_root = base.workspace_root;
            child.topic_id = base.topic_id;
            child.max_steps = base.max_steps;
            child.required_capability = step.capability;
            if (base.role == GoalRole::ReasoningPlan) {
                child.role = (step.capability == "planner" || step.capability == "reasoning")
                                 ? GoalRole::ReasoningPlan
                                 : GoalRole::SingleTask;
                child.return_target = ReturnTarget::Tier2;
                child.work_visibility = base.work_visibility;
            }
            child.ease = estimator.estimate_initial(step.title, "", base.topic_id).ease;
            child.created_at_ms = child.updated_at_ms = base.created_at_ms;

            for (const size_t dependency : step.after) {
                if (dependency == 0 || dependency > child_ids.size()) return false;
                child.depends_on.push_back(child_ids[dependency - 1]);
            }

            if (!persist(child)) return false;
            child_ids.push_back(child.goal_id);
        }

        return true;
    });

    if (root_intention_id) *root_intention_id = ok ? work_id : 0;
    return ok ? root_id : 0;
}

} // namespace simulacrum::cognitive
