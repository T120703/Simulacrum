#include "memoria/vector_index/vector_store.hpp"
#include "memoria/vector_index/vector_store_manager.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
using namespace simulacrum::memoria;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

class TempDir {
public:
    TempDir() {
        path_ = std::filesystem::temp_directory_path() /
                ("memoria-vector-index-" + std::to_string(
                    std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(path_);
    }
    ~TempDir() { std::error_code ec; std::filesystem::remove_all(path_, ec); }
    const std::filesystem::path& path() const { return path_; }
private:
    std::filesystem::path path_;
};

VectorStoreConfig disk_config(const std::filesystem::path& path, DistanceMetric metric = DistanceMetric::Cosine,
                              VectorPrecision precision = VectorPrecision::Float32) {
    VectorStoreConfig cfg;
    cfg.db_path = path.string();
    cfg.dimension = 3;
    cfg.metric = metric;
    cfg.precision = precision;
    cfg.flush_threshold_ops = 10000;
    cfg.auto_flush_on_close = false;
    return cfg;
}

void ranking_and_score_stats(const std::filesystem::path& dir) {
    const std::array precisions{VectorPrecision::Float32, VectorPrecision::Float16, VectorPrecision::Int8};
    const std::array metrics{DistanceMetric::Cosine, DistanceMetric::DotProduct, DistanceMetric::Euclidean};
    for (auto precision : precisions) for (auto metric : metrics) {
        VectorStore store;
        require(store.open(disk_config(dir / (std::to_string(static_cast<int>(precision)) + "-" +
                            std::to_string(static_cast<int>(metric)) + ".sqlite"), metric, precision)).ok(), "open ranking store");
        for (const auto& item : std::array<std::pair<const char*, std::vector<float>>, 3>{{
                 {"best", {2.f, 0.f, 0.f}}, {"middle", {1.f, 1.f, 0.f}}, {"last", {0.f, 0.f, 2.f}}}}) {
            UpsertRequest req; req.id = item.first; req.embedding = item.second;
            require(store.upsert(req).ok(), "insert ranking record");
        }
        VectorSearchRequest q; q.query_vector = {1.f, 0.f, 0.f}; q.top_k = 3; q.collect_score_stats = true;
        auto result = store.search(q);
        require(result.ok() && result.value.hits.size() == 3, "ranking search failed");
        require(result.value.hits.front().id == "best", "unexpected leading result");
        const auto& st = result.value.score_stats;
        require(st.count == 3, "score statistics did not include every scanned candidate");
        require(std::isfinite(st.min) && std::isfinite(st.max) && std::isfinite(st.mean) &&
                std::isfinite(st.stddev) && std::isfinite(st.median), "non-finite score statistic");
        require(st.min <= st.median && st.median <= st.max && st.mean >= st.min && st.mean <= st.max,
                "score statistics outside observed score range");
    }
}

void metadata_only_update_and_reopen(const std::filesystem::path& dir) {
    const auto db = dir / "metadata.sqlite";
    auto cfg = disk_config(db);
    {
        VectorStore store; require(store.open(cfg).ok(), "open metadata store");
        UpsertRequest a; a.id="persisted"; a.embedding={1,0,0}; a.text="persisted text";
        require(store.upsert(a).ok() && store.flush().ok(), "persist initial record");
        UpsertRequest b; b.id="pending"; b.embedding={0,1,0}; b.text="pending text";
        require(store.upsert(b).ok(), "insert pending record");
        require(store.update_metadata("persisted", {{"state", "updated"}}).ok(), "update persisted metadata");
        require(store.update_metadata("pending", {{"state", "updated"}}).ok(), "update pending metadata");
        auto p = store.get("pending", true);
        require(p.ok() && p.value.text == "pending text" && p.value.embedding.size() == 3, "metadata update changed payload");
        require(store.flush().ok(), "flush metadata-only changes");
    }
    VectorStore reopened; require(reopened.open(cfg).ok(), "reopen metadata store");
    for (const auto& id : {"persisted", "pending"}) {
        auto r = reopened.get(id, true);
        require(r.ok() && r.value.text.has_value() && r.value.embedding.size() == 3 &&
                r.value.metadata.at("state") == "updated", "metadata/text/vector did not survive reopen");
    }
}

void candidates_filter_and_scanned_count(const std::filesystem::path& dir) {
    VectorStore store; require(store.open(disk_config(dir / "candidate.sqlite")).ok(), "open candidate store");
    for (int i=0; i<5; ++i) {
        UpsertRequest r; r.id="id"+std::to_string(i); r.embedding={1.f, static_cast<float>(i), 0.f};
        r.metadata={{"group", i%2 ? "odd" : "even"}}; require(store.upsert(r).ok(), "insert candidate record");
    }
    VectorSearchRequest q; q.query_vector={1,0,0}; q.top_k=10; q.candidate_ids={"id1","id1","id2","id4","missing"};
    q.filter.equals("group", "even");
    auto r=store.search(q);
    require(r.ok() && r.value.hits.size()==2 && r.value.scanned_count==2, "candidate dedup/filter scanned_count mismatch");
}

void sqlite_auto_flush_failure_retains_pending_on_close(const std::filesystem::path& dir) {
    const auto db = dir / "auto-close-retry.sqlite";
    auto cfg = disk_config(db);
    cfg.sqlite_busy_timeout_ms = 25;
    cfg.auto_flush_on_close = true;
    {
        VectorStore store;
        require(store.open(cfg).ok(), "open auto-close retry store");
        for (const char* id : {"one", "two"}) {
            UpsertRequest r; r.id = id; r.embedding = {1, 0, 0};
            require(store.upsert(r).ok(), "insert before auto-flush close");
        }
        sqlite3* reader = nullptr;
        require(sqlite3_open(db.c_str(), &reader) == SQLITE_OK, "open SQLite reader");
        require(sqlite3_exec(reader, "BEGIN DEFERRED;", nullptr, nullptr, nullptr) == SQLITE_OK,
                "begin SQLite reader transaction");
        sqlite3_stmt* stmt = nullptr;
        require(sqlite3_prepare_v2(reader, "SELECT COUNT(*) FROM entries;", -1, &stmt, nullptr) == SQLITE_OK,
                "prepare reader query");
        require(sqlite3_step(stmt) == SQLITE_ROW, "establish SQLite shared lock");
        store.close();
        sqlite3_finalize(stmt);
        require(sqlite3_exec(reader, "ROLLBACK;", nullptr, nullptr, nullptr) == SQLITE_OK,
                "release SQLite reader lock");
        sqlite3_close(reader);
        require(store.is_open(), "failed auto-flush close must leave store open for retry");
        store.close();
        require(!store.is_open(), "close succeeds after releasing SQLite lock");
    }
    VectorStore reopened;
    require(reopened.open(cfg).ok(), "reopen after failed auto-flush");
    require(reopened.exists("one").value && reopened.exists("two").value,
            "failed auto-flush during close discarded pending entries");
}

void sqlite_flush_failure_retains_pending(const std::filesystem::path& dir) {
    const auto db = dir / "retry.sqlite";
    auto cfg = disk_config(db);
    cfg.sqlite_busy_timeout_ms = 25;
    VectorStore store;
    require(store.open(cfg).ok(), "open retry store");
    for (const char* id : {"one", "two"}) { UpsertRequest r; r.id=id; r.embedding={1,0,0}; require(store.upsert(r).ok(), "insert before failed flush"); }

    // Hold a SQLite read transaction: inserts can run, but COMMIT cannot obtain
    // the exclusive rollback-journal lock. This specifically exercises the
    // post-COMMIT slot_to_seq update ordering.
    sqlite3* reader = nullptr;
    require(sqlite3_open(db.c_str(), &reader) == SQLITE_OK, "open SQLite reader");
    require(sqlite3_exec(reader, "BEGIN DEFERRED;", nullptr, nullptr, nullptr) == SQLITE_OK,
            "begin SQLite reader transaction");
    sqlite3_stmt* read_stmt = nullptr;
    require(sqlite3_prepare_v2(reader, "SELECT COUNT(*) FROM entries;", -1, &read_stmt, nullptr) == SQLITE_OK,
            "prepare reader query");
    require(sqlite3_step(read_stmt) == SQLITE_ROW, "establish SQLite shared lock");
    require(!store.flush().ok() && store.stats().pending_writes==2, "failed transaction discarded pending writes");
    sqlite3_finalize(read_stmt);
    require(sqlite3_exec(reader, "ROLLBACK;", nullptr, nullptr, nullptr) == SQLITE_OK,
            "release SQLite reader lock");
    sqlite3_close(reader);
    require(store.flush().ok() && store.stats().pending_writes==0, "retry flush failed");
    store.close(); VectorStore reopened; require(reopened.open(cfg).ok(), "reopen retried database");
    require(reopened.exists("one").value && reopened.exists("two").value, "retry lost records");
}

void ephemeral_budget_updates_and_zeroization() {
    VectorStoreConfig cfg; cfg.storage_mode=VectorStorageMode::EphemeralRam; cfg.dimension=3;
    cfg.max_ram_bytes=32*1024; cfg.full_policy=FullPolicy::EvictOldest;
    VectorStore store; require(store.open(cfg).ok(), "open ephemeral store");
    UpsertRequest first; first.id="victim"; first.embedding={1,0,0}; first.text=std::string(10*1024,'v');
    UpsertRequest second; second.id="survivor"; second.embedding={0,1,0}; second.text=std::string(10*1024,'s');
    require(store.upsert(first).ok() && store.upsert(second).ok(), "seed ephemeral records");
    UpsertRequest too_big; too_big.id="victim"; too_big.embedding={1,0,0}; too_big.text=std::string(25*1024,'x');
    require(!store.upsert(too_big).ok() && store.exists("victim").value, "oversized update evicted another record");
    require(store.update_metadata("survivor", {{"tag","retained"}}).ok(), "ephemeral metadata update");
    require(store.get("survivor").value.text == second.text, "metadata update lost text");
    UpsertRequest valid; valid.id="victim"; valid.embedding={0,0,1}; valid.text=std::string(18*1024,'u');
    require(store.upsert(valid).ok(), "valid update should evict oldest record");
    require(!store.exists("survivor").value, "valid update did not evict the non-updated LRU victim");
    auto removed=store.get("survivor", true);
    require(!removed.ok() || (removed.value.embedding.empty() && (!removed.value.text || removed.value.text->empty())),
            "evicted victim vector/data was not zeroed");
}

void manager_pinning_protects_from_lru(const std::filesystem::path& dir) {
    VectorStoreManager manager; VectorManagerConfig mc; mc.max_total_ram_bytes=1200*1024;
    mc.default_store_config=disk_config(dir / "default.sqlite"); require(manager.configure(mc).ok(), "configure manager");
    auto cfg1=disk_config(dir / "pinned.sqlite"), cfg2=disk_config(dir / "other.sqlite");
    cfg1.dimension=cfg2.dimension=64;
    cfg1.sqlite_cache_kb=cfg2.sqlite_cache_kb=512;
    cfg1.flush_threshold_bytes=cfg2.flush_threshold_bytes=256*1024;
    cfg1.max_ram_bytes=cfg2.max_ram_bytes=2*1024*1024;
    { auto lease=manager.acquire("pinned",cfg1); require(lease.ok(), "acquire pinned store"); }
    require(manager.pin_store("pinned").ok() && manager.is_pinned("pinned"), "pin store");
    auto blocked=manager.acquire("other",cfg2);
    require(!blocked.ok() && blocked.status==MemoriaStatus::ErrorMemoryBudgetExceeded,
            "pinned store should prevent eviction when RAM budget is pressured");
    require(manager.is_active("pinned"), "LRU evicted pinned store");
    require(manager.unpin_store("pinned").ok() && !manager.is_pinned("pinned"), "unpin store");
    { auto lease=manager.acquire("other",cfg2); require(lease.ok(), "acquire after unpin"); }
    require(!manager.is_active("pinned") && manager.is_active("other"), "unpin did not restore LRU eviction");
    manager.shutdown();
}

void failed_manager_acquire_preserves_existing_store(const std::filesystem::path& dir) {
    VectorStoreManager manager;
    VectorManagerConfig mc;
    mc.max_total_ram_bytes = 1200 * 1024;
    mc.flush_on_evict = false;
    mc.default_store_config = disk_config(dir / "manager-default.sqlite");
    require(manager.configure(mc).ok(), "configure transactional eviction manager");

    auto existing_cfg = disk_config(dir / "manager-existing.sqlite");
    existing_cfg.dimension = 64;
    existing_cfg.sqlite_cache_kb = 512;
    existing_cfg.flush_threshold_bytes = 256 * 1024;
    existing_cfg.auto_flush_on_close = false;
    existing_cfg.max_ram_bytes = 2 * 1024 * 1024;
    {
        auto lease = manager.acquire("existing", existing_cfg);
        require(lease.ok(), "acquire existing store");
        UpsertRequest request;
        request.id = "pending-record";
        request.embedding = std::vector<float>(64, 1.0f);
        require(lease.value->upsert(request).ok(), "add pending record to existing store");
    }

    auto impossible_cfg = disk_config(dir / "manager-impossible.sqlite");
    impossible_cfg.dimension = 64;
    impossible_cfg.sqlite_cache_kb = 2048;
    impossible_cfg.flush_threshold_bytes = 256 * 1024;
    impossible_cfg.auto_flush_on_close = false;
    impossible_cfg.max_ram_bytes = 4 * 1024 * 1024;
    auto failed = manager.acquire("impossible", impossible_cfg);
    require(!failed.ok() && failed.status == MemoriaStatus::ErrorMemoryBudgetExceeded,
            "oversized store acquisition should fail");
    require(manager.is_active("existing"), "failed acquisition evicted an existing store");
    auto existing = manager.acquire("existing", existing_cfg);
    require(existing.ok() && existing.value->exists("pending-record").value,
            "failed acquisition lost pending data in existing store");
}

void manager_batch_acquire_is_atomic_and_evicts_as_a_batch(const std::filesystem::path& dir) {
    VectorStoreManager manager;
    VectorManagerConfig manager_cfg;
    manager_cfg.max_total_ram_bytes = 1800 * 1024;
    manager_cfg.flush_on_evict = false;
    manager_cfg.default_store_config = disk_config(dir / "batch-default.sqlite");
    require(manager.configure(manager_cfg).ok(), "configure batch manager");

    auto base_cfg = disk_config(dir / "batch-existing.sqlite");
    base_cfg.dimension = 64;
    base_cfg.sqlite_cache_kb = 512;
    base_cfg.flush_threshold_bytes = 256 * 1024;
    base_cfg.auto_flush_on_close = false;
    base_cfg.max_ram_bytes = 2 * 1024 * 1024;
    {
        auto lease = manager.acquire("existing", base_cfg);
        require(lease.ok(), "acquire batch fixture store");
        UpsertRequest request;
        request.id = "pending-batch-fixture";
        request.embedding = std::vector<float>(64, 1.0f);
        require(lease.value->upsert(request).ok(), "seed pending batch fixture");
    }

    auto first_cfg = base_cfg;
    first_cfg.db_path = (dir / "batch-first.sqlite").string();
    auto second_cfg = base_cfg;
    second_cfg.db_path = (dir / "batch-second.sqlite").string();
    auto impossible_cfg = base_cfg;
    impossible_cfg.db_path = (dir / "batch-impossible.sqlite").string();
    impossible_cfg.sqlite_cache_kb = 2048;
    impossible_cfg.max_ram_bytes = 4 * 1024 * 1024;

    auto failed_batch = manager.acquire_batch({{"first", first_cfg}, {"impossible", impossible_cfg}});
    require(!failed_batch.ok() && failed_batch.status == MemoriaStatus::ErrorMemoryBudgetExceeded,
            "batch exceeding total budget should fail");
    require(manager.is_active("existing"), "failed batch acquisition evicted existing store");
    {
        auto preserved = manager.acquire("existing", base_cfg);
        require(preserved.ok() && preserved.value->exists("pending-batch-fixture").value,
                "failed batch acquisition lost existing pending record");
    }

    auto loaded = manager.acquire_batch({{"first", first_cfg}, {"second", second_cfg}});
    require(loaded.ok() && loaded.value.size() == 2, "batch acquisition did not load both stores");
    require(loaded.value[0]->is_open() && loaded.value[1]->is_open(), "batch returned a closed store");
    require(!manager.is_active("existing") && manager.is_active("first") && manager.is_active("second"),
            "batch eviction did not atomically replace the LRU store");
}

void concurrent_upsert_metadata_search(const std::filesystem::path& dir) {
    VectorStore store; require(store.open(disk_config(dir / "concurrent.sqlite")).ok(), "open concurrent store");
    std::atomic<bool> failed{false}; std::vector<std::thread> workers;
    for (int t=0;t<4;++t) workers.emplace_back([&,t] {
        for (int i=0;i<100;++i) {
            const auto id="t"+std::to_string(t)+"-"+std::to_string(i%20);
            UpsertRequest r; r.id=id; r.embedding={1.f,static_cast<float>(t),static_cast<float>(i%3)}; r.text="record";
            if (!store.upsert(r).ok() || !store.update_metadata(id, {{"writer",std::to_string(t)}}).ok()) failed=true;
            VectorSearchRequest q; q.query_vector={1,0,0}; q.top_k=5;
            if (!store.search(q).ok()) failed=true;
        }
    });
    for (auto& worker:workers) worker.join();
    require(!failed, "concurrent upsert/metadata/search returned failure");
    require(store.stats().entry_count==80, "concurrent stress lost or duplicated identifiers");
}
} // namespace

int main() {
    TempDir temp;
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"all precisions/metrics and score statistics", [&] { ranking_and_score_stats(temp.path()); }},
        {"metadata-only update and reopen persistence", [&] { metadata_only_update_and_reopen(temp.path()); }},
        {"candidate allow-list/filter/scanned count", [&] { candidates_filter_and_scanned_count(temp.path()); }},
        {"SQLite COMMIT failure retains pending writes", [&] { sqlite_flush_failure_retains_pending(temp.path()); }},
        {"SQLite auto-flush close failure retains pending writes", [&] { sqlite_auto_flush_failure_retains_pending_on_close(temp.path()); }},
        {"ephemeral budget, LRU update, metadata, zeroization", [&] { ephemeral_budget_updates_and_zeroization(); }},
        {"manager pin/unpin LRU protection", [&] { manager_pinning_protects_from_lru(temp.path()); }},
        {"failed manager acquire preserves existing store", [&] { failed_manager_acquire_preserves_existing_store(temp.path()); }},
        {"manager batch acquire and eviction are atomic", [&] { manager_batch_acquire_is_atomic_and_evicts_as_a_batch(temp.path()); }},
        {"concurrent upsert/metadata/search", [&] { concurrent_upsert_metadata_search(temp.path()); }}
    };
    size_t passed = 0;
    for (const auto& test : tests) {
        try { test.second(); ++passed; std::cout << "[PASS] " << test.first << '\n'; }
        catch (const std::exception& e) { std::cerr << "[FAIL] " << test.first << ": " << e.what() << '\n'; }
    }
    std::cout << passed << " PASS, " << tests.size() - passed << " FAIL\n";
    return passed == tests.size() ? 0 : 1;
}
