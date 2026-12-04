#include "agent/pipeline/work_reference.hpp"
#include "agent/pipeline/cached_embedding_adapter.hpp"
#include "agent/app/agent_config.hpp"
#include "agent/pipeline/context_assembler.hpp"
#include "agent/app/debug_logger.hpp"
#include "agent/pipeline/focus_manager.hpp"
#include "agent/pipeline/intent_bridge.hpp"
#include "agent/pipeline/recall_orchestrator.hpp"
#include "agent/pipeline/turn_stream_store.hpp"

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
    require(!simple.spawn_goal && !simple.needs_reasoning && simple.suppress_recall, "fast transformation");
    auto comparison = bridge.analyze("Bandingkan dua usulan ini dan pilih satu.");
    require(!comparison.spawn_goal && comparison.needs_reasoning, "reason within conversation");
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

void test_read_path_focus_shift_l1_l2_and_context_assembly() {
    TempDir tmp;
    AgentDebugLogger logger;
    DebugLoggerConfig dcfg;
    dcfg.enabled  = true;
    dcfg.log_file = (tmp.path / "trace.log").string();
    require(logger.configure(dcfg), "logger");

    auto embedder = std::make_shared<MockAgentEmbedder>();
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

    // A. Basa-basi -> suppressed!
    auto sig_hi = bridge.analyze("halo!");
    require(sig_hi.suppress_recall, "basa-basi harus suppress_recall");
    auto b_hi = recaller.recall("halo!", sig_hi, 1000);
    require(b_hi.suppressed && b_hi.empty(), "recall kosong saat suppressed");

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
    require(ctx.ephemeral_position3.find("M-000001") == std::string::npos,
            "ID internal sistem TIDAK boleh bocor ke Posisi 3 LLM!");

    auto fast = assembler.assemble("Apa konflik LAM?", b_lam, &store, "Proyek/LAM",
                                   std::string(900, 'x'), true);
    require(fast.messages.size() <= 3 && fast.ephemeral_position3.size() <= 640 &&
            fast.messages.back().content.find("Pesan pengguna:\nApa konflik LAM?") != std::string::npos,
            "fast reply caps history and notes, preserving the active message");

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
        {"Shared embedding LRU and chapter intent", test_embedding_cache},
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
