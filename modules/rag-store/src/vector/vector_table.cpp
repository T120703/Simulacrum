#include "vector/vector_table.hpp"
#include "common/math_utils.hpp"
#include "vector/vector_codec.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

namespace simulacrum::rag {

Result<void> VectorTable::configure(const StoreConfig& cfg, bool use_mmap) {
    cfg_ = cfg;
    dimension_ = cfg.dimension;
    mlock_degraded_ = false;

    vec_f32_.configure(use_mmap, cfg.lock_memory, cfg.strict_mlock);
    vec_f16_.configure(use_mmap, cfg.lock_memory, cfg.strict_mlock);
    vec_i8_.configure(use_mmap, cfg.lock_memory, cfg.strict_mlock);
    vec_i8_scales_.configure(use_mmap, cfg.lock_memory, cfg.strict_mlock);

    return Result<void>::success();
}

void VectorTable::set_dimension(int32_t dim) {
    dimension_ = dim;
}

bool VectorTable::probe_lock() {
    switch (cfg_.precision) {
        case VectorPrecision::Float32: return vec_f32_.probe_lock_page();
        case VectorPrecision::Float16: return vec_f16_.probe_lock_page();
        case VectorPrecision::Int8:    return vec_i8_.probe_lock_page() && vec_i8_scales_.probe_lock_page();
    }
    return vec_f32_.probe_lock_page();
}

Result<void> VectorTable::recompute_capacity(size_t fixed_overhead) {
    if (dimension_ <= 0) return Result<void>::success();

    const size_t entry_cost = sat_add(
        detail::bytes_per_slot_vector(dimension_, cfg_.precision),
        kPerEntryIndexOverhead);
    const size_t min_required = entry_cost;

    size_t available_ram = cfg_.max_ram_bytes;
    if (available_ram > fixed_overhead) {
        available_ram -= fixed_overhead;
    } else {
        available_ram = 0;
    }

    if (min_required == std::numeric_limits<size_t>::max() ||
        available_ram < min_required) {
        return Result<void>::error(
            StoreStatus::ErrorInvalidConfig,
            "max_ram_bytes is too small for even 1 entry with dim=" + std::to_string(dimension_));
    }

    const size_t computed_max = available_ram / entry_cost;
    max_entries_limit_ = (cfg_.max_entries > 0)
                             ? std::min(cfg_.max_entries, computed_max)
                             : computed_max;
    if (max_entries_limit_ == 0) {
        return Result<void>::error(StoreStatus::ErrorInvalidConfig, "Computed max_entries is 0");
    }
    return Result<void>::success();
}

Result<void> VectorTable::ensure_capacity(size_t needed_slots) {
    if (needed_slots <= allocated_slots_) return Result<void>::success();
    size_t new_cap = std::max<size_t>(allocated_slots_ == 0 ? 64 : allocated_slots_ * 2, needed_slots);
    new_cap = std::min(new_cap, max_entries_limit_);
    const size_t dim = static_cast<size_t>(dimension_);

    switch (cfg_.precision) {
        case VectorPrecision::Float32:
            if (!vec_f32_.resize(new_cap * dim)) {
                return Result<void>::error(StoreStatus::ErrorMemoryLockFailed,
                                           "Failed to allocate/mlock Float32 vector buffer");
            }
            if (cfg_.lock_memory && !vec_f32_.is_locked()) mlock_degraded_ = true;
            break;
        case VectorPrecision::Float16:
            if (!vec_f16_.resize(new_cap * dim)) {
                return Result<void>::error(StoreStatus::ErrorMemoryLockFailed,
                                           "Failed to allocate/mlock Float16 vector buffer");
            }
            if (cfg_.lock_memory && !vec_f16_.is_locked()) mlock_degraded_ = true;
            break;
        case VectorPrecision::Int8:
            // BUG-4 FIX: ensure both buffers are sized before modifying state.
            // Probe required capacity first; if either resize fails, no state has changed.
            if (!vec_i8_.resize(new_cap * dim)) {
                return Result<void>::error(StoreStatus::ErrorMemoryLockFailed,
                                           "Failed to allocate/mlock Int8 vector buffer");
            }
            if (!vec_i8_scales_.resize(new_cap)) {
                // Roll back vec_i8_ to previous capacity to avoid inconsistency
                vec_i8_.resize(allocated_slots_ * dim);
                return Result<void>::error(StoreStatus::ErrorMemoryLockFailed,
                                           "Failed to allocate/mlock Int8 scale buffer");
            }
            if (cfg_.lock_memory && (!vec_i8_.is_locked() || !vec_i8_scales_.is_locked())) {
                mlock_degraded_ = true;
            }
            break;
    }

    slot_active_.resize(new_cap, 0);
    slot_to_id_.resize(new_cap);
    slot_to_seq_.resize(new_cap, 0);
    slot_created_at_.resize(new_cap, 0);
    slot_updated_at_.resize(new_cap, 0);
    slot_lru_iters_.resize(new_cap);
    allocated_slots_ = new_cap;
    return Result<void>::success();
}

uint32_t VectorTable::allocate_slot(const std::string& id, int64_t now) {
    uint32_t slot = 0;
    if (!free_slots_.empty()) {
        slot = free_slots_.back();
        free_slots_.pop_back();
    } else {
        slot = static_cast<uint32_t>(id_to_slot_.size());
    }

    slot_active_[slot]     = 1;
    slot_to_id_[slot]      = id;
    slot_to_seq_[slot]     = 0;
    slot_created_at_[slot] = now;
    lru_slots_.push_back(slot);
    slot_lru_iters_[slot]  = std::prev(lru_slots_.end());
    id_to_slot_[id]        = slot;

    return slot;
}

void VectorTable::touch_slot(uint32_t slot, int64_t now) {
    lru_slots_.splice(lru_slots_.end(), lru_slots_, slot_lru_iters_[slot]);
    if (slot_created_at_[slot] == 0) {
        slot_created_at_[slot] = now;
    }
    slot_updated_at_[slot] = now;
}

void VectorTable::remove_slot(uint32_t slot) noexcept {
    lru_slots_.erase(slot_lru_iters_[slot]);
    slot_active_[slot]     = 0;
    if (!slot_to_id_[slot].empty()) {
        id_to_slot_.erase(slot_to_id_[slot]);
    }
    slot_to_id_[slot].clear();
    if (slot_to_seq_[slot] != 0) {
        seq_to_slot_.erase(slot_to_seq_[slot]);
    }
    slot_to_seq_[slot]     = 0;
    slot_created_at_[slot] = 0;
    slot_updated_at_[slot] = 0;
    free_slots_.push_back(slot);
}

uint32_t VectorTable::oldest_slot() const noexcept {
    if (lru_slots_.empty()) return kNullSlot;
    return lru_slots_.front();
}

bool VectorTable::is_slot_active(uint32_t slot) const noexcept {
    return slot < slot_active_.size() && slot_active_[slot] != 0;
}

void VectorTable::write_vector(uint32_t slot, const std::vector<float>& emb) {
    const size_t offset = static_cast<size_t>(slot) * static_cast<size_t>(dimension_);
    if (cfg_.precision == VectorPrecision::Float32) {
        std::memcpy(vec_f32_.data() + offset, emb.data(), emb.size() * sizeof(float));
    } else if (cfg_.precision == VectorPrecision::Float16) {
        for (int32_t i = 0; i < dimension_; ++i) {
            vec_f16_[offset + static_cast<size_t>(i)] = detail::float_to_f16(emb[static_cast<size_t>(i)]);
        }
    } else {
        vec_i8_scales_[slot] = detail::quantize_int8(emb.data(), dimension_, vec_i8_.data() + offset);
    }
}

std::vector<float> VectorTable::read_vector(uint32_t slot) const {
    std::vector<float> out(static_cast<size_t>(dimension_));
    const size_t offset = static_cast<size_t>(slot) * static_cast<size_t>(dimension_);
    if (cfg_.precision == VectorPrecision::Float32) {
        std::memcpy(out.data(), vec_f32_.data() + offset, out.size() * sizeof(float));
    } else if (cfg_.precision == VectorPrecision::Float16) {
        for (int32_t i = 0; i < dimension_; ++i) {
            out[static_cast<size_t>(i)] = detail::f16_to_float(vec_f16_[offset + static_cast<size_t>(i)]);
        }
    } else {
        const float s = vec_i8_scales_[slot];
        for (int32_t i = 0; i < dimension_; ++i) {
            out[static_cast<size_t>(i)] = static_cast<float>(vec_i8_[offset + static_cast<size_t>(i)]) * s;
        }
    }
    return out;
}

float VectorTable::score_slot(const float* q, uint32_t slot) const {
    const size_t offset = static_cast<size_t>(slot) * static_cast<size_t>(dimension_);
    switch (cfg_.precision) {
        case VectorPrecision::Float32:
            return detail::score_f32(q, vec_f32_.data() + offset, dimension_, cfg_.metric);
        case VectorPrecision::Float16:
            return detail::score_f16(q, vec_f16_.data() + offset, dimension_, cfg_.metric);
        case VectorPrecision::Int8:
            return detail::score_i8(q, vec_i8_.data() + offset, vec_i8_scales_[slot], dimension_, cfg_.metric);
    }
    return 0.0f;
}

const void* VectorTable::vector_raw_ptr(uint32_t slot) const noexcept {
    const size_t offset = static_cast<size_t>(slot) * static_cast<size_t>(dimension_);
    if (cfg_.precision == VectorPrecision::Float32 && vec_f32_.data()) {
        return vec_f32_.data() + offset;
    }
    if (cfg_.precision == VectorPrecision::Float16 && vec_f16_.data()) {
        return vec_f16_.data() + offset;
    }
    if (cfg_.precision == VectorPrecision::Int8 && vec_i8_.data()) {
        return vec_i8_.data() + offset;
    }
    return nullptr;
}

void* VectorTable::vector_raw_ptr_mut(uint32_t slot) noexcept {
    const size_t offset = static_cast<size_t>(slot) * static_cast<size_t>(dimension_);
    if (cfg_.precision == VectorPrecision::Float32 && vec_f32_.data()) {
        return vec_f32_.data() + offset;
    }
    if (cfg_.precision == VectorPrecision::Float16 && vec_f16_.data()) {
        return vec_f16_.data() + offset;
    }
    if (cfg_.precision == VectorPrecision::Int8 && vec_i8_.data()) {
        return vec_i8_.data() + offset;
    }
    return nullptr;
}

float VectorTable::vector_scale(uint32_t slot) const noexcept {
    if (cfg_.precision == VectorPrecision::Int8) {
        return vec_i8_scales_[slot];
    }
    return 1.0f;
}

void VectorTable::set_vector_scale(uint32_t slot, float scale) noexcept {
    if (cfg_.precision == VectorPrecision::Int8) {
        vec_i8_scales_[slot] = scale;
    }
}

void VectorTable::zero_slot(uint32_t slot) noexcept {
    if (dimension_ <= 0 || slot >= allocated_slots_) return;
    const size_t offset = static_cast<size_t>(slot) * static_cast<size_t>(dimension_);
    if (cfg_.precision == VectorPrecision::Float32 && vec_f32_.data()) {
        detail::secure_zero(vec_f32_.data() + offset, static_cast<size_t>(dimension_) * sizeof(float));
    } else if (cfg_.precision == VectorPrecision::Float16 && vec_f16_.data()) {
        detail::secure_zero(vec_f16_.data() + offset, static_cast<size_t>(dimension_) * sizeof(uint16_t));
    } else if (cfg_.precision == VectorPrecision::Int8 && vec_i8_.data()) {
        detail::secure_zero(vec_i8_.data() + offset, static_cast<size_t>(dimension_) * sizeof(int8_t));
        if (vec_i8_scales_.data()) vec_i8_scales_[slot] = 1.0f;
    }
}

bool VectorTable::find_slot(const std::string& id, uint32_t& slot) const noexcept {
    auto it = id_to_slot_.find(id);
    if (it == id_to_slot_.end()) return false;
    slot = it->second;
    return true;
}

std::string VectorTable::id_of_slot(uint32_t slot) const {
    return slot_to_id_[slot];
}

bool VectorTable::contains(const std::string& id) const noexcept {
    return id_to_slot_.find(id) != id_to_slot_.end();
}

std::vector<std::string> VectorTable::all_ids() const {
    std::vector<std::string> ids;
    ids.reserve(id_to_slot_.size());
    for (const auto& kv : id_to_slot_) ids.push_back(kv.first);
    std::sort(ids.begin(), ids.end());
    return ids;
}

std::vector<uint32_t> VectorTable::active_slots() const {
    std::vector<uint32_t> slots;
    slots.reserve(id_to_slot_.size());
    for (uint32_t s = 0; s < slot_active_.size(); ++s) {
        if (slot_active_[s]) slots.push_back(s);
    }
    return slots;
}

void VectorTable::import_loaded_slot(uint32_t slot, const std::string& id, int64_t seq, int64_t created_at) {
    slot_active_[slot]     = 1;
    slot_to_id_[slot]      = id;
    slot_to_seq_[slot]     = seq;
    slot_created_at_[slot] = created_at;
    lru_slots_.push_back(slot);
    slot_lru_iters_[slot]  = std::prev(lru_slots_.end());
    id_to_slot_[id]        = slot;
    seq_to_slot_[seq]      = slot;
}

int64_t VectorTable::seq_of_slot(uint32_t slot) const noexcept {
    return slot_to_seq_[slot];
}

void VectorTable::set_seq_of_slot(uint32_t slot, int64_t seq) noexcept {
    slot_to_seq_[slot] = seq;
}

int64_t VectorTable::created_at_of_slot(uint32_t slot) const noexcept {
    return slot_created_at_[slot];
}

void VectorTable::set_created_at_of_slot(uint32_t slot, int64_t ts) noexcept {
    slot_created_at_[slot] = ts;
}

int64_t VectorTable::updated_at_of_slot(uint32_t slot) const noexcept {
    return slot_updated_at_[slot];
}

void VectorTable::set_updated_at_of_slot(uint32_t slot, int64_t ts) noexcept {
    slot_updated_at_[slot] = ts;
}

size_t VectorTable::locked_ram_bytes() const noexcept {
    return compute_locked_ram_bytes_locked();
}

size_t VectorTable::vector_buffer_bytes() const noexcept {
    return vector_buffer_bytes_locked();
}

size_t VectorTable::entry_count() const noexcept {
    return id_to_slot_.size();
}

void VectorTable::clear_entries() noexcept {
    vec_f32_.clear();
    vec_f16_.clear();
    vec_i8_.clear();
    vec_i8_scales_.clear();

    allocated_slots_ = 0;
    free_slots_.clear();
    slot_active_.clear();
    slot_to_id_.clear();
    slot_to_seq_.clear();
    slot_created_at_.clear();
    slot_updated_at_.clear();
    slot_lru_iters_.clear();
    lru_slots_.clear();
    id_to_slot_.clear();
    seq_to_slot_.clear();
    mlock_degraded_ = false;
}

void VectorTable::clear() noexcept {
    clear_entries();
    max_entries_limit_ = 0;
    dimension_ = 0;
}

size_t VectorTable::vector_buffer_bytes_locked() const noexcept {
    if (allocated_slots_ == 0 || dimension_ <= 0) return 0;
    if (cfg_.lock_memory) {
        switch (cfg_.precision) {
            case VectorPrecision::Float32: return vec_f32_.capacity_bytes();
            case VectorPrecision::Float16: return vec_f16_.capacity_bytes();
            case VectorPrecision::Int8:    return vec_i8_.capacity_bytes() + vec_i8_scales_.capacity_bytes();
        }
    }
    return allocated_slots_ * detail::bytes_per_slot_vector(dimension_, cfg_.precision);
}

size_t VectorTable::compute_locked_ram_bytes_locked() const noexcept {
    size_t total = 0;
    if (vec_f32_.is_locked())       total += vec_f32_.capacity_bytes();
    if (vec_f16_.is_locked())       total += vec_f16_.capacity_bytes();
    if (vec_i8_.is_locked())        total += vec_i8_.capacity_bytes();
    if (vec_i8_scales_.is_locked()) total += vec_i8_scales_.capacity_bytes();
    return total;
}

} // namespace simulacrum::rag
