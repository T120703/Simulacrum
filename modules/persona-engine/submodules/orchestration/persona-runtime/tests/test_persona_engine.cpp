#include "persona/persona_engine.hpp"
#include "persona/persona_prompt_formatter.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace simulacrum::persona;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::absolute(std::filesystem::temp_directory_path()) /
               ("persona-engine-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

// Contoh Custom EmotionModel bebas (mis. model RPG/Companion non-Plutchik)
class CustomMoodModel final : public EmotionModel {
public:
    std::string model_id() const override { return "custom_mood"; }

    EmotionState make_baseline(const EmotionPolicy&, int64_t now_ms) const override {
        EmotionState st;
        st.model_id           = "custom_mood";
        st.primary_tag        = "calm";
        st.intensity          = "low";
        st.dimensions         = {{"energy", 0.50f}, {"warmth", 0.60f}};
        st.last_updated_at_ms = now_ms;
        return st;
    }

    float tag_similarity(const std::string& a, const std::string& b) const override {
        if (a == b) return 1.0f;
        if ((a == "curious" && b == "calm") || (a == "calm" && b == "curious")) return 0.70f;
        if ((a == "grumpy" && b == "playful") || (a == "playful" && b == "grumpy")) return -1.0f;
        return 0.0f;
    }

    EmotionStepResult step(const EmotionState& current,
                           const EmotionStepInput& in,
                           const EmotionPolicy& policy) const override {
        EmotionStepResult r;
        r.previous = current;
        r.current  = current.primary_tag.empty() ? make_baseline(policy, in.now_ms) : current;
        if (in.reaction.active && !in.reaction.target_tag.empty()) {
            r.current.primary_tag = in.reaction.target_tag;
        } else if (in.intent.active && !in.intent.target_tag.empty()) {
            r.current.primary_tag = in.intent.target_tag;
        }
        r.current.turn_counter += 1;
        if (in.now_ms > 0) r.current.last_updated_at_ms = in.now_ms;
        r.display_label = "mood:" + r.current.primary_tag;
        r.reason        = "custom_step->" + r.current.primary_tag;
        return r;
    }
};

void test_engine_4_primitives_multises_dryrun_and_hooks() {
    TempDir tmp;
    PersonaConfig cfg;
    cfg.db_path        = (tmp.path / "persona.sqlite").string();
    cfg.idle_decay_sec = 600;

    PersonaEngine engine;
    require(engine.open(cfg).ok(), "open PersonaEngine");

    // Tambah trigger & exemplar
    PersonaTriggerRule praise{"tr_praise", "reaction", "user.praise", "", {"keren banget"}, {},
                              "joy", "medium", 0.8f, 0.7f, {}, 0.25f, false, 20};
    require(engine.store().upsert_trigger(praise), "upsert trigger");

    PersonaExemplar ex{"ex_1", "seed", "casual", "joy", "medium",
                       "Cuaca hari ini cerah", "Asik banget!", 0.70f, 0.70f, 0, 0, 0, 0, {}, ""};
    require(engine.store().upsert_exemplar(ex), "upsert exemplar");
    require(engine.reload().ok(), "reload");

    // Uji hook ekstensi
    bool hook_called = false;
    engine.set_post_feedback_hook([&](const std::string&, float, const std::vector<std::string>&, size_t) {
        hook_called = true;
    });

    // 1. Startup greeting via SystemEvent
    auto s_start = PersonaStimulus::system_event("startup_greeting", 1000, "s1");
    auto r_start = engine.appraise(s_start);
    require(r_start.ok() && r_start.value.startup_plan.has_value(), "startup_greeting plan");
    auto g_start = engine.select_guidance(GuidanceQuery::from_appraisal(r_start.value));
    require(g_start.ok(), "guidance startup");
    ResponseRecord rec_start;
    rec_start.session_id                 = "s1";
    rec_start.response_text              = "Halo! Siap mulai hari ini?";
    rec_start.stage_for_feedback         = false;
    rec_start.remember_as_proactive_note = true;
    require(engine.record_response(rec_start).ok(), "record startup note");

    // 2. Prompt turn normal + format output + commit staging
    auto s1 = PersonaStimulus::from_prompt("Keren banget hasilnya!!", "user", 2000, "s1");
    auto a1 = engine.appraise(s1);
    require(a1.ok() && a1.value.emotion_transition.current.primary_tag == "joy", "praise -> joy");

    auto g1 = engine.select_guidance(GuidanceQuery::from_appraisal(a1.value));
    require(g1.ok() && !g1.value.exemplars.empty(), "select guidance");
    const std::string formatted = PersonaPromptFormatter::format_guidance_block(g1.value.to_format_input());
    require(formatted.find("[PERSONA:") != std::string::npos &&
            formatted.find("SAPAAN PEMBUKA KAMU TADI") != std::string::npos,
            "formatter menghasilkan blok persona + catatan startup");

    ResponseRecord rr;
    rr.session_id        = "s1";
    rr.stimulus_text     = "Keren banget hasilnya!!";
    rr.response_text     = "Makasih banyak!";
    rr.used_exemplar_ids = g1.value.used_exemplar_ids;
    rr.now_ms            = 2500;
    require(engine.record_response(rr).ok(), "record_response");

    // 3. Dry-run (persist_state=false + state_override) tidak mengubah emosi s1
    auto s_dry = PersonaStimulus::from_prompt("halo", "user", 3000, "s1");
    s_dry.persist_state = false;
    auto before_em = engine.emotion_state("s1");
    require(engine.appraise(s_dry).ok(), "dry-run appraise");
    require(engine.emotion_state("s1").turn_counter == before_em.turn_counter,
            "dry-run tidak boleh mengubah state sesi");

    // 4. Isolasi multi-sesi: s2 tetap neutral sementara s1 joy
    require(engine.emotion_state("s2").primary_tag == "neutral", "s2 terisolasi dari s1");

    // 5. Explicit feedback memicu PostFeedbackHook & menaikkan bobot exemplar
    require(engine.apply_feedback(0.95f, {}, "s1").ok() && hook_called, "explicit feedback + hook");
    require(engine.store().get_exemplar("ex_1")->salience_weight > 0.70f, "bobot exemplar naik");
}

void test_pluggable_custom_emotion_model() {
    TempDir tmp;
    PersonaConfig cfg;
    cfg.db_path = (tmp.path / "custom.sqlite").string();

    PersonaEngine engine;
    require(engine.open(cfg, nullptr, nullptr, std::make_shared<CustomMoodModel>()).ok(),
            "open dengan CustomMoodModel");

    PersonaTriggerRule tr{"tr_cur", "intent", "explore", "", {"coba cek"}, {},
                          "curious", "low", 0.0f, 0.5f, {}, 0.0f, false, 10};
    require(engine.store().upsert_trigger(tr) && engine.reload().ok(), "seed custom trigger");

    auto app = engine.appraise(PersonaStimulus::from_prompt("coba cek modul ini", "user", 1000));
    require(app.ok() &&
            app.value.emotion_transition.current.model_id == "custom_mood" &&
            app.value.emotion_transition.current.primary_tag == "curious" &&
            app.value.emotion_transition.display_label == "mood:curious",
            "CustomMoodModel berjalan penuh di PersonaEngine");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"PersonaEngine 4 primitif, multi-session, dry-run, formatter & hooks",
         test_engine_4_primitives_multises_dryrun_and_hooks},
        {"PersonaEngine pluggable CustomEmotionModel (non-Plutchik)",
         test_pluggable_custom_emotion_model},
    };

    int failed = 0;
    std::cout << "=== PERSONA ENGINE TESTS ===\n";
    for (const auto& [name, fn] : suite) {
        try {
            fn();
            std::cout << "[PASS] " << name << "\n";
        } catch (const std::exception& e) {
            std::cout << "[FAIL] " << name << "\n       -> " << e.what() << "\n";
            ++failed;
        }
    }
    std::cout << "=== " << (suite.size() - failed) << " PASS, " << failed << " FAIL ===\n";
    return failed == 0 ? 0 : 1;
}