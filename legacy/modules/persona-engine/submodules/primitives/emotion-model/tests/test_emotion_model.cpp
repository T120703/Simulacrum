#include "emotion-model/emotion_model.hpp"

#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace simulacrum::emotion;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

void test_plutchik_model_inertia_cooldown_and_blocking() {
    PlutchikEmotionModel model;
    require(model.tag_similarity("joy", "trust") > 0.5f, "tetangga Plutchik mirip");
    require(model.tag_similarity("joy", "sadness") < 0.0f, "lawan 180° Plutchik negatif");

    EmotionPolicy pol;
    pol.baseline_tag = "neutral";
    pol.baseline_intensity = "low";
    pol.inertia_weight = 0.50f;
    pol.high_intensity_cooldown = 2;
    pol.idle_decay_sec = 60;
    pol.enforce_friction_grounding = true;

    EmotionState st = model.make_baseline(pol, 0);

    EmotionStepInput t1;
    t1.now_ms = 1000;
    t1.reaction = {true, "user.praise", "joy", "high", {{"valence", 0.9f}, {"arousal", 0.8f}}, false, false, {}};
    auto r1 = model.step(st, t1, pol);
    require(r1.current.primary_tag == "joy" && r1.current.intensity == "high" && r1.display_label == "ecstasy",
            "turn 1 harus mencapai ecstasy");

    EmotionStepInput t2 = t1;
    t2.now_ms = 2000;
    auto r2 = model.step(r1.current, t2, pol);
    require(r2.high_cooldown_clamped && r2.current.intensity == "medium",
            "high berturut-turut harus diturunkan ke medium");

    EmotionStepInput t3;
    t3.now_ms = 3000;
    t3.reaction = {true, "user.correction", "trust", "low", {{"valence", 0.1f}, {"arousal", 0.4f}}, true, true, {}};
    t3.intent = {true, "troubleshooting", "anticipation", "medium", {{"valence", 0.3f}, {"arousal", 0.6f}}, false, false, {}};
    auto r3 = model.step(r2.current, t3, pol);
    require(r3.friction_grounded && r3.current.primary_tag == "trust", "friction grounding ke trust");

    bool has_disgust = false, has_joy = false;
    for (const auto& b : r3.blocked_tags) {
        if (b == "disgust") has_disgust = true;
        if (b == "joy") has_joy = true;
    }
    require(has_disgust && has_joy, "blokir lawan dan joy");

    EmotionStepInput t4;
    t4.now_ms = 200000;
    auto r4 = model.step(r3.current, t4, pol);
    require(r4.idle_decayed && r4.current.primary_tag == "neutral", "idle decay kembali ke neutral");
}

void test_null_emotion_model() {
    NullEmotionModel model;
    EmotionPolicy pol;
    pol.baseline_tag = "calm";
    pol.baseline_intensity = "low";

    auto st = model.make_baseline(pol, 100);
    require(st.model_id == "none" && st.primary_tag == "calm", "baseline null model");

    EmotionStepInput in;
    in.now_ms = 500;
    in.reaction.active = true;
    in.reaction.target_tag = "anger";
    auto res = model.step(st, in, pol);
    require(res.current.primary_tag == "calm" && res.current.turn_counter == 1,
            "NullEmotionModel mempertahankan state statis");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"PlutchikEmotionModel inertia, cooldown, opposite blocking & decay", test_plutchik_model_inertia_cooldown_and_blocking},
        {"NullEmotionModel static baseline & step", test_null_emotion_model},
    };

    int failed = 0;
    std::cout << "=== EMOTION-MODEL TESTS ===\n";
    for (const auto& [name, fn] : suite) {
        try { fn(); std::cout << "[PASS] " << name << "\n"; }
        catch (const std::exception& e) {
            std::cout << "[FAIL] " << name << "\n       -> " << e.what() << "\n";
            ++failed;
        }
    }
    std::cout << "=== " << (suite.size() - failed) << " PASS, " << failed << " FAIL ===\n";
    return failed == 0 ? 0 : 1;
}
