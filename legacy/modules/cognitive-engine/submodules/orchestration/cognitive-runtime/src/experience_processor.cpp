#include "cognitive/runtime/experience_processor.hpp"

#include <algorithm>
#include <sstream>
#include <unordered_set>

namespace simulacrum::cognitive {

ExecutionEpisodeDraft ExperienceProcessor::build_execution_episode(
    const GoalTask& goal, const std::vector<GoalStep>& steps,
    const std::vector<ExecutionObservation>& observations, int64_t now_ms) {
    ExecutionEpisodeDraft episode;
    episode.goal_id = goal.goal_id;
    episode.topic_id = goal.topic_id.empty() ? "T-UMUM-EXPERIENCE" : goal.topic_id;
    episode.title = (goal.status == GoalStatus::Achieved ? "Eksekusi berhasil: " : "Eksekusi gagal: ") + goal.title;
    episode.succeeded = goal.status == GoalStatus::Achieved;
    episode.duration_ms = goal.created_at_ms > 0 && now_ms > goal.created_at_ms
        ? now_ms - goal.created_at_ms : 0;
    episode.created_at_ms = now_ms;

    std::unordered_set<std::string> seen_refs;
    for (const auto& observation : observations) {
        std::string event = "TOOL " + observation.action + " -> " +
            (observation.succeeded ? "OK" : "FAIL(" + observation.error_kind + ")");
        if (!observation.outcome_summary.empty())
            event += ": " + observation.outcome_summary.substr(0, 140);
        episode.events.push_back(std::move(event));
        if (!observation.succeeded) episode.failed_actions.push_back(observation.action);
        for (const auto& ref : observation.memory_refs)
            if (seen_refs.insert(ref).second) episode.memory_refs.push_back(ref);
    }

    if (episode.events.empty()) {
        for (const auto& step : steps) {
            std::string event = step.action_kind;
            if (!step.tool_name.empty()) event += " " + step.tool_name;
            event += " -> ";
            event += step.succeeded ? "OK: " : "ERR: ";
            event += step.observation_summary.substr(0, 140);
            episode.events.push_back(std::move(event));
            if (!step.succeeded && !step.tool_name.empty())
                episode.failed_actions.push_back(step.tool_name);
        }
    }

    std::ostringstream summary;
    summary << "Goal \"" << goal.title << "\" berakhir " << goal_status_name(goal.status)
            << " dalam " << goal.step_count << " langkah";
    if (!goal.result_summary.empty()) summary << ". Ringkasan: " << goal.result_summary.substr(0, 180);
    episode.summary = summary.str();
    return episode;
}

std::vector<ReflectedLesson> ExperienceProcessor::reflect_deterministic(
    const ExecutionEpisodeDraft& episode,
    const std::vector<TaskExperience>& prior_experiences,
    const std::string& episode_id) {
    std::vector<ReflectedLesson> lessons;
    if (episode.events.empty() && episode.summary.empty()) return lessons;

    ReflectedLesson lesson;
    lesson.scope = "topic";
    lesson.topic_id = episode.topic_id;
    lesson.origin_episode_id = episode_id;
    lesson.supporting_memory_ids = episode.memory_refs;

    if (!episode.succeeded) {
        lesson.template_id = "atomic.state";
        lesson.epistemic = "hypothesis";
        lesson.is_failure_lesson = true;
        std::ostringstream text;
        text << "Hipotesis hambatan pada \"" << episode.title << "\": ";
        if (!episode.failed_actions.empty()) text << "aksi " << episode.failed_actions.front() << " gagal. ";
        text << episode.summary;
        lesson.text = text.str();
        lessons.push_back(std::move(lesson));
        return lessons;
    }

    const bool tool_success_evidence = std::any_of(
        episode.events.begin(), episode.events.end(), [](const std::string& event) {
            return event.rfind("TOOL ", 0) == 0 && event.find(" -> OK") != std::string::npos;
        });
    const auto prior_successes = std::count_if(
        prior_experiences.begin(), prior_experiences.end(), [&](const TaskExperience& experience) {
            return experience.succeeded &&
                (episode.topic_id.empty() || experience.topic_id == episode.topic_id);
        });

    if (tool_success_evidence && prior_successes >= 1) {
        lesson.template_id = "atomic.procedure";
        lesson.epistemic = "observation";
        const auto event = std::find_if(episode.events.begin(), episode.events.end(),
            [](const std::string& value) {
                return value.rfind("TOOL ", 0) == 0 && value.find(" -> OK") != std::string::npos;
            });
        lesson.text = "Prosedur teramati untuk \"" + episode.title + "\": " + *event + ". " + episode.summary;
    } else {
        lesson.template_id = "atomic.state";
        lesson.epistemic = "hypothesis";
        lesson.text = "Pengalaman awal yang berhasil: " + episode.summary;
    }
    lessons.push_back(std::move(lesson));
    return lessons;
}

} // namespace simulacrum::cognitive
