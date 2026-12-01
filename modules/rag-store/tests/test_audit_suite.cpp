#include "rag-store/rag_store.hpp"
#include "rag-store/store_manager.hpp"

#include <sqlite3.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <mutex>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace simulacrum::rag;

namespace {

struct TestFailure : public std::runtime_error {
    using std::runtime_error::runtime_error;
};

void check(bool cond, const std::string& msg) {
    if (!cond) throw TestFailure(msg);
}

struct TempDirGuard {
    std::filesystem::path path;
    explicit TempDirGuard(const std::string& prefix) {
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::absolute(std::filesystem::temp_directory_path()) /
               (prefix + "-" + std::to_string(tick));
        std::filesystem::create_directories(path);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void write_file(const std::filesystem::path& p, const std::string& content) {
    std::ofstream f(p, std::ios::binary);
    check(static_cast<bool>(f), "Gagal menulis file: " + p.string());
    f << content;
}

void exec_sqlite(const std::string& db_path, const char* sql) {
    sqlite3* db = nullptr;
    check(sqlite3_open_v2(db_path.c_str(), &db, SQLITE_OPEN_READWRITE, nullptr) == SQLITE_OK && db,
          "sqlite3_open_v2 helper gagal");
    char* errmsg = nullptr;
    const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &errmsg);
    std::string err = errmsg ? errmsg : "";
    if (errmsg) sqlite3_free(errmsg);
    sqlite3_close_v2(db);
    check(rc == SQLITE_OK, "sqlite3_exec gagal: " + err);
}

// ============================================================================
// 1. Kelayakan Pakai: Auto-lock dimension=0, nested dir, auto_flush_on_close, clear()
// ============================================================================
void test_usability_autolock_nested_dir_and_clear(const std::filesystem::path& dir) {
    const auto db_file = dir / "nested" / "sub" / "folder" / "auto.sqlite";

    StoreConfig cfg;
    cfg.db_path = db_file.string();
    cfg.dimension = 0; // auto-lock
    cfg.space_id = "embed-model-v3";
    cfg.precision = VectorPrecision::Float16;
    cfg.flush_threshold_ops = 100;
    cfg.auto_flush_on_close = true;

    {
        RagStore s;
        auto r = s.open(cfg);
        check(r.ok(), "open dengan nested directory belum ada gagal: " + r.error_message);

        auto u1 = s.upsert({"d1", {1.0f, 0.0f, 0.0f, 0.0f, 0.5f}, "dokumen satu", {{"lang", "id"}}});
        check(u1.ok() && u1.value.inserted, "upsert pertama saat dimension=0 gagal: " + u1.error_message);
        check(s.stats().dimension == 5, "dimension seharusnya terkunci ke 5 setelah insert pertama");
        check(s.stats().max_entries > 0, "max_entries harus > 0 setelah auto-lock");

        auto u_bad = s.upsert({"d2", {1.0f, 0.0f, 0.0f, 0.0f}, "salah dim", {}});
        check(!u_bad.ok() && u_bad.status == StoreStatus::ErrorDimensionMismatch,
              "dimensi salah setelah auto-lock harus ditolak");
        // Sengaja tidak memanggil flush() — menguji auto_flush_on_close di destructor
    }

    // Reopen dengan dimension=0 dan space_id="" untuk memastikan metadata dari DB terbaca penuh
    StoreConfig reopen_cfg;
    reopen_cfg.db_path = db_file.string();
    reopen_cfg.dimension = 0;
    reopen_cfg.precision = VectorPrecision::Float16;
    reopen_cfg.space_id = "";

    RagStore s2;
    auto r2 = s2.open(reopen_cfg);
    check(r2.ok(), "reopen DB auto-locked gagal: " + r2.error_message);
    check(s2.stats().dimension == 5, "reopen harus memulihkan dimension=5 dari store_meta");
    check(s2.stats().space_id == "embed-model-v3", "reopen harus memulihkan space_id dari store_meta");
    check(s2.stats().entry_count == 1, "auto_flush_on_close gagal menyimpan data sebelum close");

    auto g1 = s2.get("d1", true);
    check(g1.ok() && g1.value.text.value_or("") == "dokumen satu", "data reopen tidak sesuai");

    // Uji clear(): tidak boleh merusak dimension_ dan max_entries_limit_
    check(s2.clear().ok(), "clear() gagal");
    check(s2.stats().entry_count == 0, "entry_count setelah clear() harus 0");
    check(s2.stats().dimension == 5, "clear() tidak boleh mereset dimension menjadi 0");
    check(s2.stats().max_entries > 0, "clear() tidak boleh mereset max_entries menjadi 0");

    auto u_after_clear = s2.upsert({"d3", {0.0f, 1.0f, 0.0f, 0.0f, 0.0f}, "pasca clear", {}});
    check(u_after_clear.ok(), "upsert pasca clear() gagal: " + u_after_clear.error_message);

    auto bad_after_clear = s2.upsert({"d4", {1.0f, 0.0f}, "dim salah", {}});
    check(!bad_after_clear.ok() && bad_after_clear.status == StoreStatus::ErrorDimensionMismatch,
          "setelah clear(), dimensi 5 harus tetap terkunci");
}

// ============================================================================
// 2. Celah Error Handling pada open(json_path) & Invalid Config Paths
// ============================================================================
void test_open_json_exception_safety_and_bad_paths(const std::filesystem::path& dir) {
    RagStore s;

    // File JSON tidak ada — tidak boleh melempar uncaught exception
    auto r_missing = s.open((dir / "tidak_ada.json").string());
    check(!r_missing.ok() && r_missing.status == StoreStatus::ErrorInvalidConfig,
          "open(nonexistent_json) harus return ErrorInvalidConfig");

    // JSON korup
    const auto bad_json = dir / "bad.json";
    write_file(bad_json, "{ \"store\": { \"dimension\": ");
    auto r_bad = s.open(bad_json.string());
    check(!r_bad.ok() && r_bad.status == StoreStatus::ErrorInvalidConfig,
          "open(malformed_json) harus return ErrorInvalidConfig");

    // Path berakhir slash (direktori)
    StoreConfig dir_cfg;
    dir_cfg.db_path = (dir / "folder_only").string() + "/";
    dir_cfg.dimension = 4;
    auto r_dir = s.open(dir_cfg);
    check(!r_dir.ok() && r_dir.status == StoreStatus::ErrorInvalidConfig,
          "db_path yang menunjuk ke direktori harus ditolak");

    // Anggaran RAM lebih kecil dari sqlite_cache_kb * 1024 + flush_threshold_bytes
    StoreConfig tight_cfg;
    tight_cfg.db_path = (dir / "tight.sqlite").string();
    tight_cfg.dimension = 4;
    tight_cfg.sqlite_cache_kb = 1024;          // 1 MB
    tight_cfg.flush_threshold_bytes = 64 * 1024; // 64 KB
    tight_cfg.max_ram_bytes = 512 * 1024;      // 512 KB (< 1 MB + 64 KB)
    auto r_tight = s.open(tight_cfg);
    check(!r_tight.ok() && r_tight.status == StoreStatus::ErrorInvalidConfig,
          "max_ram_bytes < sqlite_cache + flush_threshold harus ditolak");
}

// ============================================================================
// 3. Celah Transaksi SQLite: Rollback di tengah loop flush() + Retry
// ============================================================================
void test_sqlite_mid_transaction_rollback_and_retry(const std::filesystem::path& dir) {
    StoreConfig cfg;
    cfg.db_path = (dir / "tx_rollback.sqlite").string();
    cfg.dimension = 4;
    cfg.flush_threshold_ops = 100;

    {
        RagStore s;
        check(s.open(cfg).ok(), "open awal gagal");
        check(s.upsert({"seed", {1, 0, 0, 0}, "awal", {{"tag", "seed"}}}).ok(), "upsert seed gagal");
        check(s.flush().ok(), "flush seed gagal");

        // Trigger membatalkan INSERT INTO entry_metadata SETELAH INSERT INTO entries berhasil!
        exec_sqlite(cfg.db_path,
                    "CREATE TRIGGER fail_on_meta BEFORE INSERT ON entry_metadata "
                    "BEGIN SELECT RAISE(ABORT, 'simulated_metadata_abort'); END;");

        check(s.upsert({"k1", {0, 1, 0, 0}, "teks k1", {{"tag", "v1"}}}).ok(), "upsert k1 gagal");
        check(s.upsert({"k2", {0, 0, 1, 0}, "teks k2", {{"tag", "v2"}}}).ok(), "upsert k2 gagal");

        auto fr = s.flush();
        check(!fr.ok(), "flush harus gagal karena trigger abort");
        check(s.stats().pending_writes == 2, "pending_writes harus tetap terjaga setelah rollback");

        // Pastikan dirty read masih utuh
        check(s.get("k1").ok() && s.get("k2").ok(), "data dirty buffer hilang setelah rollback");

        // Cabut trigger dan retry flush
        exec_sqlite(cfg.db_path, "DROP TRIGGER fail_on_meta;");
        auto retry = s.flush();
        check(retry.ok(), "retry flush setelah rollback gagal: " + retry.error_message);
        check(s.stats().pending_writes == 0, "pending_writes harus 0 setelah retry flush");
        s.close();
    }

    // Reopen dan verifikasi tidak ada silent data loss (akibat UPDATE pada seq hasil rollback)
    RagStore verify;
    check(verify.open(cfg).ok(), "reopen pasca retry gagal");
    check(verify.stats().entry_count == 3, "seharusnya ada 3 entri di disk setelah reopen");
    auto g1 = verify.get("k1");
    auto g2 = verify.get("k2");
    check(g1.ok() && g1.value.text.value_or("") == "teks k1" && g1.value.metadata.at("tag") == "v1",
          "k1 hilang atau korup di disk setelah rollback+retry!");
    check(g2.ok() && g2.value.text.value_or("") == "teks k2" && g2.value.metadata.at("tag") == "v2",
          "k2 hilang atau korup di disk setelah rollback+retry!");
}

// ============================================================================
// 4. Siklus Dirty Buffer Kompleks: insert -> flush -> remove -> upsert(same id) -> search/flush
// ============================================================================
void test_dirty_buffer_lifecycle_edge_cases(const std::filesystem::path& dir) {
    StoreConfig cfg;
    cfg.db_path = (dir / "lifecycle.sqlite").string();
    cfg.dimension = 4;
    cfg.flush_threshold_ops = 100;

    RagStore s;
    check(s.open(cfg).ok(), "open gagal");

    // 1) Insert + Flush
    check(s.upsert({"x1", {1, 0, 0, 0}, "v1", {{"status", "old"}}}).ok(), "upsert v1 gagal");
    check(s.flush().ok(), "flush 1 gagal");

    // 2) Remove lalu re-insert ID yang sama sebelum flush
    check(s.remove("x1").ok(), "remove x1 gagal");
    check(!s.exists("x1").value, "x1 tidak boleh exists setelah remove");
    check(s.upsert({"x1", {0, 1, 0, 0}, "v2", {{"status", "new"}}}).ok(), "re-upsert x1 gagal");

    // Search berfilter di dirty state
    SearchRequest q_old;
    q_old.query_vector = {1, 0, 0, 0};
    q_old.filter.equals("status", "old");
    auto sr_old = s.search(q_old);
    check(sr_old.ok() && sr_old.value.hits.empty(), "filter status=old masih menemukan data terhapus");

    SearchRequest q_new;
    q_new.query_vector = {0, 1, 0, 0};
    q_new.filter.equals("status", "new");
    auto sr_new = s.search(q_new);
    check(sr_new.ok() && sr_new.value.hits.size() == 1 && sr_new.value.hits[0].id == "x1",
          "filter status=new tidak menemukan re-upsert");

    check(s.flush().ok(), "flush 2 gagal");

    // 3) Reopen untuk pastikan versi baru yang bertahan
    s.close();
    check(s.open(cfg).ok(), "reopen gagal");
    auto gx = s.get("x1");
    check(gx.ok() && gx.value.text.value_or("") == "v2" && gx.value.metadata.at("status") == "new",
          "versi v2 tidak tersimpan dengan benar setelah delete+reinsert+flush");
}

// ============================================================================
// 5. Disk FullPolicy::EvictOldest + Konsistensi Persistence setelah Eviksi
// ============================================================================
void test_disk_evict_oldest_persistence(const std::filesystem::path& dir) {
    StoreConfig cfg;
    cfg.db_path = (dir / "evict_disk.sqlite").string();
    cfg.dimension = 4;
    cfg.max_entries = 3;
    cfg.full_policy = FullPolicy::EvictOldest;
    cfg.flush_threshold_ops = 100;

    {
        RagStore s;
        check(s.open(cfg).ok(), "open gagal");
        check(s.upsert({"a", {1, 0, 0, 0}, "A", {}}).ok(), "insert a gagal");
        check(s.upsert({"b", {0, 1, 0, 0}, "B", {}}).ok(), "insert b gagal");
        check(s.upsert({"c", {0, 0, 1, 0}, "C", {}}).ok(), "insert c gagal");
        check(s.flush().ok(), "flush awal gagal");

        // Update "a" supaya LRU-nya berpindah ke belakang -> korban tertua sekarang "b"
        check(s.upsert({"a", {1, 0, 0, 0}, "A2", {}}).ok(), "update a gagal");
        // Insert "d" -> harus meng-evict "b"
        check(s.upsert({"d", {0, 0, 0, 1}, "D", {}}).ok(), "insert d gagal");

        check(!s.exists("b").value, "b seharusnya ter-evict oleh LRU");
        check(s.exists("a").value && s.exists("c").value && s.exists("d").value,
              "a, c, d seharusnya tetap ada");
        check(s.flush().ok(), "flush akhir gagal");
    }

    RagStore verify;
    check(verify.open(cfg).ok(), "reopen gagal");
    check(verify.stats().entry_count == 3, "jumlah entri di disk harus 3");
    check(!verify.exists("b").value, "entri b yang ter-evict masih ada di SQLite!");
    check(verify.get("a").value.text.value_or("") == "A2", "update a tidak tersimpan");
}

// ============================================================================
// 6. EphemeralRam: EvictOldest, Update slot tertua, Oversized Entry, & mlock Arena
// ============================================================================
void test_ephemeral_ram_evict_oldest_and_mlock_audit(const std::filesystem::path&) {
    // A. EvictOldest & perlindungan terhadap single oversized request
    {
        StoreConfig cfg;
        cfg.storage_mode = StorageMode::EphemeralRam;
        cfg.dimension = 4;
        cfg.max_ram_bytes = 32 * 1024;
        cfg.full_policy = FullPolicy::EvictOldest;

        RagStore s;
        check(s.open(cfg).ok(), "open EphemeralRam EvictOldest gagal");

        check(s.upsert({"e1", {1, 0, 0, 0}, std::string(10 * 1024, '1'), {}}).ok(), "insert e1 gagal");
        check(s.upsert({"e2", {0, 1, 0, 0}, std::string(10 * 1024, '2'), {}}).ok(), "insert e2 gagal");

        // Update e1 (slot tertua) dengan ukuran 18 KB -> harus evict e2, BUKAN gagal!
        auto upd = s.upsert({"e1", {1, 0, 0, 0}, std::string(18 * 1024, 'U'), {}});
        check(upd.ok(), "update slot tertua (e1) seharusnya mengevict e2 dan sukses: " + upd.error_message);
        check(!s.exists("e2").value && s.exists("e1").value, "e2 harus ter-evict, e1 tetap ada");

        // Request tunggal > max_ram_bytes (64 KB > 32 KB) -> HARUS gagal tanpa menghapus e1!
        auto too_big = s.upsert({"huge", {0, 0, 1, 0}, std::string(64 * 1024, 'H'), {}});
        check(!too_big.ok() && too_big.status == StoreStatus::ErrorMemoryBudgetExceeded,
              "single oversized entry harus ditolak dengan ErrorMemoryBudgetExceeded");
        check(s.exists("e1").value && s.get("e1").value.text.value().size() == 18 * 1024,
              "single oversized entry yang ditolak TIDAK BOLEH menghapus data lama (e1)!");
    }

    // B. Verifikasi text_arena_ benar-benar ikut di-mlock bila lock_memory=true
    {
        StoreConfig cfg;
        cfg.storage_mode = StorageMode::EphemeralRam;
        cfg.lock_memory = true;
        cfg.strict_mlock = false;
        cfg.dimension = 4;
        cfg.max_ram_bytes = 512 * 1024;

        RagStore s;
        check(s.open(cfg).ok(), "open mlock ephemeral gagal");
        check(s.upsert({"small", {1, 0, 0, 0}, "ok", {}}).ok(), "upsert small gagal");

        const size_t locked_before = s.stats().locked_ram_bytes;
        const bool was_locked = s.stats().memory_locked;

        // Tambahkan 128 KB text ke arena (vektor hanya bertambah 16 byte)
        check(s.upsert({"big", {0, 1, 0, 0}, std::string(128 * 1024, 'S'), {}}).ok(),
              "upsert big text ke arena gagal");

        const auto st = s.stats();
        if (st.memory_locked) {
            check(was_locked, "status memory_locked tidak konsisten");
            check(st.locked_ram_bytes >= locked_before + 128 * 1024,
                  "text_arena_ tidak ikut ter-mlock! locked_ram_bytes tidak bertambah >= 128KB");
        }
    }
}

// ============================================================================
// 7. Numerical Edge Cases, NaN/Inf, Zero Vector, Float16/Int8 Extreme, SQLi Strings
// ============================================================================
void test_adversarial_inputs_and_numerical_safety(const std::filesystem::path& dir) {
    const std::vector<VectorPrecision> precs = {
        VectorPrecision::Float32, VectorPrecision::Float16, VectorPrecision::Int8
    };
    const std::vector<DistanceMetric> metrics = {
        DistanceMetric::Cosine, DistanceMetric::DotProduct, DistanceMetric::Euclidean
    };

    for (size_t p = 0; p < precs.size(); ++p) {
        for (size_t m = 0; m < metrics.size(); ++m) {
            StoreConfig cfg;
            cfg.db_path = (dir / ("num_" + std::to_string(p) + "_" + std::to_string(m) + ".sqlite")).string();
            cfg.dimension = 4;
            cfg.precision = precs[p];
            cfg.metric = metrics[m];

            RagStore s;
            check(s.open(cfg).ok(), "open numeric test gagal");

            // Reject NaN / Inf / empty
            check(!s.upsert({"nan", {std::numeric_limits<float>::quiet_NaN(), 0, 0, 0}, "x", {}}).ok(),
                  "NaN embedding harus ditolak");
            check(!s.upsert({"inf", {std::numeric_limits<float>::infinity(), 0, 0, 0}, "x", {}}).ok(),
                  "Inf embedding harus ditolak");
            check(!s.upsert({"empty", {}, "x", {}}).ok(),
                  "Empty embedding harus ditolak");

            // Zero vector + extreme normal values + SQL-injection-like metadata/id
            check(s.upsert({"zero' OR 1=1;--", {0.0f, 0.0f, 0.0f, 0.0f}, "line1\nline2\"'",
                            {{"k'\"", "v%'; DROP TABLE entries;--"}, {"empty_val", ""}}}).ok(),
                  "insert zero vector & karakter khusus gagal");
            check(s.upsert({"large", {100000.0f, -100000.0f, 1e-6f, -1e-6f}, std::nullopt,
                            {{"kind", "extreme"}}}).ok(),
                  "insert extreme vector gagal");

            check(s.flush().ok(), "flush numeric test gagal");

            // Search dengan zero vector — skor tidak boleh NaN atau Inf
            SearchRequest q_zero;
            q_zero.query_vector = {0.0f, 0.0f, 0.0f, 0.0f};
            q_zero.top_k = 5;
            auto sz = s.search(q_zero);
            check(sz.ok() && sz.value.hits.size() == 2, "search zero vector gagal");
            for (const auto& h : sz.value.hits) {
                check(std::isfinite(h.score), "score tidak finite pada search zero vector");
            }

            // Search dengan query normal terhadap zero & extreme vector
            SearchRequest q_norm;
            q_norm.query_vector = {1.0f, -1.0f, 0.0f, 0.0f};
            q_norm.top_k = 5;
            auto sn = s.search(q_norm);
            check(sn.ok() && sn.value.hits.size() == 2, "search normal gagal");
            for (const auto& h : sn.value.hits) {
                check(std::isfinite(h.score), "score tidak finite pada extreme vector");
            }

            // Filter dengan karakter SQLi
            MetadataFilter f;
            f.equals("k'\"", "v%'; DROP TABLE entries;--");
            auto found = s.find_by_metadata(f);
            check(found.ok() && found.value.size() == 1 && found.value[0].id == "zero' OR 1=1;--",
                  "find_by_metadata dengan karakter khusus/SQLi gagal");
        }
    }
}

// ============================================================================
// 8. Batch Upsert Parsial, Pagination, Remove by Filter, & Validasi Input
// ============================================================================
void test_batch_partial_errors_and_pagination(const std::filesystem::path& dir) {
    StoreConfig cfg;
    cfg.db_path = (dir / "batch_pag.sqlite").string();
    cfg.dimension = 3;

    RagStore s;
    check(s.open(cfg).ok(), "open gagal");

    BatchUpsertRequest empty_batch;
    check(!s.upsert_batch(empty_batch).ok(), "batch kosong harus ditolak");

    BatchUpsertRequest batch;
    batch.requests.push_back({"b1", {1, 0, 0}, "satu", {{"grp", "x"}}});
    batch.requests.push_back({"bad_dim", {1, 0}, "salah", {{"grp", "x"}}});
    batch.requests.push_back({"bad_nan", {NAN, 0, 0}, "nan", {{"grp", "x"}}});
    batch.requests.push_back({"b2", {0, 1, 0}, "dua", {{"grp", "x"}}});
    batch.requests.push_back({"b3", {0, 0, 1}, "tiga", {{"grp", "y"}}});

    auto bres = s.upsert_batch(batch);
    check(bres.ok(), "upsert_batch campuran seharusnya tetap return Success dengan status per-item");
    check(bres.value.successful_count() == 3 && bres.value.failed_count() == 2,
          "jumlah item sukses/gagal di upsert_batch tidak sesuai");
    check(bres.value.items[1].status == StoreStatus::ErrorDimensionMismatch, "status item 1 salah");
    check(bres.value.items[2].status == StoreStatus::ErrorInvalidConfig, "status item 2 salah");

    // Pagination find_by_metadata
    MetadataFilter all_x;
    all_x.equals("grp", "x");
    auto p0 = s.find_by_metadata(all_x, 1, 0);
    auto p1 = s.find_by_metadata(all_x, 1, 1);
    auto p2 = s.find_by_metadata(all_x, 1, 5);
    auto p_lim0 = s.find_by_metadata(all_x, 0, 0);
    check(p0.ok() && p0.value.size() == 1 && p1.ok() && p1.value.size() == 1 &&
              p0.value[0].id != p1.value[0].id,
          "pagination offset/limit bermasalah");
    check(p2.ok() && p2.value.empty(), "offset melebihi jumlah hasil harus kosong");
    check(p_lim0.ok() && p_lim0.value.empty(), "limit=0 harus mengembalikan kosong");

    // remove_by_filter dengan filter kosong harus ditolak
    MetadataFilter empty_filter;
    auto bad_rm = s.remove_by_filter(empty_filter);
    check(!bad_rm.ok() && bad_rm.status == StoreStatus::ErrorInvalidConfig,
          "remove_by_filter dengan filter kosong harus ditolak");

    auto rm_x = s.remove_by_filter(all_x);
    check(rm_x.ok() && rm_x.value == 2, "remove_by_filter harus menghapus tepat 2 entri");
    check(s.stats().entry_count == 1 && s.exists("b3").value, "hanya b3 yang boleh tersisa");
}

// ============================================================================
// 9. RagStoreManager: Self-Evict / Use-After-Free Regression (Idle Oversized Store)
// ============================================================================
void test_manager_acquire_idle_oversized_no_uaf(const std::filesystem::path& dir) {
    ManagerConfig mcfg;
    mcfg.max_total_ram_bytes = 20ull * 1024ull * 1024ull;
    mcfg.flush_on_evict = true;

    RagStoreManager mgr;
    check(mgr.configure(mcfg).ok(), "configure awal gagal");

    StoreConfig scfg;
    scfg.db_path = (dir / "oversized.sqlite").string();
    scfg.dimension = 64;
    scfg.sqlite_cache_kb = 1024;
    scfg.flush_threshold_bytes = 512 * 1024;
    scfg.max_ram_bytes = 4 * 1024 * 1024;

    {
        auto l1 = mgr.acquire("s1", scfg);
        check(l1.ok(), "acquire s1 gagal");
        check(l1.value->upsert({"k1", std::vector<float>(64, 1.0f), "hello", {}}).ok(), "upsert gagal");
    } // lease dilepas -> s1 sekarang idle (active_leases == 0)

    // Perkecil anggaran RAM manager agar s1 melebihi max_total_ram_bytes
    mcfg.max_total_ram_bytes = 128 * 1024;
    check(mgr.configure(mcfg).ok(), "reconfigure gagal");

    // Acquire s1 lagi -> TIDAK BOLEH self-evict lalu UAF atau return closed lease!
    auto l2 = mgr.acquire("s1", scfg);
    check(l2.ok(), "acquire ulang s1 gagal: " + l2.error_message);
    check(l2.value.get() != nullptr && l2.value->is_open(),
          "BUG-1 REGRESI: StoreLease menunjuk ke RagStore yang sudah closed!");
    check(mgr.is_active("s1"), "BUG-1 REGRESI: s1 terhapus dari daftar active stores saat di-acquire!");

    auto g = l2.value->get("k1");
    check(g.ok() && g.value.text.value_or("") == "hello", "gagal membaca dari lease s1");
}

// ============================================================================
// 10. Multi-Threaded Stress Test (Single Store Concurrent R/W + Manager Concurrent Ops)
// ============================================================================
void test_concurrency_and_thread_safety(const std::filesystem::path& dir) {
    // A. Concurrent readers + writers pada 1 RagStore
    {
        StoreConfig cfg;
        cfg.db_path = (dir / "mt_store.sqlite").string();
        cfg.dimension = 8;
        cfg.flush_threshold_ops = 16;

        RagStore store;
        check(store.open(cfg).ok(), "open mt_store gagal");

        std::atomic<bool> failed{false};
        std::string fail_msg;
        std::mutex msg_mu;
        auto record_fail = [&](const std::string& m) {
            std::lock_guard<std::mutex> lk(msg_mu);
            if (!failed.exchange(true)) fail_msg = m;
        };

        std::vector<std::thread> threads;
        for (int w = 0; w < 3; ++w) {
            threads.emplace_back([&, w]() {
                std::mt19937 rng(static_cast<uint32_t>(w + 1));
                for (int i = 0; i < 60 && !failed.load(); ++i) {
                    const std::string id = "id_" + std::to_string((w * 20) + (i % 25));
                    std::vector<float> vec(8, 0.1f * static_cast<float>((i % 7) + 1));
                    auto ur = store.upsert({id, vec, "payload_" + std::to_string(i), {{"w", std::to_string(w)}}});
                    if (!ur.ok()) {
                        record_fail("concurrent upsert gagal: " + ur.error_message);
                        return;
                    }
                    if (i % 17 == 0) {
                        auto rr = store.remove(id);
                        if (!rr.ok()) {
                            record_fail("concurrent remove gagal: " + rr.error_message);
                            return;
                        }
                    }
                }
            });
        }

        for (int r = 0; r < 3; ++r) {
            threads.emplace_back([&]() {
                for (int i = 0; i < 80 && !failed.load(); ++i) {
                    SearchRequest q;
                    q.query_vector = std::vector<float>(8, 1.0f);
                    q.top_k = 5;
                    auto sr = store.search(q);
                    if (!sr.ok()) {
                        record_fail("concurrent search gagal: " + sr.error_message);
                        return;
                    }
                    (void)store.stats();
                }
            });
        }

        for (auto& t : threads) t.join();
        check(!failed.load(), fail_msg);
        check(store.flush().ok(), "flush pasca concurrency gagal");
    }

    // B. Concurrent RagStoreManager acquire / flush_all / configure / shutdown
    {
        ManagerConfig mcfg;
        mcfg.max_total_ram_bytes = 8 * 1024 * 1024;
        RagStoreManager mgr;
        check(mgr.configure(mcfg).ok(), "configure gagal");

        std::atomic<bool> failed{false};
        std::vector<std::thread> workers;
        for (int t = 0; t < 4; ++t) {
            workers.emplace_back([&, t]() {
                for (int iter = 0; iter < 20 && !failed.load(); ++iter) {
                    const int idx = (t + iter) % 3;
                    StoreConfig scfg;
                    scfg.db_path = (dir / ("mgr_mt_" + std::to_string(idx) + ".sqlite")).string();
                    scfg.dimension = 4;
                    scfg.sqlite_cache_kb = 256;
                    scfg.flush_threshold_bytes = 64 * 1024;
                    scfg.max_ram_bytes = 2 * 1024 * 1024;

                    auto lease = mgr.acquire("store_" + std::to_string(idx), scfg);
                    if (!lease.ok()) {
                        if (lease.status != StoreStatus::ErrorMemoryBudgetExceeded &&
                            lease.status != StoreStatus::ErrorBusy) {
                            failed.store(true);
                        }
                        continue;
                    }
                    (void)lease.value->upsert({"k_" + std::to_string(iter), {1, 0, 0, 0}, "ok", {}});
                }
            });
        }
        std::thread flusher([&]() {
            for (int i = 0; i < 15; ++i) {
                (void)mgr.flush_all();
                (void)mgr.active_store_ids();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });

        for (auto& w : workers) w.join();
        flusher.join();
        check(!failed.load(), "concurrent RagStoreManager worker mengalami error tak terduga");
        mgr.shutdown();
    }
}

// ============================================================================
// 11. Open In-Memory Helper & State Validation Ketika Store Belum Dibuka
// ============================================================================

void test_not_open_guards_and_open_in_memory(const std::filesystem::path&) {
    RagStore s;
    check(!s.is_open(), "store baru seharusnya belum open");

    // 1) stats() sebelum open() tidak boleh crash
    {
        const auto st = s.stats();
        check(st.entry_count == 0 && st.estimated_ram_bytes == 0 &&
              st.locked_ram_bytes == 0 && !st.memory_locked,
              "stats() sebelum open harus aman dan bernilai nol");
    }

    // 2) stats() setelah open() gagal pada validasi awal tidak boleh crash
    {
        StoreConfig bad_cfg;
        bad_cfg.storage_mode = StorageMode::Disk;
        bad_cfg.db_path = "relative/path.sqlite";
        auto r = s.open(bad_cfg);
        check(!r.ok() && r.status == StoreStatus::ErrorInvalidConfig, "open path relatif harus gagal");

        const auto st = s.stats();
        check(st.entry_count == 0 && st.estimated_ram_bytes == 0,
              "stats() setelah open() gagal harus aman dan bernilai nol");
    }

    check(s.flush().status == StoreStatus::ErrorNotOpen, "flush sebelum open harus ErrorNotOpen");
    check(s.upsert({"1", {1, 0}, "a", {}}).status == StoreStatus::ErrorNotOpen, "upsert sebelum open");
    check(s.get("1").status == StoreStatus::ErrorNotOpen, "get sebelum open");
    check(s.remove("1").status == StoreStatus::ErrorNotOpen, "remove sebelum open");
    check(s.search({{1, 0}, 1}).status == StoreStatus::ErrorNotOpen, "search sebelum open");
    check(s.clear().status == StoreStatus::ErrorNotOpen, "clear sebelum open");

    StoreConfig mem_cfg;
    mem_cfg.db_path = "/tidak/akan/dipakai.sqlite"; // open_in_memory harus memaksa EphemeralRam
    mem_cfg.dimension = 2;
    check(s.open_in_memory(mem_cfg).ok(), "open_in_memory gagal");
    check(s.stats().storage_mode == StorageMode::EphemeralRam,
          "open_in_memory harus memaksa storage_mode=EphemeralRam");
    check(s.upsert({"m", {1, 0}, "ram", {}}).ok(), "upsert di open_in_memory gagal");
    check(s.get("m").value.text.value_or("") == "ram", "get di open_in_memory gagal");

    // 3) stats() setelah close() tidak boleh crash dan RAM/entry harus kembali 0
    s.close();
    {
        const auto st = s.stats();
        check(st.entry_count == 0 && st.estimated_ram_bytes == 0 &&
              st.locked_ram_bytes == 0 && !st.memory_locked,
              "stats() setelah close() harus kembali nol");
    }
}

// ============================================================================
// 12. Auto-Generate ID (request.id kosong) pada Mode Disk & Batch
// ============================================================================
void test_disk_autogenerated_ids_persistence(const std::filesystem::path& dir) {
    StoreConfig cfg;
    cfg.db_path = (dir / "auto_ids.sqlite").string();
    cfg.dimension = 4;
    cfg.flush_threshold_ops = 100;

    std::vector<std::string> ids;
    {
        RagStore s;
        check(s.open(cfg).ok(), "open gagal");

        auto u1 = s.upsert({"", {1, 0, 0, 0}, "auto satu", {{"k", "1"}}});
        auto u2 = s.upsert({"", {0, 1, 0, 0}, "auto dua", {{"k", "2"}}});
        auto u3 = s.upsert({"", {0, 0, 1, 0}, "auto tiga", {{"k", "3"}}});
        check(u1.ok() && u2.ok() && u3.ok(), "auto-id upsert gagal");
        check(!u1.value.id.empty() && !u2.value.id.empty() && !u3.value.id.empty(),
              "auto-id tidak boleh kosong");
        check(u1.value.id != u2.value.id && u2.value.id != u3.value.id,
              "auto-id harus unik");

        BatchUpsertRequest batch;
        batch.requests.push_back({"", {0, 0, 0, 1}, "auto empat", {{"k", "4"}}});
        batch.requests.push_back({"", {0.5f, 0.5f, 0, 0}, "auto lima", {{"k", "5"}}});
        auto bres = s.upsert_batch(batch);
        check(bres.ok() && bres.value.successful_count() == 2, "batch auto-id gagal");

        const std::string id4 = bres.value.items[0].id;
        const std::string id5 = bres.value.items[1].id;
        check(!id4.empty() && !id5.empty() && id4 != id5,
              "batch auto-id harus non-empty dan unik");

        const auto dirty_u1 = s.get(u1.value.id);
        const auto dirty_u2 = s.get(u2.value.id);
        const auto dirty_id4 = s.get(id4);
        const auto dirty_id5 = s.get(id5);
        check(dirty_u1.ok() && dirty_u1.value.text.value_or("") == "auto satu",
              "dirty get u1 salah");
        check(dirty_u2.ok() && dirty_u2.value.text.value_or("") == "auto dua",
              "dirty get u2 salah");
        check(dirty_id4.ok() && dirty_id4.value.text.value_or("") == "auto empat",
              "dirty get id4 salah");
        check(dirty_id5.ok() && dirty_id5.value.text.value_or("") == "auto lima",
              "dirty get id5 salah");

        auto rm = s.remove(u2.value.id);
        check(rm.ok() && rm.value, "remove auto-id gagal");
        check(s.flush().ok(), "flush pertama auto-id gagal");

        auto u6 = s.upsert({"", {0, 0.5f, 0.5f, 0}, "auto enam", {{"k", "6"}}});
        check(u6.ok() && !u6.value.id.empty(), "upsert auto-id pasca flush gagal");
        check(s.flush().ok(), "flush kedua auto-id gagal");

        ids = {u1.value.id, u3.value.id, id4, id5, u6.value.id};
        s.close();
    }

    RagStore reopen;
    check(reopen.open(cfg).ok(), "reopen gagal");
    check(reopen.stats().entry_count == 5,
          "seharusnya ada tepat 5 entri di SQLite setelah penghapusan dan insert");
    const std::vector<std::string> expected_texts = {
        "auto satu", "auto tiga", "auto empat", "auto lima", "auto enam"};
    for (size_t i = 0; i < ids.size(); ++i) {
        const auto record = reopen.get(ids[i]);
        check(record.ok() && record.value.text.value_or("") == expected_texts[i],
              "record auto-id hilang/salah setelah reopen: " + ids[i]);
    }

    auto u7 = reopen.upsert({"", {1, 1, 1, 1}, "auto tujuh", {{"k", "7"}}});
    check(u7.ok() && !u7.value.id.empty(), "auto-id setelah reopen gagal: " + u7.error_message);
    check(reopen.flush().ok(), "flush auto-id setelah reopen gagal");
    check(reopen.stats().entry_count == 6,
          "entry_count setelah reopen+auto-id harus 6");
    const auto record7 = reopen.get(u7.value.id);
    check(record7.ok() && record7.value.text.value_or("") == "auto tujuh",
          "record auto-id setelah reopen tidak tersimpan");
}

// ============================================================================
// 13. EphemeralRam: Reject Policy, No Self-Evict on Insert, & Atomic Reject
// ============================================================================
void test_ephemeral_ram_reject_and_no_self_evict_insert(const std::filesystem::path&) {
    {
        StoreConfig cfg;
        cfg.storage_mode = StorageMode::EphemeralRam;
        cfg.dimension = 4;
        cfg.max_ram_bytes = 16 * 1024;
        cfg.full_policy = FullPolicy::EvictOldest;

        RagStore s;
        check(s.open(cfg).ok(), "open gagal");
        check(s.upsert({"old", {1, 0, 0, 0}, std::string(5000, 'o'), {}}).ok(),
              "insert old gagal");
        const auto removed = s.remove("old");
        check(removed.ok() && removed.value, "remove old gagal");
        check(s.stats().entry_count == 0, "entry_count harus 0");

        auto ins = s.upsert({"fresh", {0, 1, 0, 0}, std::string(16000, 'f'), {}});
        check(ins.ok() && ins.value.inserted, "insert pasca remove gagal: " + ins.error_message);
        check(s.stats().entry_count == 1, "entry_count harus 1 setelah insert pasca remove");
        const auto exists = s.exists("fresh");
        check(exists.ok() && exists.value, "fresh hilang (self-evicted zombie slot!)");
        const auto fresh = s.get("fresh");
        check(fresh.ok() && fresh.value.text.value_or("").size() == 16000,
              "payload fresh rusak/hilang");
    }

    {
        StoreConfig cfg;
        cfg.storage_mode = StorageMode::EphemeralRam;
        cfg.dimension = 4;
        cfg.max_ram_bytes = 24 * 1024;
        cfg.full_policy = FullPolicy::Reject;

        RagStore s;
        check(s.open(cfg).ok(), "open Reject gagal");
        check(s.upsert({"k1", {1, 0, 0, 0}, std::string(9000, '1'), {}}).ok(),
              "insert k1 gagal");
        check(s.upsert({"k2", {0, 1, 0, 0}, std::string(9000, '2'), {}}).ok(),
              "insert k2 gagal");

        auto rejected = s.upsert({"k3", {0, 0, 1, 0}, std::string(9000, '3'), {}});
        check(!rejected.ok() && rejected.status == StoreStatus::ErrorMemoryBudgetExceeded,
              "FullPolicy::Reject harus menolak entry ke-3, bukan meng-evict k1");
        check(s.stats().entry_count == 2, "entry_count harus tetap 2");
        const auto k1_exists = s.exists("k1");
        const auto k2_exists = s.exists("k2");
        const auto k3_exists = s.exists("k3");
        check(k1_exists.ok() && k1_exists.value &&
              k2_exists.ok() && k2_exists.value &&
              k3_exists.ok() && !k3_exists.value,
              "k1 atau k2 terhapus secara diam-diam saat FullPolicy::Reject!");
    }

    {
        StoreConfig cfg;
        cfg.storage_mode = StorageMode::EphemeralRam;
        cfg.dimension = 4;
        cfg.max_ram_bytes = 32 * 1024;
        cfg.full_policy = FullPolicy::EvictOldest;

        RagStore s;
        check(s.open(cfg).ok(), "open EvictOldest gagal");
        check(s.upsert({"e1", {1, 0, 0, 0}, std::string(10 * 1024, '1'), {}}).ok(),
              "insert e1 gagal");
        check(s.upsert({"e2", {0, 1, 0, 0}, std::string(10 * 1024, '2'), {}}).ok(),
              "insert e2 gagal");

        auto update = s.upsert({"e1", {1, 0, 0, 0}, std::string(25 * 1024, 'X'), {}});
        check(!update.ok() && update.status == StoreStatus::ErrorMemoryBudgetExceeded,
              "update oversized harus ditolak");
        const auto e1_exists = s.exists("e1");
        const auto e2_exists = s.exists("e2");
        check(e1_exists.ok() && e1_exists.value && e2_exists.ok() && e2_exists.value,
              "update yang gagal tidak boleh menghapus e2!");
        const auto e1 = s.get("e1");
        check(e1.ok() && e1.value.text.value_or("").size() == 10 * 1024,
              "isi e1 harus tetap utuh");
    }
}

// ============================================================================
// 14. Auto-Lock fixed_overhead Consistency & Manager Shutdown Serialization
// ============================================================================
void test_autolock_overhead_and_manager_shutdown_race(const std::filesystem::path& dir) {
    {
        StoreConfig bad;
        bad.db_path = (dir / "bad_dim0_budget.sqlite").string();
        bad.dimension = 0;
        bad.sqlite_cache_kb = 512;
        bad.flush_threshold_bytes = 64 * 1024;
        bad.max_ram_bytes = 576 * 1024;

        RagStore s;
        const auto opened = s.open(bad);
        check(!opened.ok() && opened.status == StoreStatus::ErrorInvalidConfig,
              "dimension=0 dengan max_ram_bytes <= overhead harus ditolak di open()");
    }

    {
        StoreConfig cfg;
        cfg.db_path = (dir / "dim0_consistent.sqlite").string();
        cfg.dimension = 0;
        cfg.precision = VectorPrecision::Float32;
        cfg.sqlite_cache_kb = 128;
        cfg.flush_threshold_bytes = 64 * 1024;
        cfg.max_ram_bytes = 256 * 1024;

        size_t max_entries_first_open = 0;
        {
            RagStore s;
            check(s.open(cfg).ok(), "open dim0_consistent gagal");
            check(s.upsert({"k1", {1, 0, 0, 0}, "a", {}}).ok(), "upsert pertama gagal");
            max_entries_first_open = s.stats().max_entries;
            check(max_entries_first_open == (64ull * 1024ull) / (16 + 128),
                  "max_entries auto-lock tidak memperhitungkan fixed_overhead");
            check(s.flush().ok(), "flush gagal");
        }

        RagStore reopen;
        check(reopen.open(cfg).ok(), "reopen dim0_consistent gagal");
        check(reopen.stats().max_entries == max_entries_first_open,
              "max_entries setelah reopen berbeda dari saat auto-lock!");
    }

    {
        RagStoreManager mgr;
        ManagerConfig mcfg;
        mcfg.max_total_ram_bytes = 8 * 1024 * 1024;
        mcfg.flush_on_evict = true;
        check(mgr.configure(mcfg).ok(), "configure gagal");

        StoreConfig scfg;
        scfg.db_path = (dir / "shutdown_race.sqlite").string();
        scfg.dimension = 4;
        scfg.sqlite_cache_kb = 128;
        scfg.flush_threshold_bytes = 64 * 1024;
        scfg.max_ram_bytes = 1024 * 1024;

        std::atomic<bool> failed{false};
        for (int round = 0; round < 10 && !failed.load(); ++round) {
            {
                auto lease = mgr.acquire("shared", scfg);
                check(lease.ok(), "acquire awal gagal");
                check(lease.value->upsert(
                          {"k_" + std::to_string(round), {1, 0, 0, 0}, "v", {}}).ok(),
                      "upsert gagal");
            }

            std::thread shutdown_thread([&]() { mgr.shutdown(); });
            std::thread reconfigure_thread([&]() {
                if (!mgr.configure(mcfg).ok()) {
                    failed.store(true);
                    return;
                }
                auto lease = mgr.acquire("shared", scfg);
                if (!lease.ok() && lease.status != StoreStatus::ErrorShutdown) {
                    failed.store(true);
                }
            });
            shutdown_thread.join();
            reconfigure_thread.join();
            check(mgr.configure(mcfg).ok(), "reconfigure antar round gagal");
        }
        check(!failed.load(), "race pada shutdown() + configure()/acquire()");
        mgr.shutdown();
    }
}

} // namespace

int main() {
    struct TestCase {
        const char* name;
        std::function<void(const std::filesystem::path&)> fn;
    };

    const std::vector<TestCase> suite = {
        {"1. Usability: auto-lock dim=0, nested dir, auto_flush_on_close, clear()", test_usability_autolock_nested_dir_and_clear},
        {"2. Error safety: open(json_path), slash path, RAM < overhead",            test_open_json_exception_safety_and_bad_paths},
        {"3. SQLite tx: rollback di tengah flush() & retry tanpa data loss",         test_sqlite_mid_transaction_rollback_and_retry},
        {"4. Dirty buffer lifecycle: flush -> remove -> re-upsert -> search/flush",  test_dirty_buffer_lifecycle_edge_cases},
        {"5. Disk FullPolicy::EvictOldest konsisten hingga ke SQLite reopen",        test_disk_evict_oldest_persistence},
        {"6. EphemeralRam: EvictOldest, oversized guard, & mlock text_arena_",       test_ephemeral_ram_evict_oldest_and_mlock_audit},
        {"7. Adversarial: NaN/Inf, zero-vector, extreme values, SQLi strings",       test_adversarial_inputs_and_numerical_safety},
        {"8. Batch partial errors, pagination, remove_by_filter, input guards",      test_batch_partial_errors_and_pagination},
        {"9. RagStoreManager: idle oversized store acquire (no self-evict UAF)",     test_manager_acquire_idle_oversized_no_uaf},
        {"10. Concurrency: multi-thread R/W RagStore & RagStoreManager",             test_concurrency_and_thread_safety},
        {"11. Guards: ErrorNotOpen & open_in_memory()",                              test_not_open_guards_and_open_in_memory},
        {"12. Disk auto-generated IDs (upsert, batch, remove, multi-flush, reopen)", test_disk_autogenerated_ids_persistence},
        {"13. EphemeralRam: Reject policy, no self-evict on insert, & atomic reject", test_ephemeral_ram_reject_and_no_self_evict_insert},
        {"14. Auto-lock fixed_overhead consistency & manager shutdown sync",          test_autolock_overhead_and_manager_shutdown_race},
    };

    TempDirGuard root("rag-store-audit");
    size_t passed = 0;
    size_t failed = 0;

    std::cout << "=== RAG-STORE AUDIT & BUG-HUNTING SUITE ===\n";
    for (size_t i = 0; i < suite.size(); ++i) {
        const auto case_dir = root.path / ("case_" + std::to_string(i + 1));
        std::filesystem::create_directories(case_dir);
        try {
            suite[i].fn(case_dir);
            std::cout << "[PASS] " << suite[i].name << "\n";
            ++passed;
        } catch (const std::exception& e) {
            std::cout << "[FAIL] " << suite[i].name << "\n       -> " << e.what() << "\n";
            ++failed;
        } catch (...) {
            std::cout << "[FAIL] " << suite[i].name << "\n       -> unknown exception\n";
            ++failed;
        }
    }

    std::cout << "===========================================\n";
    std::cout << "Ringkasan: " << passed << " PASS, " << failed << " FAIL (Total " << suite.size() << ")\n";
    return failed == 0 ? 0 : 1;
}
