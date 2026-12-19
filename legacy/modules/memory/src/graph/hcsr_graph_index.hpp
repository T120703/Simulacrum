#pragma once

#include "memory/memory_config.hpp"
#include "memory/memory_status.hpp"
#include "memory/memory_types.hpp"
#include "storage/main_coordinator_db.hpp"

#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace simulacrum::memory {

struct HcsrRawEdge {
    uint32_t     src_node_id       = 0;
    uint32_t     dst_node_id       = 0;
    RelationType relation          = RelationType::RelatedTo;
    uint32_t     origin_ep_node_id = 0; // 0 jika tidak ada
    int64_t      created_at        = 0;
};

struct HcsrNeighbor {
    uint32_t     neighbor_node_id  = 0;
    RelationType relation          = RelationType::RelatedTo;
    uint32_t     origin_ep_node_id = 0;
    int64_t      created_at        = 0;
};

struct HcsrNodeVisit {
    uint32_t     node_id               = 0;
    int          depth                 = 0;
    RelationType via_relation          = RelationType::RelatedTo;
    uint32_t     from_node_id          = 0;
    uint32_t     origin_anchor_node_id = 0;
};

struct HcsrTraverseOutput {
    std::vector<HcsrNodeVisit> nodes;
    std::vector<HcsrRawEdge>   edges;
};

struct HcsrGraphStats {
    size_t total_directed_edges = 0; // jumlah edge arah OUT (= total edge unik)
    size_t total_chunks         = 0; // total baris chunk Level 2 (OUT + IN)
    size_t cached_chunks        = 0;
};

// =============================================================================
// 2-LEVEL HIERARCHICAL CSR GRAPH INDEX (disimpan di memory_main.sqlite)
// =============================================================================
class HcsrGraphIndex {
public:
    HcsrGraphIndex() = default;
    ~HcsrGraphIndex() = default;

    HcsrGraphIndex(const HcsrGraphIndex&) = delete;
    HcsrGraphIndex& operator=(const HcsrGraphIndex&) = delete;

    // Inisialisasi tabel graph_csr_dir & graph_csr_chunks di MainCoordinatorDB
    // serta muat direktori Level 1 ke RAM.
    Result<void> initialize(MainCoordinatorDB* coord_db, const MemoryConfig& cfg);
    void         reset();

    // Sinkronkan ulang direktori Level 1 & bersihkan LRU cache (mis. pasca rollback luar)
    Result<void> reload_cache();

    // Tambah edge terarah (mengembalikan true jika baru ditambahkan, false jika sudah ada & diupdate)
    Result<bool> add_edge(uint32_t src_node_id,
                          uint32_t dst_node_id,
                          RelationType relation,
                          uint32_t origin_ep_node_id = 0,
                          int64_t created_at = 0);

    // Hapus 1 edge terarah spesifik
    Result<bool> remove_edge(uint32_t src_node_id,
                             uint32_t dst_node_id,
                             RelationType relation);

    // Hapus seluruh edge OUT & IN milik node_id (dipakai saat hard remove memory).
    // Mengembalikan jumlah edge terarah unik yang terhapus.
    Result<size_t> remove_all_for_node(uint32_t node_id);

    // Ambil tetangga langsung dari 1 node (memanfaatkan bitmask pruning & CSR binary search)
    Result<std::vector<HcsrNeighbor>> get_neighbors(uint32_t node_id,
                                                    TraverseDirection direction,
                                                    uint16_t relation_mask = 0xFFFFu) const;

    // Cek cepat apakah node memiliki minimal 1 edge dengan arah & bitmask relasi tertentu
    Result<bool> has_any_edge(uint32_t node_id,
                              TraverseDirection direction,
                              uint16_t relation_mask) const;

    // Traversal BFS terkontrol (anti-siklus) untuk GraphQuery & AnchorScope
    Result<HcsrTraverseOutput> traverse_nodes(const std::vector<uint32_t>& start_node_ids,
                                              TraverseDirection direction,
                                              uint16_t relation_mask,
                                              int max_depth,
                                              size_t max_nodes,
                                              bool include_start = false) const;

    HcsrGraphStats stats() const;

private:
    enum DirectionCode : uint8_t {
        DirOut = 0,
        DirIn  = 1
    };

    struct DirEntry {
        int64_t  chunk_id      = 0;
        uint8_t  direction     = DirOut;
        uint32_t partition_id  = 0;
        uint32_t chunk_seq     = 0;
        uint32_t node_min      = 0;
        uint32_t node_max      = 0;
        uint32_t edge_count    = 0;
        uint16_t relation_mask = 0;
    };

    struct DecodedCsrChunk {
        std::vector<uint32_t> row_nodes;
        std::vector<uint32_t> row_ptr;
        std::vector<uint32_t> col_idx;
        std::vector<uint8_t>  rel_type;
        std::vector<uint32_t> origin_ep_node;
        std::vector<int64_t>  created_at;
    };

    struct FlatEdge {
        uint32_t key_node       = 0;
        uint32_t neighbor_node  = 0;
        uint8_t  rel_type       = 0;
        uint32_t origin_ep_node = 0;
        int64_t  created_at     = 0;

        bool operator<(const FlatEdge& o) const noexcept {
            if (key_node != o.key_node) return key_node < o.key_node;
            if (neighbor_node != o.neighbor_node) return neighbor_node < o.neighbor_node;
            return rel_type < o.rel_type;
        }
    };

    struct PartitionKey {
        uint8_t  direction    = DirOut;
        uint32_t partition_id = 0;
        bool operator<(const PartitionKey& o) const noexcept {
            if (direction != o.direction) return direction < o.direction;
            return partition_id < o.partition_id;
        }
    };

    // Encode / Decode CSR biner kompak
    static std::vector<uint8_t> encode_chunk(const std::vector<FlatEdge>& sorted_edges,
                                             uint32_t& out_node_min,
                                             uint32_t& out_node_max,
                                             uint16_t& out_rel_mask);
    static bool                 decode_chunk(const void* data, size_t len, DecodedCsrChunk& out);
    static std::vector<FlatEdge> unpack_to_flat(const DecodedCsrChunk& chunk);

    // Helper internal (dipanggil dengan graph_mutex_ sudah terkunci)
    Result<void>            ensure_schema_locked();
    Result<void>            load_directory_locked();
    Result<DecodedCsrChunk> load_chunk_locked(int64_t chunk_id) const;
    void                    cache_put_locked(int64_t chunk_id, DecodedCsrChunk chunk) const;
    void                    cache_evict_locked(int64_t chunk_id) const;

    Result<void> exec_sql_locked(const char* sql) const;
    Result<bool> upsert_directed_locked(uint8_t dir, uint32_t key_node, uint32_t neighbor_node,
                                        RelationType rel, uint32_t origin_ep_node, int64_t created_at);
    Result<bool> delete_directed_locked(uint8_t dir, uint32_t key_node, uint32_t neighbor_node,
                                        RelationType rel);

    Result<void> collect_dir_neighbors_locked(uint8_t dir, uint32_t key_node, uint16_t relation_mask,
                                              std::vector<HcsrNeighbor>& out) const;

    Result<int64_t> db_insert_chunk_locked(const DirEntry& entry, const std::vector<uint8_t>& blob);
    Result<void>    db_update_chunk_locked(const DirEntry& entry, const std::vector<uint8_t>& blob);
    Result<void>    db_delete_chunk_locked(int64_t chunk_id);
    Result<void>    db_shift_chunk_seqs_up_locked(uint8_t dir, uint32_t partition_id,
                                                  const std::vector<DirEntry>& entries,
                                                  size_t from_index);

    mutable std::mutex                      graph_mutex_;
    MainCoordinatorDB*                      coord_db_ = nullptr;
    MemoryConfig                            cfg_;
    bool                                    initialized_ = false;

    // Direktori Level 1 di RAM: (direction, partition_id) -> daftar chunk terurut chunk_seq ASC
    std::map<PartitionKey, std::vector<DirEntry>> dir_map_;

    // LRU cache chunk Level 2 di RAM
    mutable std::list<int64_t>                                                           cache_lru_;
    mutable std::unordered_map<int64_t, std::pair<DecodedCsrChunk, std::list<int64_t>::iterator>> chunk_cache_;
};

} // namespace simulacrum::memory
