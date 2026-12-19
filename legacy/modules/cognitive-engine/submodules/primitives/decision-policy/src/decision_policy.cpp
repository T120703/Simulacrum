#include "cognitive/decision_policy/decision_policy.hpp"

#include <algorithm>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>

namespace simulacrum::cognitive {

namespace {

struct EffectiveWeights {
    float importance = 0.45f;
    float urgency = 0.30f;
    float ease = 0.25f;
    float social = 0.35f;
};

EffectiveWeights compute_weights(const CognitiveTraits& traits, const AffectContext& affect) {
    const float volatility = std::clamp(traits.emotional_volatility, 0.0f, 1.0f);
    const float valence = std::clamp(affect.dimension("valence", 0.0f), -1.0f, 1.0f);
    const float arousal = std::clamp(affect.dimension("arousal", 0.35f), 0.0f, 1.0f);
    float discipline = std::clamp(traits.priority_discipline, 0.0f, 1.0f);
    float quick_win = std::clamp(traits.quick_win_bias, 0.0f, 1.0f);
    float social = std::clamp(traits.social_responsiveness, 0.0f, 1.0f);

    if (arousal < 0.35f || valence < -0.20f) {
        quick_win = std::clamp(quick_win + 0.22f * volatility, 0.0f, 1.0f);
        discipline = std::clamp(discipline - 0.10f * volatility, 0.0f, 1.0f);
        if (valence < -0.25f) social = std::clamp(social - 0.18f * volatility, 0.0f, 1.0f);
    } else if (arousal >= 0.55f && valence >= 0.10f) {
        discipline = std::clamp(discipline + 0.15f * volatility, 0.0f, 1.0f);
    }
    if (affect.is_repeat_question) social = std::clamp(social + 0.20f, 0.0f, 1.0f);

    return {0.20f + 0.55f * discipline,
            0.20f + 0.35f * discipline,
            0.05f + 0.65f * quick_win,
            0.10f + 0.60f * social};
}

float deadline_boost(int64_t deadline, int64_t now) {
    if (deadline <= 0 || now <= 0) return 0.0f;
    const int64_t remaining = deadline - now;
    if (remaining <= 0) return 0.45f;
    if (remaining <= 60 * 1000) return 0.30f;
    if (remaining <= 5 * 60 * 1000) return 0.15f;
    return 0.0f;
}

} // namespace

DecisionPolicyEngine::DecisionPolicyEngine(PolicyLogSink log_sink)
    : log_sink_(std::move(log_sink)) {}

float DecisionPolicyEngine::score_intention(const PolicyIntentionView& intention,
                                            const PolicyGoalView* linked_goal,
                                            const CognitiveTraits& traits,
                                            const AffectContext& affect,
                                            int64_t now_ms) const {
    const EffectiveWeights weights = compute_weights(traits, affect);
    float importance = 0.45f;
    float ease = std::clamp(intention.ease_snapshot, 0.0f, 1.0f);
    float deadline = 0.0f;

    if (linked_goal) {
        importance = std::clamp(linked_goal->importance, 0.0f, 1.0f);
        ease = std::clamp(linked_goal->ease, 0.0f, 1.0f);
        deadline = deadline_boost(linked_goal->deadline_ms, now_ms);
    }

    float urgency = std::clamp(intention.urgency, 0.0f, 1.0f);
    if (intention.has_defer_deadline() && now_ms > intention.defer_started_at_ms) {
        const float ratio = static_cast<float>(now_ms - intention.defer_started_at_ms) /
                            static_cast<float>(std::max<int64_t>(1, intention.max_defer_ms));
        urgency = std::clamp(urgency + 0.45f * std::clamp(ratio, 0.0f, 1.0f), 0.0f, 1.0f);
    }

    if (intention.kind == IntentionKind::ReplyUser) {
        float score = weights.social * std::clamp(intention.social_expectation, 0.0f, 1.0f)
                    + weights.urgency * urgency + 0.10f * ease;
        if (linked_goal && !linked_goal->is_terminal) score -= 0.10f;
        return std::clamp(score, 0.0f, 2.0f);
    }
    if (intention.kind == IntentionKind::MaintainMemory) {
        return std::clamp(0.15f + 0.15f * urgency + 0.10f * ease, 0.0f, 1.0f);
    }
    if (intention.kind == IntentionKind::AskUser || intention.kind == IntentionKind::NotifyUser) {
        return std::clamp(weights.social * 0.70f + weights.urgency * urgency + 0.15f * importance, 0.0f, 2.0f);
    }

    return std::clamp(weights.importance * importance + weights.urgency * urgency
                    + weights.ease * ease + deadline, 0.0f, 2.5f);
}

ReplyDecision DecisionPolicyEngine::evaluate_incoming_reply(
        const PolicyIntentionView& reply_candidate,
        const std::vector<PolicyIntentionView>& competing_intentions,
        const std::unordered_map<int64_t, PolicyGoalView>& goals_by_id,
        const CognitiveTraits& traits,
        const AffectContext& affect,
        int64_t now_ms) const {
    ReplyDecision decision;
    const PolicyGoalView* reply_goal = nullptr;
    if (reply_candidate.linked_goal_id > 0) {
        const auto found = goals_by_id.find(reply_candidate.linked_goal_id);
        if (found != goals_by_id.end()) reply_goal = &found->second;
    }
    decision.reply_score = score_intention(reply_candidate, reply_goal, traits, affect, now_ms);

    const bool low_expectation = reply_candidate.social_expectation < 0.45f
                              && reply_candidate.urgency < 0.45f
                              && !affect.is_repeat_question;
    if (traits.allow_silence && low_expectation && decision.reply_score < traits.silence_threshold) {
        decision.kind = ReplyDecisionKind::NoReply;
        decision.reason = "no_reply score=" + std::to_string(decision.reply_score);
        if (log_sink_) log_sink_("COGNITIVE", decision.reason, "");
        return decision;
    }

    for (const auto& competitor : competing_intentions) {
        if (competitor.intention_id == reply_candidate.intention_id) continue;
        if (competitor.status != IntentionStatus::Active) continue;
        if (competitor.kind == IntentionKind::ReplyUser || competitor.kind == IntentionKind::MaintainMemory) continue;

        const PolicyGoalView* competitor_goal = nullptr;
        if (competitor.linked_goal_id > 0) {
            const auto found = goals_by_id.find(competitor.linked_goal_id);
            if (found == goals_by_id.end() || !found->second.is_runnable) continue;
            competitor_goal = &found->second;
        }
        const float score = score_intention(competitor, competitor_goal, traits, affect, now_ms);
        if (score > decision.best_competitor_score) {
            decision.best_competitor_score = score;
            decision.competing_intention_id = competitor.intention_id;
        }
    }

    const int64_t max_defer = reply_candidate.max_defer_ms > 0
                            ? reply_candidate.max_defer_ms
                            : std::max<int64_t>(1000, traits.default_reply_max_defer_ms);
    if (traits.allow_deferred_reply && decision.competing_intention_id > 0
        && decision.best_competitor_score > decision.reply_score) {
        decision.kind = ReplyDecisionKind::DeferReply;
        decision.max_defer_ms = max_defer;
        decision.defer_until_ms = now_ms + std::min<int64_t>(max_defer, 5000);
        decision.reason = "defer_reply";
        if (log_sink_) log_sink_("COGNITIVE", decision.reason, "");
        return decision;
    }

    decision.kind = ReplyDecisionKind::ReplyNow;
    decision.reason = "reply_now";
    if (log_sink_) log_sink_("COGNITIVE", decision.reason, "");
    return decision;
}

IntentionSelection DecisionPolicyEngine::select_next_intention(
        const std::vector<PolicyIntentionView>& intentions,
        const std::unordered_map<int64_t, PolicyGoalView>& goals_by_id,
        const CognitiveTraits& traits,
        const AffectContext& affect,
        int64_t now_ms) const {
    IntentionSelection selection;
    int64_t earliest_wake = std::numeric_limits<int64_t>::max();

    for (const auto& intention : intentions) {
        if (intention.status != IntentionStatus::Active && intention.status != IntentionStatus::Deferred) continue;

        const PolicyGoalView* goal = nullptr;
        if (intention.linked_goal_id > 0) {
            const auto found = goals_by_id.find(intention.linked_goal_id);
            if (found != goals_by_id.end()) goal = &found->second;
            if ((intention.kind == IntentionKind::AdvanceGoal || intention.kind == IntentionKind::Curiosity) &&
                (!goal || !goal->is_runnable)) continue;
        }

        if (intention.is_defer_expired(now_ms)) {
            const float forced_score = (intention.kind == IntentionKind::ReplyUser ? 20.0f : 10.0f) + intention.urgency;
            if (!selection.has_selection || forced_score > selection.score) {
                selection = {true, intention.intention_id, forced_score, true, 0,
                             "defer_timeout_escalation intention=#" + std::to_string(intention.intention_id)};
            }
            continue;
        }

        if (intention.status == IntentionStatus::Deferred) {
            if (intention.defer_until_ms > now_ms) {
                earliest_wake = std::min(earliest_wake, intention.defer_until_ms);
                if (intention.has_defer_deadline()) earliest_wake = std::min(earliest_wake, intention.defer_deadline_ms());
                continue;
            }
            if (intention.has_defer_deadline()) earliest_wake = std::min(earliest_wake, intention.defer_deadline_ms());
        }

        const float score = score_intention(intention, goal, traits, affect, now_ms);
        if (!selection.has_selection || (!selection.forced_by_timeout && score > selection.score)) {
            selection = {true, intention.intention_id, score, false, 0,
                         "selected intention=#" + std::to_string(intention.intention_id)};
        }
    }

    if (earliest_wake != std::numeric_limits<int64_t>::max()) selection.earliest_wake_ms = earliest_wake;
    return selection;
}

} // namespace simulacrum::cognitive
