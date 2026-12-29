#include "thinking.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <thread>
#include <unistd.h>

using namespace simulacrum;
namespace fs = std::filesystem;
using memoria::Json;

static void check(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error(reason);
}

struct Temp {
    fs::path path = fs::temp_directory_path() / ("sim-mem-pipe-" + std::to_string(getpid()));
    Temp() { check(fs::create_directory(path), "temp"); }
    ~Temp() { std::error_code ec; fs::remove_all(path, ec); }
};

template <class Pred>
static bool wait_for(Pred pred, int max_ms = 4000) {
    for (int elapsed = 0; elapsed < max_ms; elapsed += 10) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return pred();
}

int main() try {
    Temp tmp;
    const auto gcfg = tmp.path / "grounding.json";
    const auto mcfg = tmp.path / "memory.json";
    std::ofstream(gcfg) << R"({"enabled":true,"ask_on_gap":true})";
    std::ofstream(mcfg) << R"({
        "enabled": true,
        "segment_turns": 6,
        "max_active_episodes": 2,
        "recall_history": true,
        "recall_episodes": true,
        "natural_statements": true
    })";
    check(setenv("SIMULACRUM_GROUNDING_CONFIG", gcfg.c_str(), 1) == 0, "grounding env");
    check(setenv("SIMULACRUM_MEMORY_CONFIG", mcfg.c_str(), 1) == 0, "memory env");

    const auto storage = (tmp.path / "agent").string();
    agent::Conversation conv(storage);

    std::mutex gate_mu;
    std::condition_variable gate_cv;
    bool allow_associate = false;
    std::atomic<int> compress_calls{0};
    std::atomic<int> associate_calls{0};
    std::string orchid_fact_id;

    agent::ThinkingLoop loop(conv, 4096, [&](const machina::GenerateRequest& req) -> std::string {
        const auto& chat = std::get<machina::ChatInput>(req.input);
        const auto& sys = chat.messages.front().content;
        const auto& payload = chat.messages.back().content;
        if (sys.find("History -> Episode") != std::string::npos) {
            const int n = ++compress_calls;
            if (payload.find("basa basi kosong") != std::string::npos) {
                return R"(<tool_call>{"name":"compress_episode","arguments":{"keep":false,"title":"","summary":"","events":[]}}</tool_call>)";
            }
            if (payload.find("NILA47") != std::string::npos) {
                return R"(<tool_call>{"name":"compress_episode","arguments":{"keep":true,"title":"Perkenalan Budi dan proyek anggrek","summary":"Budi memperkenalkan diri, menyebutkan proyek anggrek berkode NILA47, dan menyukai kopi hitam.","events":["Nama pengguna Budi","Kode proyek anggrek NILA47","Pengguna suka kopi hitam"]}}</tool_call>)";
            }
            if (payload.find("sensor tanah") != std::string::npos) {
                return R"(<tool_call>{"name":"compress_episode","arguments":{"keep":true,"title":"Sensor kelembapan tanah","summary":"Budi memasang sensor kelembapan tanah untuk proyek anggrek.","events":["Sensor kelembapan tanah dipakai untuk proyek anggrek"]}}</tool_call>)";
            }
            if (payload.find("EMAS99") != std::string::npos) {
                return R"(<tool_call>{"name":"compress_episode","arguments":{"keep":true,"title":"Pembaruan kode anggrek","summary":"Kode proyek anggrek diperbarui menjadi EMAS99.","events":["Kode proyek anggrek diperbarui menjadi EMAS99"]}}</tool_call>)";
            }
            return "<tool_call>{\"name\":\"compress_episode\",\"arguments\":{\"keep\":true,\"title\":\"Sesi " +
                   std::to_string(n) + "\",\"summary\":\"Ringkasan sesi\",\"events\":[\"Catatan sesi\"]}}</tool_call>";
        }
        if (sys.find("Episode -> Atomic") != std::string::npos) {
            {
                std::unique_lock lk(gate_mu);
                while (!allow_associate && !(req.abort_signal && req.abort_signal->load())) {
                    gate_cv.wait_for(lk, std::chrono::milliseconds(10));
                }
            }
            if (req.abort_signal && req.abort_signal->load()) return "";
            ++associate_calls;
            auto parsed = Json::parse(payload);
            const auto title = parsed.at("title").get<std::string>();
            if (title.find("Perkenalan Budi") != std::string::npos) {
                return R"(<tool_call>{"name":"commit_atomic","arguments":{"items":[
                    {"template":"atomic.fact","text":"Nama pengguna adalah Budi","epistemic":"user_fact","interlocutor":true},
                    {"template":"atomic.fact","text":"Kode proyek anggrek adalah NILA47","epistemic":"user_fact"},
                    {"template":"atomic.preference","text":"Pengguna menyukai kopi hitam","epistemic":"user_fact"},
                    {"template":"atomic.fact","text":"Kemungkinan Budi sering bekerja lembur","epistemic":"hypothesis"}
                ]}}</tool_call>)";
            }
            if (title.find("Sensor kelembapan") != std::string::npos) {
                std::string target;
                for (const auto& ex : parsed.at("existing_atomics")) {
                    if (ex.at("text").get<std::string>().find("NILA47") != std::string::npos) {
                        target = ex.at("id").get<std::string>();
                        orchid_fact_id = target;
                    }
                }
                check(!target.empty(), "existing orchid atomic not provided to associate step");
                return "<tool_call>{\"name\":\"commit_atomic\",\"arguments\":{\"items\":["
                       "{\"template\":\"atomic.fact\",\"text\":\"Sensor kelembapan tanah digunakan untuk proyek anggrek\","
                       "\"epistemic\":\"user_fact\",\"links\":[{\"target_id\":\"" + target +
                       "\",\"relation\":\"related_to\"}]}]}}</tool_call>";
            }
            if (title.find("Pembaruan kode") != std::string::npos) {
                std::string target = orchid_fact_id;
                for (const auto& ex : parsed.at("existing_atomics")) {
                    if (ex.at("text").get<std::string>().find("NILA47") != std::string::npos) {
                        target = ex.at("id").get<std::string>();
                    }
                }
                check(!target.empty(), "target for supersede missing");
                return "<tool_call>{\"name\":\"commit_atomic\",\"arguments\":{\"items\":["
                       "{\"template\":\"atomic.fact\",\"text\":\"Kode proyek anggrek terbaru adalah EMAS99\","
                       "\"epistemic\":\"user_fact\",\"action\":\"supersede\",\"target_id\":\"" + target +
                       "\"}]}}</tool_call>";
            }
            return R"(<tool_call>{"name":"commit_atomic","arguments":{"items":[]}}</tool_call>)";
        }
        throw std::runtime_error("unexpected Thinking prompt: " + sys);
    });

    // 1. Natural statement without Catat: -> acknowledged naturally & stored in Tier 1 History.
    auto t1 = conv.begin("Namaku Budi, aku sedang mengerjakan proyek anggrek kode NILA47 dan aku suka kopi hitam.", 4096);
    check(t1.intents.at(0) == "chat.natural_statement", "expected chat.natural_statement");
    check(conv.cognitive_snapshot().last_expression == "lam.acknowledge_statement",
          "expected lam.acknowledge_statement");
    auto r1 = loop.respond(t1, [](const auto&) {
        return R"({"type":"public","text":"Baik Budi, saya mengerti."})";
    });
    check(loop.snapshot().last_route == "natural-statement", "natural-statement route");
    conv.acknowledge(t1.event, r1, true);
    check(conv.cognitive_snapshot().episodes == 0 && conv.cognitive_snapshot().facts == 0,
          "natural turn should stay in History before compression");

    // 2. Tier 1 Recall Priority: History answers immediately within the same session!
    auto t2 = conv.begin("Apa kode proyek anggrek?", 4096);
    check(std::find(t2.intents.begin(), t2.intents.end(), "chat.tidak_tahu") == t2.intents.end(),
          "History recall failed inside active session");
    auto r2 = loop.respond(t2, [](const auto& req) {
        const auto& chat = std::get<machina::ChatInput>(req.input);
        const auto& user_msg = chat.messages.back().content;
        check(user_msg.find("[Riwayat sesi ini]") != std::string::npos &&
              user_msg.find("NILA47") != std::string::npos,
              "Tier 1 History evidence not injected");
        return R"({"type":"public","text":"NILA47"})";
    });
    check(r2 == "NILA47", "History-grounded reply");
    conv.acknowledge(t2.event, r2, true);

    // 3. End session -> Thinking compresses History into Tier 2 Episode (unassociated while gated).
    conv.clear();
    check(wait_for([&] { return compress_calls.load() == 1 && conv.cognitive_snapshot().episodes == 1; }),
          "History -> Episode compression did not finish");
    check(conv.cognitive_snapshot().facts == 0, "Atomic created before associate gate opened");

    // 4. Tier 2 Recall Priority: Unassociated compressed Episode is recallable across sessions!
    auto t3 = conv.begin("Apa kode proyek anggrek?", 4096);
    check(std::find(t3.intents.begin(), t3.intents.end(), "chat.tidak_tahu") == t3.intents.end(),
          "Tier 2 Episode recall failed across sessions");
    auto r3 = loop.respond(t3, [](const auto& req) {
        const auto& chat = std::get<machina::ChatInput>(req.input);
        const auto& user_msg = chat.messages.back().content;
        check(user_msg.find("[Episode]") != std::string::npos &&
              user_msg.find("NILA47") != std::string::npos,
              "Tier 2 Episode evidence not injected");
        return R"({"type":"public","text":"NILA47"})";
    });
    check(r3 == "NILA47", "Episode-grounded reply");
    conv.acknowledge(t3.event, r3, true);

    // 5. Release associate gate -> Thinking extracts Atomics + Graph links (OriginEpisode + RelatedTo).
    {
        std::lock_guard lk(gate_mu);
        allow_associate = true;
    }
    gate_cv.notify_all();
    check(wait_for([&] {
        return associate_calls.load() == 1 && loop.snapshot().state == "idle" &&
               conv.cognitive_snapshot().facts >= 3;
    }), "Episode -> Atomic association did not finish");

    // Check atomic.preference was created too and graph links exist.
    auto prefs = conv.memory().list_sector("preference");
    check(prefs.ok() && prefs.value.size() == 1 &&
          prefs.value.front().llm_content.at("text").get<std::string>().find("kopi hitam") != std::string::npos,
          "atomic.preference not created");
    const auto pref_id = prefs.value.front().system.memory_id;
    memoria::GraphQuery gq;
    gq.relations = {memoria::RelationType::OriginEpisode, memoria::RelationType::RelatedTo};
    gq.direction = memoria::TraverseDirection::Both;
    gq.max_depth = 1;
    gq.max_nodes = 16;
    auto graph = conv.memory().traverse({pref_id}, gq);
    check(graph.ok() && graph.value.nodes.size() >= 2,
          "Atomic missing OriginEpisode or inter-atomic RelatedTo link");

    // Natural interlocutor learning via History -> Episode -> Atomic makes "halo" recognize Budi!
    conv.clear();
    auto greet = conv.begin("halo", 4096);
    check(greet.intents.at(0) == "chat.greeting_known",
          "Natural consolidated interlocutor not recognized on greeting");
    auto gr = loop.respond(greet, [](const auto& req) {
        const auto& chat = std::get<machina::ChatInput>(req.input);
        check(chat.messages.back().content.find("Budi") != std::string::npos,
              "Consolidated interlocutor identity missing on greeting");
        return R"({"type":"public","text":"Halo Budi!"})";
    });
    conv.acknowledge(greet.event, gr, true);

    // Hypothesis atomic must NOT bypass Lapis-1 grounding!
    auto hypo_q = conv.begin("Apakah Budi sering bekerja lembur?", 4096);
    check(hypo_q.intents.at(0) == "chat.tidak_tahu",
          "Consolidated Hypothesis atomic bypassed Lapis-1 grounding");
    auto hypo_r = loop.respond(hypo_q, [](const auto&) {
        return R"({"type":"public","text":"Iya, Budi lembur."})";
    });
    check(loop.snapshot().last_route == "memory-miss" &&
          hypo_r.find("lembur") == std::string::npos,
          "Hypothesis answer leaked");
    conv.acknowledge(hypo_q.event, hypo_r, true);

    // 6. Priority Ordering Test: History -> Episode -> Atomic in same turn!
    auto upd = conv.begin("Sekarang kode proyek anggrek diganti jadi SEMENTARA88", 4096);
    auto ur = loop.respond(upd, [](const auto&) {
        return R"({"type":"public","text":"Baik, saya catat perubahannya."})";
    });
    conv.acknowledge(upd.event, ur, true);
    auto prio = conv.begin("Apa kode proyek anggrek?", 4096);
    auto pr = loop.respond(prio, [](const auto& req) {
        const auto& chat = std::get<machina::ChatInput>(req.input);
        const auto& msg = chat.messages.back().content;
        const auto pos_hist = msg.find("[Riwayat sesi ini]");
        const auto pos_ep = msg.find("[Episode]");
        const auto pos_mem = msg.find("[Memori]");
        check(pos_hist != std::string::npos && pos_ep != std::string::npos && pos_mem != std::string::npos,
              "expected all 3 tiers in priority recall");
        check(pos_hist < pos_ep && pos_ep < pos_mem,
              "recall priority order must be History -> Episode -> Atomic");
        return R"({"type":"public","text":"SEMENTARA88"})";
    });
    check(pr == "SEMENTARA88", "priority order reply");
    conv.acknowledge(prio.event, pr, true);

    // 7. Noise filtering (keep=false), inter-atomic link across sessions, episode retention cap (max=2),
    //    and supersede + Tier 3 Atomic recall after Episode #1 is archived!
    // Clear session (triggers noise-only or general compression), then run Sensor + EMAS99 sessions.
    conv.clear();
    check(wait_for([&] {
        return compress_calls.load() >= 2 && associate_calls.load() >= 2 &&
               loop.snapshot().state == "idle";
    }), "session 2 consolidation failed");

    auto noise = conv.begin("basa basi kosong saja", 4096);
    auto nr = loop.respond(noise, [](const auto&) { return R"({"type":"public","text":"Oke."})"; });
    conv.acknowledge(noise.event, nr, true);
    const int before_noise = compress_calls.load();
    conv.clear();
    check(wait_for([&] {
        return compress_calls.load() > before_noise && loop.snapshot().state == "idle";
    }), "noise session compression did not run");

    auto sensor = conv.begin("Aku memasang sensor tanah untuk proyek anggrek", 4096);
    auto sr = loop.respond(sensor, [](const auto&) { return R"({"type":"public","text":"Baik."})"; });
    conv.acknowledge(sensor.event, sr, true);
    const int before_sensor = associate_calls.load();
    conv.clear();
    check(wait_for([&] {
        return associate_calls.load() > before_sensor && loop.snapshot().state == "idle";
    }), "sensor session association did not finish");

    auto emas = conv.begin("Kode proyek anggrek sekarang EMAS99", 4096);
    auto er = loop.respond(emas, [](const auto&) { return R"({"type":"public","text":"Baik."})"; });
    conv.acknowledge(emas.event, er, true);
    const int before_emas = associate_calls.load();
    conv.clear();
    check(wait_for([&] {
        return associate_calls.load() > before_emas && loop.snapshot().state == "idle";
    }), "EMAS99 supersede association did not finish");

    // Episode #1 (containing kopi hitam & NILA47) has now been archived by max_active_episodes=2!
    // Querying "kopi hitam" must still succeed via Tier 3 Atomic (atomic.preference)!
    auto atomic_only = conv.begin("Apakah pengguna menyukai kopi hitam?", 4096);
    check(std::find(atomic_only.intents.begin(), atomic_only.intents.end(), "chat.tidak_tahu") ==
          atomic_only.intents.end(), "Tier 3 Atomic recall failed after episode archival");
    auto ar = loop.respond(atomic_only, [](const auto& req) {
        const auto& chat = std::get<machina::ChatInput>(req.input);
        const auto& msg = chat.messages.back().content;
        check(msg.find("[Riwayat sesi ini]") == std::string::npos, "unexpected History hit");
        check(msg.find("[Episode]") == std::string::npos, "archived Episode #1 leaked into recall");
        check(msg.find("[Memori]") != std::string::npos && msg.find("kopi hitam") != std::string::npos,
              "Tier 3 Atomic preference missing");
        return R"({"type":"public","text":"Kopi hitam"})";
    });
    check(ar == "Kopi hitam", "Tier 3 Atomic reply");
    conv.acknowledge(atomic_only.event, ar, true);

    // Querying superseded orchid code must surface EMAS99!
    auto sup_q = conv.begin("Apa kode proyek anggrek terbaru?", 4096);
    auto sqr = loop.respond(sup_q, [](const auto& req) {
        const auto& chat = std::get<machina::ChatInput>(req.input);
        check(chat.messages.back().content.find("EMAS99") != std::string::npos,
              "Superseded EMAS99 missing from recall");
        return R"({"type":"public","text":"EMAS99"})";
    });
    check(sqr == "EMAS99", "Superseded code reply");
    conv.acknowledge(sup_q.event, sqr, true);

    std::cout << "PASS agent-memory-pipeline\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
