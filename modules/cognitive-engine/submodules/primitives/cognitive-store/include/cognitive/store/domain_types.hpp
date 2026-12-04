#pragma once

#include "cognitive/decision_policy/policy_types.hpp"
#include "cognitive/difficulty_estimator/experience_types.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::cognitive {

using CognitiveLogSink = std::function<void(
    const std::string& tag,
    const std::string& summary,
    const std::string& detail_block)>;

// =============================================================================
// LAPISAN 1: GOAL / TASK (Tujuan Jangka Menengah, Percabangan, & Tingkat Kesulitan)
// =============================================================================

enum class GoalSource : uint8_t {
    UserRequest = 0,
    SubGoal,
    Watcher,
    SystemReflection
};

enum class GoalStatus : uint8_t {
    Open = 0,
    InProgress,
    Blocked,
    WaitingApproval,
    Achieved,
    Failed,
    Abandoned,
    WaitingChildren
};

inline const char* goal_source_name(GoalSource s) {
    switch (s) {
        case GoalSource::UserRequest:      return "user_request";
        case GoalSource::SubGoal:          return "subgoal";
        case GoalSource::Watcher:          return "watcher";
        case GoalSource::SystemReflection: return "system_reflection";
    }
    return "user_request";
}

inline bool parse_goal_source(const std::string& s, GoalSource& out) {
    if (s == "user_request")      { out = GoalSource::UserRequest;      return true; }
    if (s == "subgoal")           { out = GoalSource::SubGoal;          return true; }
    if (s == "watcher")           { out = GoalSource::Watcher;          return true; }
    if (s == "system_reflection") { out = GoalSource::SystemReflection; return true; }
    return false;
}

inline const char* goal_status_name(GoalStatus s) {
    switch (s) {
        case GoalStatus::WaitingChildren: return "waiting_children";
        case GoalStatus::Open:            return "open";
        case GoalStatus::InProgress:      return "in_progress";
        case GoalStatus::Blocked:         return "blocked";
        case GoalStatus::WaitingApproval: return "waiting_approval";
        case GoalStatus::Achieved:        return "achieved";
        case GoalStatus::Failed:          return "failed";
        case GoalStatus::Abandoned:       return "abandoned";
    }
    return "open";
}

inline bool parse_goal_status(const std::string& s, GoalStatus& out) {
    if (s == "waiting_children") { out = GoalStatus::WaitingChildren; return true; }
    if (s == "open")             { out = GoalStatus::Open;            return true; }
    if (s == "in_progress")      { out = GoalStatus::InProgress;      return true; }
    if (s == "blocked")          { out = GoalStatus::Blocked;         return true; }
    if (s == "waiting_approval") { out = GoalStatus::WaitingApproval; return true; }
    if (s == "achieved")         { out = GoalStatus::Achieved;        return true; }
    if (s == "failed")           { out = GoalStatus::Failed;          return true; }
    if (s == "abandoned")        { out = GoalStatus::Abandoned;       return true; }
    return false;
}

struct GoalTask {
    int64_t         goal_id         = 0;
    int64_t         parent_goal_id  = 0; // 0 = root goal; > 0 = cabang (sub-goal)
    std::string     title;
    std::string     description;
    std::string     success_criteria;
    std::string     topic_id;
    std::string     workspace_root;
    GoalSource      source          = GoalSource::UserRequest;
    GoalStatus      status          = GoalStatus::Open;

    float           importance      = 0.55f; // [0..1]
    float           ease            = 0.50f; // [0..1] 1=mudah, 0=sulit (dari pengalaman + cabang)
    DifficultyClass difficulty      = DifficultyClass::Medium;
    int             branch_count    = 0;     // jumlah cabang sub-goal yang lahir dari goal ini

    int             step_count      = 0;
    int             max_steps       = 10;
    int64_t         deadline_ms     = 0;     // opsional (0 = tidak ada deadline keras)
    std::string     result_summary;
    nlohmann::json  metadata        = nlohmann::json::object();
    int64_t         created_at_ms   = 0;
    int64_t         updated_at_ms   = 0;

    std::vector<int64_t> depends_on;
    std::string required_capability;
    std::string assigned_agent;

    bool is_terminal() const noexcept {
        return status == GoalStatus::Achieved ||
               status == GoalStatus::Failed ||
               status == GoalStatus::Abandoned;
    }
};

struct TaskHandoff {
    int64_t handoff_id = 0;
    int64_t goal_id = 0;
    std::string from_agent, to_capability, to_agent, objective, success_criteria;
    std::vector<std::string> input_artifacts, output_artifacts;
    std::string status = "pending";
    int64_t created_at_ms = 0, updated_at_ms = 0;
};

struct GoalStep {
    int64_t     step_id             = 0;
    int64_t     goal_id             = 0;
    int         step_index          = 0;
    std::string action_kind;        // "TOOL" | "DECOMPOSE" | "SLEEP" | "ASK_USER" | "COMPLETE" | "FAIL"
    std::string tool_name;
    std::string tool_args;
    std::string observation_summary;
    bool        succeeded           = true;
    int64_t     created_at_ms       = 0;
};

// =============================================================================
// LAPISAN 2: AGENDA INTENTION (Niat Aksi Taktis, Penundaan Berbatas Waktu, & Diam)
// =============================================================================

struct AgendaIntention {
    int64_t         intention_id        = 0;
    std::string     session_id          = "default";
    IntentionKind   kind                = IntentionKind::ReplyUser;
    int64_t         linked_goal_id      = 0;     // 0 = tidak terikat GoalTask (mis. obrolan ringan)
    std::string     cue_text;                    // teks pesan user atau ringkasan pemicu
    std::string     action_hint;                 // petunjuk langkah taktis

    float           urgency             = 0.50f; // [0..1]
    float           social_expectation  = 0.50f; // [0..1] seberapa kuat user mengharapkan balasan
    float           ease_snapshot       = 0.50f; // [0..1] disinkronkan dari GoalTask (atau ringan jika non-goal)

    IntentionStatus status              = IntentionStatus::Active;
    int64_t         defer_started_at_ms = 0;
    int64_t         defer_until_ms      = 0;
    int64_t         max_defer_ms        = 0;     // batas keras penundaan (0 = tanpa batas khusus)
    int             defer_count         = 0;
    std::string     decision_reason;

    nlohmann::json  payload             = nlohmann::json::object();
    int64_t         created_at_ms       = 0;
    int64_t         updated_at_ms       = 0;

    bool has_defer_deadline() const noexcept {
        return status == IntentionStatus::Deferred && defer_started_at_ms > 0 && max_defer_ms > 0;
    }

    int64_t defer_deadline_ms() const noexcept {
        return has_defer_deadline() ? (defer_started_at_ms + max_defer_ms) : 0;
    }

    bool is_defer_expired(int64_t now_ms) const noexcept {
        return has_defer_deadline() && now_ms >= defer_deadline_ms();
    }
};

// =============================================================================
// PENGALAMAN TUGAS, KONTEKS KEPRIBADIAN/EMOSI, OUTBOX, & SNAPSHOT UI
// =============================================================================

struct ProactiveOutboxItem {
    int64_t     outbox_id      = 0;
    std::string session_id     = "default";
    std::string event_type;    // "deferred_reply" | "approval_request" | "goal_update" | "notice"
    int64_t     linked_goal_id = 0;
    std::string message;
    nlohmann::json payload     = nlohmann::json::object();
    bool        delivered      = false;
    int64_t     created_at_ms  = 0;
};

} // namespace simulacrum::cognitive
