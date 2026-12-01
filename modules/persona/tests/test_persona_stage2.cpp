#include "persona/emotion_model.hpp"
#include "persona/external_feedback_analyzer.hpp"
#include "persona/greeting_manager.hpp"
#include "persona/persona_store.hpp"
#include "persona/persona_trigger_matcher.hpp"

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
               ("persona-s2-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

class MockEmbedderS2 : public EmbeddingAdapter {
public:
    bool ready() const override { return true; }
    int  dimension() const override { return 5; }
    std::string identity_fingerprint() const override { return "mock-s2-v1"; }

    std::vector<float> embed(const std::string& text) override {
        std::string t = text;
        for (char& c : t) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        std::vector<float> v = {0.05f, 0.05f, 0.05f, 0.05f, 0.05f};
        if (t.find("halo") != std::string::npos || t.find("pagi") != std::string::npos)       v[0] += 1.0f;
        if (t.find("error") != std::string::npos || t.find("cmake") != std::string::npos)     v[1] += 1.0f;
        if (t.find("salah") != std::string::npos || t.find("bukan gitu") != std::string::npos) v[2] += 1.0f;
        if (t.find("keren") != std::string::npos || t.find("mantap") != std::string::npos)    v[3] += 1.0f;
        if (t.find("cuaca") != std::string::npos)                                              v[4] += 1.0f;
        float n = 0.0f;
        for (float x : v) n += x * x;
        n = std::sqrt(n);
        for (float& x : v) x /= n;
        return v;
    }
};

void seed_triggers(PersonaStore& store) {
    PersonaTriggerRule greet{"tr_greet", "intent", "greeting", "", {"halo", "pagi"}, {},
                             "joy", "low", 0.50f, 0.40f, {}, 0.0f, false, 10};
    PersonaTriggerRule trb{"tr_trb", "intent", "troubleshooting", "", {"error build cmake"}, {},
                           "anticipation", "medium", 0.20f, 0.65f, {}, 0.0f, false, 10};
    PersonaTriggerRule praise{"tr_praise", "reaction", "user.praise", "", {"keren banget", "mantap"}, {},
                              "joy", "medium", 0.80f, 0.65f, {}, 0.25f, false, 20};
    PersonaTriggerRule corr{"tr_corr", "reaction", "user.correction", "", {"salah bukan gitu"}, {},
                            "trust", "low", 0.10f, 0.45f, {}, -0.35f, true, 30};
    require(store.upsert_trigger(greet) && store.upsert_trigger(trb) &&
            store.upsert_trigger(praise) && store.upsert_trigger(corr), "seed triggers");
}

void test_matcher_and_windowed_feedback_role_awareness() {
    TempDir tmp;
    PersonaStore store;
    std::string err;
    require(store.open((tmp.path / "persona.sqlite").string(), err), "open store");
    require(store.ensure_default_profile(), "default profile");
    seed_triggers(store);

    auto emb = std::make_shared<MockEmbedderS2>();
    PersonaTriggerMatcher matcher(&store);
    matcher.configure(&store, emb, (tmp.path / "persona_proto.bin").string());
    require(matcher.reload() && matcher.using_embeddings(), "reload embedding mode");

    FeedbackAnalyzerConfig fcfg;
    fcfg.idle_decay_sec = 60;
    ExternalFeedbackAnalyzer analyzer(fcfg, &store, &matcher);

    // 1. History window (stateless): mendeteksi repeat_question dari dalam vector messages!
    {
        FeedbackAnalysisInput in;
        in.messages = {
            {"user",      "Bagaimana cara fix link sqlite3 di cmake?", 10000},
            {"assistant", "Coba cek konfigurasi umum.",               11000},
            {"user",      "Bagaimana cara fix link sqlite3 di cmake ya?", 15000}
        };
        in.now_ms = 15000;
        auto rep = analyzer.analyze(in);
        require(rep.evaluated_window_size == 3, "window size = 3");
        require(rep.is_repeat_question && rep.is_friction, "repeat_question dari history window");
        require(rep.has_delayed_feedback && rep.s_delayed <= 0.35f, "S_delayed turun");
    }

    // 2. Role awareness: pesan dari "assistant" tidak boleh salah memicu S_delayed user!
    {
        FeedbackAnalysisInput in;
        in.messages = {
            {"user",      "Tolong jelaskan cmake", 10000},
            {"assistant", "Salah bukan gitu, ini contoh koreksi internal.", 12000}
        };
        in.now_ms = 12000;
        auto rep = analyzer.analyze(in);
        require(rep.focus_role == "assistant", "focus role = assistant");
        require(!rep.has_delayed_feedback, "pesan assistant tidak boleh memicu S_delayed otomatis");
    }
}

void test_greeting_manager() {
    GreetingManager gm(1800);
    auto c1 = gm.build_context(0, 0, 10000, "", 8);
    require(c1.arrival == ArrivalStatus::FirstTime && c1.time_flag == "morning", "first_time + morning");
    auto c2 = gm.build_context(4, 10000, 10000 + 7200 * 1000, "Proyek/LAM", 22);
    require(c2.arrival == ArrivalStatus::ReturningAfterGap && c2.time_flag == "night", "after_gap + night");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"PersonaTriggerMatcher & ExternalFeedbackAnalyzer (window + role awareness)",
         test_matcher_and_windowed_feedback_role_awareness},
        {"GreetingManager contexts", test_greeting_manager},
    };

    int failed = 0;
    std::cout << "=== PERSONA MODULE STAGE 2 TESTS ===\n";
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