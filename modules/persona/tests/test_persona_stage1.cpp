#include "persona/emotion_model.hpp"
#include "persona/persona_store.hpp"

#include <sqlite3.h>

#include <chrono>
#include <cmath>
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
               ("persona-s1-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

class MockEmbedder : public EmbeddingAdapter {
public:
    bool ready() const override { return true; }
    int  dimension() const override { return 4; }
    std::string identity_fingerprint() const override { return "mock-persona-emb-v1"; }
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

void test_plutchik_model_inertia_cooldown_and_blocking() {
    PlutchikEmotionModel model;
    require(model.tag_similarity("joy", "trust") > 0.5f, "tetangga Plutchik mirip");
    require(model.tag_similarity("joy", "sadness") < 0.0f, "lawan 180° Plutchik negatif");

    EmotionPolicy pol;
    pol.baseline_tag               = "neutral";
    pol.baseline_intensity         = "low";
    pol.inertia_weight             = 0.50f;
    pol.high_intensity_cooldown    = 2;
    pol.idle_decay_sec             = 60;
    pol.enforce_friction_grounding = true;

    EmotionState st = model.make_baseline(pol, 0);

    // 1. Masuk ke Joy/High -> cooldown aktif = 2
    EmotionStepInput t1;
    t1.now_ms   = 1000;
    t1.reaction = {true, "user.praise", "joy", "high", {{"valence", 0.9f}, {"arousal", 0.8f}}, false, false, {}};
    auto r1 = model.step(st, t1, pol);
    require(r1.current.primary_tag == "joy" && r1.current.intensity == "high" && r1.display_label == "ecstasy",
            "turn 1 harus mencapai ecstasy");

    // 2. High berturut-turut -> di-clamp ke medium
    EmotionStepInput t2 = t1;
    t2.now_ms = 2000;
    auto r2 = model.step(r1.current, t2, pol);
    require(r2.high_cooldown_clamped && r2.current.intensity == "medium",
            "high berturut-turut harus diturunkan ke medium");

    // 3. Friksi -> friction_grounded + blokir Disgust & Joy
    EmotionStepInput t3;
    t3.now_ms   = 3000;
    t3.reaction = {true, "user.correction", "trust", "low", {{"valence", 0.1f}, {"arousal", 0.4f}}, true, true, {}};
    t3.intent   = {true, "troubleshooting", "anticipation", "medium", {{"valence", 0.3f}, {"arousal", 0.6f}}, false, false, {}};
    auto r3 = model.step(r2.current, t3, pol);
    require(r3.friction_grounded && r3.current.primary_tag == "trust", "friction grounding ke trust");
    bool has_disgust = false, has_joy = false;
    for (const auto& b : r3.blocked_tags) {
        if (b == "disgust") has_disgust = true;
        if (b == "joy")     has_joy = true;
    }
    require(has_disgust && has_joy, "blokir lawan (disgust) dan joy");

    // 4. Idle decay
    EmotionStepInput t4;
    t4.now_ms = 200000;
    auto r4 = model.step(r3.current, t4, pol);
    require(r4.idle_decayed && r4.current.primary_tag == "neutral", "idle decay kembali ke neutral");
}

void test_store_external_sql_custom_tags_and_orthogonal_selection() {
    TempDir tmp;
    const std::string db_path = (tmp.path / "persona.sqlite").string();

    PersonaStore store;
    std::string err;
    require(store.open(db_path, err), "open persona.sqlite: " + err);
    require(store.ensure_default_profile(), "ensure_default_profile");

    // External SQL termasuk tag emosi non-Plutchik ("curious") untuk membuktikan bebas CHECK constraint
    {
        sqlite3* ext = nullptr;
        require(sqlite3_open_v2(db_path.c_str(), &ext, SQLITE_OPEN_READWRITE, nullptr) == SQLITE_OK, "open ext");
        const char* sql =
            "INSERT INTO persona_triggers(trigger_id, trigger_kind, tag, context_flag, trigger_examples, "
            "  target_emotion, target_intensity, valence_target, arousal_target, satisfaction_delta, block_opposite, priority) "
            "VALUES "
            "  ('tr_custom', 'intent', 'explore', '', '[\"penasaran\"]', 'curious', 'medium', 0.4, 0.6, 0.1, 0, 10);"
            "INSERT INTO persona_exemplars(id, origin, intent_tag, emotion, intensity, cue_text, reply_text, salience_weight) "
            "VALUES "
            "  ('ex_same_topic', 'seed', 'troubleshooting', 'anticipation', 'low', 'Error build CMake di proyek saya', 'Cek target CMake-nya dulu.', 0.90),"
            "  ('ex_ortho_kopi', 'seed', 'troubleshooting', 'anticipation', 'low', 'Mesin kopi saya kok airnya tidak keluar', 'Cek selangnya dulu.', 0.85),"
            "  ('ex_blocked_joy','seed', 'troubleshooting', 'joy', 'low', 'Cuaca hari ini cerah banget', 'Asik buat jalan!', 0.95),"
            "  ('ex_evolved_bad','evolved', 'casual', 'curious', 'low', 'Kucing saya tidur terus', 'Lucu juga ya.', 0.20);";
        char* errmsg = nullptr;
        const int rc = sqlite3_exec(ext, sql, nullptr, nullptr, &errmsg);
        std::string emsg = errmsg ? errmsg : "";
        if (errmsg) sqlite3_free(errmsg);
        sqlite3_close_v2(ext);
        require(rc == SQLITE_OK, "external SQL gagal: " + emsg);
    }

    MockEmbedder embedder;
    require(store.backfill_embeddings(&embedder) == 4, "backfill 4 exemplar");

    PlutchikEmotionModel plutchik;
    ExemplarQuery q;
    q.intent_tag   = "troubleshooting";
    q.emotion_tag  = "anticipation";
    q.intensity    = "low";
    q.blocked_tags = {"joy"};
    q.cue_input    = "Kenapa build CMake error terus ya?";
    q.current_turn = 5;
    q.max_count    = 1;

    int ortho_wins = 0;
    for (uint64_t seed = 1; seed <= 20; ++seed) {
        q.rng_seed = seed;
        auto picked = store.select_exemplars(q, &plutchik, &embedder);
        require(picked.size() == 1, "pilih 1 exemplar");
        require(picked[0].exemplar.emotion != "joy", "emosi terblokir tidak boleh terpilih");
        if (picked[0].exemplar.id == "ex_ortho_kopi") ++ortho_wins;
    }
    require(ortho_wins >= 15, "exemplar ortogonal harus dominan");

    // Seed floor vs prune evolved
    require(store.adjust_exemplar_weight("ex_ortho_kopi", -0.90f, 0.10f), "adjust seed");
    require(store.get_exemplar("ex_ortho_kopi")->salience_weight >= 0.349f, "seed floor terjaga");
    require(store.adjust_exemplar_weight("ex_evolved_bad", -0.15f, 0.10f), "adjust evolved");
    require(store.prune_weak_evolved(0.15f) == 1, "prune weak evolved");

    // Multi-session emotion persistence
    EmotionState sA = plutchik.make_baseline(EmotionPolicy{}, 100);
    sA.primary_tag = "trust";
    EmotionState sB = plutchik.make_baseline(EmotionPolicy{}, 200);
    sB.primary_tag = "anger";
    require(store.save_emotion_state(sA, "sess_a") && store.save_emotion_state(sB, "sess_b"), "save multi-session");
    require(store.load_emotion_state(plutchik, EmotionPolicy{}, "sess_a").primary_tag == "trust", "load sess_a");
    require(store.load_emotion_state(plutchik, EmotionPolicy{}, "sess_b").primary_tag == "anger", "load sess_b");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"PlutchikEmotionModel inertia, cooldown, opposite blocking & decay",
         test_plutchik_model_inertia_cooldown_and_blocking},
        {"PersonaStore custom tags, lazy backfill, orthogonal retrieval & multi-session",
         test_store_external_sql_custom_tags_and_orthogonal_selection},
    };

    int failed = 0;
    std::cout << "=== PERSONA MODULE STAGE 1 TESTS ===\n";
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