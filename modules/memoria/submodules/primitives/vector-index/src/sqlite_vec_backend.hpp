#pragma once
#include "storage_backend.hpp"
#include <mutex>
#include <unordered_map>
#include <unordered_set>

struct sqlite3;
namespace simulacrum::memoria {
class SqliteVecBackend final : public VectorStorageBackend {
public:
    SqliteVecBackend() = default;
    ~SqliteVecBackend() override { close(); }
    SqliteVecBackend(const SqliteVecBackend&) = delete;
    SqliteVecBackend& operator=(const SqliteVecBackend&) = delete;
    Result<void> open(const VectorStoreConfig&, VectorTable&) override;
    void close() override;
    bool is_open() const noexcept override { return is_open_; }
    void on_dimension_locked(int32_t) override;
    Result<void> prepare_upsert(const std::string&, const UpsertRequest&, uint32_t, bool, int64_t) override;
    void commit_upsert(uint32_t, bool) override;
    Result<void> update_metadata(const std::string&, uint32_t, const MetadataMap&, int64_t) override;
    void on_remove(uint32_t) override;
    Result<void> flush() override;
    bool should_auto_flush() const noexcept override;
    size_t pending_writes() const noexcept override { return pending_ops_; }
    size_t dirty_bytes() const noexcept override { return dirty_bytes_; }
    size_t extra_ram_bytes() const noexcept override;
    size_t locked_ram_bytes() const noexcept override { return 0; }
    bool is_mlock_degraded() const noexcept override { return false; }
    std::string space_id() const noexcept override { return cfg_.space_id; }
    Result<void> load_record_for_slot(uint32_t,bool,bool,bool,VectorRecord&) const override;
    Result<void> collect_matching_ids(const MetadataFilter&,std::vector<std::string>&) const override;
    Result<bool> slot_matches_filter(uint32_t,const MetadataFilter&) const override;
    Result<void> clear() override;
private:
    struct Pending { uint32_t slot=0; std::string id; std::optional<std::string> text; MetadataMap metadata; int64_t created=0, updated=0; bool metadata_only=false; };
    Result<void> exec_sql(const char*);
    Result<void> schema();
    Result<void> load_metadata();
    Result<void> load_vectors();
    static size_t dirty_size(const Pending&);
    mutable std::mutex mutex_;
    sqlite3* db_=nullptr;
    VectorStoreConfig cfg_;
    VectorTable* table_=nullptr;
    bool is_open_=false;
    std::unordered_map<std::string,Pending> upserts_;
    std::unordered_set<std::string> deletes_;
    size_t pending_ops_=0, dirty_bytes_=0;
};
using SqliteBackend = SqliteVecBackend;
}