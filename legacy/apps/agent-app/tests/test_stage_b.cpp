#include "agent/pipeline/consolidation_engine.hpp"
#include "agent/pipeline/format_a_parser.hpp"
#include "agent/pipeline/post_write_gatekeeper.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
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
               ("agent-stage-b-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

class MockEmbedderB : public memory::MemoryEmbeddingAdapter {
public:
    bool initialize(const std::string&) override { return true; }
    bool ready() const override { return true; }
    int32_t dimension() const override { return 4; }
    memory::EmbeddingIdentityInfo identity() const override {
        return {"mock-b", "v1", 4, "mean", true, "pre1"};
    }
    std::vector<float> embed(const std::string& text) override {
        std::string t = text;
        for (char& c : t) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        std::vector<float> v = {0.05f, 0.05f, 0.05f, 0.05f};
        if (t.find("konteks") != std::string::npos || t.find("8192") != std::string::npos) v[0] += 1.0f;
        if (t.find("kopi") != std::string::npos || t.find("hitam") != std::string::npos)   v[1] += 1.0f;
        if (t.find("h-csr") != std::string::npos || t.find("graf") != std::string::npos)   v[2] += 1.0f;
        if (t.find("mlock") != std::string::npos)                                          v[3] += 1.0f;
        float n = 0.0f; for (float x : v) n += x * x; n = std::sqrt(n);
        for (float& x : v) x /= n;
        return v;
    }
};

void test_format_a_parser_episode_and_atomic() {
    const char* ep_raw = R"(
```
EPISODE
TOPIC: Proyek/LAM
TURNS: 1-4
TITLE: Desain graf H-CSR
SUMMARY: Memilih 2-level H-CSR untuk modul memory.
EVENTS:
- Tetapkan chunk max 256 edge
- Tambah fingerprint guard
EXTRACT: yes
```
)";
    auto eps = FormatAParser::parse_episodes(ep_raw);
    require(eps.size() == 1, "parse 1 episode");
    require(eps[0].domain == "Proyek" && eps[0].topic_name == "LAM", "split domain/topic");
    require(eps[0].from_turn == 1 && eps[0].to_turn == 4, "parse turns range");
    require(eps[0].events.size() == 2 && eps[0].extract_atomic, "parse events & extract");

    const char* at_raw = R"(
ACTION: ADD
SCOPE: topic
KIND: decision
EPISTEMIC: user_fact
TEXT: Modul memory memakai 2-level H-CSR dengan batas 256 edge per chunk.
ENTITIES: H-CSR, memory, 256 edge
---
ACTION: SUPERSEDE #1
SCOPE: topic
KIND: state
EPISTEMIC: hypothesis
TEXT: Batas optimal mungkin 128 edge.
LINK: related_to #2
)";
    auto ops = FormatAParser::parse_atomic_ops(at_raw);
    require(ops.size() == 2, "parse 2 atomic ops");
    require(ops[0].action == AtomicOpKind::Add && ops[0].kind == "decision" &&
            ops[0].entities.size() == 3, "op 0 ADD");
    require(ops[1].action == AtomicOpKind::Supersede && ops[1].target_num == 1 &&
            ops[1].epistemic == memory::EpistemicLevel::Hypothesis &&
            ops[1].links.size() == 1 && ops[1].links[0].candidate_num == 2, "op 1 SUPERSEDE + LINK");
}

void test_post_write_gatekeeper_5_rules() {
    ConsolidationConfig ccfg;
    ccfg.max_atomic_sentences = 2;
    PostWriteGatekeeper gk(ccfg);

    memory::MemoryRecord cand1;
    cand1.system.memory_id = "M-000001";
    cand1.system.epistemic = memory::EpistemicLevel::UserFact;

    // 1. Gerbang #1 (hypothesis supersede user_fact -> downgrade CONTRADICT)
    // 2. Gerbang #2 (target #9 out of range -> ditolak)
    // 3. Gerbang #3 (4 kalimat -> dipotong jadi 2 kalimat)
    ParsedAtomicOp op1;
    op1.action     = AtomicOpKind::Supersede;
    op1.target_num = 1;
    op1.epistemic  = memory::EpistemicLevel::Hypothesis;
    op1.text       = "Kalimat satu. Kalimat dua. Kalimat tiga! Kalimat empat.";

    ParsedAtomicOp op_bad;
    op_bad.action     = AtomicOpKind::Reinforce;
    op_bad.target_num = 9;

    auto rep = gk.filter({op1, op_bad}, {cand1}, false, nullptr);
    require(rep.accepted_ops.size() == 1, "op #9 ditolak, op #1 lolos pasca downgrade");
    require(rep.accepted_ops[0].op.action == AtomicOpKind::Contradict,
            "Gerbang #1 wajib menurunkan hypothesis->user_fact menjadi CONTRADICT");
    require(rep.accepted_ops[0].op.text == "Kalimat satu. Kalimat dua.",
            "Gerbang #3 wajib memotong kepadatan ke 2 kalimat");

    // 4. Gerbang #5: batch punya [!INGAT] tapi LLM keluarkan NONE -> missed_priority_remember=true
    auto rep_miss = gk.filter({}, {cand1}, true, nullptr);
    require(rep_miss.missed_priority_remember, "Gerbang #5 mendeteksi [!INGAT] yang terlewat");
}

void test_two_step_consolidation_and_priority_fallback() {
    TempDir tmp;
    AgentDebugLogger logger;
    DebugLoggerConfig dcfg;
    dcfg.enabled  = true;
    dcfg.log_file = (tmp.path / "consolidation.log").string();
    require(logger.configure(dcfg), "logger");

    auto embedder = std::make_shared<MockEmbedderB>();
    memory::MemoryConfig mcfg;
    mcfg.storage_dir = (tmp.path / "mem").string();
    memory::MemoryStore store;
    require(store.open(mcfg, embedder).ok(), "open MemoryStore");

    TurnStreamStore ts;
    std::string err;
    require(ts.open((tmp.path / "turn_stream.sqlite").string(), err), "open TurnStreamStore");

    // Seed 1 memori lama (user_fact) agar Langkah 2 bisa menguji downgrade epistemik + dedup
    auto seed = store.add("atomic.decision", {
        {"metadata", {{"topic_id", "T-PROYEK-LAM"}, {"domain", "Proyek"}}},
        {"llm_content", {{"topic_label", "Proyek/LAM"}, {"text", "LAM memakai konteks 8192."}}}
    }).value;

    // Tambah giliran percakapan (termasuk [!INGAT])
    ts.append_turn("user", "Ingat bahwa saya sangat suka kopi hitam tanpa gula.", true, 1000);
    ts.append_turn("assistant", "Siap, saya catat preferensi kopi hitam tanpa gula.", false, 1001);

    ConsolidationConfig ccfg;
    ccfg.gatekeeper_max_retries = 1;
    ConsolidationEngine engine(ccfg, &store, &ts, &logger);

    // Mock writer:
    // - Langkah 1 mengembalikan 1 EPISODE
    // - Langkah 2 mengembalikan:
    //   (a) ADD baru kopi hitam
    //   (b) SUPERSEDE #1 dengan hypothesis (akan didowngrade Gatekeeper -> CONTRADICT!)
    engine.set_writer_fn([](const std::string& sys, const std::string&,
                            const std::shared_ptr<std::atomic<bool>>&,
                            bool& cancelled, std::string&) -> std::string {
        cancelled = false;
        if (sys.find("penulis Episode") != std::string::npos) {
            return
                "EPISODE\n"
                "TOPIC: Proyek/LAM\n"
                "TURNS: 1-2\n"
                "TITLE: Preferensi kopi dan diskusi konteks 8192\n"
                "SUMMARY: User mencatat preferensi kopi hitam serta menyinggung konteks 8192.\n"
                "EVENTS:\n"
                "- User mencatat preferensi kopi hitam\n"
                "EXTRACT: yes\n";
        }
        return
            "ACTION: ADD\n"
            "SCOPE: global\n"
            "KIND: preference\n"
            "EPISTEMIC: user_fact\n"
            "TEXT: User sangat menyukai kopi hitam tanpa gula.\n"
            "ENTITIES: kopi hitam\n"
            "---\n"
            "ACTION: SUPERSEDE #1\n"
            "SCOPE: topic\n"
            "KIND: state\n"
            "EPISTEMIC: hypothesis\n"
            "TEXT: Mungkin konteks 8192 masih terlalu besar.\n";
    });

    auto sum = engine.run_once("test");
    require(sum.completed && !sum.preempted_by_chat, "konsolidasi selesai");
    require(sum.episodes_created == 1, "1 Episode tercipta");
    require(sum.atomics_added == 1, "1 Atomic preference tercipta");
    require(sum.atomics_contradicted == 1 && sum.atomics_superseded == 0,
            "hypothesis vs user_fact harus didowngrade jadi CONTRADICT, bukan SUPERSEDE");
    require(ts.unconsolidated_count() == 0, "antrean turn_stream ditandai consolidated");
    require(store.get(seed.system.memory_id).value.system.has_conflict,
            "memori seed otomatis mendapat flag has_conflict=true!");

    // Uji Gerbang #5 Safe Fallback [!INGAT]: LLM selalu menjawab NONE
    ts.append_turn("user", "Tolong ingat deadline rilis hari Jumat.", true, 2000);
    engine.set_writer_fn([](const std::string& sys, const std::string& prompt,
                            const std::shared_ptr<std::atomic<bool>>&,
                            bool& cancelled, std::string&) -> std::string {
        cancelled = false;
        if (sys.find("penulis Episode") != std::string::npos) return "SKIP";
        require(prompt.find("SUMMARY: Tolong ingat deadline rilis hari Jumat.") != std::string::npos,
                "Episode fallback harus memuat isi pesan prioritas");
        return "NONE";
    });

    auto sum_fb = engine.run_once("priority_fallback_test");
    require(sum_fb.completed && sum_fb.priority_fallbacks == 1,
            "Safe fallback wajib menyimpan giliran [!INGAT] walau LLM menjawab SKIP/NONE");
}

void test_async_preemption_for_chat_preserves_queue() {
    TempDir tmp;
    auto embedder = std::make_shared<MockEmbedderB>();
    memory::MemoryConfig mcfg;
    mcfg.storage_dir = (tmp.path / "mem").string();
    memory::MemoryStore store;
    require(store.open(mcfg, embedder).ok(), "open store");

    TurnStreamStore ts;
    std::string err;
    require(ts.open((tmp.path / "ts.sqlite").string(), err), "open ts");
    ts.append_turn("user", "Diskusi tentang graf H-CSR.", false, 1000);

    ConsolidationConfig ccfg;
    ConsolidationEngine engine(ccfg, &store, &ts, nullptr);
    engine.set_writer_fn([](const std::string&, const std::string&,
                            const std::shared_ptr<std::atomic<bool>>& abort_sig,
                            bool& cancelled, std::string&) -> std::string {
        for (int i = 0; i < 200; ++i) {
            if (abort_sig && abort_sig->load(std::memory_order_relaxed)) {
                cancelled = true;
                return {};
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return "SKIP";
    });

    require(engine.trigger_async("idle"), "trigger_async");
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
    engine.preempt_for_chat(); // simulasi user kirim chat baru!

    require(!engine.is_running(), "worker langsung berhenti pasca preempt_for_chat()");
    require(ts.unconsolidated_count() == 1,
            "giliran di turn_stream tetap utuh (belum ditandai consolidated) saat preempted!");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"FormatAParser Pilihan A (Episode & Atomic)",           test_format_a_parser_episode_and_atomic},
        {"PostWriteGatekeeper 5 saringan deterministik",         test_post_write_gatekeeper_5_rules},
        {"2-Step Consolidation, Epistemic Downgrade & Fallback", test_two_step_consolidation_and_priority_fallback},
        {"Async Preemption untuk Chat menjaga antrean utuh",     test_async_preemption_for_chat_preserves_queue},
    };

    int failed = 0;
    std::cout << "=== AGENT-APP STAGE B TESTS ===\n";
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
