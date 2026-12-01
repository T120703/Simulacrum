#include "agent/external_feedback_analyzer.hpp"
#include "agent/greeting_manager.hpp"
#include "agent/persona_store.hpp"
#include "agent/persona_trigger_matcher.hpp"
#include "agent/plutchik_emotion.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace simulacrum;
using namespace simulacrum::agent;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::absolute(std::filesystem::temp_directory_path()) /
               ("agent-persona-s2-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

// Mock dual embedder untuk intent::EmbeddingAdapter
class MockIntentEmbedder : public intent::EmbeddingAdapter {
public:
    bool initialize(const std::string&) override { return true; }
    bool ready() const override { return true; }
    int  dimension() const override { return 5; }
    std::string identity_fingerprint() const override { return "mock-s2-intent-v1"; }

    std::vector<float> embed(const std::string& text) override {
        std::string t = text;
        for (char& c : t) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        std::vector<float> v = {0.05f, 0.05f, 0.05f, 0.05f, 0.05f};
        if (t.find("halo") != std::string::npos || t.find("pagi") != std::string::npos)         v[0] += 1.0f;
        if (t.find("error") != std::string::npos || t.find("bug") != std::string::npos ||
            t.find("cmake") != std::string::npos)                                                v[1] += 1.0f;
        if (t.find("salah") != std::string::npos || t.find("bukan gitu") != std::string::npos)   v[2] += 1.0f;
        if (t.find("keren") != std::string::npos || t.find("mantap") != std::string::npos ||
            t.find("makasih") != std::string::npos)                                              v[3] += 1.0f;
        if (t.find("cuaca") != std::string::npos || t.find("sistem") != std::string::npos)       v[4] += 1.0f;
        float n = 0.0f;
        for (float x : v) n += x * x;
        n = std::sqrt(n);
        for (float& x : v) x /= n;
        return v;
    }
};

void seed_basic_triggers(PersonaStore& store) {
    PersonaTriggerRule greet;
    greet.trigger_id       = "tr_intent_greet";
    greet.trigger_kind     = "intent";
    greet.tag              = "greeting";
    greet.trigger_examples = {"halo", "pagi", "selamat pagi"};
    greet.target_emotion   = PlutchikEmotion::Joy;
    greet.target_intensity = EmotionIntensity::Low;
    greet.valence_target   = 0.50f;
    greet.arousal_target   = 0.40f;
    greet.priority         = 10;
    require(store.upsert_trigger(greet), "upsert greet");

    PersonaTriggerRule trb;
    trb.trigger_id       = "tr_intent_troubleshoot";
    trb.trigger_kind     = "intent";
    trb.tag              = "troubleshooting";
    trb.trigger_examples = {"error build cmake", "ada bug di kode"};
    trb.target_emotion   = PlutchikEmotion::Anticipation;
    trb.target_intensity = EmotionIntensity::Medium;
    trb.valence_target   = 0.20f;
    trb.arousal_target   = 0.65f;
    trb.priority         = 10;
    require(store.upsert_trigger(trb), "upsert troubleshoot");

    PersonaTriggerRule praise;
    praise.trigger_id         = "tr_react_praise";
    praise.trigger_kind       = "reaction";
    praise.tag                = "user.praise";
    praise.trigger_examples   = {"keren banget", "mantap makasih"};
    praise.target_emotion     = PlutchikEmotion::Joy;
    praise.target_intensity   = EmotionIntensity::Medium;
    praise.valence_target     = 0.80f;
    praise.arousal_target     = 0.65f;
    praise.satisfaction_delta = 0.25f;
    praise.priority           = 20;
    require(store.upsert_trigger(praise), "upsert praise");

    PersonaTriggerRule corr;
    corr.trigger_id         = "tr_react_correction";
    corr.trigger_kind       = "reaction";
    corr.tag                = "user.correction";
    corr.trigger_examples   = {"salah bukan gitu", "kamu keliru"};
    corr.target_emotion     = PlutchikEmotion::Trust;
    corr.target_intensity   = EmotionIntensity::Low;
    corr.valence_target     = 0.10f;
    corr.arousal_target     = 0.45f;
    corr.satisfaction_delta = -0.35f;
    corr.block_opposite     = true;
    corr.priority           = 30;
    require(store.upsert_trigger(corr), "upsert correction");

    PersonaTriggerRule startup;
    startup.trigger_id       = "tr_sys_startup_ret";
    startup.trigger_kind     = "system_event";
    startup.tag              = "startup_greeting";
    startup.context_flag     = "returning_after_gap";
    startup.target_emotion   = PlutchikEmotion::Trust;
    startup.target_intensity = EmotionIntensity::Low;
    startup.valence_target   = 0.45f;
    startup.arousal_target   = 0.35f;
    startup.priority         = 15;
    require(store.upsert_trigger(startup), "upsert startup");
}

void test_trigger_matcher_embedding_and_lexical_fallback() {
    TempDir tmp;
    PersonaStore store;
    std::string err;
    require(store.open((tmp.path / "persona.sqlite").string(), err), "open store");
    require(store.ensure_default_profile(), "default profile");
    seed_basic_triggers(store);

    // 1. Mode embedding (memakai IntentRecognizer + cache proto.bin)
    auto emb = std::make_shared<MockIntentEmbedder>();
    PersonaTriggerMatcher matcher(&store);
    matcher.configure(&store, emb, (tmp.path / "persona_proto.bin").string());
    require(matcher.reload() && matcher.using_embeddings(), "reload embedding mode");

    // Pesan gabungan reaction + intent sekaligus: "Salah bukan gitu, error build cmake masih muncul"
    auto m = matcher.match("Salah bukan gitu, error build cmake masih muncul");
    require(m.reaction.matched && m.reaction.tag == "user.correction", "deteksi reaction user.correction");
    require(m.intent.matched && m.intent.tag == "troubleshooting", "deteksi intent troubleshooting");

    // 2. Mode lexical fallback (tanpa embedding adapter)
    PersonaTriggerMatcher lex_matcher(&store);
    lex_matcher.configure(&store, nullptr);
    require(lex_matcher.reload() && !lex_matcher.using_embeddings(), "reload lexical mode");

    auto ml = lex_matcher.match("Pagi! Mantap makasih ya!");
    require(ml.intent.matched && ml.intent.tag == "greeting", "lexical detect greeting");
    require(ml.reaction.matched && ml.reaction.tag == "user.praise", "lexical detect user.praise");

    // 3. Cache otomatis invalid saat aturan DB berubah
    PersonaTriggerMatcher cached(&store);
    cached.configure(&store, emb, (tmp.path / "persona_proto.bin").string());
    require(cached.reload(), "reload cache hit");
    require(store.remove_trigger("tr_react_praise"), "hapus trigger di DB");
    PersonaTriggerMatcher invalidated(&store);
    invalidated.configure(&store, emb, (tmp.path / "persona_proto.bin").string());
    require(invalidated.reload(), "reload setelah DB berubah");
    auto changed = invalidated.match("Mantap makasih ya!");
    require(!changed.reaction.matched || changed.reaction.tag != "user.praise",
            "cache harus invalid setelah aturan dihapus dari DB");
}

void test_external_feedback_analyzer_and_emotion_pipeline() {
    TempDir tmp;
    PersonaStore store;
    std::string err;
    require(store.open((tmp.path / "persona.sqlite").string(), err), "open store");
    require(store.ensure_default_profile(), "default profile");
    seed_basic_triggers(store);

    PersonaTriggerMatcher matcher(&store);
    matcher.configure(&store, std::make_shared<MockIntentEmbedder>());
    require(matcher.reload(), "reload");

    FeedbackAnalyzerConfig fcfg;
    fcfg.idle_decay_sec = 60;
    ExternalFeedbackAnalyzer analyzer(fcfg, &store, &matcher);
    EmotionStateMachine sm(store.load_profile().to_emotion_policy(60));

    // A. User memuji (user.praise) + tanda seru beruntun -> Joy/Medium + S_delayed tinggi
    {
        FeedbackAnalysisInput in;
        in.user_input          = "Keren banget!! Mantap makasih!!";
        in.prev_user_text      = "Tolong jelaskan H-CSR";
        in.prev_assistant_text = "H-CSR memecah edge menjadi chunk 256.";
        in.prev_turn_at_ms     = 10000;
        in.now_ms              = 15000;
        auto rep = analyzer.analyze(in);
        require(rep.has_delayed_feedback && rep.s_delayed >= 0.85f, "praise menaikkan S_delayed");
        require(rep.surface_arousal_delta > 0.10f, "!! menaikkan surface_arousal_delta");

        auto tr = sm.step(rep.emotion_input);
        require(tr.current.emotion == PlutchikEmotion::Joy, "praise menggeser ke Joy");
    }

    // B. User mengoreksi sambil troubleshooting -> reaction kendalikan emosi (Trust/Low),
    //    intent tetap "troubleshooting", Disgust & Joy terblokir, S_delayed turun!
    {
        FeedbackAnalysisInput in;
        in.user_input          = "Salah bukan gitu, error build cmake masih keluar";
        in.prev_user_text      = "Kenapa build gagal?";
        in.prev_assistant_text = "Coba hapus folder build.";
        in.prev_turn_at_ms     = 15000;
        in.now_ms              = 22000;
        auto rep = analyzer.analyze(in);
        require(rep.is_friction, "user.correction harus menandai is_friction");
        require(rep.resolved_intent_tag == "troubleshooting", "slot exemplar tetap troubleshooting");
        require(rep.s_delayed <= 0.35f, "koreksi menurunkan S_delayed");

        auto tr = sm.step(rep.emotion_input);
        require(tr.friction_grounded && tr.current.emotion == PlutchikEmotion::Trust,
                "friction grounding menggeser emosi ke Trust (acceptance)");
        require(!tr.blocked_emotions.empty(), "blocked_emotions terisi untuk PersonaStore");
    }

    // C. User mengulang pertanyaan yang hampir sama persis -> sys.repeat_question!
    {
        FeedbackAnalysisInput in;
        in.user_input          = "Bagaimana cara fix link sqlite3 di cmake ya?";
        in.prev_user_text      = "Bagaimana cara fix link sqlite3 di cmake?";
        in.prev_assistant_text = "Coba cek konfigurasi umum.";
        in.prev_turn_at_ms     = 22000;
        in.now_ms              = 35000;
        auto rep = analyzer.analyze(in);
        require(rep.is_repeat_question && rep.is_friction,
                "pertanyaan berulang harus memicu sys.repeat_question & is_friction");
        require(rep.s_delayed <= 0.35f, "repeat_question menurunkan S_delayed");
        require(rep.emotion_input.reaction.active &&
                rep.emotion_input.reaction.tag == "sys.repeat_question",
                "sys.repeat_question mengisi sinyal reaction");
    }

    // D. Jeda panjang (> 60 detik) -> is_long_pause, force_idle_decay, & S_delayed tidak menghukum sesi lama
    {
        FeedbackAnalysisInput in;
        in.user_input          = "Halo pagi!";
        in.prev_user_text      = "Halo pagi!";
        in.prev_assistant_text = "Jawaban sesi kemarin.";
        in.prev_turn_at_ms     = 35000;
        in.now_ms              = 300000;
        auto rep = analyzer.analyze(in);
        require(rep.is_long_pause && !rep.is_repeat_question && !rep.has_delayed_feedback,
                "jeda panjang menonaktifkan repeat_question & S_delayed untuk sesi lama");
        require(rep.is_greeting, "deteksi is_greeting");
    }
}

void test_greeting_manager_contexts_and_startup_plan() {
    TempDir tmp;
    PersonaStore store;
    std::string err;
    require(store.open((tmp.path / "persona.sqlite").string(), err), "open store");
    require(store.ensure_default_profile(), "default profile");
    seed_basic_triggers(store);

    GreetingManager gm(1800);

    // 1. First time di pagi hari (jam 08:00)
    auto c1 = gm.build_context(0, 0, 10000, "", 8);
    require(c1.arrival == ArrivalStatus::FirstTime && c1.time_flag == "morning", "first_time + morning");

    // 2. Returning soon (jeda 5 menit) membawa warm_topic_label
    auto c2 = gm.build_context(6, 10000, 10000 + 300 * 1000, "Proyek/LAM", 13);
    require(c2.arrival == ArrivalStatus::ReturningSoon && c2.time_flag == "afternoon" &&
            c2.warm_topic_label == "Proyek/LAM", "returning_soon + warm_topic");

    // 3. Returning after gap (jeda 2 jam) di malam hari -> mengambil aturan startup DB & force_idle_decay
    auto c3 = gm.build_context(10, 10000, 10000 + 7200 * 1000, "Proyek/LAM", 21);
    require(c3.arrival == ArrivalStatus::ReturningAfterGap && c3.time_flag == "night" &&
            c3.warm_topic_label.empty(), "returning_after_gap membersihkan warm_topic");

    auto plan = gm.build_startup_plan(&store, c3, 10000 + 7200 * 1000);
    require(plan.emotion_input.force_idle_decay, "returning_after_gap wajib force_idle_decay");
    require(plan.emotion_input.intent.emotion == PlutchikEmotion::Trust,
            "plan startup mengambil aturan tr_sys_startup_ret dari DB");
    require(plan.situation_block.find("malam") != std::string::npos &&
            plan.situation_block.find("kembali setelah jeda") != std::string::npos,
            "situation_block memuat waktu & status kedatangan");

    const std::string note = GreetingManager::render_previous_startup_note("Malam! Siap lanjut?");
    require(note.find("SAPAAN PEMBUKA KAMU TADI") != std::string::npos, "startup note ephemeral");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"PersonaTriggerMatcher embedding & lexical fallback",
         test_trigger_matcher_embedding_and_lexical_fallback},
        {"ExternalFeedbackAnalyzer (A+B), repeat_question, S_delayed & Emotion",
         test_external_feedback_analyzer_and_emotion_pipeline},
        {"GreetingManager waktu, arrival status & StartupGreetingPlan",
         test_greeting_manager_contexts_and_startup_plan},
    };

    int failed = 0;
    std::cout << "=== AGENT-APP PERSONA STAGE 2 TESTS ===\n";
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
