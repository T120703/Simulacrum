#include "cognitive/difficulty_estimator.hpp"

#include <algorithm>
#include <iomanip>
#include <locale>
#include <sstream>

namespace simulacrum::cognitive {

DifficultyEstimator::DifficultyEstimator(CognitiveStore* store,
                                         ExperienceMemoryProvider::Ptr memory_provider,
                                         CognitiveLogSink log_sink)
    : store_(store),
      memory_provider_(std::move(memory_provider)),
      log_sink_(std::move(log_sink)) {}

void DifficultyEstimator::configure(CognitiveStore* store,
                                    ExperienceMemoryProvider::Ptr memory_provider,
                                    CognitiveLogSink log_sink) {
    store_           = store;
    memory_provider_ = std::move(memory_provider);
    if (log_sink) log_sink_ = std::move(log_sink);
}

DifficultyEstimate DifficultyEstimator::estimate_initial(const std::string& title,
                                                         const std::string& description,
                                                         const std::string& topic_id) const {
    DifficultyEstimate out;
    const std::string query = description.empty() ? title : (title + " " + description);

    double weighted_sum = 0.0;
    double total_weight = 0.0;
    bool   saw_branch_history = false;

    // 1. Konsultasi pengalaman tugas lampau di CognitiveStore (task_experiences)
    if (store_ && store_->is_open()) {
        const auto exps = store_->find_similar_experiences(query, topic_id, 5);
        out.matched_experiences = exps.size();

        for (size_t i = 0; i < exps.size(); ++i) {
            const auto& e = exps[i];
            float exp_ease = 0.50f;
            if (e.branch_count > 0) {
                saw_branch_history = true;
                exp_ease = std::max(0.10f, 0.26f - 0.04f * static_cast<float>(e.branch_count));
            } else if (!e.succeeded) {
                exp_ease = 0.22f;
            } else if (e.steps_taken <= 3) {
                exp_ease = 0.85f;
            } else if (e.steps_taken <= 6) {
                exp_ease = 0.65f;
            } else {
                exp_ease = 0.42f;
            }

            // Pengalaman yang lebih cocok / lebih tinggi urutannya diberi bobot lebih besar
            const double w = 1.0 / (1.0 + 0.35 * static_cast<double>(i));
            weighted_sum += w * static_cast<double>(exp_ease);
            total_weight += w;
        }
    }

    float ease = (total_weight > 0.0)
                     ? static_cast<float>(weighted_sum / total_weight)
                     : 0.50f; // novel / belum ada pengalaman -> sedang

    // 2. Konsultasi memori jangka panjang (atomic.procedure, konflik, dll.) via provider opsional
    bool has_procedure_boost = false;
    bool has_conflict_penalty = false;
    if (memory_provider_) {
        const auto hints = memory_provider_->query_experience(query, topic_id, 5);
        out.matched_memory_hints = hints.size();
        for (const auto& h : hints) {
            if (h.mentions_branch) {
                saw_branch_history = true;
            }
            if (h.kind == "procedure" && h.similarity >= 0.55f && !h.has_conflict) {
                has_procedure_boost = true;
            }
            if (h.has_conflict && h.similarity >= 0.45f) {
                has_conflict_penalty = true;
            }
        }
    }

    if (has_procedure_boost)  ease += 0.15f;
    if (has_conflict_penalty) ease -= 0.18f;
    if (saw_branch_history)   ease = std::min(ease, 0.30f);

    out.ease       = std::clamp(ease, 0.05f, 0.98f);
    out.difficulty = classify_ease(out.ease, saw_branch_history ? 1 : 0);

    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << "estimate_initial ease=" << std::fixed << std::setprecision(2) << out.ease
        << " class=" << difficulty_class_name(out.difficulty)
        << " exp=" << out.matched_experiences
        << " mem_hints=" << out.matched_memory_hints;
    if (saw_branch_history)   oss << " [hist_branch]";
    if (has_procedure_boost)  oss << " [procedure+]";
    if (has_conflict_penalty) oss << " [conflict-]";
    out.reason = oss.str();

    if (log_sink_) log_sink_("COGNITIVE", out.reason, "");
    return out;
}

void DifficultyEstimator::escalate_on_branch(GoalTask& goal, int added_branches) const {
    const int add = std::max(1, added_branches);
    goal.branch_count += add;
    const float ceiling = std::max(0.08f, 0.28f - 0.04f * static_cast<float>(goal.branch_count));
    goal.ease           = std::min(goal.ease, ceiling);
    goal.difficulty     = DifficultyClass::Hard;

    if (store_ && store_->is_open() && goal.goal_id > 0) {
        (void)store_->update_goal(goal);
    }

    if (log_sink_) {
        std::ostringstream oss;
        oss.imbue(std::locale::classic());
        oss << "branch_escalation goal=#" << goal.goal_id
            << " branches=" << goal.branch_count
            << " ease=" << std::fixed << std::setprecision(2) << goal.ease
            << " class=hard";
        log_sink_("COGNITIVE", oss.str(), "");
    }
}

int64_t DifficultyEstimator::record_outcome(const GoalTask& goal, int64_t duration_ms) const {
    if (!store_ || !store_->is_open() || goal.title.empty()) return 0;

    TaskExperience exp;
    exp.goal_title   = goal.title;
    exp.topic_id     = goal.topic_id;
    exp.steps_taken  = goal.step_count;
    exp.branch_count = goal.branch_count;
    exp.succeeded    = (goal.status == GoalStatus::Achieved);
    exp.duration_ms  = duration_ms;
    exp.summary      = goal.result_summary.empty() ? goal.description : goal.result_summary;
    return store_->record_experience(exp);
}

} // namespace simulacrum::cognitive
