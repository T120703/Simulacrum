#pragma once

#include "cognitive/difficulty_estimator/experience_types.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::cognitive {

struct MemoryExperienceHint {
    std::string kind;
    float similarity = 0.0f;
    bool has_conflict = false;
    bool mentions_branch = false;
};

class ExperienceMemoryProvider {
public:
    using Ptr = std::shared_ptr<ExperienceMemoryProvider>;
    virtual ~ExperienceMemoryProvider() = default;
    virtual std::vector<MemoryExperienceHint> query_experience(
        const std::string& query_text,
        const std::string& topic_id,
        size_t top_k = 5) const = 0;
};

class IExperienceRepository {
public:
    virtual ~IExperienceRepository() = default;
    virtual bool is_available() const = 0;
    virtual int64_t record_experience(const TaskExperience& exp) = 0;
    virtual std::vector<TaskExperience> find_similar_experiences(
        const std::string& query_text,
        const std::string& topic_id = "",
        size_t limit = 5) const = 0;
};

struct DifficultyEstimate {
    float ease = 0.50f;
    DifficultyClass difficulty = DifficultyClass::Medium;
    size_t matched_experiences = 0;
    size_t matched_memory_hints = 0;
    std::string reason;
};

class DifficultyEstimatorEngine {
public:
    explicit DifficultyEstimatorEngine(IExperienceRepository* repo = nullptr,
                                       ExperienceMemoryProvider::Ptr memory_provider = nullptr,
                                       DifficultyLogSink log_sink = nullptr);

    void configure(IExperienceRepository* repo,
                   ExperienceMemoryProvider::Ptr memory_provider = nullptr,
                   DifficultyLogSink log_sink = nullptr);

    DifficultyEstimate estimate_initial(const std::string& title,
                                        const std::string& description = "",
                                        const std::string& topic_id = "") const;

    void escalate_branch_metrics(int& branch_count,
                                 float& ease,
                                 DifficultyClass& difficulty,
                                 int added_branches = 1,
                                 int64_t goal_id = 0) const;

    int64_t record_experience(const std::string& title,
                              const std::string& topic_id,
                              int steps_taken,
                              int branch_count,
                              bool succeeded,
                              int64_t duration_ms,
                              const std::string& summary) const;

private:
    IExperienceRepository* repo_ = nullptr;
    ExperienceMemoryProvider::Ptr memory_provider_;
    DifficultyLogSink log_sink_;
};

} // namespace simulacrum::cognitive
