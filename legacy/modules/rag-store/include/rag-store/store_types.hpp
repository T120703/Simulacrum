#pragma once

#include "rag-store/metadata.hpp"
#include "rag-store/store_config.hpp"
#include "rag-store/store_status.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace simulacrum::rag {

struct UpsertRequest {
    std::string                id;        // kosong = auto-generate
    std::vector<float>         embedding; // wajib non-empty
    std::optional<std::string> text;      // opsional
    MetadataMap                metadata;

    bool valid() const { return !embedding.empty(); }
};

struct BatchUpsertRequest {
    std::vector<UpsertRequest> requests;
    bool valid() const { return !requests.empty(); }
};

struct UpsertResult {
    std::string id;
    bool        inserted = false;
};

struct BatchUpsertResult {
    struct Item {
        size_t      input_index = 0;
        StoreStatus status      = StoreStatus::Success;
        std::string id;
        bool        inserted    = false;
        std::string error_message;

        bool ok() const { return status == StoreStatus::Success; }
    };

    std::vector<Item> items;

    size_t successful_count() const {
        size_t n = 0;
        for (const auto& item : items) {
            if (item.ok()) ++n;
        }
        return n;
    }
    size_t failed_count() const { return items.size() - successful_count(); }
    bool valid() const { return !items.empty(); }
};

struct RagRecord {
    std::string                id;
    std::optional<std::string> text;
    MetadataMap                metadata;
    std::vector<float>         embedding;
    int64_t                    created_at = 0;
    int64_t                    updated_at = 0;
};

struct SearchRequest {
    std::vector<float> query_vector;
    size_t             top_k             = 5;
    // Catatan skor: untuk semua metrik, skor lebih besar = lebih mirip.
    // Euclidean menggunakan 1.0f / (1.0f + L2_distance), rentang (0, 1].
    float              min_score         = -1e9f;
    MetadataFilter     filter;
    bool               include_text      = true;
    bool               include_metadata  = true;
    bool               include_embedding = false;

    bool valid() const { return !query_vector.empty() && top_k > 0; }
};

struct SearchHit {
    std::string                id;
    float                      score = 0.0f;
    std::optional<std::string> text;
    MetadataMap                metadata;
    std::vector<float>         embedding;
    int64_t                    created_at = 0;
    int64_t                    updated_at = 0;
};

struct SearchResult {
    std::vector<SearchHit> hits;
    size_t                 scanned_count = 0;
    double                 elapsed_ms    = 0.0;
};

struct StoreStats {
    StorageMode     storage_mode        = StorageMode::Disk;
    bool            memory_locked       = false;
    size_t          locked_ram_bytes    = 0;
    size_t          entry_count         = 0;
    size_t          max_entries         = 0;
    int32_t         dimension           = 0;
    VectorPrecision precision           = VectorPrecision::Float32;
    DistanceMetric  metric              = DistanceMetric::Cosine;
    std::string     space_id;
    size_t          pending_writes      = 0;
    size_t          dirty_bytes         = 0;
    size_t          estimated_ram_bytes = 0;
};

} // namespace simulacrum::rag
