#include "memory/template_registry.hpp"
#include "storage/main_coordinator_db.hpp"
#include "storage/search_index_manager.hpp"
#include "storage/shard_store_manager.hpp"

#include <chrono>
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
               ("memory-stage2-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void test_coordinator_ids_and_locations() {
    TempDir tmp;
    MemoryConfig cfg;
    cfg.storage_dir = tmp.path.string();

    MainCoordinatorDB db;
    require(db.open((tmp.path / "memory_main.sqlite").string(), cfg).ok(), "open coordinator");

    std::string m1, m2, e1;
    uint32_t n1 = 0, n2 = 0, n3 = 0;
    require(db.allocate_ids("M-", m1, n1).ok(), "alloc M- 1");
    require(db.allocate_ids("M-", m2, n2).ok(), "alloc M- 2");
    require(db.allocate_ids("E-", e1, n3).ok(), "alloc E- 1");

    require(m1 == "M-000001" && m2 == "M-000002" && e1 == "E-000001", "prefix ID monotonik");
    require(n1 == 1 && n2 == 2 && n3 == 3, "node_id global padat & berurutan");

    MemoryLocation loc;
    loc.memory_id        = m1;
    loc.node_id          = n1;
    loc.template_id      = "atomic.decision";
    loc.storage_group    = "decision";
    loc.layer            = MemoryLayer::Surface;
    loc.searchable       = true;
    loc.lifecycle_status = "active";
    loc.epistemic        = EpistemicLevel::UserFact;
    loc.updated_at       = 1000;
    require(db.upsert_location(loc).ok(), "upsert location");

    auto found = db.find_location(m1);
    require(found.ok() && found.value.storage_group == "decision" && found.value.node_id == 1,
            "find_location O(1)");
    auto by_node = db.find_location_by_node_id(1);
    require(by_node.ok() && by_node.value.memory_id == m1, "find_location_by_node_id");

    require(db.update_status(m1, "superseded", 1, 2000).ok(), "update_status");
    require(db.set_has_conflict(m1, true, 2001).ok(), "set_has_conflict");
    auto updated = db.find_location(m1);
    require(updated.ok() && updated.value.lifecycle_status == "superseded" &&
            updated.value.supersede_depth == 1 && updated.value.has_conflict,
            "status & conflict terupdate");

    MemoryStats st;
    require(db.fill_stats(st).ok(), "fill_stats");
    require(st.total_records == 1 && st.superseded_count == 1 && st.count_by_group["decision"] == 1,
            "stats lokasi akurat");
}

void test_shard_store_multi_db_and_move() {
    TempDir tmp;
    MemoryConfig cfg;
    cfg.storage_dir = tmp.path.string();

    ShardStoreManager shards;
    require(shards.open((tmp.path / "shards").string(), cfg).ok(), "open shards");

    MemoryRecord r1;
    r1.system.memory_id        = "M-000001";
    r1.system.node_id          = 1;
    r1.system.template_id      = "atomic.decision";
    r1.system.storage_group    = "decision";
    r1.system.lifecycle_status = "active";
    r1.system.epistemic        = EpistemicLevel::UserFact;
    r1.metadata                = {{"scope", "topic"}, {"topic_id", "T-0001"}};
    r1.llm_content             = {{"kind_label", "Keputusan"}, {"text", "Pakai H-CSR."}};

    MemoryRecord ep;
    ep.system.memory_id        = "E-000001";
    ep.system.node_id          = 2;
    ep.system.template_id      = "episode";
    ep.system.storage_group    = "episode";
    ep.system.layer            = MemoryLayer::Deep;
    ep.system.lifecycle_status = "active_deep";
    ep.metadata                = {{"topic_id", "T-0001"}, {"source_turns", {{"from_turn", 1}, {"to_turn", 8}}}};
    ep.llm_content             = {{"title", "Kickoff"}, {"summary", "Bahasan awal"}, {"events", {"A", "B"}}};

    require(shards.put_record("decision", r1).ok(), "put decision");
    require(shards.put_record("episode", ep).ok(), "put episode");

    // Pastikan file terpisah benar-benar terbentuk per kelompok jenis
    require(std::filesystem::is_regular_file(shards.shard_file_path("decision")), "decision.sqlite ada");
    require(std::filesystem::is_regular_file(shards.shard_file_path("episode")), "episode.sqlite ada");

    auto g1 = shards.get_record("decision", "M-000001");
    require(g1.ok() && g1.value.llm_content["text"] == "Pakai H-CSR.", "get decision");

    auto gep = shards.get_record("episode", "E-000001");
    require(gep.ok() && gep.value.metadata["source_turns"]["to_turn"] == 8, "get episode object");

    // Pindahkan M-000001 dari decision -> fact (mis. overwrite mengubah template)
    r1.system.template_id   = "atomic.fact";
    r1.system.storage_group = "fact";
    require(shards.move_record("decision", "fact", r1).ok(), "move_record");
    require(!shards.get_record("decision", "M-000001").ok(), "hilang dari shard lama");
    require(shards.get_record("fact", "M-000001").ok(), "tersimpan di shard baru");
}

void test_search_index_separation_and_scoped_scoring() {
    TempDir tmp;
    MemoryConfig cfg;
    cfg.storage_dir                = tmp.path.string();
    cfg.vector_precision           = VectorPrecisionMode::Float16;
    cfg.distance_metric            = DistanceMetricMode::Cosine;
    cfg.search_total_ram_bytes     = 16 * 1024 * 1024;
    cfg.search_per_group_ram_bytes = 4 * 1024 * 1024;

    SearchIndexManager sim;
    require(sim.open((tmp.path / "search_index").string(), cfg, 4).ok(), "open search_index");

    require(sim.upsert_active("decision", "M-000001", {1.0f, 0.0f, 0.0f, 0.0f},
                              {{"template_id", "atomic.decision"}, {"metadata.topic_id", "T-0001"}}).ok(),
            "upsert decision vec");
    require(sim.upsert_active("fact", "M-000002", {0.8f, 0.6f, 0.0f, 0.0f},
                              {{"template_id", "atomic.fact"}, {"metadata.topic_id", "T-0001"}}).ok(),
            "upsert fact vec");
    require(sim.upsert_active("fact", "M-000003", {0.95f, 0.05f, 0.0f, 0.0f},
                              {{"template_id", "atomic.fact"}, {"metadata.topic_id", "T-0002"}}).ok(),
            "upsert fact vec T-0002");

    // 1. Pencarian lintas grup dengan filter metadata terpisah
    MetadataCondition cond;
    cond.key    = "metadata.topic_id";
    cond.op     = MetadataCondition::Op::Equals;
    cond.values = {"T-0001"};

    auto res = sim.search_groups({1.0f, 0.0f, 0.0f, 0.0f}, {"decision", "fact"}, 5, -1.0f, {}, {cond});
    require(res.ok() && res.value.candidates.size() == 2, "search_groups topic T-0001 dapat 2 hasil");
    require(res.value.candidates[0].memory_id == "M-000001", "urutan ranking teratas M-000001");

    // 2. Scoped scoring (untuk AnchorScope) hanya menilai kandidat tertentu (M-000002 saja)
    auto scoped = sim.score_scoped_candidates(
        {1.0f, 0.0f, 0.0f, 0.0f},
        {{"M-000002", "fact"}},
        5, -1.0f, {}, {});
    require(scoped.ok() && scoped.value.total_scanned == 1 &&
            scoped.value.candidates.size() == 1 &&
            scoped.value.candidates[0].memory_id == "M-000002",
            "score_scoped_candidates hanya memindai kandidat anchor");

    // 3. Clear & reset all files (simulasi AutoRebuild)
    require(sim.clear_and_reset_all_files().ok(), "clear_and_reset_all_files");
    auto after_clear = sim.search_groups({1.0f, 0.0f, 0.0f, 0.0f}, {"decision", "fact"}, 5, -1.0f, {}, {});
    require(after_clear.ok() && after_clear.value.candidates.empty(), "kosong setelah clear_and_reset");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"MainCoordinatorDB IDs, locations, & stats",     test_coordinator_ids_and_locations},
        {"ShardStoreManager multi-DB shards & move",      test_shard_store_multi_db_and_move},
        {"SearchIndexManager RagStore & scoped scoring",  test_search_index_separation_and_scoped_scoring},
    };

    int failed = 0;
    std::cout << "=== MEMORY MODULE STAGE 2 TESTS ===\n";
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
