#include "rag-store/rag_store.hpp"
#include "common/math_utils.hpp"
#include "common/metadata_eval.hpp"
#include "common/path_utils.hpp"
#include "rag-store/store_config.hpp"
#include "storage/ephemeral_backend.hpp"
#include "storage/sqlite_backend.hpp"
#include "storage/storage_backend.hpp"
#include "vector/vector_table.hpp"
#include "vector/vector_codec.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <list>
#include <mutex>
#include <queue>
#include <shared_mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace simulacrum::rag {
namespace {

} // namespace

class RagStore::Impl {
public:
    ~Impl() { close(); }

    Result<void> open(const StoreConfig& config, bool force_ephemeral) {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        close_locked();

        if (config.dimension < 0 || config.sqlite_cache_kb <= 0 || config.sqlite_busy_timeout_ms < 0) {
            return Result<void>::error(StoreStatus::ErrorInvalidConfig, "Invalid StoreConfig parameters");
        }

        cfg_ = config;
        if (force_ephemeral) {
            cfg_.storage_mode = StorageMode::EphemeralRam;
            cfg_.db_path.clear();
        }

        if (!is_ephemeral() && (cfg_.db_path.empty() || !std::filesystem::path(cfg_.db_path).is_absolute())) {
            return Result<void>::error(
                StoreStatus::ErrorInvalidConfig,
                "StoreConfig::db_path must be a non-empty absolute path");
        }

        if (!is_ephemeral()) {
            std::string norm_path;
            std::string path_err;
            if (!normalize_absolute_db_path(cfg_.db_path, norm_path, path_err)) {
                return Result<void>::error(StoreStatus::ErrorInvalidConfig, std::move(path_err));
            }
            cfg_.db_path = norm_path;
            std::string dir_err;
            if (!ensure_parent_directory(std::filesystem::path(cfg_.db_path), dir_err)) {
                return Result<void>::error(StoreStatus::ErrorInvalidConfig, std::move(dir_err));
            }
        }

        if (cfg_.max_ram_bytes < kPerEntryIndexOverhead) {
            return Result<void>::error(
                StoreStatus::ErrorInvalidConfig,
                "max_ram_bytes must be >= per-entry index overhead (" +
                std::to_string(kPerEntryIndexOverhead) + " bytes)");
        }
        if (!is_ephemeral()) {
            const size_t disk_fixed_overhead = sat_add(
                sat_mul(static_cast<size_t>(cfg_.sqlite_cache_kb), 1024),
                cfg_.flush_threshold_bytes);
            if (disk_fixed_overhead > cfg_.max_ram_bytes ||
                (cfg_.max_ram_bytes - disk_fixed_overhead) < kPerEntryIndexOverhead) {
                return Result<void>::error(
                    StoreStatus::ErrorInvalidConfig,
                    "max_ram_bytes is too small for sqlite_cache_kb + flush_threshold_bytes + 1 entry");
            }
        }

        vec_table_ = std::make_unique<VectorTable>();
        vec_table_->configure(cfg_, is_ephemeral() || cfg_.lock_memory);

        if (is_ephemeral()) {
            backend_ = std::make_unique<EphemeralBackend>();
        } else {
            backend_ = std::make_unique<SqliteBackend>();
        }

        if (auto r = backend_->open(cfg_, *vec_table_); !r) {
            close_locked_noflush();
            return r;
        }

        cfg_.space_id = backend_->space_id();

        is_open_ = true;
        return Result<void>::success();
    }

    Result<void> flush() {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        if (!is_open_) {
            return Result<void>::error(StoreStatus::ErrorNotOpen, "Store is not open");
        }
        return backend_->flush();
    }

    void close() {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        close_locked();
    }

    bool is_open() const {
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        return is_open_;
    }

    Result<UpsertResult> upsert(const UpsertRequest& request) {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        if (!is_open_) return Result<UpsertResult>::error(StoreStatus::ErrorNotOpen, "Store is not open");

        if (!request.valid() || !valid_vector(request.embedding)) {
            return Result<UpsertResult>::error(StoreStatus::ErrorInvalidConfig,
                                               "Embedding must be non-empty and finite");
        }

        if (request.embedding.size() > static_cast<size_t>(std::numeric_limits<int32_t>::max())) {
            return Result<UpsertResult>::error(
                StoreStatus::ErrorInvalidConfig,
                "Embedding dimension exceeds int32_t max");
        }

        if (vec_table_->dimension() == 0) {
            cfg_.dimension = static_cast<int32_t>(request.embedding.size());
            vec_table_->set_dimension(cfg_.dimension);
            const size_t fixed_overhead = is_ephemeral()
                ? 0
                : sat_add(sat_mul(static_cast<size_t>(cfg_.sqlite_cache_kb), 1024),
                          cfg_.flush_threshold_bytes);
            if (auto r = vec_table_->recompute_capacity(fixed_overhead); !r) {
                cfg_.dimension = 0;
                vec_table_->set_dimension(0);
                return Result<UpsertResult>::error(r.status, r.error_message);
            }
            backend_->on_dimension_locked(vec_table_->dimension());
        } else if (static_cast<int32_t>(request.embedding.size()) != vec_table_->dimension()) {
            return Result<UpsertResult>::error(
                StoreStatus::ErrorDimensionMismatch,
                "Embedding dim=" + std::to_string(request.embedding.size()) +
                " mismatches store dim=" + std::to_string(vec_table_->dimension()));
        }

        std::string id = request.id;
        if (id.empty()) {
            do {
                id = "rec_" + std::to_string(id_counter_++);
            } while (vec_table_->contains(id));
        }

        const int64_t now = unix_now_ms();
        uint32_t existing_slot = 0;
        const bool is_insert = !vec_table_->find_slot(id, existing_slot);

        uint32_t slot = 0;
        if (is_insert) {
            if (vec_table_->entry_count() >= vec_table_->max_entries_limit()) {
                if (cfg_.full_policy == FullPolicy::Reject) {
                    return Result<UpsertResult>::error(
                        StoreStatus::ErrorDatabaseFull,
                        "Store reached max capacity (" + std::to_string(vec_table_->max_entries_limit()) + " entries)");
                }
                uint32_t victim_slot = vec_table_->oldest_slot();
                if (victim_slot == VectorTable::kNullSlot) {
                    return Result<UpsertResult>::error(
                        StoreStatus::ErrorDatabaseFull,
                        "Store reached max capacity (" + std::to_string(vec_table_->max_entries_limit()) + " entries)");
                }
                std::string victim_id = vec_table_->id_of_slot(victim_slot);
                remove_locked(victim_id);
            }

            if (vec_table_->entry_count() >= vec_table_->allocated_slots()) {
                if (auto r = vec_table_->ensure_capacity(vec_table_->entry_count() + 1); !r) {
                    return Result<UpsertResult>::error(r.status, r.error_message);
                }
            }

            slot = vec_table_->allocate_slot(id, now);
        } else {
            slot = existing_slot;
            vec_table_->touch_slot(slot, now);
        }

        if (auto r = backend_->prepare_upsert(id, request, slot, is_insert, now); !r) {
            if (is_insert) {
                vec_table_->remove_slot(slot);
            }
            return Result<UpsertResult>::error(r.status, r.error_message);
        }

        vec_table_->write_vector(slot, request.embedding);

        if (is_insert) {
            vec_table_->set_updated_at_of_slot(slot, now);
        } else {
            vec_table_->set_updated_at_of_slot(slot, now);
        }

        backend_->commit_upsert(slot, is_insert);

        if (!is_ephemeral() && should_auto_flush_locked()) {
            if (auto fr = backend_->flush(); !fr) {
                return Result<UpsertResult>::error(
                    fr.status,
                    "In-memory upsert succeeded, but auto-flush failed (data remains in dirty buffer): " +
                    fr.error_message);
            }
        }

        return Result<UpsertResult>::success({std::move(id), is_insert});
    }

    Result<BatchUpsertResult> upsert_batch(const BatchUpsertRequest& request) {
        if (!request.valid()) {
            return Result<BatchUpsertResult>::error(StoreStatus::ErrorInvalidConfig,
                                                    "BatchUpsertRequest must not be empty");
        }
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        if (!is_open_) {
            return Result<BatchUpsertResult>::error(StoreStatus::ErrorNotOpen, "Store is not open");
        }

        BatchUpsertResult out;
        out.items.reserve(request.requests.size());
        for (size_t i = 0; i < request.requests.size(); ++i) {
            auto r = upsert_locked(request.requests[i]);
            BatchUpsertResult::Item item;
            item.input_index   = i;
            item.status        = r.status;
            item.id            = r.value.id;
            item.inserted      = r.value.inserted;
            item.error_message = std::move(r.error_message);
            out.items.push_back(std::move(item));

            if (!is_ephemeral() && r.ok() && should_auto_flush_locked()) {
                if (auto fr = backend_->flush(); !fr) {
                    return Result<BatchUpsertResult>::error(
                        fr.status,
                        "Auto-flush failed during batch upsert (pending changes remain in dirty buffer): " +
                        fr.error_message);
                }
            }
        }

        return Result<BatchUpsertResult>::success(std::move(out));
    }

    Result<bool> remove(const std::string& id) {
        if (id.empty()) {
            return Result<bool>::error(StoreStatus::ErrorInvalidConfig, "Record id must not be empty");
        }
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        if (!is_open_) return Result<bool>::error(StoreStatus::ErrorNotOpen, "Store is not open");

        const bool removed = remove_locked(id);
        if (!is_ephemeral() && removed && should_auto_flush_locked()) {
            if (auto fr = backend_->flush(); !fr) {
                return Result<bool>::error(
                    fr.status,
                    "In-memory remove succeeded, but auto-flush failed (data remains in dirty buffer): " +
                    fr.error_message);
            }
        }
        return Result<bool>::success(removed);
    }

    Result<size_t> remove_by_filter(const MetadataFilter& filter) {
        if (filter.empty()) {
            return Result<size_t>::error(StoreStatus::ErrorInvalidConfig,
                                         "Filter must not be empty; use clear() to remove all");
        }
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        if (!is_open_) return Result<size_t>::error(StoreStatus::ErrorNotOpen, "Store is not open");

        std::vector<std::string> targets;
        if (auto r = backend_->collect_matching_ids(filter, targets); !r) {
            return Result<size_t>::error(r.status, r.error_message);
        }

        size_t removed = 0;
        for (const auto& id : targets) {
            if (remove_locked(id)) ++removed;
        }
        if (!is_ephemeral() && removed > 0 && should_auto_flush_locked()) {
            if (auto fr = backend_->flush(); !fr) {
                return Result<size_t>::error(
                    fr.status,
                    "In-memory remove_by_filter succeeded, but auto-flush failed (data remains in dirty buffer): " +
                    fr.error_message);
            }
        }
        return Result<size_t>::success(removed);
    }

    Result<void> clear() {
        std::unique_lock<std::shared_mutex> lock(rw_mutex_);
        if (!is_open_) return Result<void>::error(StoreStatus::ErrorNotOpen, "Store is not open");

        if (auto r = backend_->clear(); !r) {
            return r;
        }

        vec_table_->clear_entries();
        id_counter_ = 0;

        return Result<void>::success();
    }

    Result<RagRecord> get(const std::string& id, bool include_embedding) const {
        if (id.empty()) {
            return Result<RagRecord>::error(StoreStatus::ErrorInvalidConfig, "Record id must not be empty");
        }
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        if (!is_open_) return Result<RagRecord>::error(StoreStatus::ErrorNotOpen, "Store is not open");

        uint32_t slot = 0;
        if (!vec_table_->find_slot(id, slot)) {
            return Result<RagRecord>::error(StoreStatus::ErrorNotFound, "Record not found: " + id);
        }

        RagRecord rec;
        if (auto r = backend_->load_record_for_slot(slot, true, true, include_embedding, rec); !r) {
            return Result<RagRecord>::error(r.status, r.error_message);
        }
        return Result<RagRecord>::success(std::move(rec));
    }

    Result<bool> exists(const std::string& id) const {
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        if (!is_open_) return Result<bool>::error(StoreStatus::ErrorNotOpen, "Store is not open");
        return Result<bool>::success(vec_table_->contains(id));
    }

    Result<std::vector<RagRecord>> find_by_metadata(const MetadataFilter& filter,
                                                     size_t limit,
                                                     size_t offset) const {
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        if (!is_open_) {
            return Result<std::vector<RagRecord>>::error(StoreStatus::ErrorNotOpen, "Store is not open");
        }

        std::vector<std::string> ids;
        if (filter.empty()) {
            ids = vec_table_->all_ids();
        } else {
            if (auto r = backend_->collect_matching_ids(filter, ids); !r) {
                return Result<std::vector<RagRecord>>::error(r.status, r.error_message);
            }
        }

        std::vector<RagRecord> out;
        if (offset >= ids.size() || limit == 0) return Result<std::vector<RagRecord>>::success(std::move(out));

        const size_t end = std::min(ids.size(), offset + limit);
        out.reserve(end - offset);
        for (size_t i = offset; i < end; ++i) {
            uint32_t slot = 0;
            if (!vec_table_->find_slot(ids[i], slot)) continue;
            RagRecord rec;
            if (auto r = backend_->load_record_for_slot(slot, true, true, false, rec); !r) {
                return Result<std::vector<RagRecord>>::error(r.status, r.error_message);
            }
            out.push_back(std::move(rec));
        }
        return Result<std::vector<RagRecord>>::success(std::move(out));
    }

    Result<SearchResult> search(const SearchRequest& request, bool collect_metrics) const {
        if (!request.valid() || !valid_vector(request.query_vector)) {
            return Result<SearchResult>::error(StoreStatus::ErrorInvalidConfig,
                                               "Invalid query vector or top_k");
        }

        const auto t0 = std::chrono::steady_clock::now();
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        if (!is_open_) return Result<SearchResult>::error(StoreStatus::ErrorNotOpen, "Store is not open");

        if (vec_table_->entry_count() == 0 || vec_table_->dimension() == 0) {
            SearchResult empty_res;
            if (collect_metrics) {
                empty_res.elapsed_ms = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - t0).count();
            }
            return Result<SearchResult>::success(std::move(empty_res));
        }

        if (static_cast<int32_t>(request.query_vector.size()) != vec_table_->dimension()) {
            return Result<SearchResult>::error(
                StoreStatus::ErrorDimensionMismatch,
                "Query vector dim=" + std::to_string(request.query_vector.size()) +
                " does not match store dim=" + std::to_string(vec_table_->dimension()));
        }

        std::vector<uint32_t> candidate_slots;
        if (request.filter.empty()) {
            candidate_slots = vec_table_->active_slots();
        } else {
            std::vector<std::string> matching_ids;
            if (auto r = backend_->collect_matching_ids(request.filter, matching_ids); !r) {
                return Result<SearchResult>::error(r.status, r.error_message);
            }
            candidate_slots.reserve(matching_ids.size());
            for (const auto& id : matching_ids) {
                uint32_t slot = 0;
                if (vec_table_->find_slot(id, slot)) candidate_slots.push_back(slot);
            }
        }

        struct ScoredSlot {
            float    score;
            uint32_t slot;
            bool operator>(const ScoredSlot& o) const { return score > o.score; }
        };

        std::priority_queue<ScoredSlot, std::vector<ScoredSlot>, std::greater<ScoredSlot>> min_heap;
        const float* q = request.query_vector.data();

        for (uint32_t s : candidate_slots) {
            const float sc = vec_table_->score_slot(q, s);
            if (sc < request.min_score) continue;
            if (min_heap.size() < request.top_k) {
                min_heap.push({sc, s});
            } else if (sc > min_heap.top().score) {
                min_heap.pop();
                min_heap.push({sc, s});
            }
        }

        std::vector<ScoredSlot> winners;
        winners.reserve(min_heap.size());
        while (!min_heap.empty()) {
            winners.push_back(min_heap.top());
            min_heap.pop();
        }
        std::sort(winners.begin(), winners.end(),
                  [](const ScoredSlot& a, const ScoredSlot& b) { return a.score > b.score; });

        SearchResult out;
        out.scanned_count = candidate_slots.size();
        out.hits.reserve(winners.size());

        for (const auto& w : winners) {
            RagRecord rec;
            if (auto r = backend_->load_record_for_slot(w.slot, request.include_text,
                                                       request.include_metadata,
                                                       request.include_embedding, rec); !r) {
                return Result<SearchResult>::error(r.status, r.error_message);
            }
            SearchHit hit;
            hit.id         = std::move(rec.id);
            hit.score      = w.score;
            hit.text       = std::move(rec.text);
            hit.metadata   = std::move(rec.metadata);
            hit.embedding  = std::move(rec.embedding);
            hit.created_at = rec.created_at;
            hit.updated_at = rec.updated_at;
            out.hits.push_back(std::move(hit));
        }

        if (collect_metrics) {
            out.elapsed_ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - t0).count();
        }
        return Result<SearchResult>::success(std::move(out));
    }

    StoreStats stats() const {
        std::shared_lock<std::shared_mutex> lock(rw_mutex_);
        if (!is_open_ || !vec_table_ || !backend_) {
            return StoreStats{};
        }

        StoreStats s;
        s.storage_mode        = cfg_.storage_mode;
        s.locked_ram_bytes    = vec_table_->locked_ram_bytes() + backend_->locked_ram_bytes();
        s.memory_locked       = cfg_.lock_memory && !vec_table_->is_mlock_degraded()
                                && !backend_->is_mlock_degraded()
                                && (s.locked_ram_bytes > 0);
        s.entry_count         = vec_table_->entry_count();
        s.max_entries         = vec_table_->max_entries_limit();
        s.dimension           = vec_table_->dimension();
        s.precision           = cfg_.precision;
        s.metric              = cfg_.metric;
        s.space_id            = cfg_.space_id;
        s.pending_writes      = backend_->pending_writes();
        s.dirty_bytes         = backend_->dirty_bytes();
        s.estimated_ram_bytes = vec_table_->vector_buffer_bytes() +
                                vec_table_->entry_count() * kPerEntryIndexOverhead +
                                backend_->extra_ram_bytes();
        return s;
    }

private:
    bool is_ephemeral() const noexcept {
        return cfg_.storage_mode == StorageMode::EphemeralRam;
    }

    void close_locked() {
        if (is_open_ && cfg_.auto_flush_on_close && backend_->pending_writes() > 0) {
            (void)backend_->flush();
        }
        close_locked_noflush();
    }

    void close_locked_noflush() {
        if (backend_) backend_->close();
        is_open_ = false;
        if (vec_table_) vec_table_->clear();
        id_counter_ = 0;
    }

    bool should_auto_flush_locked() const noexcept {
        if (is_ephemeral()) return false;
        if (cfg_.flush_threshold_ops > 0 && backend_->pending_writes() >= cfg_.flush_threshold_ops) return true;
        if (cfg_.flush_threshold_bytes > 0 && backend_->dirty_bytes() >= cfg_.flush_threshold_bytes) return true;
        return false;
    }

    bool remove_locked(const std::string& id) {
        uint32_t slot = 0;
        if (!vec_table_->find_slot(id, slot)) return false;

        backend_->on_remove(slot);
        vec_table_->remove_slot(slot);
        return true;
    }

    Result<UpsertResult> upsert_locked(const UpsertRequest& request) {
        // This is called by upsert_batch with lock already held
        if (!request.valid() || !valid_vector(request.embedding)) {
            return Result<UpsertResult>::error(StoreStatus::ErrorInvalidConfig,
                                               "Embedding must be non-empty and finite");
        }

        if (request.embedding.size() > static_cast<size_t>(std::numeric_limits<int32_t>::max())) {
            return Result<UpsertResult>::error(
                StoreStatus::ErrorInvalidConfig,
                "Embedding dimension exceeds int32_t max");
        }

        if (vec_table_->dimension() == 0) {
            cfg_.dimension = static_cast<int32_t>(request.embedding.size());
            vec_table_->set_dimension(cfg_.dimension);
            const size_t fixed_overhead = is_ephemeral()
                ? 0
                : sat_add(sat_mul(static_cast<size_t>(cfg_.sqlite_cache_kb), 1024),
                          cfg_.flush_threshold_bytes);
            if (auto r = vec_table_->recompute_capacity(fixed_overhead); !r) {
                cfg_.dimension = 0;
                vec_table_->set_dimension(0);
                return Result<UpsertResult>::error(r.status, r.error_message);
            }
            backend_->on_dimension_locked(vec_table_->dimension());
        } else if (static_cast<int32_t>(request.embedding.size()) != vec_table_->dimension()) {
            return Result<UpsertResult>::error(
                StoreStatus::ErrorDimensionMismatch,
                "Embedding dim=" + std::to_string(request.embedding.size()) +
                " mismatches store dim=" + std::to_string(vec_table_->dimension()));
        }

        std::string id = request.id;
        if (id.empty()) {
            do {
                id = "rec_" + std::to_string(id_counter_++);
            } while (vec_table_->contains(id));
        }

        const int64_t now = unix_now_ms();
        uint32_t existing_slot = 0;
        const bool is_insert = !vec_table_->find_slot(id, existing_slot);

        uint32_t slot = 0;
        if (is_insert) {
            if (vec_table_->entry_count() >= vec_table_->max_entries_limit()) {
                if (cfg_.full_policy == FullPolicy::Reject) {
                    return Result<UpsertResult>::error(
                        StoreStatus::ErrorDatabaseFull,
                        "Store reached max capacity (" + std::to_string(vec_table_->max_entries_limit()) + " entries)");
                }
                uint32_t victim_slot = vec_table_->oldest_slot();
                if (victim_slot == VectorTable::kNullSlot) {
                    return Result<UpsertResult>::error(
                        StoreStatus::ErrorDatabaseFull,
                        "Store reached max capacity (" + std::to_string(vec_table_->max_entries_limit()) + " entries)");
                }
                std::string victim_id = vec_table_->id_of_slot(victim_slot);
                remove_locked(victim_id);
            }

            if (vec_table_->entry_count() >= vec_table_->allocated_slots()) {
                if (auto r = vec_table_->ensure_capacity(vec_table_->entry_count() + 1); !r) {
                    return Result<UpsertResult>::error(r.status, r.error_message);
                }
            }

            slot = vec_table_->allocate_slot(id, now);
        } else {
            slot = existing_slot;
            vec_table_->touch_slot(slot, now);
        }

        if (auto r = backend_->prepare_upsert(id, request, slot, is_insert, now); !r) {
            if (is_insert) {
                vec_table_->remove_slot(slot);
            }
            return Result<UpsertResult>::error(r.status, r.error_message);
        }

        vec_table_->write_vector(slot, request.embedding);

        if (is_insert) {
            vec_table_->set_updated_at_of_slot(slot, now);
        } else {
            vec_table_->set_updated_at_of_slot(slot, now);
        }

        backend_->commit_upsert(slot, is_insert);

        return Result<UpsertResult>::success({std::move(id), is_insert});
    }

    mutable std::shared_mutex rw_mutex_;
    StoreConfig               cfg_;
    std::unique_ptr<VectorTable> vec_table_;
    std::unique_ptr<StorageBackend> backend_;
    size_t  id_counter_ = 0;
    bool    is_open_ = false;
};

} // namespace simulacrum::rag

// ============================================================================
// Public wrapper
// ============================================================================

namespace simulacrum::rag {

RagStore::RagStore() : impl_(std::make_unique<Impl>()) {}
RagStore::~RagStore() = default;

Result<void> RagStore::open(const StoreConfig& config) {
    return impl_->open(config, false);
}

Result<void> RagStore::open(const std::string& config_json_path) {
    StoreConfig cfg;
    try {
        cfg = load_store_config(config_json_path, StoreConfig{});
    } catch (const std::exception& e) {
        return Result<void>::error(StoreStatus::ErrorInvalidConfig, e.what());
    }
    return impl_->open(cfg, false);
}

Result<void> RagStore::open_in_memory(const StoreConfig& config) {
    StoreConfig cfg = config;
    cfg.storage_mode = StorageMode::EphemeralRam;
    cfg.db_path.clear();
    return impl_->open(cfg, true);
}

Result<void> RagStore::flush() {
    return impl_->flush();
}

void RagStore::close() {
    impl_->close();
}

bool RagStore::is_open() const {
    return impl_->is_open();
}

Result<UpsertResult> RagStore::upsert(const UpsertRequest& request) {
    return impl_->upsert(request);
}

Result<BatchUpsertResult> RagStore::upsert_batch(const BatchUpsertRequest& request) {
    return impl_->upsert_batch(request);
}

Result<bool> RagStore::remove(const std::string& id) {
    return impl_->remove(id);
}

Result<size_t> RagStore::remove_by_filter(const MetadataFilter& filter) {
    return impl_->remove_by_filter(filter);
}

Result<void> RagStore::clear() {
    return impl_->clear();
}

Result<RagRecord> RagStore::get(const std::string& id, bool include_embedding) const {
    return impl_->get(id, include_embedding);
}

Result<bool> RagStore::exists(const std::string& id) const {
    return impl_->exists(id);
}

Result<std::vector<RagRecord>> RagStore::find_by_metadata(const MetadataFilter& filter,
                                                           size_t limit,
                                                           size_t offset) const {
    return impl_->find_by_metadata(filter, limit, offset);
}

Result<SearchResult> RagStore::search(const SearchRequest& request, bool collect_metrics) const {
    return impl_->search(request, collect_metrics);
}

StoreStats RagStore::stats() const {
    return impl_->stats();
}

} // namespace simulacrum::rag
