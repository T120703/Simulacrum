#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace simulacrum::cognitive {

enum class WorkerActionKind : uint8_t {
    Invalid = 0,
    Tool,
    Decompose,
    Sleep,
    AskUser,
    Complete,
    Fail,
};

const char* worker_action_kind_name(WorkerActionKind kind);

struct ParsedWorkerAction {
    WorkerActionKind kind = WorkerActionKind::Invalid;
    std::string tool_name;
    std::string tool_args;
    std::string text;
    int sleep_sec = 0;
    std::vector<std::string> subgoals;
};

class WorkerActionParser {
public:
    static ParsedWorkerAction parse(const std::string& raw_output);
    static std::string gbnf_grammar();
};

} // namespace simulacrum::cognitive
