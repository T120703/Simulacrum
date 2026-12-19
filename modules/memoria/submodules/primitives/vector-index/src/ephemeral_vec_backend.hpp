#pragma once

#include "storage_backend.hpp"
#include "memoria/locked_memory/locked_buffer.hpp"

#include <optional>

namespace simulacrum::memoria {

class EphemeralVecBackend final : public VectorStorageBackend {
public:
    EphemeralVecBackend() = default;
    ~EphemeralVecBackend() override = default;
    EphemeralVecBackend(const EphemeralVecBackend&) = delete;
    EphemeralVecBackend& operator=(const EphemeralVecBackend&) = delete;

    Result<void> open(const VectorStoreConfig&, VectorTable&) override;
    void close() override;
    bool is_open() const noexcept override { return is_open_; }
    void on_dimension_locked(int32_t) override;
    Result<void> prepare_upsert(const std::string&, const UpsertRequest&, uint32_t, bool, int64_t) override;
    void commit_upsert(uint32_t, bool) override;
    Result<void> update_metadata(const std::string&, uint32_t, const MetadataMap&, int64_t) override;
    void on_remove(uint32_t) override;
    Result<void> flush() override;
    bool should_auto_flush() const noexcept override { return false; }
    size_t pending_writes() const noexcept override { return 0; }
    size_t dirty_bytes() const noexcept override { return 0; }
    size_t extra_ram_bytes() const noexcept override;
    size_t locked_ram_bytes() const noexcept override;
    bool is_mlock_degraded() const noexcept override;
    std::string space_id() const noexcept override;
    Result<void> load_record_for_slot(uint32_t, bool, bool, bool, VectorRecord&) const override;
    Result<void> collect_matching_ids(const MetadataFilter&, std::vector<std::string>&) const override;
    Result<bool> slot_matches_filter(uint32_t, const MetadataFilter&) const override;
    Result<void> clear() override;

private:
    struct MetaSlice { size_t k_off=0, k_len=0, v_off=0, v_len=0; };
    struct SlotRecord { bool has_text=false; size_t text_off=0, text_len=0; std::vector<MetaSlice> meta; };
    Result<void> stage_payload(const std::optional<std::string>&, const MetadataMap&, SlotRecord&, size_t&);
    void zero_slot_data(uint32_t) noexcept;
    Result<void> compact_arena();
    static size_t payload_bytes(const std::optional<std::string>&, const MetadataMap&) noexcept;
    static size_t record_bytes(const SlotRecord&) noexcept;
    bool matches(const SlotRecord&, const MetadataFilter&) const noexcept;

    VectorStoreConfig cfg_;
    VectorTable* vec_table_=nullptr;
    bool is_open_=false;
    mem::LockedBuffer<char> arena_;
    std::vector<SlotRecord> slots_;
    size_t live_bytes_=0;
};

} // namespace simulacrum::memoria
