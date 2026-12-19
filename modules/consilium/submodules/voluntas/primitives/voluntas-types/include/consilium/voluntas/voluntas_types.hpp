#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace simulacrum::consilium::voluntas {

using IntentionId = int64_t;

enum class IntentionKind : uint8_t {
    Reply = 0,
    Goal = 1,
    Action = 2,
    Maintenance = 3,
    Custom = 4
};

enum class IntentionStatus : uint8_t {
    Pending = 0,
    Active = 1,
    Deferred = 2,
    WaitingChildren = 3,
    Blocked = 4,
    Completed = 5,
    Cancelled = 6
};

enum class GoalHorizon : uint8_t { Session = 0, Persistent = 1 };

enum class WorkDirective : uint8_t { None = 0, Pause = 1, Resume = 2, Revise = 3, Cancel = 4 };

inline const char* intention_kind_name(IntentionKind kind) noexcept {
    switch (kind) {
        case IntentionKind::Reply: return "reply";
        case IntentionKind::Goal: return "goal";
        case IntentionKind::Action: return "action";
        case IntentionKind::Maintenance: return "maintenance";
        case IntentionKind::Custom: return "custom";
    }
    return "custom";
}

inline bool parse_intention_kind(const std::string& text, IntentionKind& out) noexcept {
    if (text == "reply") { out = IntentionKind::Reply; return true; }
    if (text == "goal") { out = IntentionKind::Goal; return true; }
    if (text == "action") { out = IntentionKind::Action; return true; }
    if (text == "maintenance") { out = IntentionKind::Maintenance; return true; }
    if (text == "custom") { out = IntentionKind::Custom; return true; }
    return false;
}

inline const char* intention_status_name(IntentionStatus status) noexcept {
    switch (status) {
        case IntentionStatus::Pending: return "pending";
        case IntentionStatus::Active: return "active";
        case IntentionStatus::Deferred: return "deferred";
        case IntentionStatus::WaitingChildren: return "waiting_children";
        case IntentionStatus::Blocked: return "blocked";
        case IntentionStatus::Completed: return "completed";
        case IntentionStatus::Cancelled: return "cancelled";
    }
    return "pending";
}

inline bool parse_intention_status(const std::string& text, IntentionStatus& out) noexcept {
    if (text == "pending") { out = IntentionStatus::Pending; return true; }
    if (text == "active") { out = IntentionStatus::Active; return true; }
    if (text == "deferred") { out = IntentionStatus::Deferred; return true; }
    if (text == "waiting_children") { out = IntentionStatus::WaitingChildren; return true; }
    if (text == "blocked") { out = IntentionStatus::Blocked; return true; }
    if (text == "completed") { out = IntentionStatus::Completed; return true; }
    if (text == "cancelled") { out = IntentionStatus::Cancelled; return true; }
    return false;
}

inline const char* goal_horizon_name(GoalHorizon horizon) noexcept {
    return horizon == GoalHorizon::Persistent ? "persistent" : "session";
}

inline bool parse_goal_horizon(const std::string& text, GoalHorizon& out) noexcept {
    if (text == "session") { out = GoalHorizon::Session; return true; }
    if (text == "persistent") { out = GoalHorizon::Persistent; return true; }
    return false;
}

inline const char* work_directive_name(WorkDirective directive) noexcept {
    switch (directive) {
        case WorkDirective::None: return "none";
        case WorkDirective::Pause: return "pause";
        case WorkDirective::Resume: return "resume";
        case WorkDirective::Revise: return "revise";
        case WorkDirective::Cancel: return "cancel";
    }
    return "none";
}

inline bool parse_work_directive(const std::string& text, WorkDirective& out) noexcept {
    if (text == "none") { out = WorkDirective::None; return true; }
    if (text == "pause") { out = WorkDirective::Pause; return true; }
    if (text == "resume") { out = WorkDirective::Resume; return true; }
    if (text == "revise") { out = WorkDirective::Revise; return true; }
    if (text == "cancel") { out = WorkDirective::Cancel; return true; }
    return false;
}

inline bool is_open_status(IntentionStatus status) noexcept {
    return status == IntentionStatus::Pending || status == IntentionStatus::Active ||
           status == IntentionStatus::Deferred || status == IntentionStatus::WaitingChildren ||
           status == IntentionStatus::Blocked;
}

inline bool is_schedulable_status(IntentionStatus status) noexcept {
    return status == IntentionStatus::Pending || status == IntentionStatus::Active ||
           status == IntentionStatus::Deferred;
}

inline bool is_closed_status(IntentionStatus status) noexcept {
    return status == IntentionStatus::Completed || status == IntentionStatus::Cancelled;
}

struct AgendaItem {
    IntentionId id = 0;
    IntentionId parent_id = 0;
    IntentionKind kind = IntentionKind::Goal;
    IntentionStatus status = IntentionStatus::Pending;
    GoalHorizon horizon = GoalHorizon::Session;
    std::string session_id = "default";
    std::string topic_id;
    std::string summary;
    std::string blocked_reason;
    bool paused = false;
    size_t sequence_order = 0;
    std::vector<IntentionId> depends_on;
    float urgency = 0.5f;
    float importance = 0.5f;
    float social_expectation = 0.0f;
    int64_t defer_until_ms = 0;
    std::string batch_correlation_id;
    std::string external_emitted_id;
    std::string payload;
    int64_t created_at_ms = 0;
    int64_t updated_at_ms = 0;
};

struct AgendaBatchEntry {
    std::string ref;
    std::string parent_ref;
    std::vector<std::string> depends_on_refs;
    AgendaItem item;
};

struct AgendaFilter {
    bool open_only = true;
    IntentionId parent_id = -1;
    std::string session_id;
    bool include_persistent = true;
    std::string topic_id;
    std::optional<IntentionKind> kind;
};

struct WorkRevision {
    int64_t revision_id = 0;
    IntentionId item_id = 0;
    std::string session_id = "default";
    std::string note;
    int64_t created_at_ms = 0;
};

struct AgendaSnapshot {
    size_t active_items_count = 0;
    size_t closed_items_count = 0;
    size_t deferred_items_count = 0;
    size_t open_items_count = 0;
    size_t blocked_items_count = 0;
    bool has_active_item = false;
    IntentionId active_item_id = 0;
    IntentionKind active_item_kind = IntentionKind::Goal;
    std::string active_item_summary;
    bool reply_deferred = false;
    bool forced_by_timeout = false;
    int64_t next_wake_ms = 0;
};

struct SelectResult {
    bool has_selection = false;
    AgendaItem item;
    bool forced_by_timeout = false;
    int64_t earliest_wake_ms = 0;
    std::vector<IntentionId> cascade_cancelled_ids;
};

struct DirectiveRequest {
    WorkDirective directive = WorkDirective::None;
    IntentionId target_id = 0;
    std::string session_id = "default";
    std::string note;
    int64_t now_ms = 0;
};

struct DirectiveResult {
    bool accepted = false;
    WorkDirective applied_directive = WorkDirective::None;
    IntentionId target_id = 0;
    size_t affected_count = 0;
    std::string message;
};

struct PruneOptions {
    int64_t now_ms = 0;
    int64_t min_age_ms = 0;
    size_t max_items = 0;
    bool include_completed = true;
    bool include_cancelled = true;
    bool keep_open_dependencies = true;
};

struct PruneResult { size_t pruned_items = 0; size_t skipped_referenced = 0; };

struct UrgencyWeights {
    float urgency_weight = 1.0f;
    float importance_weight = 0.0f;
    float social_weight = 0.0f;
    float aging_rate_per_hour = 0.0f;
    float aging_cap = 0.5f;
    float persistent_horizon_bias = 0.0f;
};

struct UrgencyNoiseConfig { float amplitude = 0.0f; uint64_t seed = 0; int64_t window_ms = 60000; };

struct UrgencyProfile {
    float weight = 1.0f;
    UrgencyWeights weights;
    std::map<IntentionKind, float> kind_bias;
    std::map<std::string, float> topic_bias;
    UrgencyNoiseConfig noise;
};

struct UrgencyOverlay {
    float weight = 1.0f;
    float urgency_weight_delta = 0.0f;
    float importance_weight_delta = 0.0f;
    float social_weight_delta = 0.0f;
    float aging_rate_per_hour_delta = 0.0f;
    float aging_cap_delta = 0.0f;
    float persistent_horizon_bias_delta = 0.0f;
    std::map<IntentionKind, float> kind_bias_delta;
    std::map<std::string, float> topic_bias_delta;
    float noise_amplitude_delta = 0.0f;
    uint64_t noise_seed_delta = 0;
    int64_t noise_window_ms_delta = 0;
};

} // namespace simulacrum::consilium::voluntas
