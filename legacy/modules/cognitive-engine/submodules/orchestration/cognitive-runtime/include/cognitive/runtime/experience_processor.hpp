#pragma once

#include "cognitive/store/domain_types.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace simulacrum::cognitive {

struct ExecutionEpisodeDraft {
    int64_t goal_id = 0;
    std::string topic_id;
    std::string title;
    std::string summary;
    bool succeeded = false;
    std::vector<std::string> events;
    std::vector<std::string> memory_refs;
    std::vector<std::string> failed_actions;
    int64_t duration_ms = 0;
    int64_t created_at_ms = 0;
};

struct ReflectedLesson {
    std::string template_id;
    std::string epistemic;
    std::string scope = "topic";
    std::string topic_id;
    std::string text;
    std::string origin_episode_id;
    std::vector<std::string> supporting_memory_ids;
    std::string contradicts_memory_id;
    bool is_failure_lesson = false;
};

using PersistExecutionEpisodeFn = std::function<std::string(const ExecutionEpisodeDraft&)>;
using PersistReflectedLessonFn = std::function<std::string(const ReflectedLesson&)>;

class ExperienceProcessor {
public:
    static ExecutionEpisodeDraft build_execution_episode(
        const GoalTask& goal, const std::vector<GoalStep>& steps,
        const std::vector<ExecutionObservation>& observations, int64_t now_ms);
    static std::vector<ReflectedLesson> reflect_deterministic(
        const ExecutionEpisodeDraft& episode,
        const std::vector<TaskExperience>& prior_experiences,
        const std::string& episode_id);
};

} // namespace simulacrum::cognitive
