#include "thinking.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
#include <unistd.h>

using namespace simulacrum;
namespace fs = std::filesystem;
using memoria::Json;

static void check(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error(reason);
}

struct Temp {
    fs::path path = fs::temp_directory_path() / ("sim-ret-worker-" + std::to_string(getpid()) +
                    "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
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
        "segment_turns": 20,
        "max_active_episodes": 8,
        "recall_history": true,
        "recall_episodes": true,
        "natural_statements": true
    })";
    check(setenv("SIMULACRUM_GROUNDING_CONFIG", gcfg.c_str(), 1) == 0, "grounding env");
    check(setenv("SIMULACRUM_MEMORY_CONFIG", mcfg.c_str(), 1) == 0, "memory env");

    const auto storage = (tmp.path / "agent").string();
    agent::Conversation conv(storage);

    // Seed long atomic memory (> 400 chars) with verbatim token at the very end (past compact max_entry_chars=220).
    const std::string long_note =
        "Dokumen teknis Proyek Helios-9 bagian prosedur darurat lapangan menyatakan bahwa setiap operator "
        "wajib memeriksa tegangan baterai utama, membersihkan filter masuk, mencatat suhu ruangan, memverifikasi "
        "koneksi kabel serial, memeriksa status lampu indikator hijau, memastikan katup cadangan tertutup rapat, "
        "dan apabila terjadi lonjakan arus di atas 45W segera masukkan token pemutus darurat XRAY-9921-OMEGA pada panel kontrol.";
    check(conv.memory_mut().add("atomic.fact", Json{
        {"metadata", {{"scope", "global"}, {"domain", "consolidated-memory"}, {"tags", {"helios-9"}}}},
        {"llm_content", {{"text", long_note}}}
    }).ok(), "seed long atomic fact");
    check(conv.memory_mut().add("atomic.fact", Json{
        {"metadata", {{"scope", "global"}, {"domain", "consolidated-memory"}, {"tags", {"helios-9"}}}},
        {"llm_content", {{"text", "Pada revisi terbaru Proyek Helios-9 batas daya Pompa-B adalah 28W dan kode otorisasi HELIOS-SAFE-774."}}}
    }).ok(), "seed concise atomic fact");
    check(conv.memory_mut().flush().ok(), "flush seeded atomic facts");
    {
        auto t = conv.begin("Saya sedang mempelajari dokumen teknis Proyek Helios-9.", 4096);
        conv.acknowledge(t.event, "Baik, silakan lanjutkan.", true);
    }
    {
        auto t = conv.begin("Kita juga perlu memperhatikan revisi daya Pompa-B pada Proyek Helios-9.", 4096);
        conv.acknowledge(t.event, "Dimengerti.", true);
    }

    // 1. Level 2 read_excerpt verbatim on long Atomic note + anti-leak on private & hypothesis records
    {
        std::string found_ref_id;
        std::string captured_excerpt;
        bool saw_private_blocked = false;
        bool saw_hypothesis_blocked = false;
        bool saw_traverse_public_only = false;

        // First trigger a private Thinking entry and an Episode + Hypothesis Atomic via consolidation.
        std::atomic<int> compress_done{0};
        std::atomic<int> associate_done{0};
        int orch_step = 0;
        int worker_step = 0;
        std::string private_event_id;
        std::string hypothesis_mem_id;
        std::string episode_mem_id;

        agent::ThinkingLoop loop(conv, 4096, [&](const machina::GenerateRequest& req) -> std::string {
            const auto& chat = std::get<machina::ChatInput>(req.input);
            const auto& sys = chat.messages.front().content;
            const auto& payload = chat.messages.back().content;
            if (sys.find("History -> Episode") != std::string::npos) {
                ++compress_done;
                return R"(<tool_call>{"name":"compress_episode","arguments":{"keep":true,"title":"Prosedur Helios-9","summary":"Ringkasan prosedur darurat Helios-9","events":["EVENT_DETAIL_ONLY_999 nilai eksak di episode"]}}</tool_call>)";
            }
            if (sys.find("Episode -> Atomic") != std::string::npos) {
                ++associate_done;
                return R"(<tool_call>{"name":"commit_atomic","arguments":{"items":[{"template":"atomic.fact","text":"Hipotesis bahwa Helios-9 memakai panel surya rahasia","epistemic":"hypothesis"}]}}</tool_call>)";
            }
            if (sys.find("Tugas internal.") != std::string::npos) {
                return "Catatan privat rahasia-kripton-888.";
            }
            if (req.session_id == agent::Orchestrator::kOrchestratorSession) {
                ++orch_step;
                if (orch_step == 1) {
                    return R"(<tool_call>{"name":"dispatch_worker","arguments":{"worker_type":"retrieval","brief":"Ambil token pemutus darurat XRAY-9921-OMEGA dan uji isolasi"}}</tool_call>)";
                }
                return R"(<tool_call>{"name":"report_to_speaker","arguments":{"conclusion":"Token pemutus darurat adalah XRAY-9921-OMEGA.","evidence_ids":[")" +
                       found_ref_id + R"("],"grounding_status":"grounded"}}</tool_call>)";
            }
            // Retrieval Worker steps
            ++worker_step;
            const auto parsed = Json::parse(payload);
            if (worker_step == 1) {
                check(std::any_of(chat.tools.begin(), chat.tools.end(), [](const auto& t) { return t.name == "search_memory"; }) &&
                      std::any_of(chat.tools.begin(), chat.tools.end(), [](const auto& t) { return t.name == "read_excerpt"; }) &&
                      std::any_of(chat.tools.begin(), chat.tools.end(), [](const auto& t) { return t.name == "traverse_links"; }),
                      "retrieval worker missing search_memory/read_excerpt/traverse_links tools");
                return R"(<tool_call>{"name":"search_memory","arguments":{"tier":"atomic","query":"prosedur darurat lapangan Helios-9"}}</tool_call>)";
            }
            if (worker_step == 2) {
                const auto& collected = parsed.at("collected");
                check(!collected.empty() && !collected.back().at("hits").empty(), "search_memory returned no atomic hits");
                found_ref_id = collected.back().at("hits").front().at("ref_id").get<std::string>();
                // Verify Level 1 snippet did NOT reach XRAY-9921-OMEGA (truncated at 220 bytes in compact)
                // and search_memory explicitly flags truncated=true so Retrieval Worker calls read_excerpt!
                const auto snippet = collected.back().at("hits").front().at("snippet").get<std::string>();
                check(collected.back().at("hits").front().value("truncated", false),
                      "search_memory must set truncated=true on long atomic note");
                check(snippet.size() <= 220 && snippet.find("XRAY-9921-OMEGA") == std::string::npos,
                      "expected Level 1 compact snippet to truncate before XRAY-9921-OMEGA");
                return "<tool_call>{\"name\":\"read_excerpt\",\"arguments\":{\"ref_id\":\"" + found_ref_id +
                       "\",\"focus\":\"XRAY-9921-OMEGA\"}}</tool_call>";
            }
            // Step 3 (last step of compact retrieval max_iterations=3): must narrow to finish_worker!
            check(chat.tools.size() == 1 && chat.tools.front().name == "finish_worker",
                  "retrieval worker last step must narrow to finish_worker");
            const auto& ex_entry = parsed.at("collected").back();
            check(ex_entry.at("found").get<bool>(), "read_excerpt did not find atomic record");
            captured_excerpt = ex_entry.at("excerpt").get<std::string>();
            check(captured_excerpt.size() <= 360, "read_excerpt exceeded compact max_excerpt_chars=360");
            check(captured_excerpt.find("XRAY-9921-OMEGA") != std::string::npos,
                  "read_excerpt did not preserve XRAY-9921-OMEGA verbatim");
            return R"(<tool_call>{"name":"finish_worker","arguments":{"status":"ok","summary":"Token XRAY-9921-OMEGA ditemukan secara verbatim"}}</tool_call>)";
        });

        // Create private Thinking entry + Episode + Hypothesis Atomic
        loop.schedule("rahasia-kripton-888", false);
        check(wait_for([&] {
            for (const auto& e : conv.session_history(true)) {
                if (e.visibility == "private" && e.route == "thinking") {
                    private_event_id = e.event_id;
                    return true;
                }
            }
            return false;
        }), "private thinking entry not recorded");

        conv.clear();
        check(wait_for([&] { return compress_done.load() >= 1 && associate_done.load() >= 1 && loop.snapshot().state == "idle"; }),
              "consolidation did not finish");

        auto ep_search = conv.memory().search_episodes("Helios-9", 4, 0.1f, 512);
        if (ep_search.ok() && !ep_search.value.hits.empty()) {
            episode_mem_id = ep_search.value.hits.front().record.system.memory_id;
        }
        for (const auto& r : conv.memory().list_sector("fact").value) {
            if (r.system.epistemic == memoria::EpistemicLevel::Hypothesis) {
                hypothesis_mem_id = r.system.memory_id;
            }
        }
        check(!episode_mem_id.empty() && !hypothesis_mem_id.empty(),
              "expected episode (" + episode_mem_id + ") and hypothesis (" + hypothesis_mem_id + ") records");

        // Run Orchestrator + Retrieval Worker for verbatim Level 2 excerpt!
        auto turn = conv.begin("Apa token pemutus darurat Proyek Helios-9?", 4096);
        agent::OrchestrationRequest oreq;
        oreq.input = "Apa token pemutus darurat Proyek Helios-9?";
        oreq.goal = "Ambil token pemutus darurat verbatim";
        oreq.reason = "need_excerpt";
        auto rep = loop.orchestrate(turn, oreq);
        check(rep.status == "ok" && !captured_excerpt.empty(), "orchestrator retrieval failed");
        check(std::any_of(rep.verified_evidence.begin(), rep.verified_evidence.end(), [](const auto& f) {
            return f.text.find("XRAY-9921-OMEGA") != std::string::npos;
        }), "verbatim Level 2 excerpt missing from OrchestratorReport.verified_evidence");
        conv.acknowledge(turn.event, "XRAY-9921-OMEGA", true);

        // Now verify Level 2 Episode excerpt + private/hypothesis rejection directly through a second Retrieval Worker run!
        int check_orch = 0;
        int check_worker = 0;
        std::string ep_excerpt;
        agent::ThinkingLoop loop2(conv, 4096, [&](const machina::GenerateRequest& req) -> std::string {
            const auto& chat = std::get<machina::ChatInput>(req.input);
            const auto& payload = chat.messages.back().content;
            if (req.session_id == agent::Orchestrator::kOrchestratorSession) {
                ++check_orch;
                if (check_orch == 1) {
                    return R"(<tool_call>{"name":"dispatch_worker","arguments":{"worker_type":"retrieval","brief":"Uji excerpt episode"}}</tool_call>)";
                }
                if (check_orch == 2) {
                    return R"(<tool_call>{"name":"dispatch_worker","arguments":{"worker_type":"retrieval","brief":"Uji blokir private dan hypothesis"}}</tool_call>)";
                }
                return R"(<tool_call>{"name":"report_to_speaker","arguments":{"conclusion":"Selesai uji isolasi","evidence_ids":[],"grounding_status":"grounded"}}</tool_call>)";
            }
            ++check_worker;
            const auto parsed = Json::parse(payload);
            if (check_worker == 1) {
                return "<tool_call>{\"name\":\"read_excerpt\",\"arguments\":{\"ref_id\":\"ep:" + episode_mem_id +
                       "\",\"focus\":\"EVENT_DETAIL_ONLY_999\"}}</tool_call>";
            }
            if (check_worker == 2) {
                const auto& ex = parsed.at("collected").back();
                check(ex.at("found").get<bool>(), "episode read_excerpt should succeed");
                ep_excerpt = ex.at("excerpt").get<std::string>();
                check(ep_excerpt.find("EVENT_DETAIL_ONLY_999") != std::string::npos,
                      "episode Level 2 excerpt missing events[] detail");
                return "<tool_call>{\"name\":\"traverse_links\",\"arguments\":{\"ref_id\":\"ep:" + episode_mem_id +
                       "\",\"max_hops\":1}}</tool_call>";
            }
            if (check_worker == 3) {
                const auto& links = parsed.at("collected").back().at("links");
                // Hypothesis atomic linked via OriginEpisode must NOT appear in traverse_links!
                for (const auto& lk : links) {
                    check(lk.at("ref_id").get<std::string>() != hypothesis_mem_id,
                          "traverse_links leaked hypothesis atomic");
                }
                saw_traverse_public_only = true;
                return R"(<tool_call>{"name":"finish_worker","arguments":{"status":"ok","summary":"Episode excerpt ok"}}</tool_call>)";
            }
            if (check_worker == 4) {
                return "<tool_call>{\"name\":\"read_excerpt\",\"arguments\":{\"ref_id\":\"hist:" + private_event_id +
                       "\",\"focus\":\"rahasia\"}}</tool_call>";
            }
            if (check_worker == 5) {
                saw_private_blocked = !parsed.at("collected").back().at("found").get<bool>();
                return "<tool_call>{\"name\":\"read_excerpt\",\"arguments\":{\"ref_id\":\"" + hypothesis_mem_id +
                       "\",\"focus\":\"panel surya\"}}</tool_call>";
            }
            saw_hypothesis_blocked = !parsed.at("collected").back().at("found").get<bool>();
            return R"(<tool_call>{"name":"finish_worker","arguments":{"status":"empty","summary":"Akses ditolak"}}</tool_call>)";
        });
        auto t2 = conv.begin("Apa detail prosedur darurat Proyek Helios-9?", 4096);
        agent::OrchestrationRequest oreq2;
        oreq2.input = "Apa detail prosedur darurat Proyek Helios-9?";
        oreq2.goal = "Uji isolasi retrieval worker";
        oreq2.reason = "need_excerpt";
        (void)loop2.orchestrate(t2, oreq2);
        check(saw_traverse_public_only, "traverse_links check did not run");
        check(saw_private_blocked, "read_excerpt leaked private history entry");
        check(saw_hypothesis_blocked, "read_excerpt leaked hypothesis atomic record");
        conv.acknowledge(t2.event, "", false);
    }

    // 2. Option B: 1x memory_miss escalation -> Orchestrator recovery vs safe fallback to memory-miss
    {
        bool simulate_found = true;
        agent::ThinkingLoop loop(conv, 4096, [&](const machina::GenerateRequest& req) -> std::string {
            if (req.session_id == agent::Orchestrator::kOrchestratorSession) {
                if (simulate_found) {
                    return R"(<tool_call>{"name":"report_to_speaker","arguments":{"conclusion":"Pompa-B 28W dan kode otorisasi HELIOS-SAFE-774.","evidence_ids":[],"grounding_status":"grounded"}}</tool_call>)";
                }
                return R"(<tool_call>{"name":"report_to_speaker","arguments":{"conclusion":"Tidak ditemukan jadwal rilis versi 2.0.","evidence_ids":[],"grounding_status":"empty","open_gaps":["jadwal rilis versi 2.0"]}}</tool_call>)";
            }
            return R"(<tool_call>{"name":"finish_worker","arguments":{"status":"empty","summary":"Kosong"}}</tool_call>)";
        });

        // 2A. Fast-path misses due to unindexed wording, Orchestrator recovers with verified evidence!
        auto miss_recover = conv.begin("Bagaimana status kalibrasi modul beta99?", 4096);
        check(miss_recover.intents.front() == "chat.tidak_tahu", "expected initial fast-path memory_miss");
        auto recovered = loop.respond(miss_recover, [](const machina::GenerateRequest& req) {
            const auto& chat = std::get<machina::ChatInput>(req.input);
            check(chat.tools.empty(), "recovery Speaker pass must have 0 tools");
            check(chat.messages.front().content.find("HELIOS-SAFE-774") != std::string::npos,
                  "recovered OrchestratorReport not injected into Speaker");
            return R"({"type":"public","text":"Pompa-B 28W dengan kode HELIOS-SAFE-774."})";
        });
        check(loop.snapshot().last_route == "orchestrator-recovery", "expected orchestrator-recovery route");
        check(recovered.find("HELIOS-SAFE-774") != std::string::npos, "expected recovered answer");
        conv.acknowledge(miss_recover.event, recovered, true);

        // 2B. Topic truly absent -> Orchestrator returns grounding_status=empty -> safe fallback to memory-miss!
        simulate_found = false;
        auto miss_absent = conv.begin("Kapan jadwal rilis versi 2.0?", 4096);
        auto fallback = loop.respond(miss_absent, [](const machina::GenerateRequest&) {
            return R"({"type":"public","text":"Jawaban karangan"})";
        });
        check(loop.snapshot().last_route == "memory-miss", "expected fallback to memory-miss");
        check(fallback.find("tidak tahu") != std::string::npos && fallback.find("karangan") == std::string::npos,
              "Layer-1 grounding violated on empty OrchestratorReport");
        conv.acknowledge(miss_absent.event, fallback, true);
    }

    // 3. Deterministic Auto-Excerpt (M12 Stage 1): 0-LLM focused window reaches XRAY-9921-OMEGA within 220 bytes!
    {
        const auto focused = agent::MemoryRetriever::extract_focused_excerpt(
            long_note,
            "Apa token pemutus darurat pada prosedur darurat lapangan Proyek Helios-9?",
            220);
        check(focused.size() <= 220, "focused auto-excerpt exceeded 220 bytes");
        check(focused.find("XRAY-9921-OMEGA") != std::string::npos,
              "deterministic auto-excerpt failed to center on token pemutus darurat XRAY-9921-OMEGA");
    }

    std::cout << "PASS agent-retrieval-worker\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
