#include "test_helpers.hpp"

namespace {

void test_manager_lru_and_lease_protection(const std::filesystem::path& dir) {
    std::cout << "[5/10] RagStoreManager eviksi max_total_ram_bytes & StoreLease...\n";
    StoreConfig scfg_a;
    scfg_a.db_path = (dir / "a.sqlite").string();
    scfg_a.dimension = 128;
    scfg_a.sqlite_cache_kb = 1024;
    scfg_a.flush_threshold_bytes = 256 * 1024;
    scfg_a.max_ram_bytes = 2 * 1024 * 1024;

    StoreConfig scfg_b = scfg_a;
    scfg_b.db_path = (dir / "b.sqlite").string();

    ManagerConfig mcfg;
    mcfg.max_total_ram_bytes = 2200 * 1024;
    mcfg.flush_on_evict = true;

    RagStoreManager mgr;
    require(mgr.configure(mcfg).ok(), "configure gagal");

    {
        auto lease_a_res = mgr.acquire("db_a", scfg_a);
        require(lease_a_res.ok(), "acquire db_a gagal");
        auto& lease_a = lease_a_res.value;
        lease_a->upsert({"k1", std::vector<float>(128, 0.5f), "dari A", {}});

        auto lease_b_busy = mgr.acquire("db_b", scfg_b);
        require(!lease_b_busy.ok() &&
                lease_b_busy.status == StoreStatus::ErrorMemoryBudgetExceeded,
                "db_a sedang di-lease sehingga db_b harus gagal karena budget penuh");
    }

    auto lease_b_res = mgr.acquire("db_b", scfg_b);
    require(lease_b_res.ok(), "acquire db_b setelah lease_a lepas harus sukses");
    auto& lease_b = lease_b_res.value;
    require(!mgr.is_active("db_a") && mgr.is_active("db_b"), "db_a harus sudah di-evict");

    mgr.shutdown();
    RagStore verify;
    require(verify.open(scfg_a).ok(), "reopen db_a gagal");
    auto g = verify.get("k1");
    require(g.ok() && g.value.text.value() == "dari A", "auto-flush saat eviksi gagal");
}

void test_manager_single_store_id_per_db_file(const std::filesystem::path& dir) {
    std::cout << "[8/10] Pencegahan file DB dibuka oleh dua store_id berbeda...\n";
    std::filesystem::create_directories(dir / "sub");

    StoreConfig cfg1;
    cfg1.db_path = (dir / "shared.sqlite").string();
    cfg1.dimension = 4;

    StoreConfig cfg2 = cfg1;
    cfg2.db_path = (dir / "sub" / ".." / "shared.sqlite").string();

    RagStoreManager mgr;
    require(mgr.configure(ManagerConfig{}).ok(), "configure gagal");

    {
        auto lease1 = mgr.acquire("store_1", cfg1);
        require(lease1.ok(), "acquire store_1 gagal");

        auto lease1_again = mgr.acquire("store_1", cfg2);
        require(lease1_again.ok(), "acquire store_1 ulang dengan path kanonikal sama harus diizinkan");

        auto lease2 = mgr.acquire("store_2", cfg2);
        require(!lease2.ok() && lease2.status == StoreStatus::ErrorBusy,
                "store_2 membuka file DB yang sama harus ditolak dengan ErrorBusy");
    }

    require(mgr.close_store("store_1").ok(), "close_store store_1 gagal");
    auto lease2_after = mgr.acquire("store_2", cfg2);
    require(lease2_after.ok(), "store_2 harus bisa acquire setelah store_1 ditutup");
}

void test_manager_protects_ephemeral_from_lru_eviction(const std::filesystem::path& dir) {
    std::cout << "[23/24] RagStoreManager allow_ephemeral_evict=false melindungi store RAM...\n";
    ManagerConfig mcfg;
    mcfg.max_total_ram_bytes   = 2500 * 1024;
    mcfg.allow_ephemeral_evict = false;

    RagStoreManager mgr;
    require(mgr.configure(mcfg).ok(), "configure gagal");

    StoreConfig eph_cfg;
    eph_cfg.storage_mode  = StorageMode::EphemeralRam;
    eph_cfg.dimension     = 128;
    eph_cfg.max_ram_bytes = 1500 * 1024;

    StoreConfig disk_cfg;
    disk_cfg.storage_mode          = StorageMode::Disk;
    disk_cfg.db_path               = (dir / "disk_neighbor.sqlite").string();
    disk_cfg.dimension             = 128;
    disk_cfg.sqlite_cache_kb       = 1024;
    disk_cfg.flush_threshold_bytes = 512 * 1024;
    disk_cfg.max_ram_bytes         = 2000 * 1024;

    {
        auto l_eph = mgr.acquire("eph_1", eph_cfg);
        require(l_eph.ok(), "acquire ephemeral gagal");
        auto& lease_eph = l_eph.value;
        require(lease_eph->upsert({"secret", std::vector<float>(128, 1.0f), "token", {}}).ok(),
                "upsert ephemeral gagal");
        require(lease_eph->upsert({"pad", std::vector<float>(128, 0.5f),
                                   std::string(900 * 1024, 'x'), {}}).ok(),
                "upsert padding ephemeral gagal");
    }

    auto l_disk = mgr.acquire("disk_1", disk_cfg);
    require(!l_disk.ok() && l_disk.status == StoreStatus::ErrorMemoryBudgetExceeded,
            "ephemeral store tidak boleh ter-evict saat allow_ephemeral_evict=false");
    require(mgr.is_active("eph_1"), "eph_1 harus tetap aktif");

    require(mgr.close_store("eph_1").ok(), "close_store ephemeral gagal");
    auto l_disk_ok = mgr.acquire("disk_1", disk_cfg);
    require(l_disk_ok.ok(), "acquire disk_1 setelah close_store(eph_1) harus sukses");
}

void test_manager_acquire_idle_oversized_store_no_uaf(const std::filesystem::path& dir) {
    // Regression test for BUG-1: Use-After-Free & Closed Lease in RagStoreManager::Impl::acquire()
    std::cout << "[REG-1] Manager acquire idle oversized store no UAF...\n";

    ManagerConfig mcfg;
    mcfg.max_total_ram_bytes = 1024 * 1024;
    mcfg.flush_on_evict = true;

    RagStoreManager mgr;
    require(mgr.configure(mcfg).ok(), "configure gagal");

    StoreConfig scfg;
    scfg.db_path = (dir / "uaf_store.sqlite").string();
    scfg.dimension = 64;
    scfg.sqlite_cache_kb = 256;
    scfg.max_ram_bytes = 512 * 1024;
    scfg.flush_threshold_bytes = 64 * 1024;

    // Acquire store s1
    {
        auto lease1 = mgr.acquire("s1", scfg);
        require(lease1.ok(), "acquire s1 gagal");
        auto& l1 = lease1.value;
        require(l1->upsert({"k1", std::vector<float>(64, 0.5f), "data", {}}).ok(), "upsert s1 gagal");
    } // lease1 released here; s1 becomes idle (active_leases=0) but remains in map

    // Shrink the budget so s1 is oversized for re-acquisition
    ManagerConfig mcfg2;
    mcfg2.max_total_ram_bytes = 100 * 1024; // very small
    mcfg2.flush_on_evict = true;
    require(mgr.configure(mcfg2).ok(), "re-configure dengan budget kecil gagal");

    // Re-acquire s1: must NOT UAF (BUG-1 fix). Store is already active; re-acquiring
    // should succeed even with smaller budget because the store is already running.
    auto lease2 = mgr.acquire("s1", scfg);
    require(lease2.ok(), "re-acquire s1 harus sukses (tidak UAF)");
    auto& l2 = lease2.value;
    require(mgr.is_active("s1"), "s1 harus aktif setelah re-acquire");
    auto g = l2->get("k1");
    require(g.ok() && g.value.text.value() == "data", "data harus masih tersedia setelah re-acquire");
}

} // namespace
