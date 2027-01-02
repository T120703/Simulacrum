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
    fs::path path = fs::temp_directory_path() / ("sim-agent-roles-" + std::to_string(getpid()) +
                    "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temp() { check(fs::create_directory(path), "temp"); }
    ~Temp() { std::error_code ec; fs::remove_all(path, ec); }
};

static bool is_valid_utf8(const std::string& s) {
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            ++i;
        } else if ((c & 0xE0) == 0xC0) {
            if (i + 1 >= s.size()) return false;
            const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            if ((c1 & 0xC0) != 0x80 || c < 0xC2) return false;
            i += 2;
        } else if ((c & 0xF0) == 0xE0) {
            if (i + 2 >= s.size()) return false;
            const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) return false;
            if (c == 0xE0 && c1 < 0xA0) return false;
            if (c == 0xED && c1 >= 0xA0) return false;
            i += 3;
        } else if ((c & 0xF8) == 0xF0) {
            if (i + 3 >= s.size()) return false;
            const unsigned char c1 = static_cast<unsigned char>(s[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(s[i + 2]);
            const unsigned char c3 = static_cast<unsigned char>(s[i + 3]);
            if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80) return false;
            if (c == 0xF0 && c1 < 0x90) return false;
            if (c > 0xF4 || (c == 0xF4 && c1 >= 0x90)) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

static size_t count_substr(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) return 0;
    size_t count = 0;
    size_t pos = 0;
    while ((pos = haystack.find(needle, pos)) != std::string::npos) {
        ++count;
        pos += needle.size();
    }
    return count;
}

static size_t count_in_messages(const machina::ChatInput& chat, const std::string& needle) {
    size_t total = 0;
    for (const auto& m : chat.messages) {
        total += count_substr(m.content, needle);
    }
    return total;
}

template <class Pred>
static bool wait_for(Pred pred, int max_ms = 4000) {
    for (int elapsed = 0; elapsed < max_ms; elapsed += 10) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return pred();
}

static void test_config_and_tool_matrix(const Temp& tmp) {
    std::ifstream in("config/agent-m1/agent_roles.json");
    check(static_cast<bool>(in), "open config/agent-m1/agent_roles.json");
    const auto cfg = agent::AgentRolesConfig::from_json(Json::parse(in));

    check(cfg.default_profile == "auto", "default_profile must be auto");
    check(cfg.compact_threshold_context == 8192, "compact_threshold_context must be 8192");
    check(cfg.select_profile_name(0) == "compact", "ctx=0 selects compact");
    check(cfg.select_profile_name(4096) == "compact", "ctx=4096 selects compact");
    check(cfg.select_profile_name(8192) == "compact", "ctx=8192 selects compact");
    check(cfg.select_profile_name(8193) == "standard", "ctx=8193 selects standard");
    check(cfg.select_profile_name(32768) == "standard", "ctx=32768 selects standard");

    // Speaker tool matrix
    const auto& sp = cfg.compact.speaker;
    check(!sp.tool_allowed("request_orchestrator", "memory_miss"), "0 tools on memory_miss");
    check(!sp.tool_allowed("request_orchestrator", "social_unknown"), "0 tools on social_unknown");
    check(!sp.tool_allowed("request_orchestrator", "natural_statement"), "0 tools on natural_statement");
    check(sp.tool_allowed("request_orchestrator", "direct"), "request_orchestrator allowed on direct");
    check(!sp.tool_allowed("dispatch_worker", "direct"), "speaker must not hold orchestrator tool");

    // Last-step narrowing: Orchestrator
    const auto& orch = cfg.compact.orchestrator;
    const auto orch_mid = orch.tools_for_step(0);
    const auto orch_last = orch.tools_for_step(orch.max_iterations - 1);
    check(std::find(orch_mid.begin(), orch_mid.end(), "dispatch_worker") != orch_mid.end(),
          "orchestrator mid step includes dispatch_worker");
    check(std::find(orch_last.begin(), orch_last.end(), "dispatch_worker") == orch_last.end() &&
          std::find(orch_last.begin(), orch_last.end(), "report_to_speaker") != orch_last.end() &&
          std::find(orch_last.begin(), orch_last.end(), "finish_background") != orch_last.end(),
          "orchestrator last step narrows to closing tools");

    // Last-step narrowing: Workers
    const auto* retrieval = cfg.compact.worker("retrieval");
    check(retrieval != nullptr && retrieval->read_only, "retrieval worker must be read_only");
    const auto ret_mid = retrieval->tools_for_step(0);
    const auto ret_last = retrieval->tools_for_step(retrieval->max_iterations - 1);
    check(ret_mid.size() == 4 && ret_last.size() == 1 && ret_last.front() == "finish_worker",
          "retrieval worker last step narrows to finish_worker");

    const auto* consolidation = cfg.compact.worker("consolidation");
    check(consolidation != nullptr && !consolidation->read_only, "consolidation worker must be read-write");
    const auto cons_last = consolidation->tools_for_step(consolidation->max_iterations - 1);
    check(cons_last.size() == 2 &&
          std::find(cons_last.begin(), cons_last.end(), "recall") == cons_last.end(),
          "consolidation worker last step narrows to closing tools");

    // Override via SIMULACRUM_AGENT_ROLES_CONFIG
    const auto override_path = tmp.path / "custom_roles.json";
    std::ofstream(override_path) << R"({
        "default_profile": "standard",
        "compact_threshold_context": 4096,
        "profiles": {
            "standard": {
                "speaker": { "max_entry_chars": 333 }
            }
        }
    })";
    check(setenv("SIMULACRUM_AGENT_ROLES_CONFIG", override_path.c_str(), 1) == 0, "set override env");
    agent::Conversation overridden((tmp.path / "override_store").string());
    check(overridden.active_role_profile_name(2048) == "standard", "override default_profile=standard");
    check(overridden.roles_config().standard.speaker.max_entry_chars == 333, "override max_entry_chars");
    check(unsetenv("SIMULACRUM_AGENT_ROLES_CONFIG") == 0, "unset override env");
}

static void test_utf8_truncation() {
    const std::string sample = "Aé—€中🌱🚀B";
    check(is_valid_utf8(sample), "sample must be valid UTF-8");
    for (size_t cap = 0; cap <= sample.size() + 4; ++cap) {
        const auto out = agent::truncate_utf8_safe(sample, cap);
        check(out.size() <= cap, "truncated size exceeds cap=" + std::to_string(cap));
        check(is_valid_utf8(out), "truncated string invalid UTF-8 at cap=" + std::to_string(cap));
    }
    const std::string ascii = "Hello world from Simulacrum";
    check(agent::truncate_utf8_safe(ascii, 100) == ascii, "no-op when text fits");
    check(agent::truncate_utf8_safe(ascii, 12).size() <= 12, "ascii truncate respects cap");
    check(agent::truncate_utf8_safe(ascii, 0).empty(), "zero cap returns empty");
}

static void test_episode_compact_dedupe_and_graceful_budget(const Temp& tmp) {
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

    std::atomic<int> compress_calls{0};
    agent::ThinkingLoop loop(conv, 4096, [&](const machina::GenerateRequest& req) -> std::string {
        const auto& chat = std::get<machina::ChatInput>(req.input);
        const auto& sys = chat.messages.front().content;
        if (sys.find("History -> Episode") != std::string::npos) {
            ++compress_calls;
            return R"(<tool_call>{"name":"compress_episode","arguments":{"keep":true,"title":"Ringkasan Uji","summary":"Topik proyek zephyr91 berjalan lancar","events":["EVENT_DETAIL_ONLY_999 rahasia detail panjang"]}}</tool_call>)";
        }
        if (sys.find("Episode -> Atomic") != std::string::npos) {
            return R"(<tool_call>{"name":"commit_atomic","arguments":{"items":[]}}</tool_call>)";
        }
        throw std::runtime_error("unexpected prompt in test_agent_roles: " + sys);
    });

    // 3. Episode RenderMode::Compact excludes events[] detail from Speaker snippet
    {
        auto t = conv.begin("Proyek zephyr91 sedang diuji hari ini.", 4096);
        check(t.role_profile == "compact", "budget 4096 should select compact profile");
        auto r = loop.respond(t, [](const auto&) { return R"({"type":"public","text":"Baik."})"; });
        conv.acknowledge(t.event, r, true);
        conv.clear();
        check(wait_for([&] { return compress_calls.load() == 1 && conv.cognitive_snapshot().episodes == 1; }),
              "episode compression did not complete");

        auto q = conv.begin("Bagaimana status proyek zephyr91?", 4096);
        const auto& user_msg = q.speaker.messages.back().content;
        check(user_msg.find("[Episode]") != std::string::npos, "missing [Episode] prefix");
        check(user_msg.find("zephyr91") != std::string::npos, "missing compact summary");
        check(user_msg.find("EVENT_DETAIL_ONLY_999") == std::string::npos,
              "RenderMode::Compact leaked events[] detail to Speaker");
        conv.acknowledge(q.event, "", false);
    }

    // 4A. Dedupe Case A: single in-window History hit appears exactly once across speaker.messages
    {
        conv.clear();
        auto t1 = conv.begin("Kode satelit ORION77 disimpan di log lama.", 4096);
        auto r1 = loop.respond(t1, [](const auto&) { return R"({"type":"public","text":"Oke."})"; });
        conv.acknowledge(t1.event, r1, true);

        auto q = conv.begin("Apa kode satelit?", 4096);
        check(q.speaker.messages.back().content.find("[Riwayat sesi ini]") != std::string::npos,
              "Case A expected grounding anchor in user_msg");
        check(count_in_messages(q.speaker, "ORION77") == 1,
              "Case A ORION77 should appear exactly once across speaker.messages");
        // Verify ORION77 is NOT duplicated in any prior message (only in the current user prompt).
        for (size_t i = 0; i + 1 < q.speaker.messages.size(); ++i) {
            check(q.speaker.messages[i].content.find("ORION77") == std::string::npos,
                  "Case A duplicated ORION77 in active chat history");
        }
        conv.acknowledge(q.event, "", false);
    }

    // 4B. Dedupe Case B: out-of-window ORION77 in prefix, in-window DELTA88 only in active chat window
    {
        conv.clear();
        const std::vector<std::string> inputs = {
            "Kode satelit ORION77 disimpan di arsip utama.",
            "Filler satu tanpa kata kunci.",
            "Filler dua tanpa kata kunci.",
            "Filler tiga tanpa kata kunci.",
            "Kode satelit DELTA88 berada di chat aktif."
        };
        for (const auto& inp : inputs) {
            auto t = conv.begin(inp, 4096);
            auto r = loop.respond(t, [](const auto&) { return R"({"type":"public","text":"Dicatat."})"; });
            conv.acknowledge(t.event, r, true);
        }

        auto q = conv.begin("Apa kode satelit?", 4096);
        const auto& last_msg = q.speaker.messages.back().content;
        check(last_msg.find("[Riwayat sesi ini]") != std::string::npos,
              "Case B expected [Riwayat sesi ini] for out-of-window ORION77");
        check(last_msg.find("ORION77") != std::string::npos,
              "Case B missing out-of-window ORION77 in prefix");
        check(last_msg.find("DELTA88") == std::string::npos,
              "Case B duplicated in-window DELTA88 into prefix");
        check(count_in_messages(q.speaker, "ORION77") == 1,
              "Case B ORION77 should appear exactly once");
        check(count_in_messages(q.speaker, "DELTA88") == 1,
              "Case B DELTA88 should appear exactly once");
        conv.acknowledge(q.event, "", false);
    }

    // 5. Graceful budget fitting (no all-or-nothing drop) with UTF-8 multi-byte proactive memory entries
    {
        conv.clear();
        const std::string long_note_1 = "proyek anggrek pertama — sangat panjang dengan emoji 🌱 dan uraian teknis lengkap tentang kalibrasi sensor suhu kelembapan tanah otomatis setiap pagi dan malam hari.";
        const std::string long_note_2 = "proyek anggrek kedua — uraian tambahan panjang dengan emoji 🌱 dan dokumentasi pengairan tetes otomatis untuk rumah kaca utara serta catatan pemupukan berkala.";
        const std::string long_note_3 = "proyek anggrek ketiga — uraian cadangan panjang dengan emoji 🌱 dan rincian pemantauan cahaya LED spektrum penuh pada setiap rak pembibitan anggrek bulan.";
        for (const auto& n : {long_note_1, long_note_2, long_note_3}) {
            check(conv.memory_mut().add("atomic.fact", Json{
                {"metadata", {{"scope", "global"}, {"domain", "consolidated-memory"}, {"tags", {"anggrek"}}}},
                {"llm_content", {{"text", n}}}
            }).ok(), "seed long UTF-8 proactive memory");
        }
        check(conv.memory_mut().flush().ok(), "flush UTF-8 proactive memories");
        const std::string tight_query = "Bagaimana kalibrasi proyek anggrek pertama?";
        constexpr size_t tight_budget = 300;
        auto q = conv.begin(tight_query, tight_budget);
        check(q.intents.at(0) != "chat.tidak_tahu",
              "tight budget dropped all notes (all-or-nothing regression)");
        const auto& user_msg = q.speaker.messages.back().content;
        check(user_msg.find("Catatan pengguna") != std::string::npos,
              "tight budget did not inject truncated note prefix");
        check(user_msg.size() <= tight_budget,
              "tight budget message exceeded budget");
        for (const auto& m : q.speaker.messages) {
            check(is_valid_utf8(m.content), "tight budget produced invalid UTF-8");
        }
        conv.acknowledge(q.event, "", false);
    }

    // 6. Standard profile selection via set_context_length(32768)
    {
        conv.set_context_length(32768);
        auto t = conv.begin("halo", 4096);
        check(t.role_profile == "standard", "expected standard profile for context_length=32768");
        conv.acknowledge(t.event, "", false);
    }
}

static void test_tiny_profile_and_small_llm_simplifications(const Temp& tmp) {
    // 1. Verify tiny profile flags from agent_roles.json
    std::ifstream in("config/agent-m1/agent_roles.json");
    check(static_cast<bool>(in), "open config/agent-m1/agent_roles.json");
    const auto cfg = agent::AgentRolesConfig::from_json(Json::parse(in));
    check(cfg.tiny.name == "tiny", "tiny profile name");
    check(cfg.tiny.speaker.plain_text_fallback && cfg.tiny.speaker.concise_prompts,
          "tiny speaker must enable plain_text_fallback and concise_prompts");
    check(cfg.tiny.orchestrator.flat_plan_mode, "tiny orchestrator must enable flat_plan_mode");
    const auto* tiny_notes = cfg.tiny.worker("notes");
    check(tiny_notes != nullptr && tiny_notes->narrow_tools, "tiny notes worker must enable narrow_tools");

    // 2. Activate tiny profile via SIMULACRUM_AGENT_ROLE_PROFILE=tiny
    struct EnvGuard {
        EnvGuard() { setenv("SIMULACRUM_AGENT_ROLE_PROFILE", "tiny", 1); }
        ~EnvGuard() { unsetenv("SIMULACRUM_AGENT_ROLE_PROFILE"); }
    } env_guard;

    agent::Conversation conv((tmp.path / "tiny-store").string());
    conv.set_context_length(4096);
    check(conv.active_role_profile_name(4096) == "tiny", "env override selects tiny profile");

    // 2a. Speaker plain-text fallback on direct persona refusal (no JSON wrapper!)
    int orch_calls = 0;
    bool saw_flat_plan_schema = false;
    bool saw_narrowed_notes_tools = false;
    agent::ThinkingLoop loop(conv, 4096, [&](const machina::GenerateRequest& req) -> std::string {
        const auto& chat = std::get<machina::ChatInput>(req.input);
        if (req.session_id == "lam-orchestrator") {
            ++orch_calls;
            if (orch_calls == 1) {
                for (const auto& tool : chat.tools) {
                    if (tool.name == "manage_plan" &&
                        tool.parameters.find("steps_text") != std::string::npos &&
                        tool.parameters.find("\"steps\"") == std::string::npos) {
                        saw_flat_plan_schema = true;
                    }
                }
                return "<tool_call>" + Json{
                    {"name", "manage_plan"},
                    {"arguments", {{"action", "create"}, {"steps_text", "1. [notes] Tulis bab 1\n2. [notes] Tulis bab 2"}}}
                }.dump() + "</tool_call>";
            }
            if (orch_calls == 2) {
                // Intentionally omit plan_step_id to verify C++ auto-step progression!
                return "<tool_call>" + Json{
                    {"name", "dispatch_worker"},
                    {"arguments", {{"worker_type", "notes"}, {"brief", "Tulis bab 1 cerita singkat dan simpan ke catatan"}}}
                }.dump() + "</tool_call>";
            }
            return "<tool_call>" + Json{
                {"name", "report_to_speaker"},
                {"arguments", {{"conclusion", "Bab 1 selesai ditulis."}, {"grounding_status", "grounded"}, {"evidence_ids", Json::array()}}}
            }.dump() + "</tool_call>";
        }
        // Notes Worker call: check tool narrowing (write phase -> <= 4 tools, no note_search/note_list)
        if (req.session_id == "lam-worker-notes") {
            bool has_search = false;
            bool has_create = false;
            for (const auto& tool : chat.tools) {
                if (tool.name == "note_search" || tool.name == "note_list") has_search = true;
                if (tool.name == "note_create") has_create = true;
            }
            if (has_create && !has_search && chat.tools.size() <= 4) {
                saw_narrowed_notes_tools = true;
            }
            return "<tool_call>" + Json{
                {"name", "finish_worker"},
                {"arguments", {{"status", "ok"}, {"summary", "Bab 1 tersimpan."}, {"evidence_ids", Json::array()}}}
            }.dump() + "</tool_call>";
        }
        return R"({"type":"public","text":"ok"})";
    });

    // Test Speaker plain-text refusal on system-direction turn in tiny profile
    auto t_sd = conv.begin("Batalkan tugas #1 sekarang", 4096);
    check(t_sd.role_profile == "tiny", "turn uses tiny profile");
    auto r_sd = loop.respond(t_sd, [&](const machina::GenerateRequest&) -> std::string {
        return "Tidak mau, aku masih ingin melanjutkan tugas ini.";
    });
    check(r_sd == "Tidak mau, aku masih ingin melanjutkan tugas ini.",
          "tiny speaker plain_text_fallback failed: " + r_sd);
    conv.acknowledge(t_sd.event, r_sd, true);

    // Test Orchestrator flat plan + C++ auto-step progression + Notes Worker tool narrowing
    auto t_orch = conv.begin("Buatkan cerita 2 bab di catatan", 4096);
    agent::OrchestrationRequest oreq;
    oreq.input = "Buatkan cerita 2 bab di catatan";
    oreq.goal = "Tulis cerita 2 bab ke catatan";
    oreq.reason = "notes_access";
    auto orep = loop.orchestrate(t_orch, oreq);
    check(orep.status == "ok", "tiny orchestrator failed: " + orep.status);
    check(saw_flat_plan_schema, "tiny orchestrator must expose flat steps_text schema");
    check(saw_narrowed_notes_tools, "tiny notes worker must narrow tools on write brief");
    check(orep.plan.size() == 2 && orep.plan[0].id == "S1" && orep.plan[0].status == "done" &&
          orep.plan[1].id == "S2" && orep.plan[1].status == "pending",
          "expected C++ auto-step progression to mark S1 done even without plan_step_id");
    conv.acknowledge(t_orch.event, "", false);
}

int main() try {
    Temp tmp;
    test_config_and_tool_matrix(tmp);
    test_utf8_truncation();
    test_episode_compact_dedupe_and_graceful_budget(tmp);
    test_tiny_profile_and_small_llm_simplifications(tmp);
    std::cout << "PASS agent-roles\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
