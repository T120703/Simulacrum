#include "graph/hcsr_graph_index.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <cstring>
#include <queue>
#include <tuple>
#include <unordered_set>

namespace simulacrum::memory {

namespace {

constexpr uint32_t kHcsrMagic = 0x52534348u; // "HCSR"

template <typename T>
void append_pod(std::vector<uint8_t>& buf, const T& val) {
    const size_t off = buf.size();
    buf.resize(off + sizeof(T));
    std::memcpy(buf.data() + off, &val, sizeof(T));
}

template <typename T>
void append_vec(std::vector<uint8_t>& buf, const std::vector<T>& vec) {
    if (vec.empty()) return;
    const size_t bytes = vec.size() * sizeof(T);
    const size_t off   = buf.size();
    buf.resize(off + bytes);
    std::memcpy(buf.data() + off, vec.data(), bytes);
}

template <typename T>
bool read_pod(const uint8_t* ptr, size_t total, size_t& cursor, T& out) {
    if (cursor + sizeof(T) > total) return false;
    std::memcpy(&out, ptr + cursor, sizeof(T));
    cursor += sizeof(T);
    return true;
}

template <typename T>
bool read_vec(const uint8_t* ptr, size_t total, size_t& cursor, size_t count, std::vector<T>& out) {
    if (cursor > total) return false;
    if (count > (total - cursor) / sizeof(T)) return false;
    out.resize(count);
    if (count > 0) {
        const size_t bytes = count * sizeof(T);
        std::memcpy(out.data(), ptr + cursor, bytes);
        cursor += bytes;
    }
    return true;
}

} // namespace

// =============================================================================
// ENCODE / DECODE BLOB CSR KOMPAK
// =============================================================================

std::vector<uint8_t> HcsrGraphIndex::encode_chunk(const std::vector<FlatEdge>& sorted_edges,
                                                  uint32_t& out_node_min,
                                                  uint32_t& out_node_max,
                                                  uint16_t& out_rel_mask) {
    out_node_min = 0;
    out_node_max = 0;
    out_rel_mask = 0;

    std::vector<uint32_t> row_nodes;
    std::vector<uint32_t> row_ptr;
    std::vector<uint32_t> col_idx;
    std::vector<uint8_t>  rel_type;
    std::vector<uint32_t> origin_ep;
    std::vector<int64_t>  created_at;

    const size_t n_edges = sorted_edges.size();
    col_idx.reserve(n_edges);
    rel_type.reserve(n_edges);
    origin_ep.reserve(n_edges);
    created_at.reserve(n_edges);

    if (!sorted_edges.empty()) {
        out_node_min = sorted_edges.front().key_node;
        out_node_max = sorted_edges.back().key_node;

        for (size_t i = 0; i < n_edges; ++i) {
            const auto& e = sorted_edges[i];
            if (row_nodes.empty() || row_nodes.back() != e.key_node) {
                row_nodes.push_back(e.key_node);
                row_ptr.push_back(static_cast<uint32_t>(i));
            }
            col_idx.push_back(e.neighbor_node);
            rel_type.push_back(e.rel_type);
            origin_ep.push_back(e.origin_ep_node);
            created_at.push_back(e.created_at);
            out_rel_mask |= static_cast<uint16_t>(1u << e.rel_type);
        }
    }
    row_ptr.push_back(static_cast<uint32_t>(n_edges));

    const uint32_t n_nodes = static_cast<uint32_t>(row_nodes.size());
    const uint32_t m_edges = static_cast<uint32_t>(n_edges);

    std::vector<uint8_t> blob;
    blob.reserve(12 + n_nodes * 4 + (n_nodes + 1) * 4 + m_edges * (4 + 1 + 4 + 8));
    append_pod(blob, kHcsrMagic);
    append_pod(blob, n_nodes);
    append_pod(blob, m_edges);
    append_vec(blob, row_nodes);
    append_vec(blob, row_ptr);
    append_vec(blob, col_idx);
    append_vec(blob, rel_type);
    append_vec(blob, origin_ep);
    append_vec(blob, created_at);
    return blob;
}

bool HcsrGraphIndex::decode_chunk(const void* data, size_t len, DecodedCsrChunk& out) {
    if (!data || len < 12) return false;
    const auto* ptr = static_cast<const uint8_t*>(data);
    size_t cursor = 0;

    uint32_t magic = 0, n_nodes = 0, n_edges = 0;
    if (!read_pod(ptr, len, cursor, magic) || magic != kHcsrMagic ||
        !read_pod(ptr, len, cursor, n_nodes) ||
        !read_pod(ptr, len, cursor, n_edges)) {
        return false;
    }

    DecodedCsrChunk tmp;
    if (!read_vec(ptr, len, cursor, n_nodes, tmp.row_nodes) ||
        !read_vec(ptr, len, cursor, static_cast<size_t>(n_nodes) + 1, tmp.row_ptr) ||
        !read_vec(ptr, len, cursor, n_edges, tmp.col_idx) ||
        !read_vec(ptr, len, cursor, n_edges, tmp.rel_type) ||
        !read_vec(ptr, len, cursor, n_edges, tmp.origin_ep_node) ||
        !read_vec(ptr, len, cursor, n_edges, tmp.created_at)) {
        return false;
    }
    if (cursor != len || tmp.row_ptr.back() != n_edges) return false;

    out = std::move(tmp);
    return true;
}

std::vector<HcsrGraphIndex::FlatEdge> HcsrGraphIndex::unpack_to_flat(const DecodedCsrChunk& chunk) {
    std::vector<FlatEdge> out;
    out.reserve(chunk.col_idx.size());
    for (size_t i = 0; i < chunk.row_nodes.size(); ++i) {
        const uint32_t key = chunk.row_nodes[i];
        const uint32_t beg = chunk.row_ptr[i];
        const uint32_t end = chunk.row_ptr[i + 1];
        for (uint32_t j = beg; j < end; ++j) {
            out.push_back({
                key,
                chunk.col_idx[j],
                chunk.rel_type[j],
                chunk.origin_ep_node[j],
                chunk.created_at[j]
            });
        }
    }
    return out;
}

// =============================================================================
// LIFECYCLE & CACHE
// =============================================================================

Result<void> HcsrGraphIndex::initialize(MainCoordinatorDB* coord_db, const MemoryConfig& cfg) {
    std::lock_guard<std::mutex> lock(graph_mutex_);
    if (!coord_db || !coord_db->is_open()) {
        return Result<void>::error(MemoryStatus::ErrorNotOpen,
                                   "MainCoordinatorDB harus terbuka sebelum inisialisasi HcsrGraphIndex");
    }
    coord_db_ = coord_db;
    cfg_      = cfg;
    dir_map_.clear();
    chunk_cache_.clear();
    cache_lru_.clear();

    if (auto r = ensure_schema_locked(); !r) return r;
    if (auto r = load_directory_locked(); !r) return r;

    initialized_ = true;
    return Result<void>::success();
}

void HcsrGraphIndex::reset() {
    std::lock_guard<std::mutex> lock(graph_mutex_);
    coord_db_    = nullptr;
    initialized_ = false;
    dir_map_.clear();
    chunk_cache_.clear();
    cache_lru_.clear();
}

Result<void> HcsrGraphIndex::reload_cache() {
    std::lock_guard<std::mutex> lock(graph_mutex_);
    if (!initialized_ || !coord_db_ || !coord_db_->is_open()) {
        return Result<void>::error(MemoryStatus::ErrorNotOpen, "HcsrGraphIndex belum diinisialisasi");
    }
    chunk_cache_.clear();
    cache_lru_.clear();
    return load_directory_locked();
}

Result<void> HcsrGraphIndex::exec_sql_locked(const char* sql) const {
    std::lock_guard<std::mutex> dlock(coord_db_->db_mutex());
    sqlite3* db = coord_db_->raw_handle();
    if (!db) return Result<void>::error(MemoryStatus::ErrorNotOpen, "SQLite handle null");
    char* errmsg = nullptr;
    if (sqlite3_exec(db, sql, nullptr, nullptr, &errmsg) != SQLITE_OK) {
        std::string err = errmsg ? errmsg : "SQLite exec H-CSR gagal";
        sqlite3_free(errmsg);
        return Result<void>::error(MemoryStatus::ErrorStorageIo, std::move(err));
    }
    return Result<void>::success();
}

Result<void> HcsrGraphIndex::ensure_schema_locked() {
    const char* schema =
        "CREATE TABLE IF NOT EXISTS graph_csr_dir ("
        "  chunk_id      INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  direction     INTEGER NOT NULL,"
        "  partition_id  INTEGER NOT NULL,"
        "  chunk_seq     INTEGER NOT NULL,"
        "  node_min      INTEGER NOT NULL,"
        "  node_max      INTEGER NOT NULL,"
        "  edge_count    INTEGER NOT NULL,"
        "  relation_mask INTEGER NOT NULL,"
        "  UNIQUE(direction, partition_id, chunk_seq)"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_hcsr_dir_lookup "
        "  ON graph_csr_dir(direction, partition_id, chunk_seq);"
        "CREATE TABLE IF NOT EXISTS graph_csr_chunks ("
        "  chunk_id INTEGER PRIMARY KEY REFERENCES graph_csr_dir(chunk_id) ON DELETE CASCADE,"
        "  csr_blob BLOB NOT NULL"
        ");";
    return exec_sql_locked(schema);
}

Result<void> HcsrGraphIndex::load_directory_locked() {
    dir_map_.clear();
    std::lock_guard<std::mutex> dlock(coord_db_->db_mutex());
    sqlite3* db = coord_db_->raw_handle();
    if (!db) return Result<void>::error(MemoryStatus::ErrorNotOpen, "SQLite handle null");

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "SELECT chunk_id, direction, partition_id, chunk_seq, node_min, node_max, "
        "       edge_count, relation_mask "
        "FROM graph_csr_dir ORDER BY direction ASC, partition_id ASC, chunk_seq ASC;";
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }

    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        DirEntry e;
        e.chunk_id      = sqlite3_column_int64(stmt, 0);
        e.direction     = static_cast<uint8_t>(sqlite3_column_int(stmt, 1));
        e.partition_id  = static_cast<uint32_t>(sqlite3_column_int64(stmt, 2));
        e.chunk_seq     = static_cast<uint32_t>(sqlite3_column_int64(stmt, 3));
        e.node_min      = static_cast<uint32_t>(sqlite3_column_int64(stmt, 4));
        e.node_max      = static_cast<uint32_t>(sqlite3_column_int64(stmt, 5));
        e.edge_count    = static_cast<uint32_t>(sqlite3_column_int64(stmt, 6));
        e.relation_mask = static_cast<uint16_t>(sqlite3_column_int(stmt, 7));
        dir_map_[{e.direction, e.partition_id}].push_back(e);
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }
    return Result<void>::success();
}

void HcsrGraphIndex::cache_put_locked(int64_t chunk_id, DecodedCsrChunk chunk) const {
    if (cfg_.csr_chunk_cache_capacity == 0) return;
    auto it = chunk_cache_.find(chunk_id);
    if (it != chunk_cache_.end()) {
        it->second.first = std::move(chunk);
        cache_lru_.splice(cache_lru_.begin(), cache_lru_, it->second.second);
        return;
    }
    while (chunk_cache_.size() >= cfg_.csr_chunk_cache_capacity && !cache_lru_.empty()) {
        int64_t victim = cache_lru_.back();
        cache_lru_.pop_back();
        chunk_cache_.erase(victim);
    }
    cache_lru_.push_front(chunk_id);
    chunk_cache_.emplace(chunk_id, std::make_pair(std::move(chunk), cache_lru_.begin()));
}

void HcsrGraphIndex::cache_evict_locked(int64_t chunk_id) const {
    auto it = chunk_cache_.find(chunk_id);
    if (it != chunk_cache_.end()) {
        cache_lru_.erase(it->second.second);
        chunk_cache_.erase(it);
    }
}

Result<HcsrGraphIndex::DecodedCsrChunk> HcsrGraphIndex::load_chunk_locked(int64_t chunk_id) const {
    auto cit = chunk_cache_.find(chunk_id);
    if (cit != chunk_cache_.end()) {
        cache_lru_.splice(cache_lru_.begin(), cache_lru_, cit->second.second);
        return Result<DecodedCsrChunk>::success(cit->second.first);
    }

    std::lock_guard<std::mutex> dlock(coord_db_->db_mutex());
    sqlite3* db = coord_db_->raw_handle();
    if (!db) return Result<DecodedCsrChunk>::error(MemoryStatus::ErrorNotOpen, "SQLite handle null");

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT csr_blob FROM graph_csr_chunks WHERE chunk_id = ?;",
                           -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<DecodedCsrChunk>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }
    sqlite3_bind_int64(stmt, 1, chunk_id);
    const int rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        std::string err = (rc == SQLITE_DONE) ? "CSR chunk hilang di DB" : sqlite3_errmsg(db);
        sqlite3_finalize(stmt);
        return Result<DecodedCsrChunk>::error(MemoryStatus::ErrorStorageIo, std::move(err));
    }
    const void* blob = sqlite3_column_blob(stmt, 0);
    const int   len  = sqlite3_column_bytes(stmt, 0);

    DecodedCsrChunk decoded;
    const bool ok = decode_chunk(blob, static_cast<size_t>(std::max(0, len)), decoded);
    sqlite3_finalize(stmt);
    if (!ok) {
        return Result<DecodedCsrChunk>::error(MemoryStatus::ErrorIndexCorrupted,
                                              "Payload biner CSR korup pada chunk_id=" + std::to_string(chunk_id));
    }
    cache_put_locked(chunk_id, decoded);
    return Result<DecodedCsrChunk>::success(std::move(decoded));
}

// =============================================================================
// DB PRIMITIVES
// =============================================================================

Result<int64_t> HcsrGraphIndex::db_insert_chunk_locked(const DirEntry& entry,
                                                       const std::vector<uint8_t>& blob) {
    std::lock_guard<std::mutex> dlock(coord_db_->db_mutex());
    sqlite3* db = coord_db_->raw_handle();

    sqlite3_stmt* dstmt = nullptr;
    const char* dsql =
        "INSERT INTO graph_csr_dir "
        "(direction, partition_id, chunk_seq, node_min, node_max, edge_count, relation_mask) "
        "VALUES (?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(db, dsql, -1, &dstmt, nullptr) != SQLITE_OK) {
        return Result<int64_t>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }
    sqlite3_bind_int(dstmt, 1, entry.direction);
    sqlite3_bind_int64(dstmt, 2, entry.partition_id);
    sqlite3_bind_int64(dstmt, 3, entry.chunk_seq);
    sqlite3_bind_int64(dstmt, 4, entry.node_min);
    sqlite3_bind_int64(dstmt, 5, entry.node_max);
    sqlite3_bind_int64(dstmt, 6, entry.edge_count);
    sqlite3_bind_int(dstmt, 7, entry.relation_mask);
    const int rc1 = sqlite3_step(dstmt);
    sqlite3_finalize(dstmt);
    if (rc1 != SQLITE_DONE) {
        return Result<int64_t>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }

    const int64_t new_id = sqlite3_last_insert_rowid(db);

    sqlite3_stmt* cstmt = nullptr;
    if (sqlite3_prepare_v2(db, "INSERT INTO graph_csr_chunks(chunk_id, csr_blob) VALUES (?, ?);",
                           -1, &cstmt, nullptr) != SQLITE_OK) {
        return Result<int64_t>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }
    sqlite3_bind_int64(cstmt, 1, new_id);
    sqlite3_bind_blob(cstmt, 2, blob.data(), static_cast<int>(blob.size()), SQLITE_TRANSIENT);
    const int rc2 = sqlite3_step(cstmt);
    sqlite3_finalize(cstmt);
    if (rc2 != SQLITE_DONE) {
        return Result<int64_t>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }

    return Result<int64_t>::success(new_id);
}

Result<void> HcsrGraphIndex::db_update_chunk_locked(const DirEntry& entry,
                                                    const std::vector<uint8_t>& blob) {
    std::lock_guard<std::mutex> dlock(coord_db_->db_mutex());
    sqlite3* db = coord_db_->raw_handle();

    sqlite3_stmt* dstmt = nullptr;
    const char* dsql =
        "UPDATE graph_csr_dir "
        "SET node_min = ?, node_max = ?, edge_count = ?, relation_mask = ? "
        "WHERE chunk_id = ?;";
    if (sqlite3_prepare_v2(db, dsql, -1, &dstmt, nullptr) != SQLITE_OK) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }
    sqlite3_bind_int64(dstmt, 1, entry.node_min);
    sqlite3_bind_int64(dstmt, 2, entry.node_max);
    sqlite3_bind_int64(dstmt, 3, entry.edge_count);
    sqlite3_bind_int(dstmt, 4, entry.relation_mask);
    sqlite3_bind_int64(dstmt, 5, entry.chunk_id);
    const int rc1 = sqlite3_step(dstmt);
    sqlite3_finalize(dstmt);
    if (rc1 != SQLITE_DONE) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }

    sqlite3_stmt* cstmt = nullptr;
    if (sqlite3_prepare_v2(db, "UPDATE graph_csr_chunks SET csr_blob = ? WHERE chunk_id = ?;",
                           -1, &cstmt, nullptr) != SQLITE_OK) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }
    sqlite3_bind_blob(cstmt, 1, blob.data(), static_cast<int>(blob.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(cstmt, 2, entry.chunk_id);
    const int rc2 = sqlite3_step(cstmt);
    sqlite3_finalize(cstmt);
    if (rc2 != SQLITE_DONE) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }
    return Result<void>::success();
}

Result<void> HcsrGraphIndex::db_delete_chunk_locked(int64_t chunk_id) {
    std::lock_guard<std::mutex> dlock(coord_db_->db_mutex());
    sqlite3* db = coord_db_->raw_handle();

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, "DELETE FROM graph_csr_dir WHERE chunk_id = ?;",
                           -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }
    sqlite3_bind_int64(stmt, 1, chunk_id);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }
    return Result<void>::success();
}

Result<void> HcsrGraphIndex::db_shift_chunk_seqs_up_locked(uint8_t, uint32_t,
                                                           const std::vector<DirEntry>& entries,
                                                           size_t from_index) {
    std::lock_guard<std::mutex> dlock(coord_db_->db_mutex());
    sqlite3* db = coord_db_->raw_handle();

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, "UPDATE graph_csr_dir SET chunk_seq = ? WHERE chunk_id = ?;",
                           -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }

    // Geser mundur dari belakang ke depan agar tidak menabrak UNIQUE(direction, partition_id, chunk_seq)
    for (size_t i = entries.size(); i-- > from_index;) {
        sqlite3_reset(stmt);
        sqlite3_clear_bindings(stmt);
        sqlite3_bind_int64(stmt, 1, static_cast<int64_t>(entries[i].chunk_seq) + 1);
        sqlite3_bind_int64(stmt, 2, entries[i].chunk_id);
        if (sqlite3_step(stmt) != SQLITE_DONE) {
            std::string err = sqlite3_errmsg(db);
            sqlite3_finalize(stmt);
            return Result<void>::error(MemoryStatus::ErrorStorageIo, std::move(err));
        }
    }
    sqlite3_finalize(stmt);
    return Result<void>::success();
}

// =============================================================================
// MUTASI TERARAH DENGAN AUTO-SPLIT & AUTO-MERGE
// =============================================================================

Result<bool> HcsrGraphIndex::upsert_directed_locked(uint8_t dir,
                                                    uint32_t key_node,
                                                    uint32_t neighbor_node,
                                                    RelationType rel,
                                                    uint32_t origin_ep_node,
                                                    int64_t created_at) {
    const uint32_t part_id = key_node / cfg_.csr_partition_nodes;
    const uint8_t  rel_u8  = static_cast<uint8_t>(rel);
    const PartitionKey pkey{dir, part_id};
    auto& entries = dir_map_[pkey];

    // 1. Cek apakah edge (key_node, neighbor_node, rel) sudah ada di salah satu chunk yang mencakup key_node
    for (size_t idx = 0; idx < entries.size(); ++idx) {
        auto& de = entries[idx];
        if (key_node < de.node_min || key_node > de.node_max) continue;
        if ((de.relation_mask & relation_bit(rel)) == 0) continue;

        auto ch_res = load_chunk_locked(de.chunk_id);
        if (!ch_res) return Result<bool>::error(ch_res.status, ch_res.error_message);
        auto flat = unpack_to_flat(ch_res.value);

        FlatEdge needle{key_node, neighbor_node, rel_u8, 0, 0};
        auto it = std::lower_bound(flat.begin(), flat.end(), needle);
        if (it != flat.end() && it->key_node == key_node &&
            it->neighbor_node == neighbor_node && it->rel_type == rel_u8) {
            // Sudah ada -> perbarui metadata edge di tempat (idempoten)
            it->origin_ep_node = origin_ep_node;
            it->created_at     = created_at;
            auto blob = encode_chunk(flat, de.node_min, de.node_max, de.relation_mask);
            if (auto ur = db_update_chunk_locked(de, blob); !ur) {
                return Result<bool>::error(ur.status, ur.error_message);
            }
            DecodedCsrChunk redec;
            if (decode_chunk(blob.data(), blob.size(), redec)) cache_put_locked(de.chunk_id, std::move(redec));
            else cache_evict_locked(de.chunk_id);
            return Result<bool>::success(false);
        }
    }

    // 2. Kasus partisi belum punya chunk sama sekali
    const FlatEdge new_edge{key_node, neighbor_node, rel_u8, origin_ep_node, created_at};
    if (entries.empty()) {
        std::vector<FlatEdge> single = {new_edge};
        DirEntry de;
        de.direction    = dir;
        de.partition_id = part_id;
        de.chunk_seq    = 0;
        de.edge_count   = 1;
        auto blob = encode_chunk(single, de.node_min, de.node_max, de.relation_mask);
        auto ins = db_insert_chunk_locked(de, blob);
        if (!ins) return Result<bool>::error(ins.status, ins.error_message);
        de.chunk_id = ins.value;
        entries.push_back(de);
        DecodedCsrChunk redec;
        if (decode_chunk(blob.data(), blob.size(), redec)) cache_put_locked(de.chunk_id, std::move(redec));
        return Result<bool>::success(true);
    }

    // 3. Pilih chunk target yang menjaga urutan global (key_node, neighbor_node, rel_type)
    size_t target_idx = entries.size() - 1;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (key_node <= entries[i].node_max) {
            target_idx = i;
            // Jika key_node adalah hub yang membentang ke chunk berikutnya, pilih chunk yang sesuai posisi neighbor
            while (target_idx + 1 < entries.size() && entries[target_idx + 1].node_min == key_node) {
                auto ch_next = load_chunk_locked(entries[target_idx + 1].chunk_id);
                if (!ch_next) break;
                const auto& nc = ch_next.value;
                if (!nc.col_idx.empty()) {
                    FlatEdge first_next{nc.row_nodes.front(), nc.col_idx.front(), nc.rel_type.front(), 0, 0};
                    if (!(new_edge < first_next)) {
                        ++target_idx;
                        continue;
                    }
                }
                break;
            }
            break;
        }
    }

    auto& target_de = entries[target_idx];
    auto ch_res = load_chunk_locked(target_de.chunk_id);
    if (!ch_res) return Result<bool>::error(ch_res.status, ch_res.error_message);
    auto flat = unpack_to_flat(ch_res.value);

    auto pos = std::lower_bound(flat.begin(), flat.end(), new_edge);
    flat.insert(pos, new_edge);

    // 4a. Masih muat dalam 1 chunk -> update 1 baris saja!
    if (flat.size() <= cfg_.csr_max_chunk_edges) {
        target_de.edge_count = static_cast<uint32_t>(flat.size());
        auto blob = encode_chunk(flat, target_de.node_min, target_de.node_max, target_de.relation_mask);
        if (auto ur = db_update_chunk_locked(target_de, blob); !ur) {
            return Result<bool>::error(ur.status, ur.error_message);
        }
        DecodedCsrChunk redec;
        if (decode_chunk(blob.data(), blob.size(), redec)) cache_put_locked(target_de.chunk_id, std::move(redec));
        else cache_evict_locked(target_de.chunk_id);
        return Result<bool>::success(true);
    }

    // 4b. AUTO-SPLIT: pecah menjadi 2 chunk seimbang (otomatis menangani multi-node & hub node!)
    const size_t mid = flat.size() / 2;
    std::vector<FlatEdge> left_edges(flat.begin(), flat.begin() + static_cast<std::ptrdiff_t>(mid));
    std::vector<FlatEdge> right_edges(flat.begin() + static_cast<std::ptrdiff_t>(mid), flat.end());

    // Geser chunk_seq semua chunk setelah target_idx ke atas (+1)
    if (target_idx + 1 < entries.size()) {
        if (auto sr = db_shift_chunk_seqs_up_locked(dir, part_id, entries, target_idx + 1); !sr) {
            return Result<bool>::error(sr.status, sr.error_message);
        }
        for (size_t i = target_idx + 1; i < entries.size(); ++i) {
            entries[i].chunk_seq += 1;
        }
    }

    // Update chunk kiri
    target_de.edge_count = static_cast<uint32_t>(left_edges.size());
    auto left_blob = encode_chunk(left_edges, target_de.node_min, target_de.node_max, target_de.relation_mask);
    if (auto ur = db_update_chunk_locked(target_de, left_blob); !ur) {
        return Result<bool>::error(ur.status, ur.error_message);
    }

    // Sisipkan chunk kanan baru pada chunk_seq = target_de.chunk_seq + 1
    DirEntry right_de;
    right_de.direction    = dir;
    right_de.partition_id = part_id;
    right_de.chunk_seq    = target_de.chunk_seq + 1;
    right_de.edge_count   = static_cast<uint32_t>(right_edges.size());
    auto right_blob = encode_chunk(right_edges, right_de.node_min, right_de.node_max, right_de.relation_mask);
    auto ins = db_insert_chunk_locked(right_de, right_blob);
    if (!ins) return Result<bool>::error(ins.status, ins.error_message);
    right_de.chunk_id = ins.value;

    entries.insert(entries.begin() + static_cast<std::ptrdiff_t>(target_idx + 1), right_de);

    DecodedCsrChunk ldec, rdec;
    if (decode_chunk(left_blob.data(), left_blob.size(), ldec))   cache_put_locked(entries[target_idx].chunk_id, std::move(ldec));
    else                                                          cache_evict_locked(entries[target_idx].chunk_id);
    if (decode_chunk(right_blob.data(), right_blob.size(), rdec)) cache_put_locked(right_de.chunk_id, std::move(rdec));

    return Result<bool>::success(true);
}

Result<bool> HcsrGraphIndex::delete_directed_locked(uint8_t dir,
                                                    uint32_t key_node,
                                                    uint32_t neighbor_node,
                                                    RelationType rel) {
    const uint32_t part_id = key_node / cfg_.csr_partition_nodes;
    const uint8_t  rel_u8  = static_cast<uint8_t>(rel);
    auto pit = dir_map_.find({dir, part_id});
    if (pit == dir_map_.end()) return Result<bool>::success(false);

    auto& entries = pit->second;
    for (size_t idx = 0; idx < entries.size(); ++idx) {
        auto& de = entries[idx];
        if (key_node < de.node_min || key_node > de.node_max) continue;
        if ((de.relation_mask & relation_bit(rel)) == 0) continue;

        auto ch_res = load_chunk_locked(de.chunk_id);
        if (!ch_res) return Result<bool>::error(ch_res.status, ch_res.error_message);
        auto flat = unpack_to_flat(ch_res.value);

        FlatEdge needle{key_node, neighbor_node, rel_u8, 0, 0};
        auto it = std::lower_bound(flat.begin(), flat.end(), needle);
        if (it == flat.end() || it->key_node != key_node ||
            it->neighbor_node != neighbor_node || it->rel_type != rel_u8) {
            continue;
        }

        flat.erase(it);

        // Jika chunk kosong -> hapus baris chunk
        if (flat.empty()) {
            const int64_t cid = de.chunk_id;
            if (auto dr = db_delete_chunk_locked(cid); !dr) {
                return Result<bool>::error(dr.status, dr.error_message);
            }
            cache_evict_locked(cid);
            entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(idx));
            if (entries.empty()) dir_map_.erase(pit);
            return Result<bool>::success(true);
        }

        // Update chunk yang baru saja berkurang
        de.edge_count = static_cast<uint32_t>(flat.size());
        auto blob = encode_chunk(flat, de.node_min, de.node_max, de.relation_mask);
        if (auto ur = db_update_chunk_locked(de, blob); !ur) {
            return Result<bool>::error(ur.status, ur.error_message);
        }
        DecodedCsrChunk redec;
        if (decode_chunk(blob.data(), blob.size(), redec)) cache_put_locked(de.chunk_id, std::move(redec));
        else cache_evict_locked(de.chunk_id);

        // AUTO-MERGE: jika bertetangga dengan chunk lain dan gabungan <= merge_threshold_edges
        size_t left_i = idx, right_i = idx;
        bool can_merge = false;
        if (idx + 1 < entries.size() &&
            entries[idx].edge_count + entries[idx + 1].edge_count <= cfg_.csr_merge_threshold_edges) {
            left_i    = idx;
            right_i   = idx + 1;
            can_merge = true;
        } else if (idx > 0 &&
                   entries[idx - 1].edge_count + entries[idx].edge_count <= cfg_.csr_merge_threshold_edges) {
            left_i    = idx - 1;
            right_i   = idx;
            can_merge = true;
        }

        if (can_merge) {
            auto lc = load_chunk_locked(entries[left_i].chunk_id);
            auto rc = load_chunk_locked(entries[right_i].chunk_id);
            if (lc && rc) {
                auto merged = unpack_to_flat(lc.value);
                auto right_flat = unpack_to_flat(rc.value);
                merged.insert(merged.end(), right_flat.begin(), right_flat.end());
                std::sort(merged.begin(), merged.end());

                auto& lde = entries[left_i];
                const int64_t drop_cid = entries[right_i].chunk_id;
                lde.edge_count = static_cast<uint32_t>(merged.size());
                auto mblob = encode_chunk(merged, lde.node_min, lde.node_max, lde.relation_mask);
                if (auto ur = db_update_chunk_locked(lde, mblob); !ur) {
                    return Result<bool>::error(ur.status, ur.error_message);
                }
                if (auto dr = db_delete_chunk_locked(drop_cid); !dr) {
                    return Result<bool>::error(dr.status, dr.error_message);
                }
                cache_evict_locked(drop_cid);
                DecodedCsrChunk mdec;
                if (decode_chunk(mblob.data(), mblob.size(), mdec)) cache_put_locked(lde.chunk_id, std::move(mdec));
                else cache_evict_locked(lde.chunk_id);
                entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(right_i));
            }
        }

        return Result<bool>::success(true);
    }

    return Result<bool>::success(false);
}

// =============================================================================
// API PUBLIK MUTASI (ATOMIK VIA SAVEPOINT)
// =============================================================================

Result<bool> HcsrGraphIndex::add_edge(uint32_t src_node_id,
                                      uint32_t dst_node_id,
                                      RelationType relation,
                                      uint32_t origin_ep_node_id,
                                      int64_t created_at) {
    if (src_node_id == 0 || dst_node_id == 0 || src_node_id == dst_node_id) {
        return Result<bool>::error(MemoryStatus::ErrorGraphInvalid,
                                   "Edge membutuhkan src_node_id & dst_node_id valid dan tidak self-loop");
    }

    std::lock_guard<std::mutex> lock(graph_mutex_);
    if (!initialized_) return Result<bool>::error(MemoryStatus::ErrorNotOpen, "HcsrGraphIndex belum siap");

    if (auto sp = exec_sql_locked("SAVEPOINT hcsr_add;"); !sp) {
        return Result<bool>::error(sp.status, sp.error_message);
    }

    auto r_out = upsert_directed_locked(DirOut, src_node_id, dst_node_id, relation, origin_ep_node_id, created_at);
    if (!r_out) {
        (void)exec_sql_locked("ROLLBACK TO SAVEPOINT hcsr_add; RELEASE SAVEPOINT hcsr_add;");
        chunk_cache_.clear(); cache_lru_.clear(); (void)load_directory_locked();
        return r_out;
    }

    auto r_in = upsert_directed_locked(DirIn, dst_node_id, src_node_id, relation, origin_ep_node_id, created_at);
    if (!r_in) {
        (void)exec_sql_locked("ROLLBACK TO SAVEPOINT hcsr_add; RELEASE SAVEPOINT hcsr_add;");
        chunk_cache_.clear(); cache_lru_.clear(); (void)load_directory_locked();
        return r_in;
    }

    if (auto rel_sp = exec_sql_locked("RELEASE SAVEPOINT hcsr_add;"); !rel_sp) {
        return Result<bool>::error(rel_sp.status, rel_sp.error_message);
    }
    return Result<bool>::success(r_out.value);
}

Result<bool> HcsrGraphIndex::remove_edge(uint32_t src_node_id,
                                         uint32_t dst_node_id,
                                         RelationType relation) {
    if (src_node_id == 0 || dst_node_id == 0) {
        return Result<bool>::error(MemoryStatus::ErrorGraphInvalid, "Node ID tidak valid");
    }

    std::lock_guard<std::mutex> lock(graph_mutex_);
    if (!initialized_) return Result<bool>::error(MemoryStatus::ErrorNotOpen, "HcsrGraphIndex belum siap");

    if (auto sp = exec_sql_locked("SAVEPOINT hcsr_del;"); !sp) {
        return Result<bool>::error(sp.status, sp.error_message);
    }

    auto r_out = delete_directed_locked(DirOut, src_node_id, dst_node_id, relation);
    if (!r_out) {
        (void)exec_sql_locked("ROLLBACK TO SAVEPOINT hcsr_del; RELEASE SAVEPOINT hcsr_del;");
        chunk_cache_.clear(); cache_lru_.clear(); (void)load_directory_locked();
        return r_out;
    }
    auto r_in = delete_directed_locked(DirIn, dst_node_id, src_node_id, relation);
    if (!r_in) {
        (void)exec_sql_locked("ROLLBACK TO SAVEPOINT hcsr_del; RELEASE SAVEPOINT hcsr_del;");
        chunk_cache_.clear(); cache_lru_.clear(); (void)load_directory_locked();
        return r_in;
    }

    if (auto rel_sp = exec_sql_locked("RELEASE SAVEPOINT hcsr_del;"); !rel_sp) {
        return Result<bool>::error(rel_sp.status, rel_sp.error_message);
    }
    return Result<bool>::success(r_out.value || r_in.value);
}

Result<size_t> HcsrGraphIndex::remove_all_for_node(uint32_t node_id) {
    if (node_id == 0) return Result<size_t>::success(0);

    std::lock_guard<std::mutex> lock(graph_mutex_);
    if (!initialized_) return Result<size_t>::error(MemoryStatus::ErrorNotOpen, "HcsrGraphIndex belum siap");

    std::vector<HcsrNeighbor> outs, ins;
    if (auto r = collect_dir_neighbors_locked(DirOut, node_id, 0xFFFFu, outs); !r) {
        return Result<size_t>::error(r.status, r.error_message);
    }
    if (auto r = collect_dir_neighbors_locked(DirIn, node_id, 0xFFFFu, ins); !r) {
        return Result<size_t>::error(r.status, r.error_message);
    }
    if (outs.empty() && ins.empty()) return Result<size_t>::success(0);

    if (auto sp = exec_sql_locked("SAVEPOINT hcsr_rmnode;"); !sp) {
        return Result<size_t>::error(sp.status, sp.error_message);
    }

    size_t removed = 0;
    for (const auto& nb : outs) {
        auto a = delete_directed_locked(DirOut, node_id, nb.neighbor_node_id, nb.relation);
        auto b = delete_directed_locked(DirIn, nb.neighbor_node_id, node_id, nb.relation);
        if (!a || !b) {
            (void)exec_sql_locked("ROLLBACK TO SAVEPOINT hcsr_rmnode; RELEASE SAVEPOINT hcsr_rmnode;");
            chunk_cache_.clear(); cache_lru_.clear(); (void)load_directory_locked();
            return Result<size_t>::error(MemoryStatus::ErrorStorageIo, "Gagal hapus edge OUT node");
        }
        if (a.value) ++removed;
    }
    for (const auto& nb : ins) {
        auto a = delete_directed_locked(DirOut, nb.neighbor_node_id, node_id, nb.relation);
        auto b = delete_directed_locked(DirIn, node_id, nb.neighbor_node_id, nb.relation);
        if (!a || !b) {
            (void)exec_sql_locked("ROLLBACK TO SAVEPOINT hcsr_rmnode; RELEASE SAVEPOINT hcsr_rmnode;");
            chunk_cache_.clear(); cache_lru_.clear(); (void)load_directory_locked();
            return Result<size_t>::error(MemoryStatus::ErrorStorageIo, "Gagal hapus edge IN node");
        }
        if (a.value) ++removed;
    }

    if (auto rel_sp = exec_sql_locked("RELEASE SAVEPOINT hcsr_rmnode;"); !rel_sp) {
        return Result<size_t>::error(rel_sp.status, rel_sp.error_message);
    }
    return Result<size_t>::success(removed);
}

// =============================================================================
// QUERY & TRAVERSAL CEPAT (BITMASK PRUNING + CSR BINARY SEARCH)
// =============================================================================

Result<void> HcsrGraphIndex::collect_dir_neighbors_locked(uint8_t dir,
                                                          uint32_t key_node,
                                                          uint16_t relation_mask,
                                                          std::vector<HcsrNeighbor>& out) const {
    const uint32_t part_id = key_node / cfg_.csr_partition_nodes;
    auto pit = dir_map_.find({dir, part_id});
    if (pit == dir_map_.end()) return Result<void>::success();

    for (const auto& de : pit->second) {
        // Pruning Level 1: cek rentang node & relation bitmask sebelum membuka chunk!
        if (key_node < de.node_min || key_node > de.node_max) continue;
        if ((de.relation_mask & relation_mask) == 0) continue;

        auto ch_res = load_chunk_locked(de.chunk_id);
        if (!ch_res) return Result<void>::error(ch_res.status, ch_res.error_message);
        const auto& c = ch_res.value;

        auto it = std::lower_bound(c.row_nodes.begin(), c.row_nodes.end(), key_node);
        if (it == c.row_nodes.end() || *it != key_node) continue;

        const size_t row_idx = static_cast<size_t>(it - c.row_nodes.begin());
        const uint32_t beg   = c.row_ptr[row_idx];
        const uint32_t end   = c.row_ptr[row_idx + 1];
        for (uint32_t j = beg; j < end; ++j) {
            const uint8_t rcode = c.rel_type[j];
            if (((static_cast<uint16_t>(1u << rcode)) & relation_mask) == 0) continue;
            out.push_back({
                c.col_idx[j],
                static_cast<RelationType>(rcode),
                c.origin_ep_node[j],
                c.created_at[j]
            });
        }
    }
    return Result<void>::success();
}

Result<std::vector<HcsrNeighbor>> HcsrGraphIndex::get_neighbors(uint32_t node_id,
                                                                TraverseDirection direction,
                                                                uint16_t relation_mask) const {
    std::lock_guard<std::mutex> lock(graph_mutex_);
    if (!initialized_) {
        return Result<std::vector<HcsrNeighbor>>::error(MemoryStatus::ErrorNotOpen, "HcsrGraphIndex belum siap");
    }

    std::vector<HcsrNeighbor> out;
    if (direction == TraverseDirection::Outgoing || direction == TraverseDirection::Both) {
        if (auto r = collect_dir_neighbors_locked(DirOut, node_id, relation_mask, out); !r) {
            return Result<std::vector<HcsrNeighbor>>::error(r.status, r.error_message);
        }
    }
    if (direction == TraverseDirection::Incoming || direction == TraverseDirection::Both) {
        if (auto r = collect_dir_neighbors_locked(DirIn, node_id, relation_mask, out); !r) {
            return Result<std::vector<HcsrNeighbor>>::error(r.status, r.error_message);
        }
    }
    return Result<std::vector<HcsrNeighbor>>::success(std::move(out));
}

Result<bool> HcsrGraphIndex::has_any_edge(uint32_t node_id,
                                          TraverseDirection direction,
                                          uint16_t relation_mask) const {
    auto nbs = get_neighbors(node_id, direction, relation_mask);
    if (!nbs) return Result<bool>::error(nbs.status, nbs.error_message);
    return Result<bool>::success(!nbs.value.empty());
}

Result<HcsrTraverseOutput> HcsrGraphIndex::traverse_nodes(const std::vector<uint32_t>& start_node_ids,
                                                          TraverseDirection direction,
                                                          uint16_t relation_mask,
                                                          int max_depth,
                                                          size_t max_nodes,
                                                          bool include_start) const {
    std::lock_guard<std::mutex> lock(graph_mutex_);
    if (!initialized_) {
        return Result<HcsrTraverseOutput>::error(MemoryStatus::ErrorNotOpen, "HcsrGraphIndex belum siap");
    }

    HcsrTraverseOutput out;
    if (start_node_ids.empty() || max_nodes == 0 || max_depth < 0) {
        return Result<HcsrTraverseOutput>::success(std::move(out));
    }

    struct QueueItem {
        uint32_t node_id;
        int      depth;
        uint32_t anchor_id;
    };

    std::queue<QueueItem>        q;
    std::unordered_set<uint32_t> visited;

    // Deduplikasi edge yang dikembalikan berdasarkan (src, dst, rel)
    struct EdgeKeyHash {
        size_t operator()(const std::tuple<uint32_t, uint32_t, uint8_t>& k) const noexcept {
            return (static_cast<size_t>(std::get<0>(k)) << 24) ^
                   (static_cast<size_t>(std::get<1>(k)) << 4) ^
                   static_cast<size_t>(std::get<2>(k));
        }
    };
    std::unordered_set<std::tuple<uint32_t, uint32_t, uint8_t>, EdgeKeyHash> seen_edges;

    for (uint32_t sid : start_node_ids) {
        if (sid == 0 || !visited.insert(sid).second) continue;
        q.push({sid, 0, sid});
        if (include_start && out.nodes.size() < max_nodes) {
            out.nodes.push_back({sid, 0, RelationType::RelatedTo, sid, sid});
        }
    }

    while (!q.empty() && out.nodes.size() < max_nodes) {
        const QueueItem cur = q.front();
        q.pop();
        if (cur.depth >= max_depth) continue;

        auto expand_dir = [&](uint8_t dir_code) -> Result<void> {
            std::vector<HcsrNeighbor> nbs;
            if (auto r = collect_dir_neighbors_locked(dir_code, cur.node_id, relation_mask, nbs); !r) {
                return r;
            }
            for (const auto& nb : nbs) {
                const uint32_t src = (dir_code == DirOut) ? cur.node_id : nb.neighbor_node_id;
                const uint32_t dst = (dir_code == DirOut) ? nb.neighbor_node_id : cur.node_id;
                const auto ekey = std::make_tuple(src, dst, static_cast<uint8_t>(nb.relation));
                if (seen_edges.insert(ekey).second) {
                    out.edges.push_back({src, dst, nb.relation, nb.origin_ep_node_id, nb.created_at});
                }

                if (visited.insert(nb.neighbor_node_id).second) {
                    if (out.nodes.size() >= max_nodes) break;
                    out.nodes.push_back({
                        nb.neighbor_node_id,
                        cur.depth + 1,
                        nb.relation,
                        cur.node_id,
                        cur.anchor_id
                    });
                    if (cur.depth + 1 < max_depth) {
                        q.push({nb.neighbor_node_id, cur.depth + 1, cur.anchor_id});
                    }
                }
            }
            return Result<void>::success();
        };

        if (direction == TraverseDirection::Outgoing || direction == TraverseDirection::Both) {
            if (auto r = expand_dir(DirOut); !r) {
                return Result<HcsrTraverseOutput>::error(r.status, r.error_message);
            }
        }
        if (out.nodes.size() < max_nodes &&
            (direction == TraverseDirection::Incoming || direction == TraverseDirection::Both)) {
            if (auto r = expand_dir(DirIn); !r) {
                return Result<HcsrTraverseOutput>::error(r.status, r.error_message);
            }
        }
    }

    return Result<HcsrTraverseOutput>::success(std::move(out));
}

HcsrGraphStats HcsrGraphIndex::stats() const {
    std::lock_guard<std::mutex> lock(graph_mutex_);
    HcsrGraphStats s;
    for (const auto& [pkey, vec] : dir_map_) {
        s.total_chunks += vec.size();
        if (pkey.direction == DirOut) {
            for (const auto& de : vec) s.total_directed_edges += de.edge_count;
        }
    }
    s.cached_chunks = chunk_cache_.size();
    return s;
}

} // namespace simulacrum::memory
