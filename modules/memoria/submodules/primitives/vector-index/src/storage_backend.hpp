#pragma once

#include "memoria/vector_index/vector_types.hpp"
#include "vector_table.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace simulacrum::memoria {
class VectorStorageBackend {
public:
    virtual ~VectorStorageBackend() = default;
    virtual Result<void> open(const VectorStoreConfig&, VectorTable&) = 0;
    virtual void close() = 0;
    virtual bool is_open() const noexcept = 0;
    virtual void on_dimension_locked(int32_t) = 0;
    virtual Result<void> prepare_upsert(const std::string&, const UpsertRequest&, uint32_t, bool, int64_t) = 0;
    virtual void commit_upsert(uint32_t, bool) = 0;
    virtual Result<void> update_metadata(const std::string&, uint32_t, const MetadataMap&, int64_t) = 0;
    virtual void on_remove(uint32_t) = 0;
    virtual Result<void> flush() = 0;
    virtual bool should_auto_flush() const noexcept = 0;
    virtual size_t pending_writes() const noexcept = 0;
    virtual size_t dirty_bytes() const noexcept = 0;
    virtual size_t extra_ram_bytes() const noexcept = 0;
    virtual size_t locked_ram_bytes() const noexcept = 0;
    virtual bool is_mlock_degraded() const noexcept = 0;
    virtual std::string space_id() const noexcept = 0;
    virtual Result<void> load_record_for_slot(uint32_t, bool, bool, bool, VectorRecord&) const = 0;
    virtual Result<void> collect_matching_ids(const MetadataFilter&, std::vector<std::string>&) const = 0;
    virtual Result<bool> slot_matches_filter(uint32_t, const MetadataFilter&) const = 0;
    virtual Result<void> clear() = 0;
};
} // namespace simulacrum::memoria
