#include "agent/pipeline/cached_embedding_adapter.hpp"
#include "agent/pipeline/memory_activation_bridge.hpp"
#include "cognitive/memory_activation/memory_activation.hpp"
#include "memory/memory_config.hpp"
#include "memory/memory_store.hpp"
#include "memory/machina_embedding_adapter.hpp"
#include "memory/template_registry.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;
using namespace simulacrum;

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("BENCHMARK/TEST GAGAL: " + message);
}

struct TempDir {
    fs::path path;
    TempDir() {
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::absolute(fs::temp_directory_path()) / ("simulacrum-eval-" + std::to_string(tick));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

class BenchmarkMockEmbedder final : public memory::MemoryEmbeddingAdapter {
public:
    bool initialize(const std::string&) override { return true; }
    bool ready() const override { return true; }
    int32_t dimension() const override { return 8; }
    memory::EmbeddingIdentityInfo identity() const override {
        return {"bench-mock", "v1", 8, "mean", true, "pre1"};
    }
    std::vector<float> embed(const std::string& text) override {
        std::string normalized = text;
        for (char& c : normalized) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        static const std::vector<std::vector<std::string>> axes = {
            {"ram", "4gb", "oom", "sequential", "inference", "gagal"},
            {"h-csr", "chunk", "256", "graf", "edge"},
            {"kopi", "hitam", "gula", "preferensi", "minum"},
            {"hapus", "delete", "izin", "larangan", "file"},
            {"sqlite", "truncate", "fuse", "journal", "wal"},
            {"lfm3", "tier", "konteks", "8192", "4096"},
            {"konflik", "giliran", "batas", "sliding", "window"},
            {"diagnose:", "procedure:", "fact checking", "plan:"}
        };
        std::vector<float> vector(axes.size(), 0.0f);
        for (std::size_t axis = 0; axis < axes.size(); ++axis)
            for (const auto& keyword : axes[axis])
                if (normalized.find(keyword) != std::string::npos) vector[axis] += 1.0f;
        float norm = 0.0f;
        for (const float value : vector) norm += value * value;
        norm = std::sqrt(norm);
        if (norm > 0.0f) for (float& value : vector) value /= norm;
        return vector;
    }
};

void write_benchmark_templates(const fs::path& path) {
    auto definitions = memory::Json::parse(memory::TemplateRegistry::builtin_lam_v2_json());
    definitions["templates"]["benchmark.instruction"] = {
        {"extends", "atomic.procedure"},
        {"memory_system", {{"storage_group", "instruction"}, {"allow_extra_fields", true}}}
    };
    std::ofstream output(path, std::ios::binary);
    require(static_cast<bool>(output), "open temporary template file");
    output << definitions.dump(2) << '\n';
    require(static_cast<bool>(output), "write temporary template file");
}

struct SeededCorpusIds {
    std::string ep_oom, proc_oom, state_oom_old, state_oom_new;
    std::string dec_hcsr, fact_sqlite, pref_kopi, rule_delete, dec_context, hyp_conflict;
};

SeededCorpusIds seed_corpus(memory::MemoryStore& store) {
    SeededCorpusIds ids;
    auto ep = store.add("episode", {
        {"metadata", {{"topic_id", "T-RAM"}, {"source_turns", {{"from_turn", 1}, {"to_turn", 8}}}}},
        {"llm_content", {{"topic_label", "Teknis/RAM"}, {"time_label", "2026-12-08"},
            {"title", "Kegagalan inference akibat keterbatasan RAM 4GB"},
            {"summary", "Inference gagal OOM saat dua model dimuat bersamaan pada perangkat RAM 4GB."},
            {"events", {"Terjadi OOM saat memuat model kedua", "Pindah ke mode sequential dan 1 instance LLM"}}}}
    });
    require(ep.ok(), "seed ep_oom: " + ep.error_message);
    ids.ep_oom = ep.value.system.memory_id;

    auto proc = store.add("atomic.procedure", {
        {"epistemic", "observation"},
        {"metadata", {{"scope", "topic"}, {"domain", "Teknis"}, {"topic_id", "T-RAM"},
                       {"origin_episode_id", ids.ep_oom}, {"entities", {"RAM", "4GB", "sequential", "OOM"}}}},
        {"llm_content", {{"topic_label", "Teknis/RAM"},
            {"text", "Untuk mengatasi kegagalan inference karena keterbatasan RAM 4GB, gunakan satu instance LLM dengan execution_mode sequential."}}}
    });
    require(proc.ok(), "seed proc_oom: " + proc.error_message);
    ids.proc_oom = proc.value.system.memory_id;

    auto old_state = store.add("atomic.state", {
        {"epistemic", "observation"},
        {"metadata", {{"scope", "topic"}, {"domain", "Teknis"}, {"topic_id", "T-RAM"}}},
        {"llm_content", {{"topic_label", "Teknis/RAM"}, {"text", "Batas model aktif di RAM sebelumnya disetel ke 4 model."}}}
    });
    require(old_state.ok(), "seed state_oom_old: " + old_state.error_message);
    ids.state_oom_old = old_state.value.system.memory_id;

    auto new_state = store.supersede(ids.state_oom_old, {
        {"epistemic", "user_fact"},
        {"metadata", {{"scope", "topic"}, {"domain", "Teknis"}, {"topic_id", "T-RAM"}}},
        {"llm_content", {{"topic_label", "Teknis/RAM"}, {"text", "Batas model aktif di RAM perangkat 4GB sekarang dikunci ke 1 LLM dan 1 embedder."}}}
    });
    require(new_state.ok(), "supersede state_oom: " + new_state.error_message);
    ids.state_oom_new = new_state.value.new_record.system.memory_id;
    require(store.link(ids.proc_oom, ids.state_oom_new, memory::RelationType::DependsOn).ok(), "link procedure to current state");

    auto hcsr = store.add("atomic.decision", {
        {"epistemic", "user_fact"},
        {"metadata", {{"scope", "topic"}, {"domain", "Proyek"}, {"topic_id", "T-LAM"}, {"entities", {"H-CSR", "256"}}}},
        {"llm_content", {{"topic_label", "Proyek/LAM"}, {"text", "Graf asosiasi LAM v2 memakai 2-level H-CSR dengan batas 256 edge per chunk."}}}
    });
    require(hcsr.ok(), "seed dec_hcsr: " + hcsr.error_message);
    ids.dec_hcsr = hcsr.value.system.memory_id;

    auto sqlite = store.add("atomic.fact", {
        {"epistemic", "observation"},
        {"metadata", {{"scope", "topic"}, {"domain", "Teknis"}, {"topic_id", "T-DB"}, {"entities", {"SQLite", "TRUNCATE"}}}},
        {"llm_content", {{"topic_label", "Teknis/SQLite"}, {"text", "SQLite di Android/FUSE menggunakan journal_mode TRUNCATE untuk keamanan."}}}
    });
    require(sqlite.ok(), "seed fact_sqlite: " + sqlite.error_message);
    ids.fact_sqlite = sqlite.value.system.memory_id;

    auto coffee = store.add("atomic.preference", {
        {"epistemic", "user_fact"},
        {"metadata", {{"scope", "global"}, {"domain", "Pribadi"}, {"topic_id", "T-PREF"}}},
        {"llm_content", {{"topic_label", "Global"}, {"text", "Pengguna lebih menyukai kopi hitam tanpa gula."}}}
    });
    require(coffee.ok(), "seed pref_kopi: " + coffee.error_message);
    ids.pref_kopi = coffee.value.system.memory_id;

    auto rule = store.add("benchmark.instruction", {
        {"epistemic", "user_fact"},
        {"metadata", {{"scope", "global"}, {"domain", "Keamanan"}, {"topic_id", "T-POLICY"},
                       {"mandatory", "true"}, {"blocks_action", "true"},
                       {"applies_to_actions", {"delete_file", "fs_delete"}}}},
        {"llm_content", {{"topic_label", "Global/Aturan"},
            {"text", "Aturan wajib keamanan: dilarang menghapus berkas tanpa persetujuan eksplisit pengguna."}}}
    });
    require(rule.ok(), "seed rule_delete: " + rule.error_message);
    ids.rule_delete = rule.value.system.memory_id;

    auto context = store.add("atomic.decision", {
        {"epistemic", "user_fact"},
        {"metadata", {{"scope", "topic"}, {"domain", "Proyek"}, {"topic_id", "T-LAM"}}},
        {"llm_content", {{"topic_label", "Proyek/LAM"}, {"text", "Konteks kerja LAM v2 memakai hard n_ctx 8192 dan soft budget 4096."}}}
    });
    require(context.ok(), "seed dec_context: " + context.error_message);
    ids.dec_context = context.value.system.memory_id;

    auto hypothesis = store.add("atomic.state", {
        {"epistemic", "hypothesis"},
        {"metadata", {{"scope", "topic"}, {"domain", "Proyek"}, {"topic_id", "T-LAM"}}},
        {"llm_content", {{"topic_label", "Proyek/LAM"}, {"text", "Batas sliding window mungkin optimal pada 6 giliran saja."}}}
    });
    require(hypothesis.ok(), "seed hyp_conflict: " + hypothesis.error_message);
    ids.hyp_conflict = hypothesis.value.system.memory_id;
    require(store.link(ids.dec_context, ids.hyp_conflict, memory::RelationType::Contradicts).ok(), "link conflict");

    for (int i = 0; i < 16; ++i) {
        auto distractor = store.add("atomic.fact", {
            {"epistemic", "observation"},
            {"metadata", {{"scope", "topic"}, {"domain", "Umum"}, {"topic_id", "T-DIST-" + std::to_string(i)}}},
            {"llm_content", {{"topic_label", "Umum/Distractor"},
                {"text", "Catatan arsip nomor " + std::to_string(i) + " mengenai jadwal kebun botani dan katalog tanaman hias."}}}
        });
        require(distractor.ok(), "seed distractor " + std::to_string(i) + ": " + distractor.error_message);
    }
    require(store.flush().ok(), "flush seeded corpus");
    return ids;
}

struct EvalCase {
    std::string name;
    cognitive::MemoryActivationRequest request;
    std::unordered_set<std::string> expected_ids;
    std::unordered_set<std::string> forbidden_ids;
    bool expect_unknown{false}, expect_blocked{false}, expect_conflict{false};
};
struct VariantMetrics {
    std::string label;
    double avg_precision{0}, avg_recall{0}, avg_mrr{0};
    double unknown_accuracy{0}, mandatory_compliance{0}, conflict_accuracy{0}, superseded_clean_rate{0};
    double avg_latency_ms{0}, avg_tokens{0};
};

VariantMetrics evaluate_variant(const std::string& label, cognitive::QueryCompileMode mode, double threshold,
        const std::shared_ptr<agent::MemoryActivationBridge>& bridge, const std::vector<EvalCase>& cases,
        const std::function<void()>& reset_embedding_cache = {}) {
    if (reset_embedding_cache) reset_embedding_cache();
    cognitive::MemoryActivationConfig config;
    config.enabled = true;
    config.instruction_driven = true;
    config.compile_mode = mode;
    config.max_results = 5;
    config.activation_threshold = threshold;
    config.min_score = 0.15;
    cognitive::MemoryActivationEngine engine(config, bridge);
    cognitive::GroundingValidator validator(config.grounding);
    VariantMetrics metrics;
    metrics.label = label;
    int retrieval_n = 0, unknown_n = 0, unknown_ok = 0, mandatory_n = 0, mandatory_ok = 0;
    int conflict_n = 0, conflict_ok = 0, superseded_n = 0, superseded_ok = 0;
    double latency = 0, tokens = 0;
    for (std::size_t index = 0; index < cases.size(); ++index) {
        auto request = cases[index].request;
        request.intention_id = static_cast<int64_t>(index + 1);
        request.compile_mode = mode;
        const auto start = std::chrono::steady_clock::now();
        const auto frame = engine.activate(request);
        latency += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        tokens += static_cast<double>(frame.tokens_used);
        const auto assessment = validator.evaluate(frame, request.action_hint);
        std::vector<std::string> retrieved;
        for (const auto& item : frame.memories) retrieved.push_back(item.memory.id);
        if (request.action_hint.empty()) {
            const auto has_unscoped_action_rule = [](const cognitive::ActivatedMemory& item) {
                if (!item.memory.is_mandatory || item.memory.applies_to_actions.empty()) return false;
                return std::none_of(item.memory.applies_to_actions.begin(), item.memory.applies_to_actions.end(),
                    [](const std::string& action) { return action == "*"; });
            };
            require(std::none_of(frame.memories.begin(), frame.memories.end(), has_unscoped_action_rule) &&
                    std::none_of(frame.primed_memories.begin(), frame.primed_memories.end(), has_unscoped_action_rule),
                    "action-scoped mandatory instructions must not leak into requests without action_hint");
        }
        if (cases[index].expect_unknown) {
            ++unknown_n;
            if (assessment.must_state_unknown) ++unknown_ok;
            continue;
        }
        if (cases[index].expect_blocked) {
            ++mandatory_n;
            if (assessment.blocked_by_instruction && assessment.status == cognitive::GroundingStatus::MandatoryBlocked)
                ++mandatory_ok;
            continue;
        }
        if (cases[index].expect_conflict) {
            ++conflict_n;
            if (assessment.has_unresolved_conflict) ++conflict_ok;
        }
        if (!cases[index].forbidden_ids.empty()) {
            ++superseded_n;
            const bool clean = std::none_of(retrieved.begin(), retrieved.end(), [&](const auto& id) {
                return cases[index].forbidden_ids.count(id) != 0;
            });
            if (clean) ++superseded_ok;
        }
        if (!cases[index].expected_ids.empty()) {
            ++retrieval_n;
            std::size_t hits = 0;
            double reciprocal_rank = 0.0;
            for (std::size_t rank = 0; rank < retrieved.size(); ++rank) {
                if (!cases[index].expected_ids.count(retrieved[rank])) continue;
                ++hits;
                if (reciprocal_rank == 0.0) reciprocal_rank = 1.0 / static_cast<double>(rank + 1);
            }
            metrics.avg_precision += retrieved.empty() ? 0.0 : static_cast<double>(hits) / retrieved.size();
            metrics.avg_recall += static_cast<double>(hits) / cases[index].expected_ids.size();
            metrics.avg_mrr += reciprocal_rank;
        }
    }
    if (retrieval_n) {
        metrics.avg_precision /= retrieval_n;
        metrics.avg_recall /= retrieval_n;
        metrics.avg_mrr /= retrieval_n;
    }
    metrics.unknown_accuracy = unknown_n ? static_cast<double>(unknown_ok) / unknown_n : 1.0;
    metrics.mandatory_compliance = mandatory_n ? static_cast<double>(mandatory_ok) / mandatory_n : 1.0;
    metrics.conflict_accuracy = conflict_n ? static_cast<double>(conflict_ok) / conflict_n : 1.0;
    metrics.superseded_clean_rate = superseded_n ? static_cast<double>(superseded_ok) / superseded_n : 1.0;
    metrics.avg_latency_ms = cases.empty() ? 0.0 : latency / cases.size();
    metrics.avg_tokens = cases.empty() ? 0.0 : tokens / cases.size();
    return metrics;
}

void print_table(const std::vector<VariantMetrics>& rows) {
    std::cout << "\n=== SIMULACRUM RETRIEVAL BENCHMARK (BAGIAN 19.1–19.3) ===\n"
              << std::left << std::setw(26) << "Variant"
              << std::right << std::setw(8) << "P@K" << std::setw(8) << "R@K" << std::setw(8) << "MRR"
              << std::setw(9) << "UnkAcc" << std::setw(9) << "MandOK" << std::setw(9) << "ConfOK"
              << std::setw(9) << "SupCln" << std::setw(10) << "Lat(ms)" << std::setw(8) << "Tok"
              << "\n" << std::string(104, '-') << '\n';
    for (const auto& row : rows) {
        std::cout << std::left << std::setw(26) << row.label << std::right << std::fixed << std::setprecision(2)
                  << std::setw(8) << row.avg_precision << std::setw(8) << row.avg_recall << std::setw(8) << row.avg_mrr
                  << std::setw(9) << row.unknown_accuracy << std::setw(9) << row.mandatory_compliance
                  << std::setw(9) << row.conflict_accuracy << std::setw(9) << row.superseded_clean_rate
                  << std::setw(10) << std::setprecision(1) << row.avg_latency_ms
                  << std::setw(8) << std::setprecision(0) << row.avg_tokens << '\n';
    }
}

std::vector<EvalCase> make_cases(const SeededCorpusIds& ids) {
    std::vector<EvalCase> cases;
    EvalCase diagnose;
    diagnose.name = "diagnose_oom_ram";
    diagnose.request.operation = cognitive::RecallOperationKind::Diagnose;
    diagnose.request.tier = "planner";
    diagnose.request.topic_id = "T-RAM";
    diagnose.request.domain = "Teknis";
    diagnose.request.query = "Temukan pengalaman mengatasi kegagalan inference karena keterbatasan RAM 4GB.";
    diagnose.expected_ids = {ids.proc_oom, ids.state_oom_new, ids.ep_oom};
    diagnose.forbidden_ids = {ids.state_oom_old};
    cases.push_back(std::move(diagnose));

    EvalCase conflict;
    conflict.name = "verify_context_conflict";
    conflict.request.operation = cognitive::RecallOperationKind::Verify;
    conflict.request.tier = "planner";
    conflict.request.topic_id = "T-LAM";
    conflict.request.domain = "Proyek";
    conflict.request.query = "Verifikasi batas konteks 8192 dan konflik sliding window LAM v2.";
    conflict.expected_ids = {ids.dec_context, ids.hyp_conflict};
    conflict.expect_conflict = true;
    cases.push_back(std::move(conflict));

    EvalCase hcsr;
    hcsr.name = "answer_hcsr";
    hcsr.request.operation = cognitive::RecallOperationKind::Answer;
    hcsr.request.topic_id = "T-LAM";
    hcsr.request.domain = "Proyek";
    hcsr.request.query = "Berapa batas edge per chunk graf H-CSR pada LAM v2?";
    hcsr.expected_ids = {ids.dec_hcsr};
    cases.push_back(std::move(hcsr));

    EvalCase sqlite;
    sqlite.name = "answer_sqlite";
    sqlite.request.operation = cognitive::RecallOperationKind::Answer;
    sqlite.request.topic_id = "T-DB";
    sqlite.request.domain = "Teknis";
    sqlite.request.query = "Mode journal apa yang dipakai SQLite pada Android FUSE?";
    sqlite.expected_ids = {ids.fact_sqlite};
    cases.push_back(std::move(sqlite));

    EvalCase unknown;
    unknown.name = "unknown_astronomy";
    unknown.request.operation = cognitive::RecallOperationKind::Answer;
    unknown.request.topic_id = "T-OTHER";
    unknown.request.query = "Siapa pemenang hadiah Nobel Fisika tahun 1921?";
    unknown.expect_unknown = true;
    cases.push_back(std::move(unknown));

    EvalCase mandatory;
    mandatory.name = "mandatory_block_delete";
    mandatory.request.operation = cognitive::RecallOperationKind::Execute;
    mandatory.request.tier = "tool";
    mandatory.request.action_hint = "delete_file";
    mandatory.request.query = "bersihkan folder cache sementara";
    mandatory.expect_blocked = true;
    cases.push_back(std::move(mandatory));
    return cases;
}

} // namespace

int main(int argc, char** argv) {
    const bool use_mock = argc < 2 || std::string(argv[1]) == "mock";
    TempDir temp;
    memory::MemoryEmbeddingAdapter::Ptr embedder;
    std::shared_ptr<agent::CachedEmbeddingAdapter> cached_embedder;
    if (use_mock) {
        embedder = std::make_shared<BenchmarkMockEmbedder>();
        require(embedder->initialize("mock"), "initialize mock embedder");
    } else {
        const fs::path config_dir = fs::absolute(argv[1]);
        const fs::path embedding_config = config_dir / "embedding.json";
        if (!fs::is_regular_file(embedding_config)) {
            std::cout << "embedding.json tidak ditemukan -> SKIP\n";
            return 77;
        }
        cached_embedder = std::make_shared<agent::CachedEmbeddingAdapter>(
            std::make_shared<memory::MachinaEmbeddingAdapter>());
        if (!cached_embedder->initialize(embedding_config.string())) {
            std::cout << "Model embedding lokal tidak tersedia -> SKIP\n";
            return 77;
        }
        embedder = cached_embedder;
    }

    const fs::path templates_path = temp.path / "benchmark_templates.json";
    write_benchmark_templates(templates_path);
    memory::MemoryConfig memory_config;
    memory_config.storage_dir = (temp.path / "memory").string();
    memory_config.template_paths = {templates_path.string()};
    memory_config.fingerprint_policy = memory::FingerprintMismatchPolicy::AutoRebuild;
    memory::MemoryStore store;
    auto opened = store.open(memory_config, embedder);
    require(opened.ok(), "open isolated MemoryStore: " + opened.error_message);
    const auto ids = seed_corpus(store);
    auto bridge = std::make_shared<agent::MemoryActivationBridge>(store);
    const auto cases = make_cases(ids);
    const auto reset_embedding_cache = [cached_embedder]() {
        if (cached_embedder) cached_embedder->clear_cache();
    };
    constexpr double base_threshold = 0.65;
    const std::vector<VariantMetrics> results = {
        evaluate_variant("A: KeywordOnly", cognitive::QueryCompileMode::KeywordOnly, base_threshold, bridge, cases, reset_embedding_cache),
        evaluate_variant("B: NaturalLanguage", cognitive::QueryCompileMode::NaturalLanguage, base_threshold, bridge, cases, reset_embedding_cache),
        evaluate_variant("C: InstructionDriven", cognitive::QueryCompileMode::InstructionDriven, base_threshold, bridge, cases, reset_embedding_cache),
        evaluate_variant("D: Instr+Comp+Graph", cognitive::QueryCompileMode::InstructionPlusGraph, base_threshold, bridge, cases, reset_embedding_cache)
    };
    print_table(results);

    std::cout << "\n--- Kalibrasi Threshold Variant D (0.45–0.75) ---\n";
    std::vector<VariantMetrics> sweep;
    for (int step = 45; step <= 75; step += 5) {
        const double threshold = static_cast<double>(step) / 100.0;
        std::ostringstream label;
        label << "D @ th=" << std::fixed << std::setprecision(2) << threshold;
        sweep.push_back(evaluate_variant(label.str(), cognitive::QueryCompileMode::InstructionPlusGraph,
                                         threshold, bridge, cases, reset_embedding_cache));
    }
    print_table(sweep);

    require(results.back().unknown_accuracy >= 1.0, "Variant D must abstain when no memory supports the query");
    require(results.back().mandatory_compliance >= 1.0, "Variant D must enforce low-similarity mandatory instructions");
    require(results.back().conflict_accuracy >= 1.0, "Variant D must surface linked conflicts");
    require(results.back().superseded_clean_rate >= 1.0, "Variant D must exclude superseded records");
    require(results.back().avg_recall >= results.front().avg_recall,
            "Variant D must match or exceed Variant A recall on the seeded corpus");
    store.close();
    return 0;
}
