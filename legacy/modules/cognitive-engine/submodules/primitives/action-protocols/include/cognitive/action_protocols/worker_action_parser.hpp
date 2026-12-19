#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include <optional>
#include "cognitive/action_protocols/goal_plan_parser.hpp"

namespace simulacrum::cognitive {

enum class WorkerActionKind : uint8_t {
    Invalid = 0,
    Tool,
    Decompose,
    Sleep,
    AskUser,
    Complete,
    Fail,
    Intent,
    Plan,
};

enum class ActionProtocolMode : uint8_t { LegacyWorker = 0, ReasoningTier2, WorkerTier3 };

const char* worker_action_kind_name(WorkerActionKind kind);

struct ParsedWorkerAction {
    WorkerActionKind kind = WorkerActionKind::Invalid;
    std::string tool_name;
    std::string tool_args;
    std::string text;
    int sleep_sec = 0;
    std::vector<std::string> subgoals;
    std::string intent_text;
    std::string return_target;
    std::optional<ParsedGoalPlan> plan;
};

class WorkerActionParser {
public:
    static ParsedWorkerAction parse(const std::string& raw_output);
    static ParsedWorkerAction parse(const std::string& raw_output,
                                    const std::vector<std::string>& allowed_capabilities);
    static std::string gbnf_grammar();
    static std::string gbnf_grammar(ActionProtocolMode mode,
                                    const std::vector<std::string>& capabilities = {});
};

} // namespace simulacrum::cognitive
