#pragma once

#include "cognitive/store/cognitive_store.hpp"
#include "cognitive/difficulty_estimator/difficulty_estimator.hpp"

#include <cstdint>
#include <string>

namespace simulacrum::cognitive {

class DifficultyEstimator {
public:
    explicit DifficultyEstimator(CognitiveStore* store = nullptr,
                                 ExperienceMemoryProvider::Ptr memory_provider = nullptr,
                                 CognitiveLogSink log_sink = nullptr);

    void configure(CognitiveStore* store,
                   ExperienceMemoryProvider::Ptr memory_provider = nullptr,
                   CognitiveLogSink log_sink = nullptr);

    DifficultyEstimate estimate_initial(const std::string& title,
                                        const std::string& description = "",
                                        const std::string& topic_id = "") const;

    void escalate_on_branch(GoalTask& goal, int added_branches = 1) const;
    int64_t record_outcome(const GoalTask& goal, int64_t duration_ms = 0) const;

private:
    CognitiveStore* store_ = nullptr;
    DifficultyEstimatorEngine engine_;
};

} // namespace simulacrum::cognitive
