#pragma once
#include "vector_codec.hpp"
#include "memoria/locked_memory/locked_buffer.hpp"
#include <list>
#include <limits>
#include <unordered_map>

namespace simulacrum::memoria {
class VectorTable {
public:
 VectorTable()=default; VectorTable(const VectorTable&)=delete; VectorTable& operator=(const VectorTable&)=delete;
 static constexpr uint32_t kNullSlot=std::numeric_limits<uint32_t>::max();
 Result<void> configure(const VectorStoreConfig&,bool use_mmap); void set_dimension(int32_t d) noexcept{dimension_=d;} bool probe_lock();
 Result<void> recompute_capacity(size_t fixed_overhead=0); Result<void> ensure_capacity(size_t needed_slots);
 uint32_t allocate_slot(const std::string&,int64_t); void touch_slot(uint32_t,int64_t); void remove_slot(uint32_t) noexcept;
 uint32_t oldest_slot() const noexcept; uint32_t oldest_slot_except(uint32_t) const noexcept; bool is_slot_active(uint32_t) const noexcept;
 void write_vector(uint32_t,const std::vector<float>&); std::vector<float> read_vector(uint32_t) const;
 float score_slot(const float*,uint32_t) const; float score_slot(const detail::PreparedQueryScore&,uint32_t) const; void zero_slot(uint32_t) noexcept;
 const void* vector_raw_ptr(uint32_t) const noexcept; void* vector_raw_ptr_mut(uint32_t) noexcept; float vector_scale(uint32_t) const noexcept; void set_vector_scale(uint32_t,float) noexcept;
 bool find_slot(const std::string&,uint32_t&) const noexcept; std::string id_of_slot(uint32_t) const; bool contains(const std::string&) const noexcept;
 std::vector<std::string> all_ids() const; std::vector<uint32_t> active_slots() const;
 int64_t seq_of_slot(uint32_t) const noexcept; void set_seq_of_slot(uint32_t,int64_t) noexcept; int64_t created_at_of_slot(uint32_t) const noexcept; void set_created_at_of_slot(uint32_t,int64_t) noexcept; int64_t updated_at_of_slot(uint32_t) const noexcept; void set_updated_at_of_slot(uint32_t,int64_t) noexcept;
 void import_loaded_slot(uint32_t,const std::string&,int64_t,int64_t);
 size_t locked_ram_bytes() const noexcept; size_t vector_buffer_bytes() const noexcept; size_t entry_count() const noexcept; bool is_mlock_degraded() const noexcept{return mlock_degraded_;}
 size_t allocated_slots() const noexcept{return allocated_slots_;} size_t max_entries_limit() const noexcept{return max_entries_limit_;} int32_t dimension() const noexcept{return dimension_;}
 void clear() noexcept; void clear_entries() noexcept;
private:
 VectorStoreConfig cfg_; int32_t dimension_=0; size_t max_entries_limit_=0,allocated_slots_=0; bool mlock_degraded_=false;
 mem::LockedBuffer<float> vec_f32_,vec_i8_scales_; mem::LockedBuffer<uint16_t> vec_f16_; mem::LockedBuffer<int8_t> vec_i8_;
 std::vector<uint32_t> free_slots_; std::vector<uint8_t> slot_active_; std::vector<std::string> slot_to_id_; std::vector<int64_t> slot_to_seq_,slot_created_at_,slot_updated_at_;
 std::list<uint32_t> lru_slots_; std::vector<std::list<uint32_t>::iterator> slot_lru_iters_; std::unordered_map<std::string,uint32_t> id_to_slot_;
};
} // namespace simulacrum::memoria
