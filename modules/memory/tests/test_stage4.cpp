#include "memory/memory_store.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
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
        path = std::filesystem::absolute(std::filesystem::temp_directory_path()) /
               ("memory-stage4-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

// MockEmbedder deterministik 6 dimensi untuk menguji seluruh alur MemoryStore tanpa GGUF
class MockMemoryEmbedder : public MemoryEmbeddingAdapter {
public:
    std::string model_id = "mock-embed-v1";
    int32_t     dim      = 6;

    bool initialize(const std::string&) override { ready_ = true; return true; }
    bool ready() const override { return ready_; }
    int32_t dimension() const override { return dim; }

    EmbeddingIdentityInfo identity() const override {
        EmbeddingIdentityInfo info;
        info.model_id              = model_id;
        info.model_version         = "v1";
        info.dimension             = dim;
        info.pooling               = "mean";
        info.normalize             = true;
        info.preprocessing_version = "mock-pre-v1";
        return info;
    }

    std::vector<float> embed(const std::string& text) override {
        if (!ready_) return {};
        std::string t = text;
        for (char& c : t) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        }
        static const std::vector<std::vector<std::string>> kw = {
            {"konteks", "8192", "4096", "jendela"},       // dim 0: LAM context
            {"h-csr", "graf", "chunk", "asosiasi"},       // dim 1: graph H-CSR
            {"rag", "sqlite", "mlock", "ram"},            // dim 2: rag-store
            {"bahasa", "indonesia", "ringkas", "suka"},   // dim 3: preference
            {"konflik", "batas", "optimal", "giliran"},   // dim 4: conflict / state
            {"dokumen", "sumber", "lazy"}                 // dim 5: doc_anchor
        };
        std::vector<float> v(static_cast<size_t>(dim), 0.05f);
        for (size_t d = 0; d < std::min<size_t>(kw.size(), v.size()); ++d) {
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

private:
    bool ready_ = true;
};

void test_full_crud_overwrite_supersede_epistemic_and_episode_retention() {
    TempDir tmp;
    auto embedder = std::make_shared<MockMemoryEmbedder>();

    MemoryConfig cfg;
    cfg.storage_dir               = tmp.path.string();
    cfg.supersede_archive_depth   = 2; // depth > 2 otomatis jadi archived
    cfg.enforce_epistemic_guard   = true;
    cfg.auto_archive_orphan_episodes = true;

    MemoryStore store;
    require(store.open(cfg, embedder).ok(), "open MemoryStore");

    // 1. Tambah Episode (Lapisan Dalam, non-searchable, prefix E-)
    auto ep_res = store.add("episode", {
        {"metadata", {
            {"topic_id", "T-0001"},
            {"source_turns", {{"from_turn", 1}, {"to_turn", 12}}}
        }},
        {"llm_content", {
            {"topic_label", "Proyek/LAM"},
            {"time_label",  "2026-11-16"},
            {"title",       "Penetapan Desain LAM v2"},
            {"summary",     "Pindah ke satu konteks dan graf H-CSR."},
            {"events",      {"Tetapkan satu konteks", "Tetapkan H-CSR"}}
        }}
    });
    require(ep_res.ok() && ep_res.value.system.memory_id == "E-000001", "add episode");
    require(ep_res.value.system.layer == MemoryLayer::Deep, "episode layer deep");

    // 2. Tambah Atomic Decision yang merujuk Episode asal (auto-link OriginEpisode ke H-CSR!)
    auto d1_res = store.add("atomic.decision", {
        {"metadata", {
            {"topic_id", "T-0001"},
            {"domain", "Proyek"},
            {"origin_episode_id", "E-000001"}
        }},
        {"llm_content", {
            {"topic_label", "Proyek/LAM"},
            {"text", "LAM v2 memakai konteks 8192 dengan soft budget 4096."}
        }}
    });
    require(d1_res.ok() && d1_res.value.system.memory_id == "M-000001", "add atomic.decision");
    require(d1_res.value.system.epistemic == EpistemicLevel::UserFact, "default user_fact");

    // 3. Proteksi Epistemik: hypothesis dilarang meng-supersede user_fact!
    auto bad_sup = store.supersede("M-000001", {
        {"epistemic", "hypothesis"},
        {"metadata", {{"topic_id", "T-0001"}, {"domain", "Proyek"}}},
        {"llm_content", {{"topic_label", "Proyek/LAM"}, {"text", "Mungkin konteks cukup 2048."}}}
    });
    require(!bad_sup.ok() && bad_sup.status == MemoryStatus::ErrorEpistemicViolation,
            "hypothesis tidak boleh supersede user_fact");

    // 4. Supersede sah (user_fact -> user_fact) sebanyak 3 generasi -> generasi 1 auto-archived (> depth 2)
    auto s1 = store.supersede("M-000001", {
        {"metadata", {{"topic_id", "T-0001"}, {"domain", "Proyek"}}},
        {"llm_content", {{"topic_label", "Proyek/LAM"}, {"text", "LAM v2 revisi 1: konteks 8192."}}}
    });
    require(s1.ok() && s1.value.superseded_record.system.lifecycle_status == "superseded" &&
            s1.value.superseded_record.system.supersede_depth == 1,
            "supersede gen 1");
    // Episode E-000001 kehilangan satu-satunya Atomic aktif yang merujuknya -> otomatis archived_cold!
    require(s1.value.archived_episode_ids.size() == 1 && s1.value.archived_episode_ids[0] == "E-000001",
            "episode yatim harus otomatis turun ke archived_cold");

    auto s2 = store.supersede(s1.value.new_record.system.memory_id, {
        {"metadata", {{"topic_id", "T-0001"}, {"domain", "Proyek"}}},
        {"llm_content", {{"topic_label", "Proyek/LAM"}, {"text", "LAM v2 revisi 2: konteks 8192."}}}
    });
    require(s2.ok(), "supersede gen 2");

    auto s3 = store.supersede(s2.value.new_record.system.memory_id, {
        {"metadata", {{"topic_id", "T-0001"}, {"domain", "Proyek"}}},
        {"llm_content", {{"topic_label", "Proyek/LAM"}, {"text", "LAM v2 revisi 3: konteks 8192."}}}
    });
    require(s3.ok(), "supersede gen 3");
    require(!s3.value.auto_archived_ids.empty() && s3.value.auto_archived_ids[0] == "M-000001",
            "M-000001 (depth=3 > 2) harus otomatis menjadi archived");

    // Cek rantai supersede penuh
    auto chain = store.get_supersede_chain(s3.value.new_record.system.memory_id, 5);
    require(chain.ok() && chain.value.nodes.size() == 3, "rantai supersede berisi 3 generasi lama");

    // 5. Overwrite in-place pindah shard (decision -> fact)
    const std::string latest_id = s3.value.new_record.system.memory_id;
    auto ov = store.overwrite(latest_id, {
        {"metadata", {{"topic_id", "T-0001"}, {"domain", "Proyek"}}},
        {"llm_content", {{"topic_label", "Proyek/LAM"}, {"text", "Fakta konteks 8192 final."}}}
    }, "atomic.fact");
    require(ov.ok() && ov.value.system.storage_group == "fact", "overwrite pindah shard ke fact");
    require(store.locate(latest_id).value.storage_group == "fact", "locator terupdate ke fact");
}

void test_anchor_scoped_search_and_conflicts() {
    TempDir tmp;
    auto embedder = std::make_shared<MockMemoryEmbedder>();

    MemoryConfig cfg;
    cfg.storage_dir = tmp.path.string();
    MemoryStore store;
    require(store.open(cfg, embedder).ok(), "open store");

    // Anchor utama: Keputusan LAM
    auto m_anchor = store.add("atomic.decision", {
        {"metadata", {{"topic_id", "T-0001"}, {"domain", "Proyek"}}},
        {"llm_content", {{"topic_label", "Proyek/LAM"}, {"text", "LAM memakai konteks 8192 dan graf H-CSR."}}}
    }).value;

    // Memori terasosiasi #1 (Contradicts)
    auto m_conflict = store.add("atomic.state", {
        {"epistemic", "hypothesis"},
        {"metadata", {{"topic_id", "T-0001"}, {"domain", "Proyek"}}},
        {"llm_content", {{"topic_label", "Proyek/LAM"}, {"text", "Batas optimal jendela kerja mungkin 6 giliran."}}}
    }).value;

    // Memori terasosiasi #2 (DependsOn)
    auto m_dep = store.add("atomic.doc_anchor", {
        {"metadata", {
            {"topic_id", "T-0001"},
            {"domain", "Proyek"},
            {"doc_ref", {{"document_id", "D-001"}, {"section_id", "S-02"}}}
        }},
        {"llm_content", {
            {"topic_label", "Proyek/rag-store"},
            {"source_hint", "Dokumen rag-store — Lazy Persistence"},
            {"text", "Menjelaskan batas RAM dan mlock SQLite rag-store."}
        }}
    }).value;

    // Memori TIDAK terasosiasi (meski secara vektor sangat mirip dengan query "konteks 8192"!)
    auto m_unrelated = store.add("atomic.fact", {
        {"metadata", {{"topic_id", "T-9999"}, {"domain", "Lain"}}},
        {"llm_content", {{"topic_label", "Lain/X"}, {"text", "Proyek lain juga memakai konteks 8192 dan jendela 4096."}}}
    }).value;
    (void)m_unrelated;

    // Tautkan graf H-CSR
    require(store.link(m_anchor.system.memory_id, m_conflict.system.memory_id, RelationType::Contradicts).ok(), "link conflict");
    require(store.link(m_anchor.system.memory_id, m_dep.system.memory_id, RelationType::DependsOn).ok(), "link dep");

    // Pastikan has_conflict otomatis aktif di kedua sisi!
    require(store.get(m_anchor.system.memory_id).value.system.has_conflict, "anchor has_conflict=true");
    require(store.get(m_conflict.system.memory_id).value.system.has_conflict, "conflict peer has_conflict=true");

    // 1. Anchor-Scoped Semantic Search: cari "rag-store mlock" HANYA di asosiasi m_anchor
    MemorySearchQuery q;
    q.top_k = 5;
    q.anchor_scope.anchor_ids = {m_anchor.system.memory_id};
    q.anchor_scope.max_hops   = 1;

    auto res = store.search("rag-store mlock SQLite", q);
    require(res.ok() && res.value.anchor_scope_applied, "anchor_scope_applied=true");
    require(res.value.hits.size() == 2, "hanya 2 memori terasosiasi yang boleh muncul (m_unrelated terisolasi!)");
    require(res.value.hits[0].record.system.memory_id == m_dep.system.memory_id,
            "m_dep (doc_anchor rag-store) harus ranking #1");
    require(res.value.hits[0].anchor_trace.has_value() &&
            res.value.hits[0].anchor_trace->via_relation == RelationType::DependsOn &&
            res.value.hits[0].anchor_trace->anchor_id == m_anchor.system.memory_id,
            "anchor_trace lengkap di output penuh");

    // 2. Anchor-Scoped dengan filter relasi hanya Contradicts
    q.anchor_scope.relations = {RelationType::Contradicts};
    auto res_c = store.search_by_anchor(q);
    require(res_c.ok() && res_c.value.hits.size() == 1 &&
            res_c.value.hits[0].record.system.memory_id == m_conflict.system.memory_id,
            "search_by_anchor filter Contradicts hanya mengembalikan lawan konflik");

    // 3. Hard remove lawan konflik -> flag has_conflict pada m_anchor otomatis kembali false!
    auto rm = store.remove(m_conflict.system.memory_id);
    require(rm.ok() && rm.value.removed_edges_count == 1, "remove membersihkan edge H-CSR");
    require(!store.get(m_anchor.system.memory_id).value.system.has_conflict,
            "has_conflict anchor otomatis kembali false setelah lawan dihapus");
}

void test_fingerprint_mismatch_reject_and_auto_rebuild() {
    TempDir tmp;
    MemoryConfig cfg;
    cfg.storage_dir        = tmp.path.string();
    cfg.fingerprint_policy = FingerprintMismatchPolicy::Reject;

    auto emb_v1 = std::make_shared<MockMemoryEmbedder>();
    emb_v1->model_id = "embed-model-v1";
    emb_v1->dim      = 6;

    std::string saved_id;
    {
        MemoryStore s;
        require(s.open(cfg, emb_v1).ok(), "open v1");
        auto r = s.add("atomic.preference", {
            {"llm_content", {{"text", "User suka penjelasan ringkas bahasa Indonesia."}}}
        });
        require(r.ok(), "add preference");
        saved_id = r.value.system.memory_id;
        require(s.flush().ok(), "flush v1");
    }

    // Ganti model embedding (model_id & dimensi berubah!)
    auto emb_v2 = std::make_shared<MockMemoryEmbedder>();
    emb_v2->model_id = "embed-model-v2";
    emb_v2->dim      = 8;

    // 1. Policy Reject -> gagal cepat saat open()!
    {
        MemoryStore s;
        auto r = s.open(cfg, emb_v2);
        require(!r.ok() && r.status == MemoryStatus::ErrorEmbeddingMismatch,
                "policy Reject harus menolak model embedding baru saat open()");
    }

    // 2. Policy AutoRebuild -> otomatis membersihkan search_index/ & re-embed semua memori aktif!
    {
        cfg.fingerprint_policy = FingerprintMismatchPolicy::AutoRebuild;
        MemoryStore s;
        auto r = s.open(cfg, emb_v2);
        require(r.ok(), "policy AutoRebuild harus sukses: " + r.error_message);

        auto sr = s.search("bahasa Indonesia ringkas");
        require(sr.ok() && sr.value.hits.size() == 1 &&
                sr.value.hits[0].record.system.memory_id == saved_id,
                "memori tetap dapat dicari setelah AutoRebuild ke ruang embedding 8-dim baru");
    }
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"CRUD, overwrite, supersede depth N, epistemic guard, & episode retention",
         test_full_crud_overwrite_supersede_epistemic_and_episode_retention},
        {"Anchor-Scoped search (semantic & filter), H-CSR trace, & conflict sync",
         test_anchor_scoped_search_and_conflicts},
        {"Centralized fingerprint security: Reject & AutoRebuild across model switch",
         test_fingerprint_mismatch_reject_and_auto_rebuild},
    };

    int failed = 0;
    std::cout << "=== MEMORY MODULE STAGE 4 END-TO-END TESTS ===\n";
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
