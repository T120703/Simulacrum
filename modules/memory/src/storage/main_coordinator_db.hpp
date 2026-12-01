#pragma once

#include "memory/memory_config.hpp"
#include "memory/memory_status.hpp"
#include "memory/memory_types.hpp"

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

struct sqlite3;

namespace simulacrum::memory {

// Pengelola DB Utama (<storage_dir>/memory_main.sqlite):
// - memory_meta      : versi skema & counter ID
// - memory_locations : indeks lokasi O(1) memory_id <-> (node_id, storage_group, status)
// - Koneksi & transaksi juga dipakai langsung oleh HcsrGraphIndex (Tahap 3).
class MainCoordinatorDB {
public:
    MainCoordinatorDB() = default;
    ~MainCoordinatorDB();

    MainCoordinatorDB(const MainCoordinatorDB&) = delete;
    MainCoordinatorDB& operator=(const MainCoordinatorDB&) = delete;

    Result<void> open(const std::string& db_path, const MemoryConfig& cfg);
    void         close();
    bool         is_open() const noexcept { return db_ != nullptr; }

    // Transaksi eksplisit (untuk menjaga atomisitas lokasi + graf H-CSR)
    Result<void> begin_transaction();
    Result<void> commit_transaction();
    void         rollback_transaction() noexcept;

    // Alokasi ID baru (mis. "M-000001" / "E-000001") + uint32_t node_id padat untuk CSR
    Result<void> allocate_ids(const std::string& id_prefix,
                              std::string& out_memory_id,
                              uint32_t& out_node_id);

    // CRUD Indeks Lokasi
    Result<void>           upsert_location(const MemoryLocation& loc);
    Result<void>           update_status(const std::string& memory_id,
                                         const std::string& new_status,
                                         int32_t supersede_depth,
                                         int64_t updated_at);
    Result<void>           set_has_conflict(const std::string& memory_id,
                                            bool has_conflict,
                                            int64_t updated_at);
    Result<bool>           remove_location(const std::string& memory_id);

    Result<MemoryLocation> find_location(const std::string& memory_id) const;
    Result<MemoryLocation> find_location_by_node_id(uint32_t node_id) const;

    Result<std::vector<MemoryLocation>> list_locations(const std::string& storage_group = "",
                                                       const std::string& status_filter = "") const;

    Result<void> fill_stats(MemoryStats& stats) const;

    // Akses internal terkontrol untuk HcsrGraphIndex (Tahap 3)
    sqlite3*    raw_handle() const noexcept { return db_; }
    std::mutex& db_mutex() const noexcept { return mutex_; }

private:
    Result<void> exec_locked(const char* sql) const;
    Result<void> init_pragmas_and_schema_locked(const MemoryConfig& cfg);
    Result<uint64_t> next_sequence_locked(const std::string& meta_key);

    mutable std::mutex mutex_;
    sqlite3*           db_ = nullptr;
};

} // namespace simulacrum::memory
