#include "test_helpers.hpp"

namespace {

void test_ephemeral_ram_zero_disk_and_crud(const std::filesystem::path& dir) {
    std::cout << "[20/24] EphemeralRam CRUD, search, metadata filter, & zero disk artifact...\n";
    const auto isolated_dir = dir / "ephemeral_check";
    std::filesystem::create_directories(isolated_dir);

    StoreConfig bad_cfg;
    bad_cfg.storage_mode = StorageMode::EphemeralRam;
    bad_cfg.db_path = (isolated_dir / "should_not_exist.sqlite").string();
    {
        RagStore s;
        auto r = s.open(bad_cfg);
        require(!r.ok() && r.status == StoreStatus::ErrorInvalidConfig,
                "EphemeralRam dengan db_path terisi harus ditolak");
    }

    StoreConfig cfg;
    cfg.storage_mode  = StorageMode::EphemeralRam;
    cfg.dimension     = 4;
    cfg.precision     = VectorPrecision::Float16;
    cfg.max_ram_bytes = 512 * 1024;

    RagStore s;
    require(s.open(cfg).ok(), "open EphemeralRam gagal");
    require(s.stats().storage_mode == StorageMode::EphemeralRam, "storage_mode harus EphemeralRam");
    require(s.stats().pending_writes == 0, "EphemeralRam tidak boleh menumpuk pending_writes");

    require(s.upsert({"e1", {1.0f, 0.0f, 0.0f, 0.0f}, "rahasia 1", {{"env", "ram"}, {"tag", "a"}}}).ok(),
            "upsert e1 gagal");
    require(s.upsert({"e2", {0.2f, 0.8f, 0.0f, 0.0f}, "rahasia 2", {{"env", "ram"}, {"tag", "b"}}}).ok(),
            "upsert e2 gagal");
    require(s.upsert({"e1", {0.9f, 0.1f, 0.0f, 0.0f}, "rahasia 1 rev", {{"env", "ram"}, {"tag", "a"}}}).ok(),
            "update e1 gagal");
    require(s.stats().pending_writes == 0, "pending_writes tetap 0 di EphemeralRam");

    auto g1 = s.get("e1", true);
    require(g1.ok() && g1.value.text.value() == "rahasia 1 rev" && g1.value.embedding.size() == 4,
            "get e1 tidak sesuai");

    SearchRequest q;
    q.query_vector = {1.0f, 0.0f, 0.0f, 0.0f};
    q.top_k = 5;
    q.filter.equals("env", "ram").not_equals("tag", "b");
    auto sr = s.search(q);
    require(sr.ok() && sr.value.hits.size() == 1 && sr.value.hits[0].id == "e1",
            "search + filter EphemeralRam gagal");

    require(s.remove("e2").ok() && !s.exists("e2").value, "remove e2 gagal");
    require(s.flush().ok(), "flush pada EphemeralRam harus sukses no-op");
    s.close();

    require(std::filesystem::is_empty(isolated_dir),
            "EphemeralRam tidak boleh membuat file apa pun di disk");
}

void test_ephemeral_ram_arena_compaction_and_budget(const std::filesystem::path&) {
    std::cout << "[21/24] EphemeralRam pemadatan arena & batas max_ram_bytes...\n";
    StoreConfig cfg;
    cfg.storage_mode  = StorageMode::EphemeralRam;
    cfg.dimension     = 4;
    cfg.max_ram_bytes = 64 * 1024;
    cfg.full_policy   = FullPolicy::Reject;

    RagStore s;
    require(s.open(cfg).ok(), "open gagal");

    for (int i = 0; i < 12; ++i) {
        auto r = s.upsert({"k", {1, 0, 0, 0}, std::string(4096, static_cast<char>('a' + i)), {{"i", std::to_string(i)}}});
        require(r.ok(), "update berulang di arena gagal");
    }
    auto g = s.get("k");
    require(g.ok() && g.value.text.value().size() == 4096 && g.value.text.value()[0] == 'l',
            "data setelah arena compaction tidak sesuai");

    auto too_big = s.upsert({"big", {1, 0, 0, 0}, std::string(100 * 1024, 'z'), {}});
    require(!too_big.ok() && too_big.status == StoreStatus::ErrorMemoryBudgetExceeded,
            "payload melebihi max_ram_bytes harus ditolak");
}

void test_ephemeral_ram_mlock_and_fallback(const std::filesystem::path&) {
    std::cout << "[22/24] EphemeralRam mlock (strict & non-strict fallback)...\n";
    StoreConfig fallback_cfg;
    fallback_cfg.storage_mode  = StorageMode::EphemeralRam;
    fallback_cfg.lock_memory   = true;
    fallback_cfg.strict_mlock  = false;
    fallback_cfg.dimension     = 4;
    fallback_cfg.max_ram_bytes = 256 * 1024;

    RagStore s_fb;
    require(s_fb.open(fallback_cfg).ok(), "open non-strict mlock gagal");
    require(s_fb.upsert({"m1", {1, 0, 0, 0}, "data terkunci", {{"k", "v"}}}).ok(),
            "upsert pada mode mlock gagal");
    if (s_fb.stats().memory_locked) {
        require(s_fb.stats().locked_ram_bytes > 0, "locked_ram_bytes harus > 0 bila memory_locked=true");
    }

    StoreConfig strict_cfg = fallback_cfg;
    strict_cfg.strict_mlock  = true;
    strict_cfg.max_ram_bytes = 64 * 1024;
    RagStore s_st;
    auto r_st = s_st.open(strict_cfg);
    if (r_st.ok()) {
        require(s_st.stats().memory_locked && s_st.stats().locked_ram_bytes > 0,
                "strict_mlock sukses tetapi memory_locked=false");
        require(s_st.upsert({"s1", {0, 1, 0, 0}, "rahasia", {}}).ok(), "upsert strict mlock gagal");
    } else {
        require(r_st.status == StoreStatus::ErrorMemoryLockFailed,
                "kegagalan strict_mlock harus mengembalikan ErrorMemoryLockFailed");
    }
}

void test_ephemeral_ram_evict_oldest_and_oversized_single_entry(const std::filesystem::path&) {
    // Regression test for BUG-3: EphemeralRam + FullPolicy::EvictOldest
    std::cout << "[REG-3] EphemeralRam EvictOldest + oversized single entry...\n";

    // Part A: EvictOldest evicts oldest entries to make room
    StoreConfig cfg_a;
    cfg_a.storage_mode  = StorageMode::EphemeralRam;
    cfg_a.dimension     = 4;
    cfg_a.max_ram_bytes = 32 * 1024;
    cfg_a.full_policy   = FullPolicy::EvictOldest;

    RagStore s_a;
    auto open_res = s_a.open(cfg_a);
    require(open_res.ok(), "open EvictOldest gagal");

    // Insert entries with small payloads
    for (int i = 0; i < 5; ++i) {
        auto r = s_a.upsert({"e" + std::to_string(i), {1, 0, 0, 0},
                            std::string(4000, static_cast<char>('a' + i)), {{"i", std::to_string(i)}}});
        require(r.ok(), "insert e" + std::to_string(i) + " gagal");
    }
    require(s_a.exists("e0").value, "e0 harus masih ada");
    require(s_a.exists("e4").value, "e4 harus masih ada");

    // Insert a larger entry that triggers eviction of oldest
    auto r_big = s_a.upsert({"big", {1, 0, 0, 0}, std::string(12000, 'z'), {}});
    require(r_big.ok(), "insert big harus sukses dengan eviksi entri terlama");
    // e0 and e1 should have been evicted
    require(!s_a.exists("e0").value, "e0 harus ter-evict");
    require(s_a.exists("big").value, "big harus ada setelah eviksi");

    // Part B: Oversized single entry is rejected without deleting existing entries
    StoreConfig cfg_b;
    cfg_b.storage_mode  = StorageMode::EphemeralRam;
    cfg_b.dimension     = 4;
    cfg_b.max_ram_bytes = 16 * 1024;
    cfg_b.full_policy   = FullPolicy::Reject;

    RagStore s_b;
    require(s_b.open(cfg_b).ok(), "open Reject gagal");
    require(s_b.upsert({"survivor", {1, 0, 0, 0}, "data yang harus bertahan", {}}).ok(),
            "insert survivor gagal");

    auto too_big = s_b.upsert({"oversized", {1, 0, 0, 0}, std::string(100 * 1024, 'z'), {}});
    require(!too_big.ok() && too_big.status == StoreStatus::ErrorMemoryBudgetExceeded,
            "entry melebihi budget harus ditolak");
    require(s_b.exists("survivor").value, "survivor harus tetap ada");
    require(!s_b.exists("oversized").value, "oversized tidak boleh tersimpan");

    // Part C: Update entry with payload >50% of max_ram_bytes succeeds
    StoreConfig cfg_c;
    cfg_c.storage_mode  = StorageMode::EphemeralRam;
    cfg_c.dimension     = 4;
    cfg_c.max_ram_bytes = 32 * 1024;
    cfg_c.full_policy   = FullPolicy::Reject;

    RagStore s_c;
    require(s_c.open(cfg_c).ok(), "open update-test gagal");
    require(s_c.upsert({"target", {1, 0, 0, 0}, std::string(10000, 'a'), {}}).ok(),
            "insert target gagal");
    auto r_upd = s_c.upsert({"target", {1, 0, 0, 0}, std::string(15000, 'b'), {}});
    require(r_upd.ok(), "update target dengan payload baru harus sukses");
    auto g = s_c.get("target");
    require(g.ok() && g.value.text.value().size() == 15000,
            "data setelah update harus sesuai");

    // Part D: Update slot tertua harus men-evict korban LRU lain, dan budget
    // ditegakkan terhadap footprint fisik arena (bukan hanya live bytes).
    StoreConfig cfg_d;
    cfg_d.storage_mode  = StorageMode::EphemeralRam;
    cfg_d.dimension     = 4;
    cfg_d.max_ram_bytes = 32 * 1024;
    cfg_d.full_policy   = FullPolicy::EvictOldest;

    RagStore s_d;
    require(s_d.open(cfg_d).ok(), "open update-oldest gagal");
    require(s_d.upsert({"d1", {1, 0, 0, 0}, std::string(10 * 1024, '1'), {}}).ok(),
            "insert d1 gagal");
    require(s_d.upsert({"d2", {0, 1, 0, 0}, std::string(10 * 1024, '2'), {}}).ok(),
            "insert d2 gagal");
    auto r_upd_old = s_d.upsert({"d1", {1, 0, 0, 0}, std::string(18 * 1024, 'U'), {}});
    require(r_upd_old.ok(), "update slot tertua harus sukses dengan eviksi: " + r_upd_old.error_message);
    require(!s_d.exists("d2").value && s_d.exists("d1").value,
            "d2 harus ter-evict, d1 tetap ada");
    require(s_d.stats().estimated_ram_bytes <= cfg_d.max_ram_bytes,
            "estimated_ram_bytes tidak boleh melebihi max_ram_bytes setelah update");

    // Part E: Update satu-satunya entri dengan payload <= budget tapi
    // payload + overhead > budget harus cepat gagal, BUKAN infinite loop.
    StoreConfig cfg_e;
    cfg_e.storage_mode  = StorageMode::EphemeralRam;
    cfg_e.dimension     = 4;
    cfg_e.max_ram_bytes = 32 * 1024;
    cfg_e.full_policy   = FullPolicy::EvictOldest;

    RagStore s_e;
    require(s_e.open(cfg_e).ok(), "open self-victim-test gagal");
    require(s_e.upsert({"solo", {1, 0, 0, 0}, std::string(1024, 'a'), {}}).ok(),
            "insert solo gagal");
    auto r_self = s_e.upsert({"solo", {1, 0, 0, 0}, std::string(32700, 'b'), {}});
    require(!r_self.ok() && r_self.status == StoreStatus::ErrorMemoryBudgetExceeded,
            "update self-victim harus return ErrorMemoryBudgetExceeded tanpa hang");
    require(s_e.exists("solo").value, "solo harus tetap ada setelah update ditolak");
}

} // namespace
