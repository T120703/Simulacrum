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
    Fail
};

const char* worker_action_kind_name(WorkerActionKind k);

struct ParsedWorkerAction {
    WorkerActionKind         kind = WorkerActionKind::Invalid;
    std::string              tool_name;
    std::string              tool_args;
    std::string              text;           // untuk ASK_USER / COMPLETE / FAIL / alasan SLEEP
    int                      sleep_sec = 0;  // untuk SLEEP
    std::vector<std::string> subgoals;       // untuk DECOMPOSE (melahirkan cabang GoalTask!)
};

// Parser Format-A + generator grammar GBNF untuk lam-worker (aman untuk model kecil 0.6B-3B).
class WorkerActionParser {
public:
    static ParsedWorkerAction parse(const std::string& raw_output);

    // Grammar GBNF kompatibel dengan GenerationRequest::grammar_gbnf di runtime-engine
    static std::string gbnf_grammar();
};

} // namespace simulacrum::cognitive
