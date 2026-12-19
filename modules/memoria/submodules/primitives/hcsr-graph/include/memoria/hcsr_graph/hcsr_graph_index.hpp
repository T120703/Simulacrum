#pragma once

#include "memoria/common/core_types.hpp"
#include "memoria/common/status.hpp"

#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

struct sqlite3;

namespace simulacrum::memoria {

struct HcsrConfig {
    uint32_t partition_nodes = 128;
    uint32_t max_chunk_edges = 256;
    uint32_t merge_threshold_edges = 96;
    size_t chunk_cache_capacity = 128;
    int32_t sqlite_cache_kb = 512;
    int32_t sqlite_busy_timeout_ms = 3000;
    JournalMode journal_mode = JournalMode::Truncate;
};

struct SqliteHandleView {
    sqlite3* db = nullptr;
    std::mutex* mutex = nullptr;
};

struct HcsrRawEdge {
    uint32_t src_node_id = 0;
    uint32_t dst_node_id = 0;
    RelationType relation = RelationType::RelatedTo;
    uint32_t origin_ep_node_id = 0;
    int64_t created_at = 0;
};

struct HcsrNeighbor {
    uint32_t neighbor_node_id = 0;
    RelationType relation = RelationType::RelatedTo;
    uint32_t origin_ep_node_id = 0;
    int64_t created_at = 0;
};

struct HcsrNodeVisit {
    uint32_t node_id = 0;
    int depth = 0;
    RelationType via_relation = RelationType::RelatedTo;
    uint32_t from_node_id = 0;
    uint32_t origin_anchor_node_id = 0;
};

struct HcsrTraverseOutput {
    std::vector<HcsrNodeVisit> nodes;
    std::vector<HcsrRawEdge> edges;
};

struct HcsrGraphStats {
    size_t total_directed_edges = 0;
    size_t total_chunks = 0;
    size_t cached_chunks = 0;
};

class HcsrGraphIndex {
public:
    HcsrGraphIndex() = default;
    ~HcsrGraphIndex();

    HcsrGraphIndex(const HcsrGraphIndex&) = delete;
    HcsrGraphIndex& operator=(const HcsrGraphIndex&) = delete;

    Result<void> open(const std::string& db_path, const HcsrConfig& cfg = {});
    Result<void> attach(SqliteHandleView handle, const HcsrConfig& cfg = {});
    void close();
    bool is_open() const noexcept;

    // Refresh the directory and invalidate decoded chunks after external DB changes.
    Result<void> reload_cache();

    Result<bool> add_edge(uint32_t src_node_id,
                          uint32_t dst_node_id,
                          RelationType relation,
                          uint32_t origin_ep_node_id = 0,
                          int64_t created_at = 0);
    Result<bool> remove_edge(uint32_t src_node_id,
                             uint32_t dst_node_id,
                             RelationType relation);
    Result<size_t> remove_all_for_node(uint32_t node_id);

    Result<std::vector<HcsrNeighbor>> get_neighbors(uint32_t node_id,
                                                    TraverseDirection direction,
                                                    uint16_t relation_mask = 0xFFFFu) const;
    Result<bool> has_any_edge(uint32_t node_id,
                              TraverseDirection direction,
                              uint16_t relation_mask) const;
    Result<HcsrTraverseOutput> traverse_nodes(const std::vector<uint32_t>& start_node_ids,
                                              TraverseDirection direction,
                                              uint16_t relation_mask,
                                              int max_depth,
                                              size_t max_nodes,
                                              bool include_start = false) const;

    HcsrGraphStats stats() const;

private:
    enum DirectionCode : uint8_t { DirOut = 0, DirIn = 1 };

    struct DecodedCsrChunk {
        std::vector<uint32_t> row_nodes;
        std::vector<uint32_t> row_ptr;
        std::vector<uint32_t> col_idx;
        std::vector<uint8_t> rel_type;
        std::vector<uint32_t> origin_ep_node;
        std::vector<int64_t> created_at;
    };
    using ChunkPtr = std::shared_ptr<const DecodedCsrChunk>;
    using NodeKey = std::tuple<uint8_t, uint32_t, uint32_t>;

    struct DirEntry {
        int64_t chunk_id = 0;
        uint8_t direction = DirOut;
        uint32_t partition_id = 0;
        uint32_t node_id = 0;
        uint32_t chunk_seq = 0;
        uint32_t edge_count = 0;
        uint16_t relation_mask = 0;
    };

    struct CacheEntry {
        ChunkPtr chunk;
        std::list<int64_t>::iterator lru_it;
    };

    static bool valid_config(const HcsrConfig& cfg) noexcept;
    static uint32_t partition_for(uint32_t node_id, uint32_t partition_nodes) noexcept;
    static std::vector<uint8_t> encode_chunk(uint32_t node_id,
                                              const std::vector<HcsrNeighbor>& edges);
    static bool decode_chunk(const void* data, size_t len, DecodedCsrChunk& out);

    void close_locked();
    Result<void> ensure_schema_locked();
    Result<void> load_directory_locked();
    Result<ChunkPtr> load_chunk_from_db_locked(int64_t chunk_id) const; // Caller holds db_mutex_.
    Result<ChunkPtr> load_chunk_locked(int64_t chunk_id) const;
    void cache_put_locked(int64_t chunk_id, ChunkPtr chunk) const;
    void cache_evict_locked(int64_t chunk_id) const;
    Result<void> collect_node_edges_locked(uint8_t direction,
                                           uint32_t node_id,
                                           uint16_t relation_mask,
                                           std::vector<HcsrNeighbor>& out,
                                           bool db_mutex_held = false) const;
    Result<void> write_node_chunks_db_locked(uint8_t direction,
                                              uint32_t node_id,
                                              const std::vector<HcsrNeighbor>& edges); // Caller holds db_mutex_.
    Result<void> reload_directory_after_mutation_locked();

    mutable std::mutex graph_mutex_;
    mutable std::mutex owned_db_mutex_;
    sqlite3* db_ = nullptr;
    std::mutex* db_mutex_ = nullptr;
    bool owns_db_ = false;
    bool initialized_ = false;
    HcsrConfig cfg_;

    std::map<NodeKey, std::vector<DirEntry>> directory_;
    mutable std::list<int64_t> cache_lru_;
    mutable std::unordered_map<int64_t, CacheEntry> chunk_cache_;
};

} // namespace simulacrum::memoria
