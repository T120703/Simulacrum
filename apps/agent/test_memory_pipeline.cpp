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
            auto parsed = Json::parse(payload);
            check(parsed.contains("consilium_history") && parsed.at("consilium_history").is_array() &&
                  !parsed.at("consilium_history").empty() && !parsed.contains("history"),
                  "compress payload must use consilium_history list instead of raw LLM history");
            const auto& first = parsed.at("consilium_history").front();
            check(first.contains("voluntas_id") && first.contains("kind") &&
                  first.contains("status") && first.contains("visibility") &&
                  first.contains("route") && first.contains("intents") &&
                  first.contains("links") && first.at("links").is_array() &&
                  first.contains("context") && first.at("context").is_object(),
                  "consilium_history item missing required Consilium, links, or context fields");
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
        if (sys.find("Tugas internal.") != std::string::npos) {
            return "Catatan internal privat untuk kripton99.";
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

    // 1. Natural statement without Catat: -> acknowledged naturally & stored as Consilium Reply in Tier 1 History.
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

    // Verify Consilium history structure for Reply execution.
    {
        const auto hist = conv.session_history(true);
        check(hist.size() == 1, "expected 1 Consilium history entry");
        const auto& e = hist.front();
        check(e.voluntas_id > 0 && e.kind == "reply" && e.status == "completed" &&
              e.visibility == "public" && e.route == "natural-statement" &&
              e.expression == "lam.acknowledge_statement" && !e.intents.empty() &&
              e.intents.front() == "chat.natural_statement",
              "Consilium Reply metadata mismatch in session_history");
        check(e.context.is_object() &&
              e.context.value("input", "").find("NILA47") != std::string::npos &&
              e.context.value("outcome", "") == "Baik Budi, saya mengerti." &&
              e.context.contains("grounding") && e.context.contains("persona") &&
              e.context.contains("drives") && e.context.contains("contextus"),
              "Consilium Reply context fields incomplete");
    }

    // Verify private Thinking Consilium entry is recorded in History but NEVER leaks to public Speaker recall!
    loop.schedule("rahasia-internal-kripton99", false);
    check(wait_for([&] {
        const auto hist = conv.session_history(true);
        return std::any_of(hist.begin(), hist.end(), [](const auto& e) {
            return e.visibility == "private" && e.kind == "goal" && e.route == "thinking" &&
                   e.status == "completed" && e.context.value("focus", "") == "rahasia-internal-kripton99";
        });
    }), "private Thinking Consilium entry not recorded in session_history");
    check(conv.session_history(false).size() == 1, "public session_history must exclude private Thinking entry");
    auto priv_q = conv.begin("Apa itu rahasia-internal-kripton99?", 4096);
    check(priv_q.intents.at(0) == "chat.tidak_tahu",
          "private Thinking Consilium history leaked into public Speaker recall");
    auto priv_r = loop.respond(priv_q, [](const auto&) {
        return R"({"type":"public","text":"Tidak tahu."})";
    });
    check(loop.snapshot().last_route == "memory-miss", "expected memory-miss for private Thinking topic");
    conv.acknowledge(priv_q.event, priv_r, true);

    // 2. Tier 1 Recall Priority: History answers immediately within the same session!
    auto t2 = conv.begin("Apa kode proyek anggrek?", 4096);
    check(std::find(t2.intents.begin(), t2.intents.end(), "chat.tidak_tahu") == t2.intents.end(),
          "History recall failed inside active session");
    auto r2 = loop.respond(t2, [](const auto& req) {
        const auto& chat = std::get<machina::ChatInput>(req.input);
        const auto& user_msg = chat.messages.back().content;
        check(user_msg.find("[Riwayat sesi ini]") != std::string::npos &&
              user_msg.find("[reply/natural-statement]") != std::string::npos &&
              user_msg.find("NILA47") != std::string::npos,
              "Tier 1 Consilium History evidence not injected");
        return R"({"type":"public","text":"NILA47"})";
    });
    check(r2 == "NILA47", "History-grounded reply");
    conv.acknowledge(t2.event, r2, true);

    // 2B. Easy History Query + Consilium Relationship Traversal:
    //     Searching t1 ("NILA47") returns its incoming 'referenced_by' link to t2,
    //     and looking up t2 by event_id returns its outgoing 'used_history' link to t1!
    {
        agent::HistoryQuery q1;
        q1.query = "NILA47";
        q1.include_private = false;
        q1.include_related = true;
        q1.max_hops = 1;
        const auto m1 = conv.query_session_history(q1);
        check(!m1.empty() && m1.front().entry.event_id == t1.event,
              "query_session_history failed to find t1 by text");
        const auto& rels1 = m1.front().related;
        check(std::any_of(rels1.begin(), rels1.end(), [&](const auto& lk) {
            return lk.relation == "referenced_by" && lk.direction == "incoming" &&
                   lk.entry.event_id == t2.event;
        }), "searching t1 did not return incoming referenced_by relationship to t2");
        check(std::none_of(rels1.begin(), rels1.end(), [](const auto& lk) {
            return lk.entry.visibility == "private";
        }), "public history relationship query leaked private entry");

        agent::HistoryQuery q2;
        q2.event_id = t2.event;
        q2.include_private = false;
        q2.include_related = true;
        const auto m2 = conv.query_session_history(q2);
        check(m2.size() == 1 && m2.front().entry.event_id == t2.event,
              "query_session_history lookup by event_id failed");
        const auto& rels2 = m2.front().related;
        check(std::any_of(rels2.begin(), rels2.end(), [&](const auto& lk) {
            return lk.relation == "used_history" && lk.direction == "outgoing" &&
                   lk.entry.event_id == t1.event;
        }), "looking up t2 did not return outgoing used_history relationship to t1");

        agent::HistoryQuery q_priv;
        q_priv.route = "thinking";
        q_priv.include_private = true;
        q_priv.include_related = true;
        const auto mp = conv.query_session_history(q_priv);
        check(mp.size() == 1 && mp.front().entry.visibility == "private" &&
              mp.front().entry.context.value("focus", "") == "rahasia-internal-kripton99",
              "structured private query by route='thinking' failed");
    }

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

    // 6. Early-Stop Priority Test: History hit must stop without escalating to Episode or Atomic!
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
        check(pos_hist != std::string::npos && msg.find("SEMENTARA88") != std::string::npos,
              "expected Tier 1 History hit for SEMENTARA88");
        check(pos_ep == std::string::npos && pos_mem == std::string::npos,
              "early-stop violated: Episode or Atomic leaked when History matched");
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

    // 8. Persistence Lifetime (TTL) Test driven by config/agent-m1/memory_retention.json:
    //    - History TTL = 24 hours (1 day): alive at +23h, pruned at +25h.
    //    - Episode TTL = 168 hours (7 days): alive at +25h, archived at +169h while Atomic persists.
    {
        check(conv.retention_config().history.ttl_hours == 24.0,
              "default History TTL must be 24 hours (1 day)");
        check(conv.retention_config().episode.ttl_hours == 168.0,
              "default Episode TTL must be 168 hours (7 days)");
        const auto hist_before = conv.session_history(true);
        check(!hist_before.empty(), "expected active session history before TTL pruning");
        check(conv.memory().active_episode_count() > 0, "expected active episodes before TTL expiry");
        const int64_t base_ms = hist_before.back().timestamp_ms;
        constexpr int64_t kHourMs = 3600LL * 1000LL;

        const auto at_23h = conv.enforce_retention(base_ms + 23 * kHourMs);
        check(at_23h.history_pruned == 0 && at_23h.episodes_archived == 0,
              "records within TTL must not be pruned at +23h");
        check(!conv.session_history(true).empty(), "History must survive at +23h");

        const auto at_25h = conv.enforce_retention(base_ms + 25 * kHourMs);
        check(at_25h.history_pruned >= hist_before.size() && conv.session_history(true).empty(),
              "History older than 1 day (24h) must be pruned at +25h");
        check(at_25h.episodes_archived == 0 && conv.memory().active_episode_count() > 0,
              "Episodes must survive at +25h (within 168h TTL)");

        const auto at_169h = conv.enforce_retention(base_ms + 169 * kHourMs);
        check(at_169h.episodes_archived > 0 && conv.memory().active_episode_count() == 0,
              "Episodes older than Episode TTL (168h) must be archived at +169h");

        // Tier 3 Atomic still survives after both History and Episode TTL expire!
        auto after_ttl = conv.begin("Apakah pengguna menyukai kopi hitam?", 4096);
        check(std::find(after_ttl.intents.begin(), after_ttl.intents.end(), "chat.tidak_tahu") ==
              after_ttl.intents.end(), "Atomic memory must survive after History/Episode TTL expiry");
        auto atr = loop.respond(after_ttl, [](const auto& req) {
            const auto& chat = std::get<machina::ChatInput>(req.input);
            const auto& msg = chat.messages.back().content;
            check(msg.find("[Riwayat sesi ini]") == std::string::npos &&
                  msg.find("[Episode]") == std::string::npos &&
                  msg.find("[Memori]") != std::string::npos &&
                  msg.find("kopi hitam") != std::string::npos,
                  "expected Tier 3 Atomic only after History & Episode TTL expiry");
            return R"({"type":"public","text":"Kopi hitam"})";
        });
        check(atr == "Kopi hitam", "Atomic reply after TTL expiry");
        conv.acknowledge(after_ttl.event, atr, true);
    }

    std::cout << "PASS agent-memory-pipeline\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
