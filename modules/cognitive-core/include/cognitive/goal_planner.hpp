#pragma once
#include "cognitive/difficulty_estimator.hpp"

namespace simulacrum::cognitive {
struct PlannedSubgoal {
    std::string title, capability;
    std::vector<size_t> after;
};
struct ParsedGoalPlan {
    std::string title, success, capability;
    float importance = 0.7f;
    std::vector<PlannedSubgoal> subgoals;
};
class GoalPlanner {
public:
    static std::string system_prompt(const std::vector<std::string>& capabilities);
    static std::string gbnf_grammar();
    static std::optional<ParsedGoalPlan> parse_plan(const std::string& raw);
    static int64_t materialize_plan(const ParsedGoalPlan&, CognitiveStore&, DifficultyEstimator&,
                                    GoalTask base = {}, const std::string& session = "default",
                                    int64_t* root_intention_id = nullptr);
};
}
