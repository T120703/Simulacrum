#pragma once

#include "memoria/common/core_types.hpp"
#include "memoria/common/status.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace simulacrum::memoria {

enum class VectorStorageMode : uint8_t { Disk = 0, EphemeralRam = 1 };
inline const char* vector_storage_mode_name(VectorStorageMode mode) noexcept {
    return mode == VectorStorageMode::EphemeralRam ? "ephemeral_ram" : "disk";
}
inline bool parse_vector_storage_mode(const std::string& value, VectorStorageMode& out) noexcept {
    if (value == "disk") { out = VectorStorageMode::Disk; return true; }
    if (value == "ephemeral_ram") { out = VectorStorageMode::EphemeralRam; return true; }
    return false;
}

struct MetadataFilter {
    struct Condition {
        enum class Op : uint8_t { Equals, NotEquals, In };
        std::string key;
        Op op = Op::Equals;
        std::vector<std::string> values;
    };
    std::vector<Condition> conditions;
    MetadataFilter& equals(std::string key, std::string value) {
        conditions.push_back({std::move(key), Condition::Op::Equals, {std::move(value)}}); return *this;
    }
    MetadataFilter& not_equals(std::string key, std::string value) {
        conditions.push_back({std::move(key), Condition::Op::NotEquals, {std::move(value)}}); return *this;
    }
    MetadataFilter& in(std::string key, std::vector<std::string> values) {
        conditions.push_back({std::move(key), Condition::Op::In, std::move(values)}); return *this;
    }
    bool empty() const noexcept { return conditions.empty(); }
};

struct VectorStoreConfig {
    VectorStorageMode storage_mode = VectorStorageMode::Disk;
    std::string db_path;
    bool lock_memory = false;
    bool strict_mlock = true;
    bool pinned_in_manager = false;
    int32_t dimension = 0;
    VectorPrecision precision = VectorPrecision::Float16;
    DistanceMetric metric = DistanceMetric::Cosine;
    std::string space_id;
    size_t max_ram_bytes = 16ull * 1024ull * 1024ull;
    size_t max_entries = 0;
    FullPolicy full_policy = FullPolicy::Reject;
    int32_t sqlite_cache_kb = 256;
    int32_t sqlite_busy_timeout_ms = 3000;
    JournalMode journal_mode = JournalMode::Truncate;
    size_t flush_threshold_ops = 64;
    size_t flush_threshold_bytes = 256ull * 1024ull;
    bool auto_flush_on_close = true;
};
struct VectorManagerConfig {
    size_t max_total_ram_bytes = 32ull * 1024ull * 1024ull;
    bool flush_on_evict = true;
    bool allow_ephemeral_evict = false;
    VectorStoreConfig default_store_config;
};
struct UpsertRequest {
    std::string id;
    std::vector<float> embedding;
    std::optional<std::string> text;
    MetadataMap metadata;
    bool valid() const noexcept { return !embedding.empty(); }
};
struct BatchUpsertRequest {
    std::vector<UpsertRequest> requests;
    bool valid() const noexcept { return !requests.empty(); }
};
struct UpsertResult { std::string id; bool inserted = false; };
struct BatchUpsertResult {
    struct Item {
        size_t input_index = 0;
        MemoriaStatus status = MemoriaStatus::Success;
        std::string id;
        bool inserted = false;
        std::string error_message;
        bool ok() const noexcept { return status == MemoriaStatus::Success; }
    };
    std::vector<Item> items;
    size_t successful_count() const noexcept {
        size_t n = 0; for (const auto& item : items) if (item.ok()) ++n; return n;
    }
    size_t failed_count() const noexcept { return items.size() - successful_count(); }
};
struct VectorRecord {
    std::string id;
    std::optional<std::string> text;
    MetadataMap metadata;
    std::vector<float> embedding;
    int64_t created_at = 0;
    int64_t updated_at = 0;
};
struct ScoreDistributionStats {
    size_t count = 0;
    float min = 0.0f, max = 0.0f, mean = 0.0f, stddev = 0.0f, median = 0.0f;
    float p75 = 0.0f, p90 = 0.0f;
};
struct VectorSearchRequest {
    std::vector<float> query_vector;
    size_t top_k = 8;
    float min_score = -1e9f;
    MetadataFilter filter;
    std::vector<std::string> candidate_ids;
    bool include_text = false;
    bool include_metadata = false;
    bool include_embedding = false;
    bool collect_score_stats = false;
    bool valid() const noexcept { return !query_vector.empty() && top_k > 0; }
};
struct VectorSearchHit {
    std::string id;
    float score = 0.0f;
    std::optional<std::string> text;
    MetadataMap metadata;
    std::vector<float> embedding;
    int64_t created_at = 0;
    int64_t updated_at = 0;
};
struct VectorSearchResult {
    std::vector<VectorSearchHit> hits;
    size_t scanned_count = 0;
    double elapsed_ms = 0.0;
    ScoreDistributionStats score_stats;
};
struct VectorStoreStats {
    VectorStorageMode storage_mode = VectorStorageMode::Disk;
    bool memory_locked = false;
    size_t locked_ram_bytes = 0;
    size_t entry_count = 0;
    size_t max_entries = 0;
    int32_t dimension = 0;
    VectorPrecision precision = VectorPrecision::Float16;
    DistanceMetric metric = DistanceMetric::Cosine;
    std::string space_id;
    size_t pending_writes = 0;
    size_t dirty_bytes = 0;
    size_t estimated_ram_bytes = 0;
};
} // namespace simulacrum::memoria
