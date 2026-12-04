#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace simulacrum::cognitive {

struct PlannedSubgoal {
    std::string title;
    std::string capability;
    std::vector<size_t> after;
};

struct ParsedGoalPlan {
    std::string title;
    std::string success;
    std::string capability;
    float importance = 0.7f;
    std::vector<PlannedSubgoal> subgoals;
};

class GoalPlanParser {
public:
    static std::string system_prompt(const std::vector<std::string>& capabilities);
    static std::string gbnf_grammar(bool require_subgoals = false,
                                    const std::vector<std::string>& capabilities = {"general", "researcher", "coder", "critic"});
    static std::optional<ParsedGoalPlan> parse_plan(
        const std::string& raw,
        const std::vector<std::string>& allowed_capabilities = {"general", "researcher", "coder", "critic"});
};

} // namespace simulacrum::cognitive
