#include "agent/pipeline/work_reference.hpp"
#include "agent/pipeline/cached_embedding_adapter.hpp"
#include "agent/app/agent_config.hpp"
#include "agent/pipeline/context_assembler.hpp"
#include "agent/app/debug_logger.hpp"
#include "agent/pipeline/focus_manager.hpp"
#include "agent/pipeline/intent_bridge.hpp"
#include "agent/pipeline/recall_orchestrator.hpp"
#include "agent/pipeline/turn_stream_store.hpp"
#include "agent/pipeline/tool_arg_resolver.hpp"
#include "intent-recognizer/intent_definition.hpp"

#include <sqlite3.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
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
               ("agent-stage-a-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void test_tier1_call_stream_filter_and_explicit_resolver() {
    TempDir tmp;
    std::filesystem::create_directories(tmp.path / "config");
    { std::ofstream file(tmp.path / "config" / "agent.json"); file << "{}\n"; }
    Tier1CallStreamFilter filter(true);
    std::string visible;
    for (const std::string& token : {"Sebentar, ", "kuperiksa dulu.\n", "@", "@", "CAL", "L:",
                                     " fs_read | config/agent.json\n", "teks berlebih"}) visible += filter.feed(token);
    visible += filter.finish();
    require(filter.should_abort() && filter.has_captured_call(), "mid-stream @@CALL captured");
    require(filter.captured_call() == "fs_read | config/agent.json", "captured call payload");
    require(visible == "Sebentar, kuperiksa dulu.\n" && filter.visible_text() == "Sebentar, kuperiksa dulu.",
            "preamble streamed cleanly without @@CALL leak");
    Tier1CallStreamFilter normal(true);
    const auto email = normal.feed("Kirim ke user@example.com") + normal.feed(" ya!") + normal.finish();
    require(!normal.has_captured_call() && email == "Kirim ke user@example.com ya!", "email @ is preserved");
    Tier1CallStreamFilter strip_mode(false);
    const auto clean = strip_mode.feed("Hmph, biasa saja.\n@@CALL: Jangan salah paham\nLanjut.") + strip_mode.finish();
    require(!strip_mode.should_abort() && clean == "Hmph, biasa saja.\nLanjut.", "strip mode removes call line");
    require(Tier1CallStreamFilter::strip_directives("@REPLY: Halo\n@@CALL: fs_read | a") == "Halo",
            "legacy reply and call directives are stripped");
    require(Tier1CallStreamFilter::strip_directives("Halo\n@INTENT: fs_read | config/agent.json") == "Halo",
            "legacy intent lines are stripped");
    ToolArgResolver resolver(nullptr, tmp.path.string(), true, 0.42f);
    auto read = resolver.resolve("fs_read | config/agent.json | 5 | 20", "tier1");
    require(read.matched && read.tool_name == "fs_read" && read.args_ready &&
            read.tool_args == "config/agent.json | 5 | 20", "explicit pipe fs_read");
    auto grep = resolver.resolve("fs_grep | agent | config", "tier1");
    require(grep.matched && grep.tool_name == "fs_grep" && grep.args_ready &&
            grep.tool_args == "agent | config", "explicit pipe fs_grep");
    auto fn = resolver.resolve("fs_read(\"config/agent.json\")", "tier1");
    require(fn.matched && fn.tool_name == "fs_read" && fn.args_ready &&
            fn.tool_args == "config/agent.json | 1 | 80", "function style fs_read");
    auto recall = resolver.resolve("memory_recall | keputusan desain LAM", "tier1");
    require(recall.matched && recall.tool_name == "memory_recall" && recall.args_ready &&
            recall.tool_args == "keputusan desain LAM", "explicit memory_recall");
    auto plan = resolver.resolve("deep_plan | bandingkan opsi A dan B", "tier1");
    require(plan.matched && plan.tool_name.empty() && plan.intent_key == "route.plan", "deep_plan routes to tier2");
    auto structured_plan = resolver.resolve(
        "deep_plan | Buat cerita tepat 3 paragraf tentang kehidupan di gurun", "tier1");
    require(structured_plan.matched && structured_plan.tool_name.empty() &&
            structured_plan.intent_key == "route.plan", "deep_plan accepts structured creative task");
    require(!resolver.resolve("deep_plan | rekursif", "tier2").matched, "tier2 cannot recurse to deep_plan");
    require(!resolver.resolve("Jangan salah paham", "tier1").matched, "arbitrary prose is rejected");
}

class ToolMockEmbedder : public intent::EmbeddingAdapter {
public:
    bool initialize(const std::string&) override { return true; }
    bool ready() const override { return true; }
    int dimension() const override { return 4; }
    std::string identity_fingerprint() const override { return "tool-mock-v1"; }
    std::vector<float> embed(const std::string& text) override {
        std::string low = text;
        for (char& c : low) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        std::vector<float> v(4, 0.05f);
        if (low.find("baca") != std::string::npos || low.find("lihat") != std::string::npos || low.find("file") != std::string::npos) v[0] += 1;
        if (low.find("cari simbol") != std::string::npos || low.find("grep") != std::string::npos) v[1] += 1;
        if (low.find("memori") != std::string::npos || low.find("ingat") != std::string::npos) v[2] += 1;
        if (low.find("analisis") != std::string::npos) v[3] += 1;
        float norm = 0; for (float x : v) norm += x*x; norm = std::sqrt(norm);
        for (float& x : v) x /= norm;
        return v;
    }
};

void test_three_tier_config_and_tool_arg_resolver() {
    TempDir tmp;
    std::filesystem::create_directories(tmp.path / "config");
    { std::ofstream file(tmp.path / "config" / "agent.json"); file << "{}"; }
    auto config = parse_agent_config(R"({"agent":{"strict_memory_grounding":false,"paths":{"tool_intent":"config/intents.tool.v5.json"},"tiers":{"chat":{"llm_config":"config/llm.json","session_id":"lam-chat","thinking_mode":"disabled","pin_in_memory":true,"eviction_priority":0},"reasoning":{"llm_config":"config/llm_r.json","session_id":"lam-reasoning","thinking_mode":"enabled","max_tokens":1024,"eviction_priority":1},"worker":{"llm_config":"config/llm_w.json","session_id":"lam-worker","thinking_mode":"disabled","max_tokens":256,"eviction_priority":2}},"cognitive":{"three_tier_enabled":true,"memory_persist_medium_threshold":0.55,"memory_persist_high_threshold":0.80}}})");
    require(config.tier_chat.pin_in_memory && config.tier_chat.eviction_priority == 0, "Tier 1 P0 config");
    require(config.tier_reasoning.thinking_mode == "enabled" && config.tier_reasoning.eviction_priority == 1, "Tier 2 P1 config");
    require(config.tier_worker.eviction_priority == 2 && config.cognitive.memory_persist_high_threshold == 0.80f, "Tier 3 P2 config");
    require(config.tool_intent_config_path == "config/intents.tool.v5.json", "tool intent path parsed");
    require(!config.strict_memory_grounding, "memory grounding hard gate can be disabled for Memory-First mode");
    auto search_root = std::filesystem::current_path();
    auto tool_defs_path = search_root / "config" / "intents.tool.v5.json";
    for (int depth = 0; depth < 6 && !std::filesystem::exists(tool_defs_path); ++depth) {
        search_root = search_root.parent_path();
        tool_defs_path = search_root / "config" / "intents.tool.v5.json";
    }
    const auto shipped_defs = intent::load_definitions_from_json(tool_defs_path.string());
    require(shipped_defs.find("tool.fs_read") && shipped_defs.find("route.plan"), "shipped tool intent schema v5 parses");
    auto legacy = parse_agent_config(R"({"agent":{"chat_session_id":"old-chat","paths":{"llm_chat":"old.json"}}})");
    require(legacy.tier_chat.session_id == "old-chat" && legacy.tier_chat.llm_config_path == "old.json" &&
            legacy.tier_worker.session_id == legacy.cognitive.worker_session_id, "legacy config tier defaults");

    const std::string defs_text = R"({"version":5,"phase_1_classify":{"defaults":{"threshold":0.35},"calibration":{"centering":false},"intents":[{"key":"tool.fs_read","examples":["baca isi file","lihat berkas"]},{"key":"tool.fs_grep","examples":["cari simbol di kode","grep teks"]},{"key":"tool.memory_recall","examples":["cari di memori","ingat kembali"]},{"key":"route.reasoning","examples":["analisis mendalam"]}]},"phase_3_triggers":{"gates":[{"target":"tool.memory_recall","conditions":[{"source":"state","key":"memory_enabled","op":"ne","value":"false"}]},{"target":"route.reasoning","conditions":[{"source":"state","key":"origin_tier","op":"ne","value":"tier2"}]}]},"phase_4_enrich":{"by_intent":{"tool.fs_read":{"dispatch.tier":"3","tool.name":"fs_read","tool.arg_mode":"path_range"},"tool.fs_grep":{"dispatch.tier":"3","tool.name":"fs_grep","tool.arg_mode":"pattern"},"tool.memory_recall":{"dispatch.tier":"3","tool.name":"memory_recall","tool.arg_mode":"query"},"route.reasoning":{"dispatch.tier":"2","reasoning.mode":"analyze"}}}})";
    auto definition_set = std::make_shared<intent::IntentDefinitionSet>(intent::parse_definitions(defs_text));
    auto recognizer = std::make_shared<intent::IntentRecognizer>(std::make_shared<ToolMockEmbedder>(), definition_set);
    require(recognizer->build_prototypes(), "build tool intent prototypes");
    ToolArgResolver resolver(recognizer, tmp.path.string(), true, 0.35f);
    auto read = resolver.resolve("baca isi file config/agent.json baris 10-25", "tier1");
    require(read.matched && read.tool_name == "fs_read" && read.args_ready && read.tool_args == "config/agent.json | 10 | 16", "read path and range extraction");
    auto missing = resolver.resolve("baca isi file tidak_ada.txt", "tier1");
    require(missing.matched && !missing.args_ready && missing.needs_llm, "missing file requests Tier 3 LLM fallback");
    auto grep = resolver.resolve("grep teks \"chat_session_id\" di config", "tier2");
    require(grep.matched && grep.tool_name == "fs_grep" && grep.args_ready &&
            grep.tool_args == "chat_session_id | config" && grep.default_return == cognitive::ReturnTarget::Tier2,
            "grep args and Tier 2 return target");
    require(!resolver.resolve("analisis mendalam", "tier2").matched, "Tier 2 cannot recursively route reasoning");
}

class MockAgentEmbedder : public memory::MemoryEmbeddingAdapter {
public:
    size_t calls = 0;
    bool initialize(const std::string&) override { return true; }
    bool ready() const override { return true; }
    int32_t dimension() const override { return 5; }
    memory::EmbeddingIdentityInfo identity() const override {
        return {"mock-agent-emb", "v1", 5, "mean", true, "pre1"};
    }
    std::vector<float> embed(const std::string& text) override {
        ++calls;
        std::string t = text;
        for (char& c : t) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        static const std::vector<std::vector<std::string>> kw = {
            {"lam", "konteks", "8192", "4096"},         // 0: Proyek/LAM
            {"rag", "sqlite", "mlock", "ram"},          // 1: Proyek/rag-store
            {"kopi", "teh", "minum", "suka"},           // 2: Pribadi/preferensi
            {"konflik", "giliran", "batas"},            // 3: Konflik
            {"episode", "alasan", "redesain"}           // 4: Episode
        };
        std::vector<float> v(5, 0.05f);
        for (size_t d = 0; d < kw.size(); ++d) {
            for (const auto& k : kw[d]) {
                if (t.find(k) != std::string::npos) v[d] += 1.0f;
            }
        }
        float norm = 0.0f;
        for (float x : v) norm += x * x;
        norm = std::sqrt(norm);
        for (float& x : v) x /= norm;
        return v;
    }
};

void test_embedding_cache() {
    auto mock = std::make_shared<MockAgentEmbedder>();
    CachedEmbeddingAdapter cache(mock);
    cache.initialize("model");
    auto batch = cache.embed_batch({"lam", "rag", "lam"});
    require(mock->calls == 2 && batch[0] == batch[2], "deduplicate batch");
    for (int i = 0; i < 30; ++i) cache.embed(std::to_string(i));
    require(cache.embed("lam") == batch[0] && mock->calls == 32, "single hits batch cache");
    cache.embed("new");
    cache.embed("rag");
    require(mock->calls == 34, "evict least recently used");
    cache.initialize("next-model");
    cache.embed("lam");
    require(mock->calls == 35, "reset cache on reinitialize");
    IntentBridge bridge;
    auto sig = bridge.analyze("Tolong tulis laporan dalam 3 bab");
    require(sig.spawn_goal && sig.needs_plan && sig.needs_reasoning, "multi-chapter request needs planner");
    auto simple = bridge.analyze("Ringkas paragraf ini.");
    require(!simple.spawn_goal && !simple.needs_reasoning && !simple.suppress_recall && !simple.has_inline_source,
            "transformation without inline material must search memory");
    auto inline_source = bridge.analyze("Ringkas paragraf ini: Air menguap saat dipanaskan.");
    require(inline_source.has_inline_source && inline_source.suppress_recall, "inline transformation source detected");
    auto comparison = bridge.analyze("Bandingkan dua usulan ini dan pilih satu.");
    require(!comparison.spawn_goal && comparison.needs_reasoning, "reason within conversation");
    auto inline_comparison = bridge.analyze("Bandingkan dua usulan: kereta cepat, bus murah.");
    require(inline_comparison.has_inline_source, "comparison options inline detected");
    auto status = bridge.analyze("Sudah sampai mana laporan tadi?");
    require(status.asks_work_status && !status.spawn_goal && !status.needs_reasoning, "fast status lookup");
}

void test_debug_logger_file_and_ring_buffer() {
    TempDir tmp;
    AgentDebugLogger logger;
    DebugLoggerConfig dcfg;
    dcfg.enabled          = true;
    dcfg.log_file         = (tmp.path / "logs" / "trace.log").string();
    dcfg.ring_buffer_size = 3;
    require(logger.configure(dcfg), "configure debug logger");

    logger.log(LogTag::System, "boot ok");
    logger.log(LogTag::UserInput, "turn=1 text=\"halo\"");
    logger.log(LogTag::Context, "pos3=120", "[MEMORI AKTIF]\n- baris 1");
    logger.log(LogTag::LlmChat, "gen=12", "Halo dunia!");

    auto recent = logger.recent_entries(10);
    require(recent.size() == 3, "ring buffer dibatasi 3 entri terbaru");
    require(recent.back().find("[LLM_CHAT") != std::string::npos, "entri terakhir LLM_CHAT");

    std::ifstream f(dcfg.log_file);
    std::string content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    require(content.find("boot ok") != std::string::npos &&
            content.find("[MEMORI AKTIF]") != std::string::npos &&
            content.find("Halo dunia!") != std::string::npos,
            "file log berisi seluruh trace & blok detail");
}

void test_split_log_sqlite_graph_and_cognitive_depth() {
    TempDir tmp;
    AgentDebugLogger logger;
    DebugLoggerConfig dcfg;
    dcfg.enabled          = true;
    dcfg.log_file         = (tmp.path / "logs" / "agent_debug.log").string();
    dcfg.split_long_logs  = true;
    dcfg.artifact_dir     = (tmp.path / "logs" / "artifacts").string();
    dcfg.graph_db         = (tmp.path / "logs" / "trace_graph.sqlite").string();
    dcfg.ring_buffer_size = 50;
    require(logger.configure(dcfg), "configure split sqlite logger");

    // 1. Trace chat
    const std::string t_chat = logger.begin_trace("chat_turn", "s1", CognitiveDepth::Chat, "halo");
    {
        AgentDebugLogger::ScopedTrace sc(&logger, t_chat, "", CognitiveDepth::Chat);
        const std::string u = logger.log_node({LogTag::UserInput, CognitiveDepth::Chat, "user_input", "halo"}, t_chat);
        sc.set_parent(u);
        logger.log(LogTag::Persona, "tone=calm", "{\"exemplar\":\"ex1\"}");
        const std::string p = logger.log_node({
            LogTag::LlmChat, CognitiveDepth::Chat, "llm_prompt", "request_prompt",
            "prompts", "{\"messages\":[{\"role\":\"user\",\"content\":\"halo\"}]}", true,
            {u}, "formatted_as", "fast"
        }, t_chat);
        require(!p.empty(), "prompt node created");
    }
    logger.end_trace(t_chat, "ok", CognitiveDepth::Chat);

    // 2. Trace reasoning/planner + node worker/tool
    const std::string t_plan = logger.begin_trace("chat_turn", "s1", CognitiveDepth::ReasoningPlanner, "rencana");
    {
        AgentDebugLogger::ScopedTrace sc(&logger, t_plan, "", CognitiveDepth::ReasoningPlanner);
        const std::string i = logger.log_node({
            LogTag::Intent, CognitiveDepth::ReasoningPlanner, "intent", "primary=task.plan",
            "selections", "{\"primary\":\"task.plan\"}", true
        }, t_plan);
        const std::string c = logger.log_node({
            LogTag::Context, CognitiveDepth::ReasoningPlanner, "context_assembly", "pos3=200",
            "contexts", "{\"ephemeral_position3\":\"[MEMORI AKTIF]\"}", true,
            {i}, "assembled_into"
        }, t_plan);
        const std::string w = logger.log_node({
            LogTag::System, CognitiveDepth::WorkerTool, "tool_exec", "[TOOL] memory_recall",
            "selections", "{\"tool\":\"memory_recall\"}", true,
            {i}, "executed_tool"
        }, t_plan);
        require(!c.empty() && !w.empty(), "planner & worker nodes created");
    }
    logger.end_trace(t_plan, "ok", CognitiveDepth::ReasoningPlanner);

    // 3. Verifikasi filter by cognitive_depth & waktu
    auto chat_nodes = logger.query_nodes(0, 0, "chat");
    auto plan_nodes = logger.query_nodes(0, 0, "reasoning/planner");
    auto tool_nodes = logger.query_nodes(0, 0, "worker/tool");
    require(chat_nodes.size() == 3, "3 node level chat");
    require(plan_nodes.size() == 2, "2 node level reasoning/planner");
    require(tool_nodes.size() == 1, "1 node level worker/tool");

    require(logger.query_nodes(chat_nodes.front().ts_ms, chat_nodes.back().ts_ms, "chat").size() == 3,
            "filter time range includes endpoints");
    require(logger.query_nodes(tool_nodes.back().ts_ms + 1).empty(), "filter excludes older events");

    // 4. Verifikasi graph edges pada t_plan
    auto edges = logger.query_edges(t_plan);
    require(edges.size() == 2, "2 edge pada t_plan");

    // 5. Verifikasi artifact terpisah bisa dibaca langsung via offset + len
    auto prompt_nodes = logger.query_nodes(0, 0, "chat", "LLM_CHAT");
    require(prompt_nodes.size() == 1 && prompt_nodes[0].artifact_file == "prompts.jsonl",
            "prompt masuk ke prompts.jsonl");
    const std::string raw_art = logger.read_artifact(
        prompt_nodes[0].artifact_file, prompt_nodes[0].artifact_off, prompt_nodes[0].artifact_len);
    require(raw_art.find("\"cognitive_depth\":\"chat\"") != std::string::npos &&
            raw_art.find("\"messages\"") != std::string::npos,
            "read_artifact mengembalikan JSONL lengkap sesuai offset");

    // 6. Verifikasi log utama ringkas & tidak membocorkan payload panjang inline
    std::ifstream mf(dcfg.log_file);
    std::string main_log((std::istreambuf_iterator<char>(mf)), std::istreambuf_iterator<char>());
    require(main_log.find("[depth=chat]") != std::string::npos &&
            main_log.find("[depth=reasoning/planner]") != std::string::npos &&
            main_log.find("[depth=worker/tool]") != std::string::npos &&
            main_log.find("-> ref=prompts#") != std::string::npos &&
            main_log.find("[MEMORI AKTIF]") == std::string::npos,
            "log utama hanya menyimpan ringkasan, depth tag, dan referensi");
}

void test_split_trace_depth_and_offsets() {
    TempDir tmp;
    DebugLoggerConfig cfg;
    cfg.enabled = cfg.split_long_logs = true;
    cfg.graph_db = (tmp.path / "trace.sqlite").string();
    cfg.log_file = (tmp.path / "debug.log").string();
    cfg.artifact_dir = tmp.path.string();
    const std::string payload = "baris satu\nbaris dua — selesai";
    for (const auto depth : {CognitiveDepth::Chat, CognitiveDepth::ReasoningPlanner, CognitiveDepth::WorkerTool}) {
        AgentDebugLogger logger;
        require(logger.configure(cfg), "open or reopen trace graph");
        AgentDebugLogger::ScopedTrace scope(&logger, "test", "session", depth, "test");
        logger.log(LogTag::Context, "context", payload);
        require(logger.recent_entries().back().find(std::string("[depth=") + cognitive_depth_name(depth) + "]")
                    != std::string::npos, "ring depth");
    }

    sqlite3* db = nullptr;
    require(sqlite3_open_v2(cfg.graph_db.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK, "open graph");
    const char* sql = "SELECT n.node_id,n.artifact_file,n.artifact_off,n.artifact_len FROM trace_nodes n "
                      "JOIN traces t USING(trace_id) WHERE n.cognitive_depth=? AND t.cognitive_depth=? "
                      "AND n.ts_ms BETWEEN t.started_ms AND t.ended_ms AND t.status='ok'";
    sqlite3_stmt* stmt = nullptr;
    require(sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == SQLITE_OK, "prepare depth query");
    for (const char* depth : {"chat", "reasoning/planner", "worker/tool"}) {
        sqlite3_bind_text(stmt, 1, depth, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 2, depth, -1, SQLITE_STATIC);
        require(sqlite3_step(stmt) == SQLITE_ROW, "find persisted depth");
        const auto column = [&](int index) {
            return reinterpret_cast<const char*>(sqlite3_column_text(stmt, index));
        };
        std::ifstream file(tmp.path / column(1), std::ios::binary);
        file.seekg(sqlite3_column_int64(stmt, 2));
        std::string line(sqlite3_column_int64(stmt, 3), ' ');
        require(static_cast<bool>(file.read(line.data(), line.size())), "read indexed byte range");
        auto row = nlohmann::json::parse(line);
        require(row.at("node_id") == column(0) && row.at("cognitive_depth") == depth &&
                row.at("payload") == payload, "artifact matches indexed node");
        require(sqlite3_step(stmt) == SQLITE_DONE, "unique row for each depth");
        sqlite3_reset(stmt);
    }
    sqlite3_finalize(stmt);
    sqlite3_close(db);
}

void test_read_path_focus_shift_l1_l2_and_context_assembly() {
    TempDir tmp;
    AgentDebugLogger logger;
    DebugLoggerConfig dcfg;
    dcfg.enabled  = true;
    dcfg.log_file = (tmp.path / "trace.log").string();
    require(logger.configure(dcfg), "logger");

    auto embedder = std::make_shared<MockAgentEmbedder>();
    RecallBundle grounding_probe;
    grounding_probe.shallow_items.push_back({0.705f, {}, ""});
    require(!grounding_probe.has_grounding(0.75f), "weak semantic hit is not sufficient grounding");
    grounding_probe.shallow_items.front().score = 0.842f;
    require(grounding_probe.has_grounding(0.75f), "strong memory hit qualifies as grounding");
    memory::MemoryConfig mcfg;
    mcfg.storage_dir = (tmp.path / "mem").string();

    memory::MemoryStore store;
    require(store.open(mcfg, embedder).ok(), "open MemoryStore");

    // 1. Tambah Episode + Decision + Conflict + Preference Global + Dormant rag-store
    auto ep = store.add("episode", {
        {"metadata", {{"topic_id", "T-LAM"}, {"source_turns", {{"from_turn", 1}, {"to_turn", 10}}}}},
        {"llm_content", {
            {"topic_label", "Proyek/LAM"}, {"time_label", "2026-11-16"},
            {"title", "Redesain LAM v2"}, {"summary", "Pindah ke 1 konteks 8192/4096."},
            {"events", {"Audit v1", "Tetapkan satu konteks"}}
        }}
    }).value;

    auto m_lam = store.add("atomic.decision", {
        {"metadata", {
            {"topic_id", "T-LAM"}, {"domain", "Proyek"},
            {"origin_episode_id", ep.system.memory_id},
            {"entities", {"LAM", "8192"}}
        }},
        {"llm_content", {{"topic_label", "Proyek/LAM"}, {"text", "LAM memakai konteks 8192 dan soft budget 4096."}}}
    }).value;

    auto m_conf = store.add("atomic.state", {
        {"epistemic", "hypothesis"},
        {"metadata", {{"topic_id", "T-LAM"}, {"domain", "Proyek"}}},
        {"llm_content", {{"topic_label", "Proyek/LAM"}, {"text", "Batas optimal giliran kerja mungkin 6 giliran."}}}
    }).value;
    require(store.link(m_lam.system.memory_id, m_conf.system.memory_id, memory::RelationType::Contradicts).ok(),
            "link conflict");

    auto m_rag = store.add("atomic.fact", {
        {"metadata", {{"topic_id", "T-RAG"}, {"domain", "Proyek"}, {"entities", {"rag-store", "mlock"}}}},
        {"llm_content", {{"topic_label", "Proyek/rag-store"}, {"text", "rag-store memakai SQLite dan mlock RAM."}}}
    }).value;
    (void)m_rag;

    RecallConfig rcfg;
    rcfg.warm_topic_threshold     = 0.80f; // hanya keputusan LAM yang sangat relevan yang masuk L1
    rcfg.dormant_wake_threshold   = 0.55f;
    rcfg.dormant_margin_over_warm = 0.10f;
    rcfg.focus_cooldown_sec       = 60;

    FocusManager focus(rcfg, &logger);
    RecallOrchestrator recaller(rcfg, &store, &focus, &logger);
    IntentBridge bridge(nullptr, &logger);

    // A. Basa-basi tetap mencari MemoryStore.
    auto sig_hi = bridge.analyze("halo!");
    require(!sig_hi.suppress_recall, "basa-basi tidak suppress_recall");
    auto b_hi = recaller.recall("halo!", sig_hi, 1000);
    require(!b_hi.suppressed && b_hi.empty(), "recall kosong jika memori sosial belum di-seed");

    // B. Lapisan 1 + Lapisan 2 (episode + conflict) -> tarik m_lam (L1) + ep & m_conf (L2)
    auto sig_lam = bridge.analyze("Apa alasan dan konflik keputusan LAM 8192?");
    sig_lam.expand.episodes  = true;
    sig_lam.expand.conflicts = true;
    auto b_lam = recaller.recall("Apa alasan dan konflik keputusan LAM 8192?", sig_lam, 2000);
    require(!b_lam.shallow_items.empty(), "L1 harus menemukan m_lam");
    require(focus.state().warm_topic_id == "T-LAM", "Topik Hangat terpasang ke T-LAM");
    require(b_lam.expansion_items.size() >= 2, "L2 harus menarik Episode & lawan konflik");

    // C. Focus Shift ke topik dorman T-RAG
    auto sig_rag = bridge.analyze("Jelaskan mlock SQLite pada rag-store");
    auto background = recaller.recall("Jelaskan mlock SQLite pada rag-store", sig_rag, 90000, false);
    require(!background.shallow_items.empty() && !background.cooldown_fired &&
            focus.state().warm_topic_id == "T-LAM" && focus.state().last_active_at_ms == 2000,
            "Recall worker harus mempertahankan fokus dan waktu aktivitas");
    auto b_rag = recaller.recall("Jelaskan mlock SQLite pada rag-store", sig_rag, 3000);
    require(b_rag.focus_shifted && focus.state().warm_topic_id == "T-RAG",
            "Topik dorman T-RAG harus menggeser Topik Hangat");

    // D. Cooldown setelah jeda hening panjang (> 60 detik)
    require(focus.apply_cooldown(100000), "cooldown harus aktif setelah jeda > 60s");
    require(!focus.state().has_warm_topic(), "warm topic kembali netral pasca cooldown");

    // E. ContextAssembler (4 Posisi + Posisi 3 Ephemeral + Block Sliding Window)
    ContextBudgetConfig bcfg;
    bcfg.working_memory_trigger_tokens = 30;
    ContextAssembler assembler(bcfg, "Kamu adalah LAM.", &logger);
    require(assembler.static_system_prompt().find("Fakta User > Observasi > Hipotesis") != std::string::npos,
            "Posisi 1 memuat aturan epistemik");
    require(assembler.static_system_prompt().find("Jangan mengarang fakta spesifik") != std::string::npos &&
            assembler.static_system_prompt().find("pengetahuan dasar") == std::string::npos,
            "system prompt memprioritaskan memori tanpa melarang pengetahuan umum");

    assembler.append_clean_turn({1, "user", "pesan lama satu", 10, false});
    assembler.append_clean_turn({2, "assistant", "jawaban lama satu", 12, false});
    assembler.append_clean_turn({3, "user", "pesan lama dua yang agak panjang sekali", 15, false});
    require(assembler.needs_consolidation_pressure(), "tekanan working memory terdeteksi");

    auto ctx = assembler.assemble("Apa konflik LAM?", b_lam, &store, "Proyek/LAM");
    require(ctx.messages.back().content.find("Pesan pengguna:\nApa konflik LAM?") != std::string::npos,
            "Batas antara catatan latar dan permintaan harus eksplisit");
    require(ctx.messages.size() == 4, "3 working messages + 1 active user msg");
    require(ctx.ephemeral_position3.find("[MEMORI AKTIF]") != std::string::npos &&
            ctx.ephemeral_position3.find("[EKSPANSI ASOSIASI]") != std::string::npos,
            "Posisi 3 memuat blok aktif & ekspansi");
    require(ctx.ephemeral_position3.find("[ACUAN MEMORI]") != std::string::npos,
            "Posisi 3 menyisipkan pengingat ringkas untuk memori aktif");
    require(ctx.ephemeral_position3.find("M-000001") == std::string::npos,
            "ID internal sistem TIDAK boleh bocor ke Posisi 3 LLM!");
    auto deferred = assembler.assemble("pesan lama dua yang agak panjang sekali", b_lam, &store,
                                       "Proyek/LAM", "[STATUS PEKERJAAN]\nselesai", false, true);
    require(deferred.messages.size() == 3 &&
            deferred.messages.back().content.find("pesan lama dua yang agak panjang sekali") != std::string::npos &&
            deferred.messages[1].content != "pesan lama dua yang agak panjang sekali",
            "deferred reply melewatkan user terakhir di working memory agar input tidak terduplikasi");

    auto fast = assembler.assemble("Apa konflik LAM?", b_lam, &store, "Proyek/LAM",
                                   std::string(900, 'x'), true);
    require(fast.messages.size() <= 3 && fast.ephemeral_position3.size() <= 640 &&
            fast.messages.back().content.find("Pesan pengguna:\nApa konflik LAM?") != std::string::npos,
            "fast reply caps history and notes, preserving the active message");

    // Stress a large distractor corpus: unrelated facts may still be returned,
    // but weak semantic matches must not qualify as grounding.
    for (int i = 0; i < 256; ++i) {
        const std::vector<std::string> topics = {
            "LAM memakai konteks 8192 dan soft budget 4096.",
            "rag-store memakai SQLite dan mlock RAM.",
            "Pengguna menyukai kopi hitam tanpa gula.",
            "Batas optimal giliran kerja mungkin enam giliran.",
            "Episode mencatat alasan redesain proyek."
        };
        const auto& text = topics[static_cast<size_t>(i) % topics.size()];
        auto inserted = store.add("atomic.fact", {
            {"metadata", {{"topic_id", "T-STRESS-" + std::to_string(i)}, {"domain", "Teknis"},
                          {"entities", {"fixture-" + std::to_string(i)}}}},
            {"llm_content", {{"topic_label", "Stress fixture"},
                             {"text", text + " Fixture " + std::to_string(i) + "."}}}
        });
        require(inserted.ok(), "insert stress memory " + std::to_string(i));
    }
    memory::MemorySearchQuery stress_query;
    stress_query.top_k = 16;
    stress_query.min_score = 0.0f;
    auto stress_hits = store.search("apa itu internet", stress_query);
    require(stress_hits.ok() && !stress_hits.value.hits.empty(), "large corpus search executes");
    RecallBundle weak_candidates;
    for (const auto& hit : stress_hits.value.hits)
        weak_candidates.shallow_items.push_back({hit.score, hit.record, ""});
    require(!weak_candidates.has_grounding(0.75f),
            "large unrelated corpus does not turn weak internet-query hits into grounding");

    assembler.drop_turns_up_to(2);
    require(assembler.working_turn_count() == 1, "Block Sliding Window menggeser giliran 1..2");
}

void test_persistent_work_reference() {
    TempDir tmp;
    cognitive::CognitiveStore store;
    std::string error;
    auto db = (tmp.path / "cognitive.sqlite").string();
    require(store.open(db, error), "open work store");
    auto create = [&](const std::string& session, const std::string& title, int64_t parent = 0) {
        cognitive::GoalTask goal;
        goal.title = title;
        goal.parent_goal_id = parent;
        const auto id = store.create_goal(goal);
        cognitive::AgendaIntention it;
        it.session_id = session;
        it.kind = cognitive::IntentionKind::AdvanceGoal;
        it.linked_goal_id = id;
        require(id && store.create_intention(it), "create task and agenda");
        return id;
    };
    auto first = create("a", "Susun laporan energi");
    auto second = create("a", "Susun laporan pasar");
    auto child = create("a", "Bab kedua", first);
    auto foreign = create("b", "Laporan privat");
    auto ambiguous = resolve_work_reference(store, "a", "pendekkan bab kedua");
    require(!ambiguous.step && !ambiguous.clarification.empty() && !store.referenced_work("a"),
            "ambiguous revision needs clarification before binding");
    require(store.select_work("a", second), "select report");
    auto named = resolve_work_reference(store, "a", "sudah sampai mana laporan energi?");
    require(named.root_id == first, "explicit name overrides previous report");
    require(!resolve_work_reference(store, "a", "status laporan asing?").step, "unknown name cannot target previous report");
    auto step = resolve_work_reference(store, "a", "#" + std::to_string(child));
    require(step.root_id == first && step.step->goal_id == child, "step and work have distinct identities");
    require(store.select_work("a", child) && !store.select_work("a", foreign), "session isolation");
    require(!resolve_work_reference(store, "a", "#" + std::to_string(foreign)).step, "foreign goal hidden");
    require(store.select_work("b", foreign), "independent reference");
    store.close();
    require(store.open(db, error), "restart work store");
    auto resumed = resolve_work_reference(store, "a", "sudah sampai mana laporan tadi?");
    require(resumed.root_id == first && store.referenced_work("b") == foreign, "references survive restart");
    auto chapter = resolve_work_reference(store, "a", "Pendekkan bab 2");
    require(chapter.root_id == first && chapter.step->goal_id == child, "chapter resolves to its step");
    require(store.get_goal(first)->status == cognitive::GoalStatus::Open, "reading progress leaves work runnable");
    IntentBridge bridge;
    require(!bridge.analyze("Jelaskan apa itu kondensasi").refers_to_work, "ordinary topic uses conversation context");
    require(bridge.analyze("Tunda laporan itu dulu").work_command == cognitive::WorkCommand::Pause, "pause work");
    require(bridge.analyze("Lanjutkan laporan itu").work_command == cognitive::WorkCommand::Resume, "resume work");
    require(bridge.analyze("Pakai contoh embun di bab kedua").work_command == cognitive::WorkCommand::Revise, "revise chapter");
    auto revision = bridge.analyze("Pendekkan bab kedua");
    require(revision.refers_to_work && !revision.spawn_goal, "revision targets existing work");
}

void test_turn_stream_store_persistence() {
    TempDir tmp;
    const std::string db_path = (tmp.path / "turn_stream.sqlite").string();

    {
        TurnStreamStore ts;
        std::string err;
        require(ts.open(db_path, err), "open turn_stream: " + err);

        const int64_t t1 = ts.append_turn("user", "Ingat bahwa saya suka kopi hitam", true, 1000);
        const int64_t t2 = ts.append_turn("assistant", "Baik, saya catat.", false, 1001);
        require(t1 == 1 && t2 == 2, "turn_id monotonik");
        require(ts.unconsolidated_count() == 2, "2 turn belum terkonsolidasi");

        FocusState fs{"T-LAM", "Proyek/LAM", "Proyek", 5000};
        require(ts.save_focus_state(fs), "save focus state");
    }

    // Reopen (simulasi restart pasca crash)
    {
        TurnStreamStore ts;
        std::string err;
        require(ts.open(db_path, err), "reopen turn_stream");
        auto pending = ts.get_unconsolidated_turns(10);
        require(pending.size() == 2 && pending[0].priority_marked,
                "antrean belum terkonsolidasi & tanda [!INGAT] selamat dari restart");
        auto fs = ts.load_focus_state();
        require(fs.warm_topic_id == "T-LAM" && fs.last_active_at_ms == 5000,
                "FocusState pulih setelah restart");

        TurnStreamStore other;
        require(other.open(db_path, err, "other-session"), "open second conversation");
        require(other.get_recent_turns(10).empty() && !other.load_focus_state().has_warm_topic(),
                "other session has separate history and focus");
        require(other.append_turn("user", "other conversation", false, 6000) > 0, "append other turn");
        require(other.mark_consolidated(100) && ts.unconsolidated_count() == 2, "consolidate only own turns");
        require(other.clear_all() && ts.get_recent_turns(10).size() == 2 &&
                ts.load_focus_state().warm_topic_id == "T-LAM", "clearing other session preserves context");
        require(ts.mark_consolidated(2), "mark_consolidated");
        require(ts.unconsolidated_count() == 0, "antrean bersih setelah konsolidasi");
    }
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"Tier1CallStreamFilter & explicit ToolArgResolver", test_tier1_call_stream_filter_and_explicit_resolver},
        {"Three-tier config and ToolArgResolver", test_three_tier_config_and_tool_arg_resolver},
        {"Shared embedding LRU and chapter intent", test_embedding_cache},
        {"SQLite graph queries and artifacts", test_split_log_sqlite_graph_and_cognitive_depth},
        {"Split trace depths and JSONL offsets", test_split_trace_depth_and_offsets},
        {"AgentDebugLogger file auto-flush & ring buffer",      test_debug_logger_file_and_ring_buffer},
        {"Read Path L1/L2, Focus Shift, Cooldown, & Context",   test_read_path_focus_shift_l1_l2_and_context_assembly},
        {"Persistent work and step references", test_persistent_work_reference},
        {"TurnStreamStore crash-safe queue & FocusState",       test_turn_stream_store_persistence},
    };

    int failed = 0;
    std::cout << "=== AGENT-APP STAGE A TESTS ===\n";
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
