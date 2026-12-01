#include "storage/ephemeral_backend.hpp"

#include "common/math_utils.hpp"
#include "common/metadata_eval.hpp"
#include "rag-store/store_config.hpp"
#include "vector/vector_codec.hpp"

#include <algorithm>
#include <cstring>
#include <iostream>
#include <string>

namespace simulacrum::rag {

namespace {

} // namespace

Result<void> EphemeralBackend::open(const StoreConfig& cfg, VectorTable& vec_table) {
    cfg_ = cfg;
    vec_table_ = &vec_table;

    if (!cfg_.db_path.empty()) {
        return Result<void>::error(
            StoreStatus::ErrorInvalidConfig,
            "StoreConfig::db_path must be empty when storage_mode is EphemeralRam");
    }
    if (cfg_.max_ram_bytes < 4096) {
        return Result<void>::error(
            StoreStatus::ErrorInvalidConfig,
            "max_ram_bytes must be >= 4096 for EphemeralRam");
    }

    text_arena_.configure(true, cfg_.lock_memory, cfg_.strict_mlock);
    if (!text_arena_.probe_lock_page()) {
        return Result<void>::error(
            StoreStatus::ErrorMemoryLockFailed,
            "Failed to mlock memory pages for EphemeralRam (check RLIMIT_MEMLOCK)");
    }
    if (cfg_.lock_memory && !vec_table_->probe_lock()) {
        if (cfg_.strict_mlock) {
            return Result<void>::error(
                StoreStatus::ErrorMemoryLockFailed,
                "Failed to mlock memory pages for EphemeralRam (check RLIMIT_MEMLOCK)");
        }
    }

    if (cfg_.dimension > 0) {
        if (auto r = vec_table_->recompute_capacity(0); !r) {
            return r;
        }
    }

    is_open_ = true;
    return Result<void>::success();
}

void EphemeralBackend::close() {
    is_open_ = false;
    text_arena_.configure(true, cfg_.lock_memory, cfg_.strict_mlock);
    text_arena_.clear();
    ephemeral_slots_.clear();
    live_arena_bytes_ = 0;
}

void EphemeralBackend::on_dimension_locked(int32_t dim) {
    cfg_.dimension = dim;
}

Result<void> EphemeralBackend::prepare_upsert(const std::string& resolved_id,
                                               const UpsertRequest& req, uint32_t slot,
                                               bool is_insert, int64_t now) {
    (void)resolved_id;
    const size_t payload_bytes = compute_payload_bytes(req.text, req.metadata);
    const size_t vec_slot_bytes = detail::bytes_per_slot_vector(vec_table_->dimension(), cfg_.precision);
    const size_t per_entry_overhead = sat_add(vec_slot_bytes, kPerEntryIndexOverhead);

    size_t old_payload_on_slot = 0;
    if (!is_insert && slot < ephemeral_slots_.size()) {
        const auto& rec = ephemeral_slots_[slot];
        old_payload_on_slot = rec.text_len;
        for (const auto& m : rec.meta) {
            old_payload_on_slot = sat_add(old_payload_on_slot, m.k_len);
            old_payload_on_slot = sat_add(old_payload_on_slot, m.v_len);
        }
    }

    const size_t min_entry_need = sat_add(
        sat_add(payload_bytes, is_insert ? 0 : old_payload_on_slot),
        per_entry_overhead);
    if (min_entry_need > cfg_.max_ram_bytes) {
        return Result<void>::error(
            StoreStatus::ErrorMemoryBudgetExceeded,
            "Entry payload exceeds EphemeralRam max_ram_bytes budget");
    }

    auto projected_over_budget = [&]() -> bool {
        const size_t arena_now = text_arena_.size();
        const bool staging_will_compact =
            arena_now > 8192 && arena_now > sat_mul(live_arena_bytes_, 2);
        const size_t arena_base = staging_will_compact ? live_arena_bytes_ : arena_now;
        const size_t arena_peak = sat_add(arena_base, payload_bytes);
        const size_t overhead = sat_mul(vec_table_->entry_count(), per_entry_overhead);
        return sat_add(arena_peak, overhead) > cfg_.max_ram_bytes;
    };

    if (projected_over_budget() && text_arena_.size() > live_arena_bytes_) {
        if (auto cr = compact_arena_locked(); !cr) return cr;
    }

    if (cfg_.full_policy == FullPolicy::EvictOldest) {
        while (projected_over_budget()) {
            uint32_t victim_slot = vec_table_->oldest_slot();
            if (victim_slot == VectorTable::kNullSlot || victim_slot == slot) break;

            zero_ephemeral_slot_data(victim_slot);
            vec_table_->remove_slot(victim_slot);

            if (text_arena_.size() > live_arena_bytes_) {
                if (auto cr = compact_arena_locked(); !cr) return cr;
            }
        }
    }

    if (projected_over_budget()) {
        return Result<void>::error(
            StoreStatus::ErrorMemoryBudgetExceeded,
            "Entry payload exceeds EphemeralRam max_ram_bytes budget");
    }

    EphemeralSlotRecord new_rec;
    size_t added_bytes = 0;
    if (auto sr = stage_ephemeral_payload(req.text, req.metadata, new_rec, added_bytes); !sr) {
        return sr;
    }

    // Capture space remaining after freeing old slot data BEFORE zero_ephemeral_slot_data
    // modifies live_arena_bytes_ (avoids unsigned underflow).
    size_t arena_after_free = (live_arena_bytes_ >= old_payload_on_slot)
                                  ? (live_arena_bytes_ - old_payload_on_slot)
                                  : 0;

    if (!is_insert) {
        zero_ephemeral_slot_data(slot);
        vec_table_->set_updated_at_of_slot(slot, now);
        if (vec_table_->created_at_of_slot(slot) == 0) {
            vec_table_->set_created_at_of_slot(slot, now);
        }
    } else {
        vec_table_->set_created_at_of_slot(slot, now);
    }

    vec_table_->set_updated_at_of_slot(slot, now);
    if (ephemeral_slots_.size() <= slot) {
        ephemeral_slots_.resize(slot + 1);
    }
    ephemeral_slots_[slot] = std::move(new_rec);
    live_arena_bytes_ = sat_add(arena_after_free, added_bytes);

    return Result<void>::success();
}

void EphemeralBackend::commit_upsert(uint32_t slot, bool is_insert) {
    // No-op: everything is done in prepare_upsert for EphemeralRam
    (void)slot;
    (void)is_insert;
}

void EphemeralBackend::on_remove(uint32_t slot) {
    vec_table_->zero_slot(slot);
    zero_ephemeral_slot_data(slot);
    if (text_arena_.size() > 8192 && text_arena_.size() > sat_mul(live_arena_bytes_, 2)) {
        (void)compact_arena_locked();
    }
}

Result<void> EphemeralBackend::flush() {
    // EphemeralRam: flush is a no-op (no disk persistence)
    return Result<void>::success();
}

size_t EphemeralBackend::extra_ram_bytes() const noexcept {
    return text_arena_.capacity_bytes();
}

Result<void> EphemeralBackend::load_record_for_slot(uint32_t slot, bool include_text,
                                                     bool include_metadata,
                                                     bool include_embedding,
                                                     RagRecord& out) const {
    const std::string& id = vec_table_->id_of_slot(slot);
    out.id = id;
    out.text.reset();
    out.metadata.clear();
    out.embedding.clear();

    const EphemeralSlotRecord& rec = ephemeral_slots_[slot];
    const char* base = text_arena_.data();
    if (include_text && rec.has_text) {
        if (rec.text_len == 0 || !base) {
            out.text = std::string();
        } else {
            out.text = std::string(base + rec.text_off, rec.text_len);
        }
    }
    if (include_metadata && base) {
        for (const auto& m : rec.meta) {
            std::string k = (m.k_len > 0) ? std::string(base + m.k_off, m.k_len) : std::string();
            std::string v = (m.v_len > 0) ? std::string(base + m.v_off, m.v_len) : std::string();
            out.metadata.emplace(std::move(k), std::move(v));
        }
    }
    out.created_at = vec_table_->created_at_of_slot(slot);
    out.updated_at = vec_table_->updated_at_of_slot(slot);
    if (include_embedding && vec_table_->dimension() > 0) {
        out.embedding = vec_table_->read_vector(slot);
    }
    return Result<void>::success();
}

Result<void> EphemeralBackend::collect_matching_ids(const MetadataFilter& filter,
                                                     std::vector<std::string>& out_ids) const {
    out_ids.clear();

    for (uint32_t s = 0; s < vec_table_->allocated_slots(); ++s) {
        if (!vec_table_->is_slot_active(s)) continue;
        if (ephemeral_metadata_matches(ephemeral_slots_[s], text_arena_, filter)) {
            out_ids.push_back(vec_table_->id_of_slot(s));
        }
    }
    std::sort(out_ids.begin(), out_ids.end());
    return Result<void>::success();
}

Result<void> EphemeralBackend::stage_ephemeral_payload(const std::optional<std::string>& text,
                                                        const MetadataMap& meta,
                                                        EphemeralSlotRecord& out_rec,
                                                        size_t& out_added_bytes) {
    out_added_bytes = compute_payload_bytes(text, meta);

    if (text_arena_.size() > 8192 && text_arena_.size() > sat_mul(live_arena_bytes_, 2)) {
        if (auto cr = compact_arena_locked(); !cr) return cr;
    }

    const size_t old_size = text_arena_.size();
    const size_t new_size = sat_add(old_size, out_added_bytes);
    if (new_size == std::numeric_limits<size_t>::max()) {
        return Result<void>::error(StoreStatus::ErrorMemoryBudgetExceeded,
                                   "EphemeralRam arena size overflow");
    }

    if (out_added_bytes > 0) {
        if (!text_arena_.resize(new_size)) {
            return Result<void>::error(StoreStatus::ErrorMemoryLockFailed,
                                       "Failed to allocate/mlock EphemeralRam payload arena");
        }
    }

    char* dst = text_arena_.data();
    size_t cursor = old_size;

    out_rec.has_text = text.has_value();
    out_rec.text_off = cursor;
    out_rec.text_len = text ? text->size() : 0;
    if (text && !text->empty()) {
        std::memcpy(dst + cursor, text->data(), text->size());
        cursor += text->size();
    }

    out_rec.meta.clear();
    out_rec.meta.reserve(meta.size());
    for (const auto& kv : meta) {
        MetaSlice ms;
        ms.k_off = cursor;
        ms.k_len = kv.first.size();
        if (!kv.first.empty()) {
            std::memcpy(dst + cursor, kv.first.data(), kv.first.size());
            cursor += kv.first.size();
        }
        ms.v_off = cursor;
        ms.v_len = kv.second.size();
        if (!kv.second.empty()) {
            std::memcpy(dst + cursor, kv.second.data(), kv.second.size());
            cursor += kv.second.size();
        }
        out_rec.meta.push_back(ms);
    }

    return Result<void>::success();
}

void EphemeralBackend::zero_ephemeral_slot_data(uint32_t slot) noexcept {
    if (slot >= ephemeral_slots_.size()) return;
    EphemeralSlotRecord& rec = ephemeral_slots_[slot];
    char* base = text_arena_.data();
    if (base) {
        if (rec.has_text && rec.text_len > 0 && rec.text_off + rec.text_len <= text_arena_.size()) {
            detail::secure_zero(base + rec.text_off, rec.text_len);
            live_arena_bytes_ -= std::min(live_arena_bytes_, rec.text_len);
        }
        for (const auto& m : rec.meta) {
            if (m.k_len > 0 && m.k_off + m.k_len <= text_arena_.size()) {
                detail::secure_zero(base + m.k_off, m.k_len);
                live_arena_bytes_ -= std::min(live_arena_bytes_, m.k_len);
            }
            if (m.v_len > 0 && m.v_off + m.v_len <= text_arena_.size()) {
                detail::secure_zero(base + m.v_off, m.v_len);
                live_arena_bytes_ -= std::min(live_arena_bytes_, m.v_len);
            }
        }
    }
    rec.has_text = false;
    rec.text_off = 0;
    rec.text_len = 0;
    rec.meta.clear();
}

Result<void> EphemeralBackend::compact_arena_locked() {
    detail::LockedBuffer<char> next_arena;
    next_arena.configure(true, cfg_.lock_memory, cfg_.strict_mlock);
    if (live_arena_bytes_ > 0) {
        if (!next_arena.resize(live_arena_bytes_)) {
            return Result<void>::error(StoreStatus::ErrorMemoryLockFailed,
                                       "Failed to allocate/mlock compacted EphemeralRam arena");
        }
    } else {
        if (!next_arena.probe_lock_page()) {
            return Result<void>::error(StoreStatus::ErrorMemoryLockFailed,
                                       "Failed to probe mlock on compacted EphemeralRam arena");
        }
    }

    char* dst = next_arena.data();
    const char* src = text_arena_.data();
    size_t cursor = 0;

    for (uint32_t s = 0; s < ephemeral_slots_.size(); ++s) {
        if (!vec_table_->is_slot_active(s)) continue;
        EphemeralSlotRecord& rec = ephemeral_slots_[s];
        if (rec.has_text && rec.text_len > 0) {
            std::memcpy(dst + cursor, src + rec.text_off, rec.text_len);
            rec.text_off = cursor;
            cursor += rec.text_len;
        } else {
            rec.text_off = 0;
        }
        for (auto& m : rec.meta) {
            if (m.k_len > 0) {
                std::memcpy(dst + cursor, src + m.k_off, m.k_len);
                m.k_off = cursor;
                cursor += m.k_len;
            } else {
                m.k_off = 0;
            }
            if (m.v_len > 0) {
                std::memcpy(dst + cursor, src + m.v_off, m.v_len);
                m.v_off = cursor;
                cursor += m.v_len;
            } else {
                m.v_off = 0;
            }
        }
    }

    text_arena_ = std::move(next_arena);
    return Result<void>::success();
}

size_t EphemeralBackend::compute_payload_bytes(const std::optional<std::string>& text,
                                                 const MetadataMap& meta) {
    size_t total = text ? text->size() : 0;
    for (const auto& kv : meta) {
        total = sat_add(total, sat_add(kv.first.size(), kv.second.size()));
    }
    return total;
}

bool EphemeralBackend::ephemeral_metadata_matches(const EphemeralSlotRecord& rec,
                                                    const detail::LockedBuffer<char>& arena,
                                                    const MetadataFilter& filter) {
    const char* base = arena.data();
    auto slice_sv = [&](size_t off, size_t len) -> std::string_view {
        return (len == 0 || !base) ? std::string_view{} : std::string_view(base + off, len);
    };
    auto find_val = [&](const std::string& key, std::string_view& out_val) -> bool {
        for (const auto& m : rec.meta) {
            if (slice_sv(m.k_off, m.k_len) == key) {
                out_val = slice_sv(m.v_off, m.v_len);
                return true;
            }
        }
        return false;
    };

    for (const auto& cond : filter.conditions) {
        std::string_view val;
        const bool found = find_val(cond.key, val);
        if (cond.op == MetadataFilter::Condition::Op::Equals) {
            if (!found) return false;
            bool match = false;
            for (const auto& v : cond.values) {
                if (val == v) { match = true; break; }
            }
            if (!match) return false;
        } else if (cond.op == MetadataFilter::Condition::Op::NotEquals) {
            if (found) {
                bool match = false;
                for (const auto& v : cond.values) {
                    if (val == v) { match = true; break; }
                }
                if (match) return false;
            }
        } else if (cond.op == MetadataFilter::Condition::Op::In) {
            if (!found) return false;
            bool match = false;
            for (const auto& v : cond.values) {
                if (val == v) { match = true; break; }
            }
            if (!match) return false;
        }
    }
    return true;
}

Result<void> EphemeralBackend::clear() {
    text_arena_.configure(true, cfg_.lock_memory, cfg_.strict_mlock);
    text_arena_.clear();
    ephemeral_slots_.clear();
    live_arena_bytes_ = 0;
    (void)text_arena_.probe_lock_page();
    return Result<void>::success();
}

} // namespace simulacrum::rag
