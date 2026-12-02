#pragma once

#include "cognitive/cognitive_types.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::cognitive {

enum class ReplyDecisionKind : uint8_t {
    ReplyNow = 0,
    DeferReply,
    NoReply
};

inline const char* reply_decision_kind_name(ReplyDecisionKind k) {
    switch (k) {
        case ReplyDecisionKind::ReplyNow:   return "reply_now";
        case ReplyDecisionKind::DeferReply: return "defer_reply";
        case ReplyDecisionKind::NoReply:    return "no_reply";
    }
    return "reply_now";
}

struct ReplyDecision {
    ReplyDecisionKind kind                   = ReplyDecisionKind::ReplyNow;
    float             reply_score            = 0.0f;
    float             best_competitor_score  = 0.0f;
    int64_t           competing_intention_id = 0;
    int64_t           defer_until_ms         = 0;
    int64_t           max_defer_ms           = 0;
    std::string       reason;
};

struct IntentionSelection {
    bool        has_selection     = false;
    int64_t     intention_id      = 0;
    float       score             = 0.0f;
    bool        forced_by_timeout = false; // true jika batas waktu penundaan tercapai
    int64_t     earliest_wake_ms  = 0;     // waktu bangun berikutnya untuk scheduler wait_until
    std::string reason;
};

// Arbitrase keputusan berbasis kepribadian (CognitiveTraits), emosi (AffectContext),
// tingkat kemudahan/prioritas GoalTask, dan batas waktu penundaan (max_defer_ms).
class PersonalityDecisionPolicy {
public:
    explicit PersonalityDecisionPolicy(CognitiveLogSink log_sink = nullptr);

    void set_log_sink(CognitiveLogSink log_sink) { log_sink_ = std::move(log_sink); }

    // Hitung skor daya tarik 1 AgendaIntention pada waktu now_ms
    float score_intention(const AgendaIntention& intention,
                          const GoalTask* linked_goal,
                          const CognitiveTraits& traits,
                          const AffectContext& affect,
                          int64_t now_ms) const;

    // Keputusan cepat ketika stimulus pesan user memunculkan niat ReplyUser:
    // memilih ReplyNow | DeferReply (berbatas waktu) | NoReply (diam).
    ReplyDecision evaluate_incoming_reply(
        const AgendaIntention& reply_candidate,
        const std::vector<AgendaIntention>& competing_intentions,
        const std::unordered_map<int64_t, GoalTask>& goals_by_id,
        const CognitiveTraits& traits,
        const AffectContext& affect,
        int64_t now_ms) const;

    // Pilih niat berikutnya yang akan dijalankan oleh Active Scheduler (atau waktu bangunnya)
    IntentionSelection select_next_intention(
        const std::vector<AgendaIntention>& intentions,
        const std::unordered_map<int64_t, GoalTask>& goals_by_id,
        const CognitiveTraits& traits,
        const AffectContext& affect,
        int64_t now_ms) const;

private:
    static bool is_goal_runnable(const GoalTask* goal, const std::unordered_map<int64_t, GoalTask>& goals);

    CognitiveLogSink log_sink_;
};

} // namespace simulacrum::cognitive
