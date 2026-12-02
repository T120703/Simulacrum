#pragma once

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

enum class DifficultyClass : uint8_t {
    Easy = 0,
    Medium,
    Hard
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

inline const char* difficulty_class_name(DifficultyClass d) {
    switch (d) {
        case DifficultyClass::Easy:   return "easy";
        case DifficultyClass::Medium: return "medium";
        case DifficultyClass::Hard:   return "hard";
    }
    return "medium";
}

inline bool parse_difficulty_class(const std::string& s, DifficultyClass& out) {
    if (s == "easy")   { out = DifficultyClass::Easy;   return true; }
    if (s == "medium") { out = DifficultyClass::Medium; return true; }
    if (s == "hard")   { out = DifficultyClass::Hard;   return true; }
    return false;
}

inline DifficultyClass classify_ease(float ease, int branch_count) {
    if (branch_count > 0 || ease <= 0.35f) return DifficultyClass::Hard;
    if (ease >= 0.65f)                     return DifficultyClass::Easy;
    return DifficultyClass::Medium;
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

enum class IntentionKind : uint8_t {
    ReplyUser = 0,
    AdvanceGoal,
    AskUser,
    NotifyUser,
    MaintainMemory
};

enum class IntentionStatus : uint8_t {
    Active = 0,
    Deferred,
    Executing,
    Fulfilled,
    Dropped
};

inline const char* intention_kind_name(IntentionKind k) {
    switch (k) {
        case IntentionKind::ReplyUser:      return "reply_user";
        case IntentionKind::AdvanceGoal:    return "advance_goal";
        case IntentionKind::AskUser:        return "ask_user";
        case IntentionKind::NotifyUser:     return "notify_user";
        case IntentionKind::MaintainMemory: return "maintain_memory";
    }
    return "reply_user";
}

inline bool parse_intention_kind(const std::string& s, IntentionKind& out) {
    if (s == "reply_user")      { out = IntentionKind::ReplyUser;      return true; }
    if (s == "advance_goal")    { out = IntentionKind::AdvanceGoal;    return true; }
    if (s == "ask_user")        { out = IntentionKind::AskUser;        return true; }
    if (s == "notify_user")     { out = IntentionKind::NotifyUser;     return true; }
    if (s == "maintain_memory") { out = IntentionKind::MaintainMemory; return true; }
    return false;
}

inline const char* intention_status_name(IntentionStatus s) {
    switch (s) {
        case IntentionStatus::Active:    return "active";
        case IntentionStatus::Deferred:  return "deferred";
        case IntentionStatus::Executing: return "executing";
        case IntentionStatus::Fulfilled: return "fulfilled";
        case IntentionStatus::Dropped:   return "dropped";
    }
    return "active";
}

inline bool parse_intention_status(const std::string& s, IntentionStatus& out) {
    if (s == "active")    { out = IntentionStatus::Active;    return true; }
    if (s == "deferred")  { out = IntentionStatus::Deferred;  return true; }
    if (s == "executing") { out = IntentionStatus::Executing; return true; }
    if (s == "fulfilled") { out = IntentionStatus::Fulfilled; return true; }
    if (s == "dropped")   { out = IntentionStatus::Dropped;   return true; }
    return false;
}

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

struct TaskExperience {
    int64_t     exp_id        = 0;
    std::string goal_title;
    std::string topic_id;
    int         steps_taken   = 0;
    int         branch_count  = 0;
    bool        succeeded     = true;
    int64_t     duration_ms   = 0;
    std::string summary;
    int64_t     created_at_ms = 0;
};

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

// Trait pengambilan keputusan (bisa dibaca dari PersonaProfile::extensions["cognitive"])
struct CognitiveTraits {
    float   priority_discipline        = 0.60f; // [0..1] bobot importance & urgency
    float   quick_win_bias             = 0.45f; // [0..1] kecenderungan pilih tugas mudah (ease tinggi) dulu
    float   social_responsiveness      = 0.70f; // [0..1] kecenderungan menyegerakan balasan user
    float   emotional_volatility       = 0.50f; // [0..1] pengaruh emosi pada bobot keputusan
    float   silence_threshold          = 0.28f; // [0..1] di bawah ini (bila tidak mendesak) -> NoReply
    int64_t default_reply_max_defer_ms = 25000; // batas waktu maksimal menunda balasan user (25 detik)
    int64_t default_task_max_defer_ms  = 120000;
    bool    allow_deferred_reply       = true;
    bool    allow_silence              = true;

    static CognitiveTraits from_json(const nlohmann::json& j) {
        CognitiveTraits t;
        if (!j.is_object()) return t;
        t.priority_discipline        = j.value("priority_discipline",        t.priority_discipline);
        t.quick_win_bias             = j.value("quick_win_bias",             t.quick_win_bias);
        t.social_responsiveness      = j.value("social_responsiveness",      t.social_responsiveness);
        t.emotional_volatility       = j.value("emotional_volatility",       t.emotional_volatility);
        t.silence_threshold          = j.value("silence_threshold",          t.silence_threshold);
        t.default_reply_max_defer_ms = j.value("default_reply_max_defer_ms", t.default_reply_max_defer_ms);
        t.default_task_max_defer_ms  = j.value("default_task_max_defer_ms",  t.default_task_max_defer_ms);
        t.allow_deferred_reply       = j.value("allow_deferred_reply",       t.allow_deferred_reply);
        t.allow_silence              = j.value("allow_silence",              t.allow_silence);
        return t;
    }
};

// Konteks emosi model-agnostik (kompatibel dengan Plutchik, PAD/VAD, Null, maupun model custom)
struct AffectContext {
    std::string                            model_id           = "plutchik";
    std::string                            primary_tag        = "neutral";
    std::string                            intensity          = "low";
    std::string                            display_label      = "neutral";
    std::unordered_map<std::string, float> dimensions; // mis. {"valence": 0.0f, "arousal": 0.35f}
    bool                                   is_friction        = false;
    bool                                   is_repeat_question = false;

    float dimension(const std::string& key, float fallback = 0.0f) const {
        auto it = dimensions.find(key);
        return (it != dimensions.end()) ? it->second : fallback;
    }
};

// Snapshot real-time untuk StatsWidget di ChatCLI (dan /agenda)
struct CognitiveSnapshot {
    std::string     current_activity;          // mis. "mengerjakan Goal#2 (mudah)" / "diam" / "idle"
    std::string     active_goal_title;
    int64_t         active_goal_id           = 0;
    DifficultyClass active_goal_diff     = DifficultyClass::Medium;
    int             active_goal_step         = 0;
    int             active_goal_max_steps    = 0;
    int             active_goal_branches     = 0;

    bool            reply_deferred           = false;
    int64_t         reply_defer_remaining_ms = 0;
    bool            last_chose_silence       = false;
    std::string     last_decision_reason;

    size_t          open_goals_count         = 0;
    size_t          hard_goals_count         = 0;
    size_t          active_intentions_count  = 0;
    size_t          pending_approvals_count  = 0;
    size_t          unread_outbox_count      = 0;
};

} // namespace simulacrum::cognitive
