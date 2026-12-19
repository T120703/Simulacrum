#include "coordinator_db.hpp"
#include "search_index_coordinator.hpp"
#include "shard_manager.hpp"
#include "memoria/engine/memoria_config.hpp"
#include "memoria/engine/memoria_store.hpp"
#include "memoria/engine/memoria_types.hpp"
#include "memoria/hcsr_graph/hcsr_graph_index.hpp"

#include <sqlite3.h>
#include <chrono>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace simulacrum::memoria;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("STORAGE_COORDINATORS_TEST_FAIL: " + msg);
}

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::absolute(std::filesystem::temp_directory_path()) /
               ("memoria-coord-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void test_memoria_config_json_parsing() {
    auto mounts=parse_memoria_config(R"({"sector_namespaces":{"tools":"intentio"}})");
    require(mounts.sector_namespaces.at("tools")=="intentio","namespace mapping");
    bool rejected=false;
    try{parse_memoria_config(R"({"sector_namespaces":{"tools":"../outside"}})");}
    catch(const std::exception&){rejected=true;}
    require(rejected,"reject paths as namespace names");
    auto limits=parse_memoria_config(R"({"storage_dir":"test","search_index":{"per_sector_ram_bytes":2048,"sector_limits":{"a":512,"b":4096}}})");
    require(limits.sector_search_budget("a")==512 && limits.sector_search_budget("b")==2048 &&
            limits.sector_search_budget("default")==2048,"sector overrides may only tighten limits");
    bool invalid=false;
    try{parse_memoria_config(R"({"storage_dir":"test","search_index":{"sector_limits":{"a":-1}}})");}
    catch(const std::runtime_error&){invalid=true;}
    require(invalid,"negative sector limit");
    auto cfg = parse_memoria_config(R"JSON({
      "memoria": {
        "storage_dir": "/tmp/memoria-demo",
        "fingerprint_policy": "lexical_fallback",
        "index_namespace_by_fingerprint": true,
        "embedding_prompt": {"preset": "embeddinggemma2", "mrl_dimension": 256},
        "pinned_cache": {"global_ram_budget_bytes": 2097152, "overflow_policy": "degrade_to_disk"},
        "recall": {"semantic_baseline_floor": 0.65, "relative_dropoff_margin": 0.09}
      }
    })JSON");
    require(cfg.storage_dir == "/tmp/memoria-demo", "storage_dir");
    require(cfg.fingerprint_policy == FingerprintMismatchPolicy::LexicalFallback, "lexical_fallback");
    require(cfg.index_namespace_by_fingerprint, "index_namespace_by_fingerprint");
    require(cfg.embedding_prompt.preset == PromptPreset::EmbeddingGemma2 &&
            cfg.embedding_prompt.mrl_dimension == 256, "embeddinggemma2 + mrl 256");
    require(cfg.pinned_cache.overflow_policy == PinnedOverflowPolicy::DegradeToDisk, "overflow_policy");
    require(cfg.pinned_cache.global_ram_budget_bytes == 2097152, "pinned RAM budget");
    require(cfg.recall.semantic_baseline_floor == 0.65f, "recall baseline floor");
}

void test_coordinator_db_shared_handle_with_hcsr_and_revisions() {
    TempDir tmp;
    MemoriaConfig cfg;
    cfg.storage_dir = tmp.path.string();
    CoordinatorDB coord;
    require(coord.open((tmp.path / "memoria_main.sqlite").string(), cfg).ok(), "open coord");
    require(coord.store_revision() == 1, "initial store_revision == 1");
    HcsrGraphIndex graph;
    require(graph.attach(coord.handle_view(), cfg.hcsr).ok(), "attach hcsr to coordinator");

    std::string p1, m1;
    uint32_t n1 = 0, n2 = 0;
    require(coord.allocate_ids("P-", p1, n1).ok(), "alloc P-");
    require(coord.allocate_ids("M-", m1, n2).ok(), "alloc M-");
    require(p1 == "P-000001" && m1 == "M-000001" && n1 == 1 && n2 == 2, "atomic ID alloc");

    MemoryLocation loc;
    loc.memory_id = p1;
    loc.node_id = n1;
    loc.template_id = "persona.identity";
    loc.sector_id = "persona";
    loc.residency = ResidencyTier::PinnedRam;
    loc.is_pinned = true;
    loc.record_version = 1;
    loc.updated_at = 1000;
    require(coord.upsert_location(loc).ok(), "upsert pinned loc");
    require(graph.add_edge(n1, n2, RelationType::RelatedTo).ok(), "hcsr edge on shared db");
    auto revision = coord.bump_store_revision();
    require(revision.ok() && revision.value == 2 && coord.store_revision() == 2, "bump revision");
    auto version = coord.get_record_version(p1);
    require(version && *version == 1, "get_record_version");
    auto pinned = coord.list_pinned_active_locations();
    require(pinned.ok() && pinned.value.size() == 1 && pinned.value[0].memory_id == p1,
            "list_pinned_active_locations finds P-000001");
    graph.close();
    coord.close();
}

void test_relative_storage_and_legacy_guard() {
    TempDir tmp;
    MemoriaConfig cfg;
    cfg.storage_dir = std::filesystem::relative(tmp.path/"active").string();
    MemoriaStore store;
    require(store.open(cfg).ok(), "relative storage root");
    store.close();
    require(std::filesystem::is_regular_file(tmp.path/"active"/"memory_main.sqlite"),"relative DB path");

    const auto file = (tmp.path/"memory_main.sqlite").string();
    sqlite3* db = nullptr;
    require(sqlite3_open(file.c_str(), &db)==SQLITE_OK, "legacy fixture");
    require(sqlite3_exec(db,"CREATE TABLE memory_locations(storage_group TEXT)",nullptr,nullptr,nullptr)
        ==SQLITE_OK, "legacy schema");
    sqlite3_close(db);
    CoordinatorDB raw;
    require(!raw.open(file,cfg).ok(),"never initialize Memoria over legacy memory");
    require(sqlite3_open_v2(file.c_str(),&db,SQLITE_OPEN_READONLY,nullptr)==SQLITE_OK,"read legacy");
    require(sqlite3_table_column_metadata(db,nullptr,"memory_meta","key",nullptr,nullptr,nullptr,
        nullptr,nullptr)!=SQLITE_OK,"no Memoria DDL in legacy file");
    sqlite3_close(db);
}

void test_shard_manager_and_search_index_coordinator() {
    TempDir tmp;
    MemoriaConfig cfg;
    cfg.storage_dir = tmp.path.string();
    ShardManager shards;
    require(shards.open((tmp.path / "shards").string(), cfg).ok(), "open shards");
    MemoryRecord r;
    r.system.memory_id = "M-000001";
    r.system.node_id = 1;
    r.system.template_id = "atomic.decision";
    r.system.sector_id = "decision";
    r.system.record_version = 1;
    r.metadata = {{"topic_id", "T-RAM"}};
    r.llm_content = {{"text", "Batas RAM rag-store adalah 40mb."}};
    require(shards.put_record("decision", r).ok(), "put_record");
    require(std::filesystem::exists(tmp.path/"sectors"/"decision"/"records.sqlite"),"sector layout");
    auto restored = shards.get_record("decision", "M-000001");
    require(restored.ok() && restored.value.system.record_version == 1 &&
            restored.value.metadata.value("topic_id", "") == "T-RAM", "get_record");

    SearchIndexCoordinator idx;
    require(idx.open((tmp.path / "search_index").string(),
                     (tmp.path / "search_index").string(), cfg, 4).ok(), "open search coordinator");
    const std::vector<float> v1 = {1.0f, 0.0f, 0.0f, 0.0f};
    const std::vector<float> v2 = {0.8f, 0.6f, 0.0f, 0.0f};
    require(idx.upsert_active("decision", false, false, "M-000001", &v1,
                              "Batas RAM rag-store 40mb", {"rag-store"},
                              {{"template_id", "atomic.decision"}, {"has_conflict", "0"}}).ok(),
            "upsert persistent");
    require(idx.upsert_active("session_secret", true, false, "X-000001", &v2,
                              "rahasia sesi", {}, {{"template_id", "scratch.note"}}).ok(),
            "upsert ephemeral_ram");
    require(!std::filesystem::exists(tmp.path / "search_index" / "session_secret_vec.sqlite"),
            "ephemeral_ram vector shard creates 0 disk files");
    require(idx.flush_all().ok(), "flush vector index before inspecting persisted row");
    VectorStore raw_vector_store;
    VectorStoreConfig raw_cfg;
    raw_cfg.db_path = (tmp.path / "sectors" / "decision" / "vectors.sqlite").string();
    raw_cfg.dimension = 4;
    require(raw_vector_store.open(raw_cfg).ok(), "open vector shard for text duplication check");
    auto raw_record = raw_vector_store.get("M-000001");
    require(raw_record.ok(), "read vector shard record: " + raw_record.error_message);
    require(!raw_record.value.text.has_value(), "vector shard stores no duplicate text");
    raw_vector_store.close();
    auto ephemeral_lexical = idx.search_lexical("rahasia sesi", {"session_secret"}, 5);
    require(ephemeral_lexical.ok() && ephemeral_lexical.value.hits.empty(), "ephemeral text is not written to disk lexical index");
    auto um = idx.update_metadata("decision", false, "M-000001",
                                  {{"template_id", "atomic.decision"}, {"has_conflict", "1"}});
    require(um.ok() && um.value, "0-embed update_metadata succeeds");
    MetadataCondition cond{"has_conflict", MetadataCondition::Op::Equals, {"1"}};
    auto scoped = idx.score_scoped_candidates(v1, {{"M-000001", "decision", false}}, 5, -1.0f, {}, {cond});
    require(scoped.ok() && scoped.value.candidates.size() == 1 &&
            scoped.value.candidates[0].memory_id == "M-000001", "in-RAM scoped scoring finds updated metadata");
    auto lex = idx.analyze_query("Berapa batas RAM audio-codec?");
    require(lex.ok() && lex.value.has_oov_identifiers() &&
            !lex.value.oov_identifiers.empty() && lex.value.oov_identifiers[0] == "audio-codec",
            "lexical OOV detects audio-codec");
    // Simulate an old store, including an unrelated file in its index folder.
    idx.close();
    shards.close();
    namespace fs = std::filesystem;
    fs::create_directories(tmp.path/"shards");
    fs::rename(tmp.path/"sectors"/"decision"/"records.sqlite", tmp.path/"shards"/"decision.sqlite");
    fs::rename(raw_cfg.db_path, tmp.path/"search_index"/"decision_vec.sqlite");
    require(shards.open((tmp.path/"shards").string(),cfg).ok() &&
            shards.get_record("decision","M-000001").ok(),"open old record layout");
    require(idx.open((tmp.path/"search_index").string(),(tmp.path/"search_index").string(),cfg,4).ok(),
            "reopen old vector layout");
    auto legacy = idx.search_vectors(v1, {"decision"}, {{"decision",false}},5,-1.0f,{}, {},false);
    require(legacy.ok() && legacy.value.candidates.size()==1,"search old vector layout");
    require(!fs::exists(tmp.path/"sectors"/"decision"/"records.sqlite"),"no shadow record store");
    require(idx.clear_and_reset_all_files().ok(), "clear and reset index data");
    require(shards.get_record("decision","M-000001").ok(),"vector reset preserves records");
    require(!std::filesystem::exists(tmp.path/"sectors"/"session_secret"),"ephemeral sector stays in RAM");
    require(!fs::exists(tmp.path/"search_index"/"decision_vec.sqlite"),"clear old index");
    require(idx.upsert_active("decision",false,false,"M-000001",&v1,"test",{},{}).ok(),"new index");
    require(idx.clear_and_reset_all_files().ok(),"clear new index");
    auto empty_after_reset = idx.search_vectors(v1, {"decision"}, {{"decision", false}}, 5, -1.0f, {}, {}, false);
    require(empty_after_reset.ok() && empty_after_reset.value.candidates.empty(), "reset removes vector data");
}

void test_search_store_entry_limit_from_config() {
    TempDir tmp;
    auto cfg = parse_memoria_config(R"JSON({"memoria":{"search_index":{"max_entries_per_sector":1}}})JSON");
    cfg.storage_dir = tmp.path.string();
    SearchIndexCoordinator idx;
    require(idx.open((tmp.path / "search").string(), (tmp.path / "search").string(), cfg, 4).ok(),
            "open search coordinator with per-sector entry limit");
    const std::vector<float> embedding = {1, 0, 0, 0};
    require(idx.upsert_active("decision", false, false, "one", &embedding, "one", {}, {}).ok(),
            "first record should fit per-sector capacity");
    auto second = idx.upsert_active("decision", false, false, "two", &embedding, "two", {}, {});
    require(!second && second.status == MemoriaStatus::ErrorDatabaseFull,
            "second record should be rejected at configured per-sector capacity");
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"relative storage and legacy guard", test_relative_storage_and_legacy_guard},
        {"MemoriaConfig JSON parsing", test_memoria_config_json_parsing},
        {"CoordinatorDB revisions, atomic IDs, & shared HCSR", test_coordinator_db_shared_handle_with_hcsr_and_revisions},
        {"ShardManager + SearchIndexCoordinator", test_shard_manager_and_search_index_coordinator},
        {"Search store per-sector entry limit", test_search_store_entry_limit_from_config},
    };
    int failed = 0;
    std::cout << "=== MEMORIA ORCHESTRATION: STORAGE COORDINATORS TESTS ===\n";
    for (const auto& [name, fn] : suite) {
        try { fn(); std::cout << "[PASS] " << name << "\n"; }
        catch (const std::exception& e) { std::cout << "[FAIL] " << name << "\n       -> " << e.what() << "\n"; ++failed; }
    }
    std::cout << "=== " << (suite.size() - failed) << " PASS, " << failed << " FAIL ===\n";
    return failed == 0 ? 0 : 1;
}
