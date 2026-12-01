#pragma once

#include "rag-store/rag_store.hpp"
#include "vector/vector_table.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace simulacrum::rag {

class StorageBackend {
public:
    StorageBackend() = default;
    virtual ~StorageBackend() = default;

    StorageBackend(const StorageBackend&) = delete;
    StorageBackend& operator=(const StorageBackend&) = delete;
    StorageBackend(StorageBackend&&) = default;
    StorageBackend& operator=(StorageBackend&&) = default;

    virtual Result<void> open(const StoreConfig& cfg, VectorTable& vec_table) = 0;
    virtual void close() = 0;
    virtual bool is_open() const noexcept = 0;

    virtual void on_dimension_locked(int32_t dim) = 0;

    virtual Result<void> prepare_upsert(const std::string& resolved_id,
                                        const UpsertRequest& req, uint32_t slot,
                                        bool is_insert, int64_t now) = 0;
    virtual void commit_upsert(uint32_t slot, bool is_insert) = 0;
    virtual void on_remove(uint32_t slot) = 0;

    virtual Result<void> flush() = 0;
    virtual bool should_auto_flush() const noexcept = 0;

    virtual size_t pending_writes() const noexcept = 0;
    virtual size_t dirty_bytes() const noexcept = 0;
    virtual size_t extra_ram_bytes() const noexcept = 0;
    virtual size_t locked_ram_bytes() const noexcept = 0;
    virtual bool is_mlock_degraded() const noexcept = 0;
    virtual std::string space_id() const noexcept = 0;

    virtual Result<void> load_record_for_slot(uint32_t slot, bool include_text,
                                               bool include_metadata,
                                               bool include_embedding,
                                               RagRecord& out) const = 0;
    virtual Result<void> collect_matching_ids(const MetadataFilter& filter,
                                               std::vector<std::string>& out_ids) const = 0;

    virtual Result<void> clear() = 0;
};

} // namespace simulacrum::rag
