#pragma once

#include "storage/storage_backend.hpp"
#include "vector/vector_table.hpp"

#include <cstdint>
#include <list>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace simulacrum::rag {

class EphemeralBackend : public StorageBackend {
public:
    EphemeralBackend() = default;
    ~EphemeralBackend() override = default;

    EphemeralBackend(const EphemeralBackend&) = delete;
    EphemeralBackend& operator=(const EphemeralBackend&) = delete;
    EphemeralBackend(EphemeralBackend&&) = default;
    EphemeralBackend& operator=(EphemeralBackend&&) = default;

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
    bool should_auto_flush() const noexcept override { return false; }

    size_t pending_writes() const noexcept override { return 0; }
    size_t dirty_bytes() const noexcept override { return 0; }
    size_t extra_ram_bytes() const noexcept override;
    size_t locked_ram_bytes() const noexcept override {
        return text_arena_.is_locked() ? text_arena_.capacity_bytes() : 0;
    }
    bool is_mlock_degraded() const noexcept override {
        return cfg_.lock_memory && !text_arena_.is_locked();
    }
    std::string space_id() const noexcept override { return cfg_.space_id; }

    Result<void> load_record_for_slot(uint32_t slot, bool include_text,
                                       bool include_metadata,
                                       bool include_embedding,
                                       RagRecord& out) const override;
    Result<void> collect_matching_ids(const MetadataFilter& filter,
                                       std::vector<std::string>& out_ids) const override;

    Result<void> clear() override;

private:
    struct MetaSlice {
        size_t k_off = 0;
        size_t k_len = 0;
        size_t v_off = 0;
        size_t v_len = 0;
    };

    struct EphemeralSlotRecord {
        bool                   has_text = false;
        size_t                 text_off = 0;
        size_t                 text_len = 0;
        std::vector<MetaSlice> meta;
    };

    Result<void> stage_ephemeral_payload(const std::optional<std::string>& text,
                                          const MetadataMap& meta,
                                          EphemeralSlotRecord& out_rec,
                                          size_t& out_added_bytes);
    void zero_ephemeral_slot_data(uint32_t slot) noexcept;
    Result<void> compact_arena_locked();
    static size_t compute_payload_bytes(const std::optional<std::string>& text,
                                         const MetadataMap& meta);
    static bool ephemeral_metadata_matches(const EphemeralSlotRecord& rec,
                                            const detail::LockedBuffer<char>& arena,
                                            const MetadataFilter& filter);

    StoreConfig               cfg_;
    VectorTable*              vec_table_ = nullptr;
    bool                      is_open_ = false;

    detail::LockedBuffer<char>       text_arena_;
    std::vector<EphemeralSlotRecord> ephemeral_slots_;
    size_t                           live_arena_bytes_ = 0;
};

} // namespace simulacrum::rag
