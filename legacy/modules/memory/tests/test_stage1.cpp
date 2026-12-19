#include "memory/fingerprint_guard.hpp"
#include "memory/memory_config.hpp"
#include "memory/template_registry.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace simulacrum::memory;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() / ("memory-stage1-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void test_builtin_lam_v2_templates_atomic_and_episode() {
    TemplateRegistry reg;
    require(reg.load_builtin_lam_v2().ok(), "load_builtin_lam_v2 gagal");

    // 1. atomic.preference -> default scope="global", kind_label="Preferensi", epistemic="user_fact"
    {
        auto r = reg.materialize_and_validate("atomic.preference", {
            {"llm_content", {{"text", "User menyukai jawaban singkat dalam bahasa Indonesia."}}}
        });
        require(r.ok(), "materialize atomic.preference gagal: " + r.error_message);
        require(r.value.metadata["scope"] == "global", "override default scope=global");
        require(r.value.metadata["domain"] == "Umum", "warisan default domain=Umum");
        require(r.value.llm_content["kind_label"] == "Preferensi", "override default kind_label");
        require(r.value.resolved_epistemic == EpistemicLevel::UserFact, "default epistemic user_fact");
    }

    // 2. atomic.decision -> wajib topic_id (di-override menjadi required=true oleh child)
    {
        auto bad = reg.materialize_and_validate("atomic.decision", {
            {"llm_content", {{"text", "Pakai H-CSR."}}}
        });
        require(!bad.ok() && bad.status == MemoryStatus::ErrorValidationFailed,
                "atomic.decision tanpa topic_id harus gagal validasi");

        auto ok = reg.materialize_and_validate("atomic.decision", {
            {"metadata",    {{"topic_id", "T-0001"}, {"domain", "Proyek"}}},
            {"llm_content", {{"topic_label", "Proyek/LAM"}, {"text", "Pakai H-CSR."}}}
        });
        require(ok.ok(), "atomic.decision valid gagal: " + ok.error_message);
    }

    // 3. episode -> layer=deep, searchable=false, object source_turns, string_array events
    {
        const auto* ep_tpl = reg.find("episode");
        require(ep_tpl != nullptr && ep_tpl->policy.layer == MemoryLayer::Deep &&
                !ep_tpl->policy.searchable && ep_tpl->policy.id_prefix == "E-",
                "policy episode harus deep + non-searchable + prefix E-");

        auto r = reg.materialize_and_validate("episode", {
            {"metadata", {
                {"topic_id", "T-0001"},
                {"source_turns", {{"from_turn", 10}, {"to_turn", 22}}}
            }},
            {"llm_content", {
                {"topic_label", "Proyek/LAM"},
                {"time_label",  "2026-11-16"},
                {"title",       "Desain Modul Memory"},
                {"summary",     "Menetapkan H-CSR dan template JSON hierarkis."},
                {"events",      {"Pilih H-CSR", "Pisah metadata pencarian"}}
            }}
        });
        require(r.ok(), "materialize episode gagal: " + r.error_message);
        require(r.value.resolved_epistemic == EpistemicLevel::None, "episode non-epistemic");

        // Render opsional untuk episode
        MemoryRecord rec;
        rec.system.memory_id        = "E-000001";
        rec.system.template_id      = "episode";
        rec.system.storage_group    = "episode";
        rec.system.layer            = MemoryLayer::Deep;
        rec.system.lifecycle_status = "active_deep";
        rec.metadata                = r.value.metadata;
        rec.llm_content             = r.value.llm_content;

        const std::string rendered = reg.render_record(rec);
        require(rendered.find("Desain Modul Memory") != std::string::npos, "render judul episode");
        require(rendered.find("  * Pilih H-CSR") != std::string::npos, "render bullet events");
    }
}

void test_custom_hierarchy_and_guards() {
    TemplateRegistry reg;
    require(reg.add_definitions_from_json(TemplateRegistry::builtin_lam_v2_json()).ok(), "add builtin");

    // Tambah template custom child yang mewarisi atomic.decision dan menambah member + search_index_field
    const char* custom_json = R"JSON({
      "version": 1,
      "templates": {
        "atomic.code_decision": {
          "extends": "atomic.decision",
          "memory_system": {
            "search_index_fields": ["+metadata.repo"]
          },
          "fields": {
            "metadata": {
              "domain": { "default": "Teknis" },
              "repo":   { "type": "string", "default": "simulacrum", "required": true }
            }
          }
        }
      }
    })JSON";
    require(reg.add_definitions_from_json(custom_json).ok(), "add custom");
    require(reg.compile().ok(), "compile hierarchy");

    auto mat = reg.materialize_and_validate("atomic.code_decision", {
        {"metadata",    {{"topic_id", "T-0009"}}},
        {"llm_content", {{"text", "Gunakan chunk max 256 edge di H-CSR."}}}
    });
    require(mat.ok(), "materialize custom child gagal: " + mat.error_message);
    require(mat.value.metadata["domain"] == "Teknis", "domain ditimpa child");
    require(mat.value.metadata["repo"] == "simulacrum", "member baru repo terisi default");

    MemoryRecord rec;
    rec.system.memory_id        = "M-000010";
    rec.system.template_id      = "atomic.code_decision";
    rec.system.storage_group    = "decision";
    rec.system.lifecycle_status = "active";
    rec.system.epistemic        = mat.value.resolved_epistemic;
    rec.metadata                = mat.value.metadata;
    rec.llm_content             = mat.value.llm_content;

    auto smeta = reg.extract_search_metadata("atomic.code_decision", rec);
    require(smeta["metadata.repo"] == "simulacrum", "incremental +metadata.repo ikut search metadata");
    require(smeta["metadata.scope"] == "topic", "search metadata warisan tetap ada");
    require(reg.extract_embed_text("atomic.code_decision", rec) ==
            "Gunakan chunk max 256 edge di H-CSR.", "embed text");

    // Tolak injeksi zona 'system'
    auto sys_inj = reg.materialize_and_validate("atomic.code_decision", {
        {"system",      {{"memory_id", "FAKE"}}},
        {"metadata",    {{"topic_id", "T-0009"}}},
        {"llm_content", {{"text", "Halo"}}}
    });
    require(!sys_inj.ok() && sys_inj.status == MemoryStatus::ErrorValidationFailed,
            "injeksi zona system harus ditolak");

    // Tolak instansiasi template abstract
    auto abs_res = reg.materialize_and_validate("atomic", {
        {"llm_content", {{"text", "Tidak boleh"}}}
    });
    require(!abs_res.ok() && abs_res.status == MemoryStatus::ErrorTemplateAbstract,
            "template abstract harus ditolak");

    // Tolak siklus pewarisan
    TemplateRegistry cyc;
    require(cyc.add_definitions_from_json(R"JSON({
      "version": 1,
      "templates": {
        "a": { "extends": "b", "fields": {} },
        "b": { "extends": "a", "fields": {} }
      }
    })JSON").ok(), "add cycle");
    require(!cyc.compile().ok(), "siklus pewarisan harus ditolak saat compile()");

    // Tolak konflik tipe field antara Parent dan Child
    TemplateRegistry bad_type;
    require(bad_type.add_definitions_from_json(R"JSON({
      "version": 1,
      "templates": {
        "p": { "abstract": true, "fields": { "metadata": { "x": { "type": "string" } } } },
        "c": { "extends": "p", "fields": { "metadata": { "x": { "type": "int" } } } }
      }
    })JSON").ok(), "add bad_type");
    require(!bad_type.compile().ok(), "perubahan tipe field di child harus ditolak");
}

void test_fingerprint_guard_security_and_two_phase_rebuild() {
    TempDir tmp;
    FingerprintGuard guard(tmp.path.string());

    MemoryConfig cfg;
    cfg.storage_dir      = tmp.path.string();
    cfg.vector_precision = VectorPrecisionMode::Float16;
    cfg.distance_metric  = DistanceMetricMode::Cosine;

    EmbeddingIdentityInfo id1;
    id1.model_id              = "embeddinggemma-300m";
    id1.model_version         = "v1;size=1000";
    id1.dimension             = 768;
    id1.pooling               = "mean";
    id1.normalize             = true;
    id1.preprocessing_version = "p1";

    const std::vector<std::string> groups = {"decision", "fact", "preference"};
    auto expected1 = FingerprintGuard::build_expected(id1, cfg, groups, 1, "ready");

    // 1. Folder baru -> FreshDirectory
    require(guard.verify(expected1).state == FingerprintCheckState::FreshDirectory, "fresh dir");

    // 2. Tulis manifest atomik -> Matched
    require(guard.write_atomic(expected1).ok(), "write_atomic gagal");
    require(guard.verify(expected1).state == FingerprintCheckState::Matched, "matched");

    // 3. Model / dimensi berubah -> Mismatch
    EmbeddingIdentityInfo id2 = id1;
    id2.dimension = 1024;
    auto expected2 = FingerprintGuard::build_expected(id2, cfg, groups, 1, "ready");
    auto chk_mis = guard.verify(expected2);
    require(chk_mis.state == FingerprintCheckState::Mismatch, "dimensi berubah harus Mismatch");
    require(chk_mis.detail.find("768 != 1024") != std::string::npos, "detail mismatch dimensi");

    // 4. Two-phase rebuild: begin_rebuild -> status InterruptedRebuild bila crash
    require(guard.begin_rebuild(expected2, 2).ok(), "begin_rebuild");
    require(guard.verify(expected2).state == FingerprintCheckState::InterruptedRebuild,
            "status rebuilding harus terdeteksi sebagai InterruptedRebuild");
    require(guard.finish_rebuild(expected2, 2).ok(), "finish_rebuild");
    require(guard.verify(expected2).state == FingerprintCheckState::Matched,
            "setelah finish_rebuild harus Matched");

    // 5. Tampering file -> MissingOrCorrupted (checksum gagal)
    {
        std::ifstream in(guard.manifest_path());
        std::string txt((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto pos = txt.find("1024");
        require(pos != std::string::npos, "cari 1024");
        txt.replace(pos, 4, "2048");
        std::ofstream out(guard.manifest_path(), std::ios::binary | std::ios::trunc);
        out << txt;
    }
    require(guard.verify(expected2).state == FingerprintCheckState::MissingOrCorrupted,
            "modifikasi ilegal pada manifest harus ditolak checksum");

    // 6. Manifest dihapus padahal search_index/ ada isi -> MissingOrCorrupted
    std::filesystem::remove(guard.manifest_path());
    std::filesystem::create_directories(guard.search_index_dir());
    {
        std::ofstream dummy(std::filesystem::path(guard.search_index_dir()) / "fact_search.sqlite");
        dummy << "dummy";
    }
    require(guard.verify(expected2).state == FingerprintCheckState::MissingOrCorrupted,
            "manifest hilang saat search_index/ berisi data harus ditolak");
}

void test_config_and_full_json_outputs() {
    auto cfg = parse_memory_config(R"JSON({
      "memory": {
        "storage_dir": "/tmp/lam-mem",
        "fingerprint_policy": "auto_rebuild",
        "search_index": { "vector_precision": "float16", "distance_metric": "cosine" },
        "graph_csr": { "partition_nodes": 128, "max_chunk_edges": 256, "merge_threshold_edges": 96 },
        "lifecycle": { "supersede_archive_depth": 3 }
      }
    })JSON");
    require(cfg.storage_dir == "/tmp/lam-mem", "storage_dir");
    require(cfg.fingerprint_policy == FingerprintMismatchPolicy::AutoRebuild, "fingerprint_policy");

    MemorySearchResult sres;
    sres.total_scanned        = 5;
    sres.searched_groups      = {"decision"};
    sres.anchor_scope_applied = true;
    sres.anchor_ids           = {"M-000104"};
    SearchHit hit;
    hit.score         = 0.91f;
    hit.storage_group = "decision";
    hit.anchor_trace  = AnchorTrace{"M-000104", 1, RelationType::Contradicts, "M-000104"};
    hit.record.system.memory_id   = "M-000119";
    hit.record.system.template_id = "atomic.state";
    sres.hits.push_back(std::move(hit));

    const Json j = sres.to_json();
    require(j["anchor_scope_applied"] == true, "full json anchor_scope_applied");
    require(j["hits"][0]["anchor_trace"]["via_relation"] == "contradicts", "full json anchor_trace");
    require(j["hits"][0]["record"]["system"]["memory_id"] == "M-000119", "full json record.system");
    require(!can_supersede_epistemic(EpistemicLevel::Hypothesis, EpistemicLevel::UserFact),
            "hypothesis dilarang supersede user_fact");
    require(can_supersede_epistemic(EpistemicLevel::UserFact, EpistemicLevel::Hypothesis),
            "user_fact boleh supersede hypothesis");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"builtin LAM v2 templates (atomic & episode)", test_builtin_lam_v2_templates_atomic_and_episode},
        {"custom hierarchy, guards, cycle & type check", test_custom_hierarchy_and_guards},
        {"fingerprint guard security & 2-phase rebuild", test_fingerprint_guard_security_and_two_phase_rebuild},
        {"memory_config & full JSON output formats",     test_config_and_full_json_outputs},
    };

    int failed = 0;
    std::cout << "=== MEMORY MODULE STAGE 1 TESTS ===\n";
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
