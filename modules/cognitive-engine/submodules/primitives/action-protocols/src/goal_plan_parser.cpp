#include "cognitive/action_protocols/goal_plan_parser.hpp"

#include <regex>
#include <sstream>

namespace simulacrum::cognitive {

namespace {

std::string escape_gbnf_literal(const std::string& value) {
    std::string result = "\"";
    for (char character : value) {
        if (character == '\\' || character == '"') result.push_back('\\');
        result.push_back(character);
    }
    result.push_back('"');
    return result;
}

} // namespace

std::string GoalPlanParser::system_prompt(const std::vector<std::string>& capabilities) {
    std::string prompt =
        "Rumuskan tujuan dengan kriteria sukses objektif. Gunakan format PLAN, TITLE:, SUCCESS:, "
        "CAPABILITY:, IMPORTANCE:, dan SUBGOALS: opsional. Contoh langkah: "
        "- [2 | coder | after:1] Terapkan perbaikan. Nomori langkah dari 1. Kapabilitas:";
    for (const auto& capability : capabilities) prompt += " " + capability;
    return prompt;
}

std::string GoalPlanParser::gbnf_grammar(bool require_subgoals,
                                         const std::vector<std::string>& capabilities) {
    std::string cap_rule;
    if (capabilities.empty()) {
        cap_rule = R"("general")";
    } else {
        for (size_t index = 0; index < capabilities.size(); ++index) {
            if (index > 0) cap_rule += " | ";
            cap_rule += escape_gbnf_literal(capabilities[index]);
        }
    }

    std::string root =
        R"(root ::= "PLAN\nTITLE: " line "\nSUCCESS: " line "\nCAPABILITY: " cap "\nIMPORTANCE: " importance )";
    root += require_subgoals ? R"("\nSUBGOALS:" step step+)" : R"("\nSUBGOALS:" step*)?)";

    return root +
           " \"\\n\"?\n"
           "step ::= \"\\n- [\" number \" | \" cap (\" | after:\" number (\",\" number)*)? \"] \" line\n"
           "line ::= [^\\r\\n]+\n"
           "cap ::= " + cap_rule + "\n"
           "importance ::= \"0.\" [1-9] [0-9]* | \"1\" (\".0\")?\n"
           "number ::= [1-9] [0-9]*\n";
}

std::optional<ParsedGoalPlan> GoalPlanParser::parse_plan(
    const std::string& raw,
    const std::vector<std::string>& allowed_capabilities) {
    std::istringstream input(raw);
    std::string line;

    auto field = [&](const std::string& key, std::string& value) {
        if (!std::getline(input, line) || line.compare(0, key.size(), key) != 0) return false;
        value = line.substr(key.size());
        return value.find_first_not_of(" \t\r") != std::string::npos;
    };

    ParsedGoalPlan plan;
    std::string importance;
    if (!std::getline(input, line) || line != "PLAN" ||
        !field("TITLE: ", plan.title) ||
        !field("SUCCESS: ", plan.success) ||
        !field("CAPABILITY: ", plan.capability) ||
        !field("IMPORTANCE: ", importance)) {
        return {};
    }

    bool capability_allowed = false;
    for (const auto& capability : allowed_capabilities) {
        if (plan.capability == capability) capability_allowed = true;
    }
    static const std::regex weight(R"(0\.[1-9][0-9]*|1(\.0)?)");
    if (!capability_allowed || !std::regex_match(importance, weight)) return {};

    plan.importance = std::stof(importance);
    if (!std::getline(input, line)) return plan;
    if (line != "SUBGOALS:") return {};

    static const std::regex row(
        R"(^- \[([1-9][0-9]*) \| ([^|\]]+?)( \| after:([1-9][0-9]*(,[1-9][0-9]*)*))?\] (.+)$)");

    while (std::getline(input, line)) {
        std::smatch match;
        if (!std::regex_match(line, match, row) ||
            match[1].str() != std::to_string(plan.subgoals.size() + 1)) {
            return {};
        }

        const std::string step_capability = match[2].str();
        bool step_allowed = false;
        for (const auto& capability : allowed_capabilities) {
            if (step_capability == capability) step_allowed = true;
        }
        if (!step_allowed) return {};

        PlannedSubgoal child{match[6].str(), step_capability, {}};
        std::istringstream dependencies(match[4].str());
        std::string dependency;
        while (std::getline(dependencies, dependency, ',')) {
            if (dependency.empty()) continue;
            size_t dependency_index = 0;
            try {
                dependency_index = static_cast<size_t>(std::stoull(dependency));
            } catch (...) {
                return {};
            }
            if (dependency_index == 0 || dependency_index > plan.subgoals.size()) return {};
            child.after.push_back(dependency_index);
        }
        plan.subgoals.push_back(std::move(child));
    }

    return plan;
}

} // namespace simulacrum::cognitive
