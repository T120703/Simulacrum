#pragma once

#include "cognitive/difficulty_estimator/experience_types.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace simulacrum::cognitive {

enum class WorkCommand { None, Revise, Pause, Resume };

struct CognitiveSnapshot {
    std::string current_activity;
    std::string active_goal_title;
    int64_t active_goal_id = 0;
    DifficultyClass active_goal_diff = DifficultyClass::Medium;
    int active_goal_step = 0;
    int active_goal_max_steps = 0;
    int active_goal_branches = 0;

    bool reply_deferred = false;
    int64_t reply_defer_remaining_ms = 0;
    bool last_chose_silence = false;
    std::string last_decision_reason;

    size_t open_goals_count = 0;
    size_t hard_goals_count = 0;
    size_t active_intentions_count = 0;
    size_t pending_approvals_count = 0;
    size_t unread_outbox_count = 0;
};

} // namespace simulacrum::cognitive
