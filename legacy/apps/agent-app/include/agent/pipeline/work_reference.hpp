#pragma once
#include "cognitive/cognitive_store.hpp"

namespace simulacrum::agent {
struct WorkReference {
    int64_t root_id = 0;
    std::optional<cognitive::GoalTask> step;
    std::string clarification;
};

WorkReference resolve_work_reference(const cognitive::CognitiveStore& store, const std::string& session,
                                     const std::string& input);
}
