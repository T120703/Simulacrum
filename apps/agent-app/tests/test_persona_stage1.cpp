#include "agent/persona_store.hpp"
#include "agent/plutchik_emotion.hpp"

#include <sqlite3.h>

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
               ("agent-persona-s1-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

class MockPersonaEmbedder : public memory::MemoryEmbeddingAdapter {
public:
    bool initialize(const std::string&) override { return true; }
    bool ready() const override { return true; }
    int32_t dimension() const override { return 4; }
    memory::EmbeddingIdentityInfo identity() const override {
        return {"mock-persona-emb", "v1", 4, "mean", true, "pre1"};
    }
    std::vector<float> embed(const std::string& text) override {
        std::string t = text;
        for (char& c : t) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        std::vector<float> v = {0.05f, 0.05f, 0.05f, 0.05f};
        if (t.find("cmake") != std::string::npos || t.find("build") != std::string::npos) v[0] += 1.0f;
        if (t.find("kopi") != std::string::npos || t.find("sarapan") != std::string::npos) v[1] += 1.0f;
        if (t.find("hujan") != std::string::npos || t.find("cuaca") != std::string::npos)  v[2] += 1.0f;
        if (t.find("kucing") != std::string::npos)                                          v[3] += 1.0f;
        float n = 0.0f;
        for (float x : v) n += x * x;
        n = std::sqrt(n);
        for (float& x : v) x /= n;
        return v;
    }
};

void test_plutchik_wheel_geometry_and_labels() {
    require(std::string(plutchik_specific_label(PlutchikEmotion::Joy, EmotionIntensity::Low)) == "serenity", "joy/low");
    require(std::string(plutchik_specific_label(PlutchikEmotion::Joy, EmotionIntensity::High)) == "ecstasy", "joy/high");
    require(std::string(plutchik_specific_label(PlutchikEmotion::Anticipation, EmotionIntensity::Low)) == "interest", "anticipation/low");
    require(std::string(plutchik_specific_label(PlutchikEmotion::Anticipation, EmotionIntensity::High)) == "vigilance", "anticipation/high");
    require(std::string(plutchik_specific_label(PlutchikEmotion::Anger, EmotionIntensity::Low)) == "annoyance", "anger/low");

    require(plutchik_are_opposites(PlutchikEmotion::Joy, PlutchikEmotion::Sadness), "joy <-> sadness");
    require(plutchik_are_opposites(PlutchikEmotion::Trust, PlutchikEmotion::Disgust), "trust <-> disgust");
    require(plutchik_are_opposites(PlutchikEmotion::Fear, PlutchikEmotion::Anger), "fear <-> anger");
    require(plutchik_are_opposites(PlutchikEmotion::Surprise, PlutchikEmotion::Anticipation), "surprise <-> anticipation");
    require(plutchik_wheel_distance(PlutchikEmotion::Joy, PlutchikEmotion::Sadness) == 4, "jarak lawan = 4");

    const auto [n1, n2] = plutchik_neighbors(PlutchikEmotion::Joy);
    require(n1 == PlutchikEmotion::Anticipation && n2 == PlutchikEmotion::Trust, "tetangga Joy = Anticipation & Trust");
}

void test_emotion_state_machine_inertia_cooldown_and_opposite_blocking() {
    EmotionPolicy pol;
    pol.baseline_emotion           = PlutchikEmotion::Neutral;
    pol.baseline_intensity         = EmotionIntensity::Low;
    pol.inertia_weight             = 0.50f;
    pol.high_intensity_cooldown    = 2;
    pol.idle_decay_sec             = 60;
    pol.enforce_friction_grounding = true;

    EmotionStateMachine sm(pol);

    // 1. Masuk ke Joy/High -> harus sukses & menyalakan high_cooldown=2
    EmotionTransitionInput t1;
    t1.now_ms = 1000;
    t1.reaction = {true, "user.praise", PlutchikEmotion::Joy, EmotionIntensity::High, 0.9f, 0.8f, false, false};
    auto r1 = sm.step(t1);
    require(r1.current.emotion == PlutchikEmotion::Joy && r1.current.intensity == EmotionIntensity::High,
            "turn 1 harus mencapai ecstasy (joy/high)");
    require(r1.current.high_cooldown_remaining == 2, "high cooldown aktif = 2");

    // 2. Coba Joy/High lagi berturut-turut -> wajib di-clamp ke Medium oleh cooldown!
    EmotionTransitionInput t2 = t1;
    t2.now_ms = 2000;
    auto r2 = sm.step(t2);
    require(r2.high_cooldown_clamped && r2.current.intensity == EmotionIntensity::Medium,
            "high berturut-turut harus diturunkan ke medium");

    // 3. Sinyal friksi (user.correction -> Trust/Low, is_friction=true, block_opposite=true):
    //    harus otomatis memblokir lawan 180° dari Trust (Disgust) DAN Joy (friction grounding)!
    EmotionTransitionInput t3;
    t3.now_ms   = 3000;
    t3.reaction = {true, "user.correction", PlutchikEmotion::Trust, EmotionIntensity::Low, 0.1f, 0.4f, true, true};
    t3.intent   = {true, "troubleshooting", PlutchikEmotion::Anticipation, EmotionIntensity::Medium, 0.3f, 0.6f, false, false};
    auto r3 = sm.step(t3);
    require(r3.friction_grounded, "friction_grounded harus aktif");
    require(r3.current.emotion == PlutchikEmotion::Trust, "reaction mengendalikan arah emosi (Trust)");
    bool blocked_disgust = false, blocked_joy = false;
    for (auto b : r3.blocked_emotions) {
        if (b == PlutchikEmotion::Disgust) blocked_disgust = true;
        if (b == PlutchikEmotion::Joy)     blocked_joy = true;
    }
    require(blocked_disgust && blocked_joy,
            "flag blokir emosi harus otomatis memblokir lawan 180° (Disgust) dan Joy saat friksi");

    // 4. Lompatan 180° biasa (dari Sadness/High ke Joy/High tanpa blokir) -> ditahan ke Neutral/Low
    EmotionState s_high = r3.current;
    s_high.emotion   = PlutchikEmotion::Sadness;
    s_high.intensity = EmotionIntensity::High;
    s_high.high_cooldown_remaining = 0;
    sm.restore(s_high);

    EmotionTransitionInput t4;
    t4.now_ms = 4000;
    t4.intent = {true, "casual", PlutchikEmotion::Joy, EmotionIntensity::High, 0.8f, 0.7f, false, false};
    auto r4 = sm.step(t4);
    require(r4.opposite_jump_damped && r4.current.emotion == PlutchikEmotion::Neutral,
            "lompatan 180° dari Sadness/High ke Joy/High harus diredam lewat Neutral");

    // 5. Idle decay setelah jeda > 60 detik
    EmotionTransitionInput t5;
    t5.now_ms = 200000;
    auto r5 = sm.step(t5);
    require(r5.idle_decayed && r5.current.emotion == PlutchikEmotion::Neutral,
            "idle decay harus menarik emosi kembali ke baseline");
}

void test_persona_store_external_sql_backfill_and_orthogonal_selection() {
    TempDir tmp;
    const std::string db_path = (tmp.path / "persona.sqlite").string();

    PersonaStore store;
    std::string err;
    require(store.open(db_path, err), "open persona.sqlite: " + err);
    require(store.ensure_default_profile(), "ensure_default_profile");

    // Simulasi AI agent eksternal melakukan raw SQL INSERT langsung ke persona.sqlite
    // (tanpa menyentuh cue_embedding sama sekali!)
    {
        sqlite3* ext = nullptr;
        require(sqlite3_open_v2(db_path.c_str(), &ext, SQLITE_OPEN_READWRITE, nullptr) == SQLITE_OK,
                "open external sqlite");
        const char* ext_sql =
            "INSERT INTO persona_triggers(trigger_id, trigger_kind, tag, context_flag, trigger_examples, "
            "  target_emotion, target_intensity, valence_target, arousal_target, satisfaction_delta, block_opposite, priority) "
            "VALUES "
            "  ('tr_greet_ret', 'intent', 'greeting', 'returning_after_gap', '[\"halo\",\"pagi\"]', 'joy', 'low', 0.5, 0.45, 0.1, 0, 10),"
            "  ('tr_corr', 'reaction', 'user.correction', '', '[\"salah\",\"bukan gitu\"]', 'trust', 'low', 0.1, 0.4, -0.35, 1, 20);"
            "INSERT INTO persona_exemplars(id, origin, intent_tag, emotion, intensity, cue_text, reply_text, salience_weight) "
            "VALUES "
            "  ('ex_same_topic', 'seed', 'troubleshooting', 'anticipation', 'low', 'Error build CMake di proyek saya', 'Coba cek target CMake-nya dulu.', 0.90),"
            "  ('ex_ortho_kopi', 'seed', 'troubleshooting', 'anticipation', 'low', 'Mesin kopi saya kok airnya tidak keluar', 'Hmm, cek dulu selangnya mampet atau tangkinya longgar.', 0.85),"
            "  ('ex_blocked_joy','seed', 'troubleshooting', 'joy', 'low', 'Cuaca hari ini cerah banget', 'Asik banget buat jalan sore!', 0.95),"
            "  ('ex_evolved_bad','evolved', 'casual', 'neutral', 'low', 'Kucing saya tidur terus', 'Lucu juga ya.', 0.20);";
        char* errmsg = nullptr;
        const int rc = sqlite3_exec(ext, ext_sql, nullptr, nullptr, &errmsg);
        std::string emsg = errmsg ? errmsg : "";
        if (errmsg) sqlite3_free(errmsg);
        sqlite3_close_v2(ext);
        require(rc == SQLITE_OK, "external SQL insert gagal: " + emsg);
    }

    // Verifikasi trigger & lazy embedding backfill
    auto tr = store.find_best_trigger("intent", "greeting", "returning_after_gap");
    require(tr.has_value() && tr->trigger_id == "tr_greet_ret", "find_best_trigger membaca hasil external SQL");

    MockPersonaEmbedder embedder;
    const size_t filled = store.backfill_embeddings(&embedder);
    require(filled == 4, "lazy backfill harus meng-embed 4 baris yang cue_embedding-nya NULL");
    require(store.stats().embedded_exemplars == 4, "stats embedded_exemplars == 4");

    // Uji Orthogonal Retrieval + Blocked Emotion:
    // Query tentang "build CMake" -> ex_same_topic topiknya sama (kena penalti ortogonalitas),
    // ex_blocked_joy beremosi Joy (diblokir), sehingga ex_ortho_kopi harus unggul!
    ExemplarQuery q;
    q.intent_tag       = "troubleshooting";
    q.emotion          = PlutchikEmotion::Anticipation;
    q.intensity        = EmotionIntensity::Low;
    q.blocked_emotions = {PlutchikEmotion::Joy};
    q.user_input       = "Kenapa build CMake error terus ya?";
    q.current_turn     = 5;
    q.max_count        = 1;

    int ortho_wins = 0;
    for (uint64_t seed = 1; seed <= 20; ++seed) {
        q.rng_seed = seed;
        auto picked = store.select_exemplars(q, &embedder);
        require(picked.size() == 1, "harus memilih 1 exemplar");
        require(picked[0].exemplar.emotion != PlutchikEmotion::Joy,
                "emosi yang diblokir TIDAK boleh pernah terpilih!");
        if (picked[0].exemplar.id == "ex_ortho_kopi") ++ortho_wins;
    }
    require(ortho_wins >= 15, "exemplar ortogonal (kopi) harus dominan atas exemplar topik sama (CMake)");

    // Uji seed_weight_floor vs prune_weak_evolved
    require(store.adjust_exemplar_weight("ex_ortho_kopi", -0.90f, 0.10f), "adjust seed weight");
    auto seed_after = store.get_exemplar("ex_ortho_kopi");
    require(seed_after.has_value() && seed_after->salience_weight >= 0.349f,
            "node seed tidak boleh turun di bawah seed_weight_floor (0.35)");

    require(store.adjust_exemplar_weight("ex_evolved_bad", -0.15f, 0.10f), "adjust evolved weight");
    const size_t pruned = store.prune_weak_evolved(0.15f);
    require(pruned == 1, "node evolved di bawah ambang harus ter-prune");
    require(store.get_exemplar("ex_ortho_kopi").has_value(), "node seed tidak boleh ikut ter-prune");

    // Uji persistensi EmotionState & Staging Buffer
    EmotionState st;
    st.emotion   = PlutchikEmotion::Trust;
    st.intensity = EmotionIntensity::Medium;
    st.valence   = 0.55f;
    st.arousal   = 0.42f;
    st.turn_counter = 12;
    st.last_updated_at_ms = 99999;
    require(store.save_emotion_state(st), "save_emotion_state");

    auto loaded_st = store.load_emotion_state(EmotionPolicy{});
    require(loaded_st.emotion == PlutchikEmotion::Trust &&
            loaded_st.intensity == EmotionIntensity::Medium &&
            loaded_st.turn_counter == 12,
            "EmotionState harus pulih akurat dari SQLite");

    PersonaStagingEntry stage;
    stage.turn_id           = 12;
    stage.intent_tag        = "greeting";
    stage.emotion           = PlutchikEmotion::Joy;
    stage.intensity         = EmotionIntensity::Low;
    stage.cue_text          = "Pagi!";
    stage.reply_text        = "Pagi juga! Gimana kabar hari ini?";
    stage.used_exemplar_ids = {"ex_ortho_kopi"};
    stage.s_instant         = 0.88f;
    require(store.push_staging(stage) > 0, "push_staging");
    auto latest = store.peek_latest_staging();
    require(latest.has_value() && latest->turn_id == 12 && latest->used_exemplar_ids.size() == 1,
            "peek_latest_staging cocok");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"Plutchik wheel geometry, 24 labels, opposites & neighbors",
         test_plutchik_wheel_geometry_and_labels},
        {"EmotionStateMachine inertia, high cooldown, opposite blocking & decay",
         test_emotion_state_machine_inertia_cooldown_and_opposite_blocking},
        {"PersonaStore external SQL insert, lazy backfill, orthogonal retrieval & prune",
         test_persona_store_external_sql_backfill_and_orthogonal_selection},
    };

    int failed = 0;
    std::cout << "=== AGENT-APP PERSONA STAGE 1 TESTS ===\n";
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
