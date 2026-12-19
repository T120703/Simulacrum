#include "test_helpers.hpp"

namespace {

void test_db_path_requires_absolute(const std::filesystem::path&) {
    std::cout << "[7/10] Validasi db_path wajib absolute path di StoreConfig...\n";
    StoreConfig rel_cfg;
    rel_cfg.db_path = "relative/path/test.sqlite";
    rel_cfg.dimension = 4;

    RagStore s;
    auto r1 = s.open(rel_cfg);
    require(!r1.ok() && r1.status == StoreStatus::ErrorInvalidConfig,
            "open dengan path relatif harus ditolak");

    StoreConfig empty_cfg;
    empty_cfg.dimension = 4;
    auto r2 = s.open(empty_cfg);
    require(!r2.ok() && r2.status == StoreStatus::ErrorInvalidConfig,
            "open dengan db_path kosong harus ditolak");

    RagStoreManager mgr;
    require(mgr.configure(ManagerConfig{}).ok(), "configure gagal");
    auto r3 = mgr.acquire("rel", rel_cfg);
    require(!r3.ok() && r3.status == StoreStatus::ErrorInvalidConfig,
            "acquire dengan path relatif harus ditolak");
}

void test_manager_default_store_config(const std::filesystem::path& dir) {
    std::cout << "[11/14] Pewarisan ManagerConfig::default_store_config...\n";
    const auto mgr_json   = dir / "manager.json";
    const auto store_json = dir / "store_override.json";
    const auto db_def     = (dir / "def.sqlite").string();
    const auto db_ovr     = (dir / "ovr.sqlite").string();

    write_text_file(
        mgr_json,
        "{\n"
        "  \"manager\": {\n"
        "    \"max_total_ram_bytes\": 41943040,\n"
        "    \"default_store\": {\n"
        "      \"db_path\": \"" + db_def + "\",\n"
        "      \"dimension\": 8,\n"
        "      \"precision\": \"float16\",\n"
        "      \"metric\": \"dot\",\n"
        "      \"space_id\": \"default-space\"\n"
        "    }\n"
        "  }\n"
        "}\n");

    write_text_file(
        store_json,
        "{\n"
        "  \"store\": {\n"
        "    \"db_path\": \"" + db_ovr + "\"\n"
        "  }\n"
        "}\n");

    RagStoreManager mgr;
    require(mgr.configure(mgr_json.string()).ok(), "configure dari JSON gagal");

    {
        auto l1_res = mgr.acquire("def_store");
        require(l1_res.ok(), "acquire(store_id) memakai default_store_config gagal");
        auto& l1 = l1_res.value;
        auto st1 = l1->stats();
        require(st1.dimension == 8 && st1.precision == VectorPrecision::Float16 &&
                st1.metric == DistanceMetric::DotProduct && st1.space_id == "default-space",
                "default_store_config tidak diterapkan pada acquire(store_id)");
    }

    {
        auto l2_res = mgr.acquire("ovr_store", store_json.string());
        require(l2_res.ok(), "acquire(store_id, store_json) gagal");
        auto& l2 = l2_res.value;
        auto st2 = l2->stats();
        require(st2.dimension == 8 && st2.precision == VectorPrecision::Float16 &&
                st2.metric == DistanceMetric::DotProduct && st2.space_id == "default-space",
                "store JSON tidak mewarisi default_store_config");
    }
}

void test_acquire_validates_config_on_active_store(const std::filesystem::path& dir) {
    std::cout << "[12/14] Validasi StoreConfig saat acquire ulang store_id aktif...\n";
    StoreConfig base;
    base.db_path   = (dir / "active_cfg.sqlite").string();
    base.dimension = 4;
    base.precision = VectorPrecision::Float16;
    base.metric    = DistanceMetric::Cosine;
    base.space_id  = "model-v1";

    RagStoreManager mgr;
    require(mgr.configure(ManagerConfig{}).ok(), "configure gagal");

    auto l1_res = mgr.acquire("s1", base);
    require(l1_res.ok(), "acquire awal gagal");

    StoreConfig bad_dim = base;
    bad_dim.dimension = 8;
    auto r_dim = mgr.acquire("s1", bad_dim);
    require(!r_dim.ok() && r_dim.status == StoreStatus::ErrorDimensionMismatch,
            "acquire ulang dengan dimension berbeda harus ditolak");

    StoreConfig bad_prec = base;
    bad_prec.precision = VectorPrecision::Int8;
    auto r_prec = mgr.acquire("s1", bad_prec);
    require(!r_prec.ok() && r_prec.status == StoreStatus::ErrorPrecisionMismatch,
            "acquire ulang dengan precision berbeda harus ditolak");

    StoreConfig bad_metric = base;
    bad_metric.metric = DistanceMetric::Euclidean;
    auto r_metric = mgr.acquire("s1", bad_metric);
    require(!r_metric.ok() && r_metric.status == StoreStatus::ErrorInvalidConfig,
            "acquire ulang dengan metric berbeda harus ditolak");

    StoreConfig bad_space = base;
    bad_space.space_id = "model-v2";
    auto r_space = mgr.acquire("s1", bad_space);
    require(!r_space.ok() && r_space.status == StoreStatus::ErrorSpaceMismatch,
            "acquire ulang dengan space_id berbeda harus ditolak");
}

void test_json_locale_independent_numbers(const std::filesystem::path& dir) {
    std::cout << "[13/14] JSON number parsing independen dari LC_NUMERIC locale...\n";
    const auto cfg_path = dir / "locale_num.json";
    write_text_file(
        cfg_path,
        "{\n"
        "  \"store\": {\n"
        "    \"db_path\": \"" + (dir / "locale.sqlite").string() + "\",\n"
        "    \"dimension\": 4,\n"
        "    \"flush_threshold_bytes\": 1.5e3,\n"
        "    \"sqlite_busy_timeout_ms\": 2500\n"
        "  }\n"
        "}\n");

    const char* prev = std::setlocale(LC_NUMERIC, nullptr);
    const std::string saved_locale = prev ? prev : "C";

    if (!std::setlocale(LC_NUMERIC, "id_ID.UTF-8")) {
        (void)std::setlocale(LC_NUMERIC, "de_DE.UTF-8");
    }

    StoreConfig cfg = load_store_config(cfg_path.string());
    std::setlocale(LC_NUMERIC, saved_locale.c_str());

    require(cfg.flush_threshold_bytes == 1500,
            "angka JSON 1.5e3 harus terbaca sebagai 1500 walau LC_NUMERIC koma");
    require(cfg.sqlite_busy_timeout_ms == 2500,
            "sqlite_busy_timeout_ms tidak sesuai");
}

void test_busy_timeout_config(const std::filesystem::path& dir) {
    std::cout << "[14/14] Validasi sqlite_busy_timeout_ms...\n";
    StoreConfig bad;
    bad.db_path = (dir / "busy_bad.sqlite").string();
    bad.sqlite_busy_timeout_ms = -1;

    RagStore s;
    auto r = s.open(bad);
    require(!r.ok() && r.status == StoreStatus::ErrorInvalidConfig,
            "sqlite_busy_timeout_ms negatif harus ditolak");

    StoreConfig ok_cfg;
    ok_cfg.db_path = (dir / "busy_ok.sqlite").string();
    ok_cfg.sqlite_busy_timeout_ms = 0;
    require(s.open(ok_cfg).ok(), "sqlite_busy_timeout_ms = 0 harus valid");
}

void test_sqlite_flush_rollback_preserves_pending_and_retry_succeeds(const std::filesystem::path& dir) {
    // Regression test for BUG-2: Silent Data Loss saat flush() Rollback di SqliteBackend
    std::cout << "[REG-2] SQLite flush rollback preserves pending and retry succeeds...\n";

    StoreConfig cfg;
    cfg.db_path = (dir / "rollback_test.sqlite").string();
    cfg.dimension = 4;
    cfg.flush_threshold_ops = 100;

    RagStore s;
    require(s.open(cfg).ok(), "open gagal");

    // Insert some data (goes to dirty buffer, not yet flushed)
    require(s.upsert({"r1", {1, 0, 0, 0}, "data 1", {{"k", "v1"}}}).ok(), "upsert r1 gagal");
    require(s.upsert({"r2", {0, 1, 0, 0}, "data 2", {{"k", "v2"}}}).ok(), "upsert r2 gagal");
    require(s.stats().pending_writes == 2, "pending_writes harus 2 sebelum flush");

    // Create a trigger that aborts INSERT into entry_metadata to force flush rollback
    exec_sqlite(cfg.db_path,
                "CREATE TRIGGER abort_on_meta_insert "
                "BEFORE INSERT ON entry_metadata "
                "BEGIN "
                "  SELECT RAISE(ABORT, 'forced rollback'); "
                "END;");

    // First flush should fail due to trigger aborting the transaction
    auto r1 = s.flush();
    require(!r1.ok(), "flush pertama harus gagal karena trigger memaksa rollback");
    require(s.stats().pending_writes == 2, "pending_writes harus tetap 2 setelah flush gagal");

    // Drop the trigger
    exec_sqlite(cfg.db_path, "DROP TRIGGER IF EXISTS abort_on_meta_insert;");

    // Retry flush - should succeed now
    auto r2 = s.flush();
    require(r2.ok(), "flush ulang harus sukses setelah trigger dihapus");
    require(s.stats().pending_writes == 0, "pending_writes harus 0 setelah flush sukses");

    // Verify data is intact by reopening
    s.close();
    RagStore s2;
    require(s2.open(cfg).ok(), "reopen gagal");
    auto g1 = s2.get("r1");
    auto g2 = s2.get("r2");
    require(g1.ok() && g1.value.text.value() == "data 1", "r1 harus tetap ada setelah flush rollback");
    require(g2.ok() && g2.value.text.value() == "data 2", "r2 harus tetap ada setelah flush rollback");
}

void test_ephemeral_json_config(const std::filesystem::path& dir) {
    std::cout << "[24/24] Parsing JSON storage_mode=ephemeral_ram & allow_ephemeral_evict...\n";
    const auto cfg_path = dir / "ephemeral.json";
    write_text_file(
        cfg_path,
        "{\n"
        "  \"store\": {\n"
        "    \"storage_mode\": \"ephemeral_ram\",\n"
        "    \"lock_memory\": true,\n"
        "    \"strict_mlock\": false,\n"
        "    \"dimension\": 4,\n"
        "    \"max_ram_bytes\": 262144\n"
        "  }\n"
        "}\n");

    RagStore s;
    require(s.open(cfg_path.string()).ok(), "open ephemeral dari JSON gagal");
    require(s.stats().storage_mode == StorageMode::EphemeralRam, "storage_mode JSON salah");
}

} // namespace
