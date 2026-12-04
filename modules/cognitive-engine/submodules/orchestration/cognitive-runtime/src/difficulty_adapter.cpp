#include "cognitive/runtime/difficulty_adapter.hpp"

namespace simulacrum::cognitive {

DifficultyEstimator::DifficultyEstimator(CognitiveStore* store,
                                         ExperienceMemoryProvider::Ptr memory_provider,
                                         CognitiveLogSink log_sink)
    : store_(store),
      engine_(store, std::move(memory_provider), std::move(log_sink)) {}

void DifficultyEstimator::configure(CognitiveStore* store,
                                    ExperienceMemoryProvider::Ptr memory_provider,
                                    CognitiveLogSink log_sink) {
    store_ = store;
    engine_.configure(store, std::move(memory_provider), std::move(log_sink));
}

DifficultyEstimate DifficultyEstimator::estimate_initial(const std::string& title,
                                                         const std::string& description,
                                                         const std::string& topic_id) const {
    return engine_.estimate_initial(title, description, topic_id);
}

void DifficultyEstimator::escalate_on_branch(GoalTask& goal, int added_branches) const {
    engine_.escalate_branch_metrics(goal.branch_count, goal.ease, goal.difficulty,
                                    added_branches, goal.goal_id);
    if (store_ && store_->is_open() && goal.goal_id > 0) {
        (void)store_->update_goal(goal);
    }
}

int64_t DifficultyEstimator::record_outcome(const GoalTask& goal, int64_t duration_ms) const {
    if (goal.title.empty()) return 0;
    return engine_.record_experience(goal.title,
                                     goal.topic_id,
                                     goal.step_count,
                                     goal.branch_count,
                                     goal.status == GoalStatus::Achieved,
                                     duration_ms,
                                     goal.result_summary.empty() ? goal.description : goal.result_summary);
}

} // namespace simulacrum::cognitive
