#include "cognitive/decision_policy.hpp"

#include <algorithm>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>

namespace simulacrum::cognitive {

namespace {

// Hitung bobot efektif kepribadian yang dimodulasi oleh kondisi emosi (model-agnostik via valence/arousal)
struct EffectiveWeights {
    float w_importance = 0.45f;
    float w_urgency    = 0.30f;
    float w_ease       = 0.25f;
    float w_social     = 0.35f;
};

EffectiveWeights compute_weights(const CognitiveTraits& traits, const AffectContext& affect) {
    const float vol = std::clamp(traits.emotional_volatility, 0.0f, 1.0f);
    const float val = std::clamp(affect.dimension("valence", 0.0f), -1.0f, 1.0f);
    const float aro = std::clamp(affect.dimension("arousal", 0.35f), 0.0f, 1.0f);

    float disc = std::clamp(traits.priority_discipline, 0.0f, 1.0f);
    float easy = std::clamp(traits.quick_win_bias, 0.0f, 1.0f);
    float soc  = std::clamp(traits.social_responsiveness, 0.0f, 1.0f);

    // Energi rendah / mood turun -> dorongan mencari quick-win (tugas mudah) naik, keinginan bicara sedikit turun
    if (aro < 0.35f || val < -0.20f) {
        easy = std::clamp(easy + 0.22f * vol, 0.0f, 1.0f);
        disc = std::clamp(disc - 0.10f * vol, 0.0f, 1.0f);
        if (val < -0.25f) soc = std::clamp(soc - 0.18f * vol, 0.0f, 1.0f);
    } else if (aro >= 0.55f && val >= 0.10f) {
        // Semangat tinggi & positif -> lebih siap menghadapi prioritas tinggi / tugas sulit
        disc = std::clamp(disc + 0.15f * vol, 0.0f, 1.0f);
    }

    if (affect.is_repeat_question) {
        // User mengulang pertanyaan -> naikkan dorongan sosial agar segera merespons/mengklarifikasi
        soc = std::clamp(soc + 0.20f, 0.0f, 1.0f);
    }

    EffectiveWeights w;
    w.w_importance = 0.20f + 0.55f * disc;
    w.w_urgency    = 0.20f + 0.35f * disc;
    w.w_ease       = 0.05f + 0.65f * easy;
    w.w_social     = 0.10f + 0.60f * soc;
    return w;
}

float compute_deadline_boost(int64_t deadline_ms, int64_t now_ms) {
    if (deadline_ms <= 0 || now_ms <= 0) return 0.0f;
    const int64_t remaining = deadline_ms - now_ms;
    if (remaining <= 0)         return 0.45f; // sudah jatuh tempo
    if (remaining <= 60 * 1000) return 0.30f; // < 1 menit
    if (remaining <= 5 * 60 * 1000) return 0.15f;
    return 0.0f;
}

} // namespace

PersonalityDecisionPolicy::PersonalityDecisionPolicy(CognitiveLogSink log_sink)
    : log_sink_(std::move(log_sink)) {}

bool PersonalityDecisionPolicy::is_goal_runnable(const GoalTask* goal, const std::unordered_map<int64_t, GoalTask>& goals) {
    if (!goal) return false;
    for (auto id : goal->depends_on) {
        auto dep = goals.find(id);
        if (dep == goals.end() || dep->second.status != GoalStatus::Achieved) return false;
    }
    return goal->status == GoalStatus::Open || goal->status == GoalStatus::InProgress;
}

float PersonalityDecisionPolicy::score_intention(const AgendaIntention& it,
                                                 const GoalTask* linked_goal,
                                                 const CognitiveTraits& traits,
                                                 const AffectContext& affect,
                                                 int64_t now_ms) const {
    const auto w = compute_weights(traits, affect);

    float importance = 0.45f;
    float ease       = std::clamp(it.ease_snapshot, 0.0f, 1.0f);
    float dl_boost   = 0.0f;

    if (linked_goal) {
        importance = std::clamp(linked_goal->importance, 0.0f, 1.0f);
        ease       = std::clamp(linked_goal->ease, 0.0f, 1.0f);
        dl_boost   = compute_deadline_boost(linked_goal->deadline_ms, now_ms);
    }

    // Eskalasi urgensi bertahap seiring mendekatnya batas waktu penundaan
    float eff_urgency = std::clamp(it.urgency, 0.0f, 1.0f);
    if (it.has_defer_deadline() && now_ms > it.defer_started_at_ms) {
        const float ratio = static_cast<float>(now_ms - it.defer_started_at_ms) /
                            static_cast<float>(std::max<int64_t>(1, it.max_defer_ms));
        eff_urgency = std::clamp(eff_urgency + 0.45f * std::clamp(ratio, 0.0f, 1.0f), 0.0f, 1.0f);
    }

    if (it.kind == IntentionKind::ReplyUser) {
        const float soc = std::clamp(it.social_expectation, 0.0f, 1.0f);
        float s = w.w_social * soc + w.w_urgency * eff_urgency + 0.10f * ease;
        // Jika balasan terikat GoalTask yang belum selesai, sedikit kurangi skor langsung
        // agar WorkFirst bisa menang ketika sesuai kepribadian
        if (linked_goal && !linked_goal->is_terminal()) {
            s -= 0.10f;
        }
        return std::clamp(s, 0.0f, 2.0f);
    }

    if (it.kind == IntentionKind::MaintainMemory) {
        // Pemeliharaan internal (konsolidasi / refleksi) selalu latar belakang lembut
        return std::clamp(0.15f + 0.15f * eff_urgency + 0.10f * ease, 0.0f, 1.0f);
    }

    if (it.kind == IntentionKind::AskUser || it.kind == IntentionKind::NotifyUser) {
        return std::clamp(w.w_social * 0.70f + w.w_urgency * eff_urgency + 0.15f * importance, 0.0f, 2.0f);
    }

    // AdvanceGoal: kombinasi importance + urgency + ease (yang menentukan easy-first vs high-priority-first!)
    float s = w.w_importance * importance + w.w_urgency * eff_urgency + w.w_ease * ease + dl_boost;
    return std::clamp(s, 0.0f, 2.5f);
}

ReplyDecision PersonalityDecisionPolicy::evaluate_incoming_reply(
        const AgendaIntention& reply_candidate,
        const std::vector<AgendaIntention>& competing_intentions,
        const std::unordered_map<int64_t, GoalTask>& goals_by_id,
        const CognitiveTraits& traits,
        const AffectContext& affect,
        int64_t now_ms) const {
    ReplyDecision out;

    const GoalTask* reply_goal = nullptr;
    if (reply_candidate.linked_goal_id > 0) {
        if (auto it = goals_by_id.find(reply_candidate.linked_goal_id); it != goals_by_id.end()) {
            reply_goal = &it->second;
        }
    }

    out.reply_score = score_intention(reply_candidate, reply_goal, traits, affect, now_ms);

    // 1. Evaluasi apakah AI memilih tidak menjawab (NoReply / diam)
    const bool low_expectation = (reply_candidate.social_expectation < 0.45f &&
                                  reply_candidate.urgency < 0.45f &&
                                  !affect.is_repeat_question);
    if (traits.allow_silence && low_expectation && out.reply_score < traits.silence_threshold) {
        out.kind = ReplyDecisionKind::NoReply;
        std::ostringstream oss;
        oss.imbue(std::locale::classic());
        oss << "no_reply score=" << std::fixed << std::setprecision(2) << out.reply_score
            << " < silence_threshold=" << traits.silence_threshold;
        out.reason = oss.str();
        if (log_sink_) log_sink_("COGNITIVE", out.reason, "");
        return out;
    }

    // 2. Bandingkan dengan niat kerja pesaing yang aktif (untuk memutuskan DeferReply vs ReplyNow)
    for (const auto& comp : competing_intentions) {
        if (comp.intention_id == reply_candidate.intention_id) continue;
        if (comp.status != IntentionStatus::Active) continue;
        if (comp.kind == IntentionKind::ReplyUser || comp.kind == IntentionKind::MaintainMemory) continue;

        const GoalTask* cg = nullptr;
        if (comp.linked_goal_id > 0) {
            auto git = goals_by_id.find(comp.linked_goal_id);
            if (git == goals_by_id.end() || !is_goal_runnable(&git->second, goals_by_id)) continue;
            cg = &git->second;
        }

        const float cs = score_intention(comp, cg, traits, affect, now_ms);
        if (cs > out.best_competitor_score) {
            out.best_competitor_score  = cs;
            out.competing_intention_id = comp.intention_id;
        }
    }

    const int64_t max_defer = reply_candidate.max_defer_ms > 0
                                  ? reply_candidate.max_defer_ms
                                  : std::max<int64_t>(1000, traits.default_reply_max_defer_ms);

    if (traits.allow_deferred_reply && out.competing_intention_id > 0 &&
        out.best_competitor_score > out.reply_score) {
        out.kind           = ReplyDecisionKind::DeferReply;
        out.max_defer_ms   = max_defer;
        out.defer_until_ms = now_ms + std::min<int64_t>(max_defer, 5000);
        std::ostringstream oss;
        oss.imbue(std::locale::classic());
        oss << "defer_reply max_ms=" << max_defer
            << " reply=" << std::fixed << std::setprecision(2) << out.reply_score
            << " < competitor#" << out.competing_intention_id << "=" << out.best_competitor_score;
        out.reason = oss.str();
        if (log_sink_) log_sink_("COGNITIVE", out.reason, "");
        return out;
    }

    out.kind = ReplyDecisionKind::ReplyNow;
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << "reply_now score=" << std::fixed << std::setprecision(2) << out.reply_score
        << " vs competitor=" << out.best_competitor_score;
    out.reason = oss.str();
    if (log_sink_) log_sink_("COGNITIVE", out.reason, "");
    return out;
}

IntentionSelection PersonalityDecisionPolicy::select_next_intention(
        const std::vector<AgendaIntention>& intentions,
        const std::unordered_map<int64_t, GoalTask>& goals_by_id,
        const CognitiveTraits& traits,
        const AffectContext& affect,
        int64_t now_ms) const {
    IntentionSelection sel;
    int64_t earliest_wake = std::numeric_limits<int64_t>::max();

    auto track_wake = [&](int64_t t) {
        if (t > 0 && t < earliest_wake) earliest_wake = t;
    };

    for (const auto& it : intentions) {
        if (it.status != IntentionStatus::Active && it.status != IntentionStatus::Deferred) {
            continue;
        }

        const GoalTask* goal = nullptr;
        if (it.linked_goal_id > 0) {
            auto git = goals_by_id.find(it.linked_goal_id);
            if (git != goals_by_id.end()) goal = &git->second;
            if (it.kind == IntentionKind::AdvanceGoal && !is_goal_runnable(goal, goals_by_id)) {
                continue;
            }
        }

        // 1. Cek Hard Escalation: batas waktu penundaan habis -> wajib segera dijalankan!
        if (it.is_defer_expired(now_ms)) {
            const float forced_score = (it.kind == IntentionKind::ReplyUser ? 20.0f : 10.0f) + it.urgency;
            if (!sel.has_selection || forced_score > sel.score) {
                sel.has_selection     = true;
                sel.intention_id      = it.intention_id;
                sel.score             = forced_score;
                sel.forced_by_timeout = true;
                sel.reason            = "defer_timeout_escalation intention=#" + std::to_string(it.intention_id);
            }
            continue;
        }

        // 2. Jika masih dalam jeda tidur penundaan (defer_until_ms belum tiba), catat waktu bangunnya
        if (it.status == IntentionStatus::Deferred) {
            if (it.defer_until_ms > now_ms) {
                track_wake(it.defer_until_ms);
                if (it.has_defer_deadline()) track_wake(it.defer_deadline_ms());
                continue;
            }
            if (it.has_defer_deadline()) track_wake(it.defer_deadline_ms());
        }

        const float sc = score_intention(it, goal, traits, affect, now_ms);
        if (!sel.has_selection || (!sel.forced_by_timeout && sc > sel.score)) {
            sel.has_selection     = true;
            sel.intention_id      = it.intention_id;
            sel.score             = sc;
            sel.forced_by_timeout = false;
            std::ostringstream oss;
            oss.imbue(std::locale::classic());
            oss << "selected intention=#" << it.intention_id
                << " (" << intention_kind_name(it.kind) << ")"
                << " score=" << std::fixed << std::setprecision(2) << sc;
            if (goal) {
                oss << " goal=#" << goal->goal_id
                    << "[" << difficulty_class_name(goal->difficulty) << "]";
            }
            sel.reason = oss.str();
        }
    }

    if (earliest_wake != std::numeric_limits<int64_t>::max()) {
        sel.earliest_wake_ms = earliest_wake;
    }
    return sel;
}

} // namespace simulacrum::cognitive
