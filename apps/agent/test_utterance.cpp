#include "thinking.hpp"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>

using namespace simulacrum;
namespace fs = std::filesystem;
using memoria::Json;

static void check(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error(reason);
}

struct Temp {
    fs::path path = fs::temp_directory_path() / ("sim-utterance-" + std::to_string(getpid()) +
                    "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temp() { check(fs::create_directory(path), "temp"); }
    ~Temp() { std::error_code ec; fs::remove_all(path, ec); }
};

static void test_utterance_analyzer(const Temp& tmp) {
    std::ifstream in("config/agent-m1/utterance_rules.json");
    check(static_cast<bool>(in), "open config/agent-m1/utterance_rules.json");
    const auto cfg = agent::UtteranceConfig::from_json(Json::parse(in));
    agent::UtteranceAnalyzer analyzer(cfg);

    // 1. Explicit note (even containing a question mark)
    {
        const auto f = analyzer.analyze("Catat: [daya] Apakah panel 20W cukup saat hujan?");
        check(f.is_explicit_note && f.speech_act == "explicit_note", "explicit_note precedence");
        check(f.action == "catat" && f.note_payload.find("panel 20W") != std::string::npos,
              "explicit_note payload extraction");
    }

    // 2. Greeting vs greeting + question
    {
        const auto g = analyzer.analyze("Halo!");
        check(g.is_greeting && g.speech_act == "greeting", "simple greeting");
        const auto gq = analyzer.analyze("Halo, siapa pemilik kebun?");
        check(!gq.is_greeting && gq.is_question && gq.speech_act == "question",
              "greeting with question must be question");
    }

    // 3. Decline
    {
        const auto d = analyzer.analyze("Saya tidak tahu");
        check(d.is_decline && d.speech_act == "decline", "decline detection");
    }

    // 4. Command / imperative + multi-clause
    {
        const auto c = analyzer.analyze("Tolong buatkan rencana migrasi proyek Helios-9 lalu cek jadwal rilis 2.0");
        check(c.is_command && c.speech_act == "command", "command detection");
        check(c.is_multi_clause && c.clauses.size() == 2, "multi-clause split by lalu");
        check(c.action == "buatkan", "command action verb extraction");
        check(c.object.find("Helios-9") != std::string::npos, "command object extraction");
    }

    // 5. Statement with subject / action / object
    {
        const auto s = analyzer.analyze("Budi menyukai kopi hitam");
        check(s.speech_act == "statement" && !s.is_command && !s.is_question, "statement detection");
        check(s.subject == "Budi" && s.action == "menyukai" && s.object == "kopi hitam",
              "statement S-V-O extraction");
    }

    // 6. Override via SIMULACRUM_UTTERANCE_CONFIG
    {
        const auto custom = tmp.path / "custom_utt.json";
        std::ofstream(custom) << R"({"command_verbs": ["eksekusi"]})";
        check(setenv("SIMULACRUM_UTTERANCE_CONFIG", custom.c_str(), 1) == 0, "set utterance env");
        agent::Conversation conv((tmp.path / "override_store").string());
        check(conv.utterance_config().command_verbs.size() == 1 &&
              conv.utterance_config().command_verbs.front() == "eksekusi",
              "SIMULACRUM_UTTERANCE_CONFIG override failed");
        check(unsetenv("SIMULACRUM_UTTERANCE_CONFIG") == 0, "unset utterance env");
    }
}

static void test_3layer_routing_and_request_orchestrator(const Temp& tmp) {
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

    agent::Conversation conv((tmp.path / "agent").string());
    std::string captured_assist_prompt;
    agent::ThinkingLoop loop(conv, 4096, [&](const machina::GenerateRequest& req) -> std::string {
        const auto& chat = std::get<machina::ChatInput>(req.input);
        captured_assist_prompt = chat.messages.back().content;
        return R"(<tool_call>{"name":"report_to_speaker","arguments":{"conclusion":"Total daya 48W melebihi 45W","evidence_ids":[],"grounding_status":"grounded"}}</tool_call>)";
    });

    // 1. Explicit note in M10/M11 mode -> chat.explicit_note (NOT memory-miss), 0 tools, fact saved!
    {
        auto t = conv.begin("Catat: Proyek Helios-9 memiliki Sensor-A 12W dan batas baterai 45W.", 4096);
        check(t.utterance.speech_act == "explicit_note", "expected explicit_note utterance");
        check(!t.intents.empty() && t.intents.front() == "chat.explicit_note",
              "expected chat.explicit_note intent instead of chat.tidak_tahu");
        auto r = loop.respond(t, [](const machina::GenerateRequest& req) {
            const auto& chat = std::get<machina::ChatInput>(req.input);
            check(chat.tools.empty(), "explicit_note must expose 0 tools");
            check(req.options.max_tokens == 256, "compact profile speaker max_tokens must be 256");
            return R"({"type":"public","text":"Baik, sudah saya catat."})";
        });
        check(r == "Baik, sudah saya catat.", "explicit_note reply mismatch");
        check(loop.snapshot().last_route == "explicit-note", "expected explicit-note route");
        conv.acknowledge(t.event, r, true);
        check(conv.cognitive_snapshot().notes == 1 && conv.cognitive_snapshot().facts == 0,
              "explicit Catat: must save to NoteStore instead of MemoriaStore");
    }

    // 2. Imperative command without '?' must NOT be misclassified as chat.natural_statement
    {
        auto t = conv.begin("Buatkan rencana singkat pengoperasian aman untuk sistem baru", 4096);
        check(t.utterance.is_command && t.utterance.speech_act == "command", "expected command utterance");
        check(std::find(t.intents.begin(), t.intents.end(), "chat.natural_statement") == t.intents.end(),
              "command must not be classified as chat.natural_statement");
        conv.acknowledge(t.event, "", false);
    }

    // 3. Speaker exposes request_orchestrator(goal, reason, ref_ids?) and honors max_tokens per profile
    {
        auto seeded = conv.memory_mut().add("atomic.fact", memoria::Json{
            {"metadata", {{"scope", "global"}, {"domain", "consolidated-memory"}, {"tags", {"helios-9"}}}},
            {"llm_content", {{"text", "Proyek Helios-9 memiliki Sensor-A 12W dan batas baterai 45W."}}}
        });
        check(seeded.ok(), "failed to seed proactive memory fact");
        auto t = conv.begin("Hitung apakah Sensor-A 12W pada Proyek Helios-9 aman terhadap batas baterai 45W?", 4096);
        check(!t.evidence_ids.empty(), "expected Layer-1 evidence_ids populated on grounded turn");
        int speaker_passes = 0;
        auto r = loop.respond(t, [&](const machina::GenerateRequest& req) -> std::string {
            ++speaker_passes;
            const auto& chat = std::get<machina::ChatInput>(req.input);
            check(req.options.max_tokens == 256, "compact profile max_tokens must be 256");
            if (speaker_passes == 1) {
                check(chat.tools.size() == 1 && chat.tools.front().name == "request_orchestrator",
                      "Speaker must expose declarative request_orchestrator tool");
                const auto schema = Json::parse(chat.tools.front().parameters);
                check(schema.at("properties").contains("goal") &&
                      schema.at("properties").contains("reason") &&
                      schema.at("properties").contains("ref_ids"),
                      "request_orchestrator schema missing goal/reason/ref_ids");
                return "<tool_call>{\"name\":\"request_orchestrator\",\"arguments\":{"
                       "\"goal\":\"Hitung total daya Helios-9\","
                       "\"reason\":\"need_analysis\","
                       "\"ref_ids\":[\"" + t.evidence_ids.front() + "\"]}}</tool_call>";
            }
            check(chat.tools.empty(), "request_orchestrator must not be offered on pass 2");
            check(chat.messages.front().content.find("Total daya 48W") != std::string::npos,
                  "Orchestrator report not injected into Speaker pass 2");
            return R"({"type":"public","text":"Total daya 48W melebihi batas 45W."})";
        });
        check(speaker_passes == 2, "expected 2 speaker passes with request_orchestrator");
        check(r.find("48W") != std::string::npos, "unexpected final speaker reply");
        check(captured_assist_prompt.find("Hitung total daya Helios-9") != std::string::npos &&
              captured_assist_prompt.find("need_analysis") != std::string::npos &&
              captured_assist_prompt.find(t.evidence_ids.front()) != std::string::npos,
              "request_orchestrator goal/reason/ref_ids not forwarded");
        conv.acknowledge(t.event, r, true);
    }

    // 4. Standard profile applies max_tokens=512 to Speaker
    {
        conv.set_context_length(32768);
        auto t = conv.begin("Berapa batas baterai Proyek Helios-9?", 4096);
        check(t.role_profile == "standard", "expected standard profile");
        auto r = loop.respond(t, [](const machina::GenerateRequest& req) {
            check(req.options.max_tokens == 512, "standard profile max_tokens must be 512");
            return R"({"type":"public","text":"Batas baterainya 45W."})";
        });
        check(r == "Batas baterainya 45W.", "standard profile reply");
        conv.acknowledge(t.event, r, true);
    }
}

int main() try {
    Temp tmp;
    test_utterance_analyzer(tmp);
    test_3layer_routing_and_request_orchestrator(tmp);
    std::cout << "PASS agent-utterance\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
