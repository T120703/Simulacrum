#include "cognitive/difficulty_estimator/difficulty_estimator.hpp"

#include <algorithm>
#include <iomanip>
#include <locale>
#include <sstream>

namespace simulacrum::cognitive {

DifficultyEstimatorEngine::DifficultyEstimatorEngine(IExperienceRepository* repo,
                                                     ExperienceMemoryProvider::Ptr memory_provider,
                                                     DifficultyLogSink log_sink)
    : repo_(repo), memory_provider_(std::move(memory_provider)), log_sink_(std::move(log_sink)) {}

void DifficultyEstimatorEngine::configure(IExperienceRepository* repo,
                                          ExperienceMemoryProvider::Ptr memory_provider,
                                          DifficultyLogSink log_sink) {
    repo_ = repo;
    memory_provider_ = std::move(memory_provider);
    if (log_sink) log_sink_ = std::move(log_sink);
}

DifficultyEstimate DifficultyEstimatorEngine::estimate_initial(const std::string& title,
                                                               const std::string& description,
                                                               const std::string& topic_id) const {
    DifficultyEstimate out;
    const std::string query = description.empty() ? title : title + " " + description;
    double weighted_sum = 0.0;
    double total_weight = 0.0;
    bool saw_branch_history = false;

    if (repo_ && repo_->is_available()) {
        const auto experiences = repo_->find_similar_experiences(query, topic_id, 5);
        out.matched_experiences = experiences.size();
        for (size_t index = 0; index < experiences.size(); ++index) {
            const auto& experience = experiences[index];
            float ease = 0.50f;
            if (experience.branch_count > 0) {
                saw_branch_history = true;
                ease = std::max(0.10f, 0.26f - 0.04f * static_cast<float>(experience.branch_count));
            } else if (!experience.succeeded) {
                ease = 0.22f;
            } else if (experience.steps_taken <= 3) {
                ease = 0.85f;
            } else if (experience.steps_taken <= 6) {
                ease = 0.65f;
            } else {
                ease = 0.42f;
            }
            const double weight = 1.0 / (1.0 + 0.35 * static_cast<double>(index));
            weighted_sum += weight * ease;
            total_weight += weight;
        }
    }

    float ease = total_weight > 0.0 ? static_cast<float>(weighted_sum / total_weight) : 0.50f;
    bool procedure_boost = false;
    bool conflict_penalty = false;

    if (memory_provider_) {
        const auto hints = memory_provider_->query_experience(query, topic_id, 5);
        out.matched_memory_hints = hints.size();
        for (const auto& hint : hints) {
            if (hint.mentions_branch) saw_branch_history = true;
            if (hint.kind == "procedure" && hint.similarity >= 0.55f && !hint.has_conflict) procedure_boost = true;
            if (hint.has_conflict && hint.similarity >= 0.45f) conflict_penalty = true;
        }
    }

    if (procedure_boost) ease += 0.15f;
    if (conflict_penalty) ease -= 0.18f;
    if (saw_branch_history) ease = std::min(ease, 0.30f);

    out.ease = std::clamp(ease, 0.05f, 0.98f);
    out.difficulty = classify_ease(out.ease, saw_branch_history ? 1 : 0);

    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << "estimate_initial ease=" << std::fixed << std::setprecision(2) << out.ease
           << " class=" << difficulty_class_name(out.difficulty)
           << " exp=" << out.matched_experiences
           << " mem_hints=" << out.matched_memory_hints;
    if (saw_branch_history) output << " [hist_branch]";
    if (procedure_boost) output << " [procedure+]";
    if (conflict_penalty) output << " [conflict-]";
    out.reason = output.str();

    if (log_sink_) log_sink_("COGNITIVE", out.reason, "");
    return out;
}

void DifficultyEstimatorEngine::escalate_branch_metrics(int& branch_count,
                                                        float& ease,
                                                        DifficultyClass& difficulty,
                                                        int added_branches,
                                                        int64_t goal_id) const {
    branch_count += std::max(1, added_branches);
    ease = std::min(ease, std::max(0.08f, 0.28f - 0.04f * static_cast<float>(branch_count)));
    difficulty = DifficultyClass::Hard;

    if (log_sink_) {
        std::ostringstream output;
        output.imbue(std::locale::classic());
        output << "branch_escalation goal=#" << goal_id
               << " branches=" << branch_count
               << " ease=" << std::fixed << std::setprecision(2) << ease
               << " class=hard";
        log_sink_("COGNITIVE", output.str(), "");
    }
}

int64_t DifficultyEstimatorEngine::record_experience(const std::string& title,
                                                     const std::string& topic_id,
                                                     int steps_taken,
                                                     int branch_count,
                                                     bool succeeded,
                                                     int64_t duration_ms,
                                                     const std::string& summary) const {
    if (!repo_ || !repo_->is_available() || title.empty()) return 0;
    TaskExperience experience;
    experience.goal_title = title;
    experience.topic_id = topic_id;
    experience.steps_taken = steps_taken;
    experience.branch_count = branch_count;
    experience.succeeded = succeeded;
    experience.duration_ms = duration_ms;
    experience.summary = summary;
    return repo_->record_experience(experience);
}

} // namespace simulacrum::cognitive
