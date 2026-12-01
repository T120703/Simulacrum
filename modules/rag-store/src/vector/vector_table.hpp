#pragma once

#include "common/locked_buffer.hpp"
#include "rag-store/store_config.hpp"
#include "rag-store/store_status.hpp"
#include "rag-store/store_types.hpp"

#include <cstdint>
#include <limits>
#include <list>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::rag {

class VectorTable {
public:
    VectorTable() = default;
    ~VectorTable() = default;

    VectorTable(const VectorTable&) = delete;
    VectorTable& operator=(const VectorTable&) = delete;
    VectorTable(VectorTable&&) noexcept = default;
    VectorTable& operator=(VectorTable&&) noexcept = default;

    Result<void> configure(const StoreConfig& cfg, bool use_mmap);

    void set_dimension(int32_t dim);

    bool probe_lock();

    Result<void> recompute_capacity(size_t fixed_overhead = 0);
    Result<void> ensure_capacity(size_t needed_slots);

    uint32_t allocate_slot(const std::string& id, int64_t now);
    void touch_slot(uint32_t slot, int64_t now);
    void remove_slot(uint32_t slot) noexcept;
    static constexpr uint32_t kNullSlot = std::numeric_limits<uint32_t>::max();
    uint32_t oldest_slot() const noexcept;
    bool is_slot_active(uint32_t slot) const noexcept;

    void write_vector(uint32_t slot, const std::vector<float>& emb);
    std::vector<float> read_vector(uint32_t slot) const;
    float score_slot(const float* q, uint32_t slot) const;
    void zero_slot(uint32_t slot) noexcept;

    const void* vector_raw_ptr(uint32_t slot) const noexcept;
    void*       vector_raw_ptr_mut(uint32_t slot) noexcept;
    float       vector_scale(uint32_t slot) const noexcept;
    void        set_vector_scale(uint32_t slot, float scale) noexcept;

    bool find_slot(const std::string& id, uint32_t& slot) const noexcept;
    std::string id_of_slot(uint32_t slot) const;
    bool contains(const std::string& id) const noexcept;
    std::vector<std::string> all_ids() const;
    std::vector<uint32_t> active_slots() const;
    int64_t seq_of_slot(uint32_t slot) const noexcept;
    void set_seq_of_slot(uint32_t slot, int64_t seq) noexcept;
    int64_t created_at_of_slot(uint32_t slot) const noexcept;
    void set_created_at_of_slot(uint32_t slot, int64_t ts) noexcept;
    int64_t updated_at_of_slot(uint32_t slot) const noexcept;
    void set_updated_at_of_slot(uint32_t slot, int64_t ts) noexcept;

    void import_loaded_slot(uint32_t slot, const std::string& id, int64_t seq, int64_t created_at);

    size_t locked_ram_bytes() const noexcept;
    size_t vector_buffer_bytes() const noexcept;
    size_t entry_count() const noexcept;
    bool is_mlock_degraded() const noexcept { return mlock_degraded_; }

    size_t allocated_slots() const noexcept { return allocated_slots_; }
    size_t max_entries_limit() const noexcept { return max_entries_limit_; }
    int32_t dimension() const noexcept { return dimension_; }

    void clear() noexcept;
    void clear_entries() noexcept;

private:
    StoreConfig cfg_;
    int32_t dimension_ = 0;
    size_t max_entries_limit_ = 0;
    size_t allocated_slots_ = 0;
    bool mlock_degraded_ = false;

    detail::LockedBuffer<float>    vec_f32_;
    detail::LockedBuffer<uint16_t> vec_f16_;
    detail::LockedBuffer<int8_t>   vec_i8_;
    detail::LockedBuffer<float>    vec_i8_scales_;

    std::vector<uint32_t>                    free_slots_;
    std::vector<uint8_t>                     slot_active_;
    std::vector<std::string>                 slot_to_id_;
    std::vector<int64_t>                     slot_to_seq_;
    std::vector<int64_t>                     slot_created_at_;
    std::vector<int64_t>                     slot_updated_at_;
    std::list<uint32_t>                      lru_slots_;
    std::vector<std::list<uint32_t>::iterator> slot_lru_iters_;
    std::unordered_map<std::string, uint32_t> id_to_slot_;
    std::unordered_map<int64_t, uint32_t>    seq_to_slot_;

    size_t vector_buffer_bytes_locked() const noexcept;
    size_t compute_locked_ram_bytes_locked() const noexcept;
};

} // namespace simulacrum::rag
