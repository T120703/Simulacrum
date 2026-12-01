#pragma once

#include "memory/memory_config.hpp"
#include "memory/memory_status.hpp"
#include "memory/memory_types.hpp"

#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

struct sqlite3;

namespace simulacrum::memory {

// Pengelola DB Konten Utama per Kelompok Jenis (<storage_dir>/shards/<group>.sqlite).
// Membuka koneksi shard secara lazy dan menyimpan record 3 zona penuh secara aman.
class ShardStoreManager {
public:
    ShardStoreManager() = default;
    ~ShardStoreManager();

    ShardStoreManager(const ShardStoreManager&) = delete;
    ShardStoreManager& operator=(const ShardStoreManager&) = delete;

    Result<void> open(const std::string& shards_dir, const MemoryConfig& cfg);
    void         close();
    bool         is_open() const noexcept { return open_; }

    Result<void>         put_record(const std::string& storage_group, const MemoryRecord& record);
    Result<MemoryRecord> get_record(const std::string& storage_group, const std::string& memory_id);
    Result<bool>         remove_record(const std::string& storage_group, const std::string& memory_id);

    // Update cepat field zona system tanpa menulis ulang JSON payload bila tidak berubah
    Result<void>         update_system_fields(const std::string& storage_group,
                                              const SystemFields& sys);

    // Pindahkan record lintas shard (mis. saat overwrite() mengubah template ke storage_group lain)
    Result<void>         move_record(const std::string& old_group,
                                     const std::string& new_group,
                                     const MemoryRecord& updated_record);

    // Untuk rebuild_search_index() atau inspeksi isi shard
    Result<std::vector<MemoryRecord>> list_records(const std::string& storage_group,
                                                   const std::string& status_filter = "");

    std::string shard_file_path(const std::string& storage_group) const;

private:
    static std::string sanitize_group_name(const std::string& group);
    Result<sqlite3*>   get_or_open_shard_locked(const std::string& storage_group);

    mutable std::mutex                      mutex_;
    bool                                    open_ = false;
    std::string                             shards_dir_;
    MemoryConfig                            cfg_;
    std::unordered_map<std::string, sqlite3*> shards_;
};

} // namespace simulacrum::memory
