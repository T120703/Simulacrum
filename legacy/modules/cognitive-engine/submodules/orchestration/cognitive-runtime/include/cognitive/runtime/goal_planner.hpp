#pragma once

#include "cognitive/action_protocols/goal_plan_parser.hpp"
#include "cognitive/runtime/difficulty_adapter.hpp"

namespace simulacrum::cognitive {

class GoalPlanner {
public:
    static std::string system_prompt(const std::vector<std::string>& capabilities) {
        return GoalPlanParser::system_prompt(capabilities);
    }

    static std::string gbnf_grammar(bool require_subgoals = false) {
        return GoalPlanParser::gbnf_grammar(require_subgoals);
    }

    static std::optional<ParsedGoalPlan> parse_plan(const std::string& raw) {
        return GoalPlanParser::parse_plan(raw);
    }

    static int64_t materialize_plan(const ParsedGoalPlan&, CognitiveStore&, DifficultyEstimator&,
                                    GoalTask base = {}, const std::string& session = "default",
                                    int64_t* root_intention_id = nullptr);
};

} // namespace simulacrum::cognitive
