#pragma once

#include "storage/storage_backend.hpp"
#include "vector/vector_table.hpp"

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct sqlite3;

namespace simulacrum::rag {

class SqliteBackend : public StorageBackend {
public:
    SqliteBackend() = default;
    ~SqliteBackend() override = default;

    SqliteBackend(const SqliteBackend&) = delete;
    SqliteBackend& operator=(const SqliteBackend&) = delete;
    SqliteBackend(SqliteBackend&&) = default;
    SqliteBackend& operator=(SqliteBackend&&) = default;

    Result<void> open(const StoreConfig& cfg, VectorTable& vec_table) override;
    void close() override;
    bool is_open() const noexcept override { return is_open_; }

    void on_dimension_locked(int32_t dim) override;

    Result<void> prepare_upsert(const std::string& resolved_id,
                                const UpsertRequest& req, uint32_t slot,
                                bool is_insert, int64_t now) override;
    void commit_upsert(uint32_t slot, bool is_insert) override;
    void on_remove(uint32_t slot) override;

    Result<void> flush() override;
    bool should_auto_flush() const noexcept override;

    size_t pending_writes() const noexcept override { return pending_ops_; }
    size_t dirty_bytes() const noexcept override { return dirty_bytes_; }
    size_t extra_ram_bytes() const noexcept override;
    size_t locked_ram_bytes() const noexcept override { return 0; }
    bool is_mlock_degraded() const noexcept override { return false; }
    std::string space_id() const noexcept override { return cfg_.space_id; }

    Result<void> load_record_for_slot(uint32_t slot, bool include_text,
                                       bool include_metadata,
                                       bool include_embedding,
                                       RagRecord& out) const override;
    Result<void> collect_matching_ids(const MetadataFilter& filter,
                                       std::vector<std::string>& out_ids) const override;

    Result<void> clear() override;

private:
    struct PendingUpsert {
        uint32_t                   slot = 0;
        std::string                id;
        std::optional<std::string> text;
        MetadataMap                metadata;
        int64_t                    created_at = 0;
        int64_t                    updated_at = 0;
    };

    Result<void> exec_sql(const char* sql);
    Result<void> apply_pragmas_and_schema();
    Result<std::unordered_map<std::string, std::string>> read_store_meta();
    Result<void> write_meta_key(const std::string& k, const std::string& v);
    Result<void> load_or_init_metadata();
    Result<void> load_vectors_from_sqlite();

    static size_t compute_upsert_dirty_bytes(const PendingUpsert& u);

    mutable std::mutex        db_mutex_;
    sqlite3*                  db_ = nullptr;
    StoreConfig               cfg_;
    VectorTable*              vec_table_ = nullptr;
    bool                      is_open_ = false;

    std::unordered_map<std::string, PendingUpsert> pending_upserts_;
    std::unordered_set<std::string>                pending_deletes_;
    size_t pending_ops_ = 0;
    size_t dirty_bytes_ = 0;
};

} // namespace simulacrum::rag
