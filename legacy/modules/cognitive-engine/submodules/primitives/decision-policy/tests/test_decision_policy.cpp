#include "cognitive/decision_policy/decision_policy.hpp"

#include <iostream>
#include <stdexcept>
#include <unordered_map>

using namespace simulacrum::cognitive;

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("TEST GAGAL: " + message);
}

void test_quick_win_vs_priority() {
    std::unordered_map<int64_t, PolicyGoalView> goals = {
        {1, {1, 0.90f, 0.15f, 0, false, true, "hard"}},
        {2, {2, 0.40f, 0.92f, 0, false, true, "easy"}}
    };
    PolicyIntentionView hard{10, IntentionKind::AdvanceGoal, IntentionStatus::Active, 1, 0.55f, 0.50f, 0.50f, 0, 0, 0};
    PolicyIntentionView easy{11, IntentionKind::AdvanceGoal, IntentionStatus::Active, 2, 0.50f, 0.50f, 0.50f, 0, 0, 0};

    DecisionPolicyEngine engine;
    AffectContext low_energy;
    low_energy.dimensions = {{"valence", -0.10f}, {"arousal", 0.25f}};
    CognitiveTraits quick;
    quick.priority_discipline = 0.25f;
    quick.quick_win_bias = 0.90f;
    quick.emotional_volatility = 0.60f;
    require(engine.select_next_intention({hard, easy}, goals, quick, low_energy, 1000).intention_id == 11,
            "quick-win memilih tugas mudah");

    CognitiveTraits priority;
    priority.priority_discipline = 0.95f;
    priority.quick_win_bias = 0.10f;
    priority.emotional_volatility = 0.50f;
    AffectContext high_energy;
    high_energy.dimensions = {{"valence", 0.65f}, {"arousal", 0.75f}};
    require(engine.select_next_intention({hard, easy}, goals, priority, high_energy, 1000).intention_id == 10,
            "priority-driven memilih tugas penting");
}

void test_silence_defer_timeout() {
    DecisionPolicyEngine engine;
    const CognitiveTraits traits = CognitiveTraits::from_json({
        {"priority_discipline", 0.70f}, {"quick_win_bias", 0.45f},
        {"social_responsiveness", 0.45f}, {"silence_threshold", 0.30f},
        {"default_reply_max_defer_ms", 20000}, {"allow_deferred_reply", true}, {"allow_silence", true}
    });
    AffectContext calm;
    calm.dimensions = {{"valence", 0.0f}, {"arousal", 0.35f}};

    PolicyIntentionView passive{100, IntentionKind::ReplyUser, IntentionStatus::Active, 0, 0.10f, 0.15f, 0.50f, 0, 0, 0};
    require(engine.evaluate_incoming_reply(passive, {}, {}, traits, calm, 1000).kind == ReplyDecisionKind::NoReply,
            "pesan pasif memilih NoReply");

    std::unordered_map<int64_t, PolicyGoalView> goals = {
        {5, {5, 0.90f, 0.75f, 0, false, true, "easy"}}
    };
    PolicyIntentionView work{101, IntentionKind::AdvanceGoal, IntentionStatus::Active, 5, 0.80f, 0.50f, 0.75f, 0, 0, 0};
    PolicyIntentionView reply{102, IntentionKind::ReplyUser, IntentionStatus::Active, 5, 0.50f, 0.65f, 0.75f, 0, 0, 0};
    auto deferred = engine.evaluate_incoming_reply(reply, {work}, goals, traits, calm, 1000);
    require(deferred.kind == ReplyDecisionKind::DeferReply && deferred.max_defer_ms == 20000,
            "niat kerja memilih DeferReply");

    reply.status = IntentionStatus::Deferred;
    reply.defer_started_at_ms = 1000;
    reply.defer_until_ms = 6000;
    reply.max_defer_ms = 20000;
    auto before = engine.select_next_intention({work, reply}, goals, traits, calm, 3000);
    require(before.intention_id == 101 && before.earliest_wake_ms == 6000,
            "sebelum timeout work dipilih");

    auto expired = engine.select_next_intention({work, reply}, goals, traits, calm, 21000);
    require(expired.intention_id == 102 && expired.forced_by_timeout,
            "timeout memaksa ReplyUser");
}

} // namespace

int main() {
    try {
        test_quick_win_vs_priority();
        std::cout << "[PASS] DecisionPolicyEngine quick-win vs priority\n";
        test_silence_defer_timeout();
        std::cout << "[PASS] DecisionPolicyEngine NoReply, DeferReply, timeout\n";
        return 0;
    } catch (const std::exception& error) {
        std::cout << "[FAIL] " << error.what() << "\n";
        return 1;
    }
}
