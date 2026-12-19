#include "test_helpers.hpp"

namespace {

void test_crud_and_lazy_persistence(const std::filesystem::path& dir) {
    std::cout << "[1/10] CRUD, optional text, & lazy persistence...\n";

    StoreConfig cfg;
    cfg.db_path = (dir / "crud.sqlite").string();
    cfg.dimension = 4;
    cfg.flush_threshold_ops = 100;
    cfg.auto_flush_on_close = false;

    {
        RagStore s;
        require(s.open(cfg).ok(), "open gagal");

        UpsertRequest r1;
        r1.id = "r1";
        r1.embedding = {1.0f, 0.0f, 0.0f, 0.0f};
        r1.text = "Dokumen pertama";
        r1.metadata = {{"type", "doc"}, {"lang", "id"}};
        auto u1 = s.upsert(r1);
        require(u1.ok() && u1.value.inserted, "insert r1 gagal");

        UpsertRequest r2;
        r2.id = "r2";
        r2.embedding = {0.0f, 1.0f, 0.0f, 0.0f};
        r2.metadata = {{"type", "memory"}};
        auto u2 = s.upsert(r2);
        require(u2.ok() && u2.value.inserted, "insert r2 gagal");

        require(s.stats().pending_writes == 2, "harus masih di dirty buffer");
        auto g2 = s.get("r2");
        require(g2.ok() && !g2.value.text.has_value(), "r2 harus tanpa text");

        require(s.flush().ok(), "flush gagal");
        require(s.stats().pending_writes == 0, "pending_writes harus 0 setelah flush");
        s.close();
    }

    {
        RagStore s;
        require(s.open(cfg).ok(), "reopen gagal");
        require(s.stats().entry_count == 2, "jumlah entri harus 2");
        auto g1 = s.get("r1", true);
        require(g1.ok() && g1.value.text.value() == "Dokumen pertama", "r1 tidak sesuai");
        require(g1.value.embedding.size() == 4, "embedding tidak termuat");
    }
}

void test_metadata_filter_and_dirty_read(const std::filesystem::path& dir) {
    std::cout << "[3/10] MetadataFilter + dirty buffer consistency...\n";
    StoreConfig cfg;
    cfg.db_path = (dir / "filter.sqlite").string();
    cfg.dimension = 3;
    cfg.flush_threshold_ops = 100;

    RagStore s;
    require(s.open(cfg).ok(), "open gagal");

    s.upsert({"committed_1", {1, 0, 0}, "C1", {{"topic", "cpp"}, {"lang", "id"}}});
    s.upsert({"committed_2", {0.9f, 0.1f, 0}, "C2", {{"topic", "rust"}, {"lang", "en"}}});
    require(s.flush().ok(), "flush gagal");

    s.upsert({"dirty_1", {0.8f, 0.2f, 0}, "D1", {{"topic", "cpp"}, {"lang", "en"}}});
    s.remove("committed_1");

    SearchRequest q;
    q.query_vector = {1, 0, 0};
    q.top_k = 5;
    q.filter.equals("topic", "cpp").in("lang", {"id", "en"});

    auto res = s.search(q);
    require(res.ok(), "search berfilter gagal");
    require(res.value.hits.size() == 1 && res.value.hits[0].id == "dirty_1",
            "hasil filter dirty/delete tidak konsisten");
}

void test_pola_b_reject_on_full(const std::filesystem::path& dir) {
    std::cout << "[4/10] Pola B FullPolicy::Reject & space/dim guards...\n";
    StoreConfig cfg;
    cfg.db_path = (dir / "full.sqlite").string();
    cfg.dimension = 4;
    cfg.max_entries = 2;
    cfg.full_policy = FullPolicy::Reject;
    cfg.space_id = "embed-model-v1";

    RagStore s;
    require(s.open(cfg).ok(), "open gagal");
    require(s.upsert({"1", {1, 0, 0, 0}, "1", {}}).ok(), "insert 1 gagal");
    require(s.upsert({"2", {0, 1, 0, 0}, "2", {}}).ok(), "insert 2 gagal");

    auto full_res = s.upsert({"3", {0, 0, 1, 0}, "3", {}});
    require(!full_res.ok() && full_res.status == StoreStatus::ErrorDatabaseFull,
            "harus mengembalikan ErrorDatabaseFull");

    require(s.upsert({"1", {1, 1, 0, 0}, "1-upd", {}}).ok(), "update ID lama gagal");

    auto bad_dim = s.upsert({"1", {1, 0}, "bad", {}});
    require(!bad_dim.ok() && bad_dim.status == StoreStatus::ErrorDimensionMismatch,
            "harus menolak dimensi salah");
    s.close();

    cfg.space_id = "embed-model-v2";
    auto bad_space = s.open(cfg);
    require(!bad_space.ok() && bad_space.status == StoreStatus::ErrorSpaceMismatch,
            "harus menolak space_id berbeda");
}

void test_created_at_consistent_on_update(const std::filesystem::path& dir) {
    std::cout << "[9/10] Konsistensi created_at saat update sebelum & sesudah flush...\n";
    StoreConfig cfg;
    cfg.db_path = (dir / "timestamps.sqlite").string();
    cfg.dimension = 4;
    cfg.flush_threshold_ops = 100;

    int64_t original_created_at = 0;
    {
        RagStore s;
        require(s.open(cfg).ok(), "open gagal");
        require(s.upsert({"item1", {1, 0, 0, 0}, "v1", {{"ver", "1"}}}).ok(), "insert gagal");
        require(s.flush().ok(), "flush gagal");

        auto g1 = s.get("item1");
        require(g1.ok(), "get v1 gagal");
        original_created_at = g1.value.created_at;
        require(original_created_at > 0, "created_at harus > 0");

        std::this_thread::sleep_for(std::chrono::milliseconds(10));

        require(s.upsert({"item1", {0, 1, 0, 0}, "v2", {{"ver", "2"}}}).ok(), "update gagal");

        auto g_dirty = s.get("item1");
        require(g_dirty.ok(), "get dirty v2 gagal");
        require(g_dirty.value.created_at == original_created_at,
                "created_at sebelum flush berubah saat update");
        require(g_dirty.value.updated_at > original_created_at,
                "updated_at harus lebih baru dari created_at");

        require(s.flush().ok(), "flush v2 gagal");

        auto g_flushed = s.get("item1");
        require(g_flushed.ok(), "get flushed v2 gagal");
        require(g_flushed.value.created_at == original_created_at,
                "created_at sesudah flush tidak konsisten");
        require(g_flushed.value.updated_at == g_dirty.value.updated_at,
                "updated_at sesudah flush berubah");
    }

    RagStore reopen;
    require(reopen.open(cfg).ok(), "reopen gagal");
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    require(reopen.upsert({"item1", {0, 0, 1, 0}, "v3", {}}).ok(), "update pasca reopen gagal");
    auto g_reopen = reopen.get("item1");
    require(g_reopen.ok() && g_reopen.value.created_at == original_created_at,
            "created_at setelah reopen + update tidak konsisten");
}

void test_corrupt_meta_and_sqlite_row_error(const std::filesystem::path& dir) {
    std::cout << "[10/10] Penanganan store_meta korup & error sqlite3_step...\n";
    StoreConfig cfg;
    cfg.db_path = (dir / "corrupt_dim.sqlite").string();
    cfg.dimension = 4;

    {
        RagStore s;
        require(s.open(cfg).ok(), "open awal gagal");
        require(s.upsert({"x", {1, 0, 0, 0}, "ok", {}}).ok(), "upsert gagal");
        require(s.flush().ok(), "flush gagal");
        s.close();
    }

    exec_sqlite(cfg.db_path, "UPDATE store_meta SET value = '128abc' WHERE key = 'dimension';");

    {
        RagStore s;
        auto r = s.open(cfg);
        require(!r.ok() && r.status == StoreStatus::ErrorIo,
                "dimension korup harus mengembalikan ErrorIo tanpa crash");
    }

    {
        RagStoreManager mgr;
        require(mgr.configure(ManagerConfig{}).ok(), "configure gagal");
        auto r = mgr.acquire("corrupt", cfg);
        require(!r.ok() && r.status == StoreStatus::ErrorIo,
                "acquire pada DB dengan dimension korup harus mengembalikan ErrorIo tanpa crash");
    }

    StoreConfig cfg_missing;
    cfg_missing.db_path = (dir / "missing_row.sqlite").string();
    cfg_missing.dimension = 4;
    RagStore s2;
    require(s2.open(cfg_missing).ok(), "open missing_row gagal");
    require(s2.upsert({"k", {1, 0, 0, 0}, "ada", {}}).ok(), "upsert gagal");
    require(s2.flush().ok(), "flush gagal");

    exec_sqlite(cfg_missing.db_path, "DELETE FROM entries WHERE id = 'k';");
    auto g = s2.get("k");
    require(!g.ok() && g.status == StoreStatus::ErrorIo,
            "load_record_for_slot harus mengembalikan ErrorIo jika baris SQLite hilang");
}

void test_auto_flush_on_dirty_bytes(const std::filesystem::path& dir) {
    std::cout << "[6/10] Auto-flush berdasarkan dirty_bytes...\n";
    StoreConfig cfg;
    cfg.db_path = (dir / "dirty_bytes.sqlite").string();
    cfg.dimension = 4;
    cfg.flush_threshold_ops = 1000;
    cfg.flush_threshold_bytes = 1024;

    RagStore s;
    require(s.open(cfg).ok(), "open gagal");
    s.upsert({"big", {1, 0, 0, 0}, std::string(1500, 'x'), {}});
    require(s.stats().pending_writes == 0, "harus auto-flush saat dirty_bytes melewati ambang");
}

void test_pending_writes_insert_then_remove_uncommitted(const std::filesystem::path& dir) {
    std::cout << "[15/19] Akurasi pending_writes saat insert lalu remove sebelum flush...\n";
    StoreConfig cfg;
    cfg.db_path = (dir / "pending_cancel.sqlite").string();
    cfg.dimension = 4;
    cfg.flush_threshold_ops = 100;

    RagStore s;
    require(s.open(cfg).ok(), "open gagal");
    require(s.upsert({"tmp", {1, 0, 0, 0}, "sementara", {}}).ok(), "upsert gagal");
    require(s.stats().pending_writes == 1, "pending_writes harus 1");

    auto rm = s.remove("tmp");
    require(rm.ok() && rm.value, "remove gagal");
    require(s.stats().pending_writes == 0 && s.stats().dirty_bytes == 0,
            "pending_writes & dirty_bytes harus 0 setelah insert+remove sebelum flush");
}

void test_upsert_batch_incremental_auto_flush(const std::filesystem::path& dir) {
    std::cout << "[16/19] Incremental auto-flush di dalam upsert_batch...\n";
    StoreConfig cfg;
    cfg.db_path = (dir / "batch_flush.sqlite").string();
    cfg.dimension = 4;
    cfg.flush_threshold_ops = 4;

    RagStore s;
    require(s.open(cfg).ok(), "open gagal");

    BatchUpsertRequest batch;
    for (int i = 0; i < 10; ++i) {
        batch.requests.push_back({"b_" + std::to_string(i), {1, 0, 0, 0}, "txt", {}});
    }
    auto res = s.upsert_batch(batch);
    require(res.ok() && res.value.successful_count() == 10, "upsert_batch gagal");
    // Flush terjadi di item ke-4 dan ke-8, jadi sisa pending_writes harus 2 (bukan 10)
    require(s.stats().pending_writes == 2,
            "upsert_batch harus auto-flush di tengah loop sesuai flush_threshold_ops");
    require(s.flush().ok() && s.stats().pending_writes == 0, "flush akhir gagal");
}

void test_ram_budget_early_validation_and_no_overflow(const std::filesystem::path& dir) {
    std::cout << "[17/19] Validasi awal max_ram_bytes & anti-overflow...\n";
    StoreConfig tiny;
    tiny.db_path = (dir / "tiny_ram.sqlite").string();
    tiny.dimension = 0; // belum diketahui saat open
    tiny.sqlite_cache_kb = 1024;
    tiny.flush_threshold_bytes = 1024 * 1024;
    tiny.max_ram_bytes = 512 * 1024; // lebih kecil dari overhead

    RagStore s;
    auto r1 = s.open(tiny);
    require(!r1.ok() && r1.status == StoreStatus::ErrorInvalidConfig,
            "max_ram_bytes lebih kecil dari overhead harus ditolak sejak open()");

    StoreConfig overflow_cfg;
    overflow_cfg.db_path = (dir / "overflow_ram.sqlite").string();
    overflow_cfg.dimension = 4;
    overflow_cfg.flush_threshold_bytes = std::numeric_limits<size_t>::max();
    overflow_cfg.max_ram_bytes = 20ull * 1024ull * 1024ull;

    auto r2 = s.open(overflow_cfg);
    require(!r2.ok() && r2.status == StoreStatus::ErrorInvalidConfig,
            "flush_threshold_bytes ekstrem tidak boleh menyebabkan overflow");
}

void test_manager_reconfigure_after_shutdown(const std::filesystem::path& dir) {
    std::cout << "[18/19] Reconfigure RagStoreManager setelah shutdown()...\n";
    RagStoreManager mgr;
    require(mgr.configure(ManagerConfig{}).ok(), "configure awal gagal");

    StoreConfig cfg;
    cfg.db_path = (dir / "reconf.sqlite").string();
    cfg.dimension = 4;

    {
        auto l1_res = mgr.acquire("s1", cfg);
        require(l1_res.ok(), "acquire sebelum shutdown gagal");
        auto& l1 = l1_res.value;
        require(l1->upsert({"a", {1, 0, 0, 0}, "halo", {}}).ok(), "upsert gagal");
    }

    mgr.shutdown();
    require(mgr.active_store_count() == 0, "active_store_count harus 0 setelah shutdown");

    auto after_sd = mgr.acquire("s1", cfg);
    require(!after_sd.ok() && after_sd.status == StoreStatus::ErrorShutdown,
            "acquire saat shutdown harus mengembalikan ErrorShutdown");

    require(mgr.configure(ManagerConfig{}).ok(), "re-configure gagal");
    auto l2_res = mgr.acquire("s1", cfg);
    require(l2_res.ok(), "acquire setelah re-configure gagal");
    auto& l2 = l2_res.value;
    auto g = l2->get("a");
    require(g.ok() && g.value.text.value() == "halo", "data harus tetap ada setelah shutdown & reopen");
}

void test_manager_flush_protection(const std::filesystem::path& dir) {
    std::cout << "[19/19] RagStoreManager flush & flush_all aman...\n";
    RagStoreManager mgr;
    require(mgr.configure(ManagerConfig{}).ok(), "configure gagal");

    StoreConfig c1;
    c1.db_path = (dir / "f1.sqlite").string();
    c1.dimension = 4;
    c1.flush_threshold_ops = 100;

    StoreConfig c2 = c1;
    c2.db_path = (dir / "f2.sqlite").string();

    {
        auto l1_res = mgr.acquire("f1", c1);
        auto l2_res = mgr.acquire("f2", c2);
        require(l1_res.ok() && l2_res.ok(), "acquire gagal");
        auto& l1 = l1_res.value;
        auto& l2 = l2_res.value;
        l1->upsert({"1", {1, 0, 0, 0}, "satu", {}});
        l2->upsert({"2", {0, 1, 0, 0}, "dua", {}});
    }

    require(mgr.flush("f1").ok(), "mgr.flush(f1) gagal");
    require(mgr.flush_all().ok(), "mgr.flush_all() gagal");
    auto bad_flush = mgr.flush("tidak_ada");
    require(!bad_flush.ok() && bad_flush.status == StoreStatus::ErrorNotFound,
            "flush store tidak aktif harus ErrorNotFound");
}

void test_dimension_zero_auto_lock_and_reopen(const std::filesystem::path& dir) {
    std::cout << "[REG-4] dimension=0 auto-lock + reopen...\n";
    StoreConfig cfg;
    cfg.db_path = (dir / "dim_zero.sqlite").string();
    cfg.dimension = 0; // auto-lock on first upsert
    cfg.max_ram_bytes = 64 * 1024;
    cfg.flush_threshold_bytes = 4096;
    cfg.sqlite_cache_kb = 1;

    RagStore s;
    require(s.open(cfg).ok(), "open dengan dimension=0 gagal");

    // First upsert locks dimension
    auto r1 = s.upsert({"a", {1.0f, 0.0f, 0.0f, 0.0f}, "first", {}});
    require(r1.ok() && r1.value.inserted, "upsert pertama dengan dim=0 gagal");
    require(s.stats().dimension == 4, "dimension harus terkunci menjadi 4");

    // Second upsert with same dim succeeds
    auto r2 = s.upsert({"b", {0.0f, 1.0f, 0.0f, 0.0f}, "second", {}});
    require(r2.ok() && r2.value.inserted, "upsert kedua gagal");

    // Wrong dim is rejected
    auto r3 = s.upsert({"c", {1.0f, 0.0f}, "bad", {}});
    require(!r3.ok() && r3.status == StoreStatus::ErrorDimensionMismatch,
            "dimensi yang berbeda harus ditolak");

    require(s.flush().ok(), "flush gagal");
    s.close();

    // Reopen: dimension should be read from store_meta
    RagStore s2;
    auto r_open = s2.open(cfg);
    require(r_open.ok(), "reopen dengan dimension=0 gagal");
    require(s2.stats().dimension == 4, "dimension harus dibaca dari store_meta saat reopen");
    require(s2.stats().entry_count == 2, "entry_count harus 2 setelah reopen");

    auto g = s2.get("a");
    require(g.ok() && g.value.text.value() == "first", "data 'a' harus tetap ada setelah reopen");
}

void test_clear_then_upsert_preserves_dimension(const std::filesystem::path& dir) {
    std::cout << "[REG-5] clear() lalu upsert() mempertahankan dimension...\n";
    StoreConfig cfg;
    cfg.db_path = (dir / "clear_then_upsert.sqlite").string();
    cfg.dimension = 0;
    cfg.max_ram_bytes = 64 * 1024;
    cfg.flush_threshold_bytes = 4096;
    cfg.sqlite_cache_kb = 1;

    RagStore s;
    require(s.open(cfg).ok(), "open gagal");
    require(s.upsert({"x", {1.0f, 0.0f, 0.0f, 0.0f}, "data", {}}).ok(), "upsert awal gagal");
    require(s.stats().dimension == 4, "dimension harus 4");

    require(s.clear().ok(), "clear gagal");
    // After clear(), dimension must be preserved
    require(s.stats().dimension == 4, "dimension harus tetap 4 setelah clear()");
    require(s.stats().max_entries > 0, "max_entries harus > 0 setelah clear()");

    // Upsert after clear should work
    auto r = s.upsert({"y", {0.0f, 1.0f, 0.0f, 0.0f}, "data2", {}});
    require(r.ok() && r.value.inserted, "upsert setelah clear() gagal");
    require(s.exists("y").value, "y harus ada setelah upsert pasca clear()");
    require(!s.exists("x").value, "x harus hilang setelah clear()");

    s.close();

    // Reopen after clear+upsert
    RagStore s2;
    require(s2.open(cfg).ok(), "reopen setelah clear+upsert gagal");
    require(s2.stats().dimension == 4, "dimension harus 4 setelah reopen pasca clear");
    require(s2.stats().entry_count == 1, "entry_count harus 1 setelah reopen pasca clear");
    auto g = s2.get("y");
    require(g.ok() && g.value.text.value() == "data2", "data 'y' harus tetap ada");
}

void test_auto_flush_on_close_true(const std::filesystem::path& dir) {
    std::cout << "[REG-6] auto_flush_on_close = true menyimpan data saat close()...\n";
    StoreConfig cfg;
    cfg.db_path = (dir / "auto_close.sqlite").string();
    cfg.dimension = 4;
    cfg.auto_flush_on_close = true;
    cfg.flush_threshold_ops = 100; // prevent auto-flush during upsert
    cfg.flush_threshold_bytes = 4096;

    RagStore s;
    require(s.open(cfg).ok(), "open gagal");
    require(s.upsert({"k1", {1, 0, 0, 0}, "before close", {}}).ok(), "upsert gagal");
    require(s.stats().pending_writes == 1, "pending_writes harus 1 sebelum close");
    s.close();

    // Reopen: data should be persisted because auto_flush_on_close=true
    RagStore s2;
    require(s2.open(cfg).ok(), "reopen gagal");
    require(s2.stats().pending_writes == 0, "pending_writes harus 0 setelah reopen");
    auto g = s2.get("k1");
    require(g.ok() && g.value.text.value() == "before close", "data harus tersimpan setelah close dengan auto_flush_on_close=true");
}

} // namespace
