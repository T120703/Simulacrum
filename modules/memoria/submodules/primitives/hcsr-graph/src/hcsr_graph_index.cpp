#include "memoria/hcsr_graph/hcsr_graph_index.hpp"

#include "memoria/common/path_utils.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <queue>
#include <set>
#include <utility>

namespace simulacrum::memoria {
namespace {

constexpr uint32_t kHcsrMagic = 0x52534348u; // HCSR

struct Statement {
    sqlite3_stmt* value = nullptr;
    ~Statement() { if (value) sqlite3_finalize(value); }
};

template <typename T>
void append_value(std::vector<uint8_t>& bytes, const T& value) {
    const size_t offset = bytes.size();
    bytes.resize(offset + sizeof(T));
    std::memcpy(bytes.data() + offset, &value, sizeof(T));
}

template <typename T>
void append_vector(std::vector<uint8_t>& bytes, const std::vector<T>& values) {
    const size_t amount = values.size() * sizeof(T);
    const size_t offset = bytes.size();
    bytes.resize(offset + amount);
    if (amount != 0) std::memcpy(bytes.data() + offset, values.data(), amount);
}

template <typename T>
bool read_value(const uint8_t* bytes, size_t length, size_t& offset, T& value) {
    if (offset > length || length - offset < sizeof(T)) return false;
    std::memcpy(&value, bytes + offset, sizeof(T));
    offset += sizeof(T);
    return true;
}

template <typename T>
bool read_vector(const uint8_t* bytes, size_t length, size_t& offset,
                 size_t count, std::vector<T>& values) {
    if (offset > length || count > (length - offset) / sizeof(T)) return false;
    const size_t amount = count * sizeof(T);
    values.resize(count);
    if (amount != 0) std::memcpy(values.data(), bytes + offset, amount);
    offset += amount;
    return true;
}

Result<void> exec_db(sqlite3* db, const char* sql) {
    char* error = nullptr;
    if (sqlite3_exec(db, sql, nullptr, nullptr, &error) != SQLITE_OK) {
        std::string message = error ? error : sqlite3_errmsg(db);
        sqlite3_free(error);
        return Result<void>::error(MemoriaStatus::ErrorStorageIo, std::move(message));
    }
    return Result<void>::success();
}

void bind_int64(sqlite3_stmt* stmt, int index, int64_t value) {
    sqlite3_bind_int64(stmt, index, value);
}

} // namespace

HcsrGraphIndex::~HcsrGraphIndex() {
    close();
}

bool HcsrGraphIndex::valid_config(const HcsrConfig& cfg) noexcept {
    return cfg.partition_nodes > 0 && cfg.max_chunk_edges >= 4 &&
           cfg.merge_threshold_edges < cfg.max_chunk_edges &&
           cfg.sqlite_cache_kb > 0 && cfg.sqlite_busy_timeout_ms >= 0;
}

uint32_t HcsrGraphIndex::partition_for(uint32_t node_id, uint32_t partition_nodes) noexcept {
    return (node_id - 1) / partition_nodes;
}

std::vector<uint8_t> HcsrGraphIndex::encode_chunk(
    uint32_t node_id, const std::vector<HcsrNeighbor>& edges) {
    const uint32_t node_count = 1;
    const uint32_t edge_count = static_cast<uint32_t>(edges.size());
    const std::vector<uint32_t> row_nodes{node_id};
    const std::vector<uint32_t> row_ptr{0, edge_count};
    std::vector<uint32_t> col_idx;
    std::vector<uint8_t> rel_type;
    std::vector<uint32_t> origin_ep_node;
    std::vector<int64_t> created_at;
    col_idx.reserve(edges.size());
    rel_type.reserve(edges.size());
    origin_ep_node.reserve(edges.size());
    created_at.reserve(edges.size());
    for (const auto& edge : edges) {
        col_idx.push_back(edge.neighbor_node_id);
        rel_type.push_back(static_cast<uint8_t>(edge.relation));
        origin_ep_node.push_back(edge.origin_ep_node_id);
        created_at.push_back(edge.created_at);
    }

    std::vector<uint8_t> bytes;
    append_value(bytes, kHcsrMagic);
    append_value(bytes, node_count);
    append_value(bytes, edge_count);
    append_vector(bytes, row_nodes);
    append_vector(bytes, row_ptr);
    append_vector(bytes, col_idx);
    append_vector(bytes, rel_type);
    append_vector(bytes, origin_ep_node);
    append_vector(bytes, created_at);
    return bytes;
}

bool HcsrGraphIndex::decode_chunk(const void* data, size_t length, DecodedCsrChunk& out) {
    if (!data || length < sizeof(uint32_t) * 3) return false;
    const auto* bytes = static_cast<const uint8_t*>(data);
    size_t offset = 0;
    uint32_t magic = 0;
    uint32_t node_count = 0;
    uint32_t edge_count = 0;
    if (!read_value(bytes, length, offset, magic) || magic != kHcsrMagic ||
        !read_value(bytes, length, offset, node_count) ||
        !read_value(bytes, length, offset, edge_count)) return false;

    DecodedCsrChunk decoded;
    if (!read_vector(bytes, length, offset, node_count, decoded.row_nodes) ||
        !read_vector(bytes, length, offset, static_cast<size_t>(node_count) + 1, decoded.row_ptr) ||
        !read_vector(bytes, length, offset, edge_count, decoded.col_idx) ||
        !read_vector(bytes, length, offset, edge_count, decoded.rel_type) ||
        !read_vector(bytes, length, offset, edge_count, decoded.origin_ep_node) ||
        !read_vector(bytes, length, offset, edge_count, decoded.created_at)) return false;
    if (offset != length || decoded.row_nodes.size() != node_count ||
        decoded.row_ptr.size() != static_cast<size_t>(node_count) + 1 ||
        decoded.row_ptr.front() != 0 || decoded.row_ptr.back() != edge_count ||
        decoded.col_idx.size() != edge_count || decoded.rel_type.size() != edge_count ||
        decoded.origin_ep_node.size() != edge_count || decoded.created_at.size() != edge_count) return false;
    for (size_t i = 1; i < decoded.row_ptr.size(); ++i) {
        if (decoded.row_ptr[i - 1] > decoded.row_ptr[i] || decoded.row_ptr[i] > edge_count) return false;
    }
    if (decoded.row_nodes.size() != 1 || decoded.row_ptr.size() != 2) return false;
    for (uint8_t relation : decoded.rel_type) {
        if (relation == 0 || relation >= 16) return false;
    }
    for (size_t i = 1; i < decoded.col_idx.size(); ++i) {
        if (decoded.col_idx[i - 1] > decoded.col_idx[i]) return false;
    }
    out = std::move(decoded);
    return true;
}

void HcsrGraphIndex::close_locked() {
    if (db_ && owns_db_ && db_mutex_) {
        std::lock_guard<std::mutex> db_lock(*db_mutex_);
        sqlite3_close_v2(db_);
    }
    db_ = nullptr;
    db_mutex_ = nullptr;
    owns_db_ = false;
    initialized_ = false;
    directory_.clear();
    chunk_cache_.clear();
    cache_lru_.clear();
}

void HcsrGraphIndex::close() {
    std::lock_guard<std::mutex> lock(graph_mutex_);
    close_locked();
}

bool HcsrGraphIndex::is_open() const noexcept {
    std::lock_guard<std::mutex> lock(graph_mutex_);
    return initialized_ && db_ != nullptr;
}

Result<void> HcsrGraphIndex::ensure_schema_locked() {
    if (!db_ || !db_mutex_) {
        return Result<void>::error(MemoriaStatus::ErrorNotOpen, "SQLite handle is not available");
    }
    std::lock_guard<std::mutex> db_lock(*db_mutex_);
    const std::string pragmas =
        "PRAGMA foreign_keys=ON;PRAGMA synchronous=NORMAL;PRAGMA cache_size=-" +
        std::to_string(cfg_.sqlite_cache_kb) + ";";
    if (auto result = exec_db(db_, pragmas.c_str()); !result) return result;
    if (owns_db_) {
        const char* journal = cfg_.journal_mode == JournalMode::Wal ? "PRAGMA journal_mode=WAL;" :
                                                                    "PRAGMA journal_mode=TRUNCATE;";
        if (auto result = exec_db(db_, journal); !result) return result;
    }
    return exec_db(db_,
        "CREATE TABLE IF NOT EXISTS graph_csr_dir("
        " chunk_id INTEGER PRIMARY KEY AUTOINCREMENT,"
        " direction INTEGER NOT NULL,"
        " partition_id INTEGER NOT NULL,"
        " node_id INTEGER NOT NULL,"
        " chunk_seq INTEGER NOT NULL,"
        " edge_count INTEGER NOT NULL,"
        " relation_mask INTEGER NOT NULL,"
        " UNIQUE(direction,partition_id,node_id,chunk_seq));"
        "CREATE INDEX IF NOT EXISTS idx_graph_csr_node "
        " ON graph_csr_dir(direction,partition_id,node_id,chunk_seq);"
        "CREATE TABLE IF NOT EXISTS graph_csr_chunks("
        " chunk_id INTEGER PRIMARY KEY REFERENCES graph_csr_dir(chunk_id) ON DELETE CASCADE,"
        " csr_blob BLOB NOT NULL);");
}

Result<void> HcsrGraphIndex::load_directory_locked() {
    if (!db_ || !db_mutex_) {
        return Result<void>::error(MemoriaStatus::ErrorNotOpen, "SQLite handle is not available");
    }
    std::lock_guard<std::mutex> db_lock(*db_mutex_);
    Statement stmt;
    const char* sql =
        "SELECT chunk_id,direction,partition_id,node_id,chunk_seq,edge_count,relation_mask "
        "FROM graph_csr_dir ORDER BY direction,partition_id,node_id,chunk_seq;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt.value, nullptr) != SQLITE_OK) {
        return Result<void>::error(MemoriaStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }

    std::map<NodeKey, std::vector<DirEntry>> loaded;
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt.value)) == SQLITE_ROW) {
        const int direction = sqlite3_column_int(stmt.value, 1);
        const int64_t partition = sqlite3_column_int64(stmt.value, 2);
        const int64_t node = sqlite3_column_int64(stmt.value, 3);
        const int64_t sequence = sqlite3_column_int64(stmt.value, 4);
        const int64_t count = sqlite3_column_int64(stmt.value, 5);
        const int64_t mask = sqlite3_column_int64(stmt.value, 6);
        if ((direction != DirOut && direction != DirIn) || partition < 0 || node <= 0 ||
            node > std::numeric_limits<uint32_t>::max() || sequence < 0 || count < 0 ||
            count > cfg_.max_chunk_edges || mask < 0 || mask > 0xFFFF ||
            partition != partition_for(static_cast<uint32_t>(node), cfg_.partition_nodes)) {
            return Result<void>::error(MemoriaStatus::ErrorIndexCorrupted,
                                       "Invalid H-CSR directory entry");
        }
        DirEntry entry;
        entry.chunk_id = sqlite3_column_int64(stmt.value, 0);
        entry.direction = static_cast<uint8_t>(direction);
        entry.partition_id = static_cast<uint32_t>(partition);
        entry.node_id = static_cast<uint32_t>(node);
        entry.chunk_seq = static_cast<uint32_t>(sequence);
        entry.edge_count = static_cast<uint32_t>(count);
        entry.relation_mask = static_cast<uint16_t>(mask);
        loaded[{entry.direction, entry.partition_id, entry.node_id}].push_back(entry);
    }
    if (rc != SQLITE_DONE) {
        return Result<void>::error(MemoriaStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    for (const auto& item : loaded) {
        const auto& entries = item.second;
        for (size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].chunk_seq != i) {
                return Result<void>::error(MemoriaStatus::ErrorIndexCorrupted,
                                           "Non-contiguous H-CSR chunk sequence");
            }
        }
    }
    directory_ = std::move(loaded);
    return Result<void>::success();
}

Result<void> HcsrGraphIndex::open(const std::string& db_path, const HcsrConfig& cfg) {
    if (!valid_config(cfg)) {
        return Result<void>::error(MemoriaStatus::ErrorInvalidConfig, "Invalid HcsrConfig parameters");
    }
    std::string normalized_path;
    std::string path_error;
    if (!normalize_absolute_file_path(db_path, normalized_path, path_error)) {
        return Result<void>::error(MemoriaStatus::ErrorInvalidConfig, std::move(path_error));
    }
    if (!ensure_parent_directory(normalized_path, path_error)) {
        return Result<void>::error(MemoriaStatus::ErrorStorageIo, std::move(path_error));
    }

    std::lock_guard<std::mutex> lock(graph_mutex_);
    close_locked();
    sqlite3* raw = nullptr;
    const int rc = sqlite3_open_v2(normalized_path.c_str(), &raw,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr);
    if (rc != SQLITE_OK || !raw) {
        std::string error = raw ? sqlite3_errmsg(raw) : "sqlite3_open_v2 failed";
        if (raw) sqlite3_close_v2(raw);
        return Result<void>::error(MemoriaStatus::ErrorDatabaseOpenFailed, std::move(error));
    }
    db_ = raw;
    db_mutex_ = &owned_db_mutex_;
    owns_db_ = true;
    cfg_ = cfg;
    sqlite3_busy_timeout(db_, cfg_.sqlite_busy_timeout_ms);
    if (auto result = ensure_schema_locked(); !result) {
        close_locked();
        return result;
    }
    if (auto result = load_directory_locked(); !result) {
        close_locked();
        return result;
    }
    initialized_ = true;
    return Result<void>::success();
}

Result<void> HcsrGraphIndex::attach(SqliteHandleView handle, const HcsrConfig& cfg) {
    if (!handle.db || !handle.mutex || !valid_config(cfg)) {
        return Result<void>::error(MemoriaStatus::ErrorInvalidConfig,
                                   "SqliteHandleView or HcsrConfig is invalid");
    }
    std::lock_guard<std::mutex> lock(graph_mutex_);
    close_locked();
    db_ = handle.db;
    db_mutex_ = handle.mutex;
    owns_db_ = false;
    cfg_ = cfg;
    if (auto result = ensure_schema_locked(); !result) {
        close_locked();
        return result;
    }
    if (auto result = load_directory_locked(); !result) {
        close_locked();
        return result;
    }
    initialized_ = true;
    return Result<void>::success();
}

Result<void> HcsrGraphIndex::reload_cache() {
    std::lock_guard<std::mutex> lock(graph_mutex_);
    if (!initialized_ || !db_) {
        return Result<void>::error(MemoriaStatus::ErrorNotOpen, "HcsrGraphIndex is not open");
    }
    chunk_cache_.clear();
    cache_lru_.clear();
    return load_directory_locked();
}

Result<HcsrGraphIndex::ChunkPtr> HcsrGraphIndex::load_chunk_from_db_locked(int64_t chunk_id) const {
    Statement stmt;
    if (sqlite3_prepare_v2(db_, "SELECT csr_blob FROM graph_csr_chunks WHERE chunk_id=?", -1,
                           &stmt.value, nullptr) != SQLITE_OK) {
        return Result<ChunkPtr>::error(MemoriaStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    bind_int64(stmt.value, 1, chunk_id);
    const int rc = sqlite3_step(stmt.value);
    if (rc != SQLITE_ROW) {
        const std::string message = rc == SQLITE_DONE ? "H-CSR chunk is missing" : sqlite3_errmsg(db_);
        return Result<ChunkPtr>::error(MemoriaStatus::ErrorStorageIo, message);
    }
    const void* blob = sqlite3_column_blob(stmt.value, 0);
    const int byte_count = sqlite3_column_bytes(stmt.value, 0);
    auto decoded = std::make_shared<DecodedCsrChunk>();
    if (byte_count < 0 || !decode_chunk(blob, static_cast<size_t>(byte_count), *decoded)) {
        return Result<ChunkPtr>::error(MemoriaStatus::ErrorIndexCorrupted,
                                       "Corrupt H-CSR chunk " + std::to_string(chunk_id));
    }
    return Result<ChunkPtr>::success(std::move(decoded));
}

Result<HcsrGraphIndex::ChunkPtr> HcsrGraphIndex::load_chunk_locked(int64_t chunk_id) const {
    auto found = chunk_cache_.find(chunk_id);
    if (found != chunk_cache_.end()) {
        cache_lru_.splice(cache_lru_.begin(), cache_lru_, found->second.lru_it);
        return Result<ChunkPtr>::success(found->second.chunk);
    }
    std::lock_guard<std::mutex> db_lock(*db_mutex_);
    auto loaded = load_chunk_from_db_locked(chunk_id);
    if (!loaded) return loaded;
    cache_put_locked(chunk_id, loaded.value);
    return loaded;
}

void HcsrGraphIndex::cache_put_locked(int64_t chunk_id, ChunkPtr chunk) const {
    if (cfg_.chunk_cache_capacity == 0 || !chunk) return;
    auto found = chunk_cache_.find(chunk_id);
    if (found != chunk_cache_.end()) {
        found->second.chunk = std::move(chunk);
        cache_lru_.splice(cache_lru_.begin(), cache_lru_, found->second.lru_it);
        return;
    }
    while (chunk_cache_.size() >= cfg_.chunk_cache_capacity && !cache_lru_.empty()) {
        const int64_t victim = cache_lru_.back();
        cache_lru_.pop_back();
        chunk_cache_.erase(victim);
    }
    cache_lru_.push_front(chunk_id);
    chunk_cache_.emplace(chunk_id, CacheEntry{std::move(chunk), cache_lru_.begin()});
}

void HcsrGraphIndex::cache_evict_locked(int64_t chunk_id) const {
    auto found = chunk_cache_.find(chunk_id);
    if (found == chunk_cache_.end()) return;
    cache_lru_.erase(found->second.lru_it);
    chunk_cache_.erase(found);
}

Result<void> HcsrGraphIndex::collect_node_edges_locked(uint8_t direction,
                                                       uint32_t node_id,
                                                       uint16_t relation_mask,
                                                       std::vector<HcsrNeighbor>& out,
                                                       bool db_mutex_held) const {
    const uint32_t partition = partition_for(node_id, cfg_.partition_nodes);
    const auto found = directory_.find({direction, partition, node_id});
    if (found == directory_.end()) return Result<void>::success();

    for (const auto& entry : found->second) {
        Result<ChunkPtr> chunk_result = [&]() {
            if (!db_mutex_held) return load_chunk_locked(entry.chunk_id);
            auto cached = chunk_cache_.find(entry.chunk_id);
            if (cached != chunk_cache_.end()) {
                cache_lru_.splice(cache_lru_.begin(), cache_lru_, cached->second.lru_it);
                return Result<ChunkPtr>::success(cached->second.chunk);
            }
            auto chunk = load_chunk_from_db_locked(entry.chunk_id);
            if (chunk) cache_put_locked(entry.chunk_id, chunk.value);
            return chunk;
        }();
        if (!chunk_result) return Result<void>::error(chunk_result.status, chunk_result.error_message);
        const auto& chunk = *chunk_result.value;
        if (chunk.row_nodes.size() != 1 || chunk.row_nodes.front() != node_id ||
            chunk.row_ptr.size() != 2 || chunk.row_ptr.front() != 0 ||
            chunk.row_ptr.back() != entry.edge_count) {
            return Result<void>::error(MemoriaStatus::ErrorIndexCorrupted,
                                       "H-CSR directory/payload mismatch");
        }
        for (uint32_t i = chunk.row_ptr.front(); i < chunk.row_ptr.back(); ++i) {
            const uint8_t relation = chunk.rel_type[i];
            if ((static_cast<uint16_t>(1u << relation) & relation_mask) == 0) continue;
            out.push_back({chunk.col_idx[i], static_cast<RelationType>(relation),
                           chunk.origin_ep_node[i], chunk.created_at[i]});
        }
    }
    std::sort(out.begin(), out.end(), [](const HcsrNeighbor& a, const HcsrNeighbor& b) {
        if (a.neighbor_node_id != b.neighbor_node_id) return a.neighbor_node_id < b.neighbor_node_id;
        return static_cast<uint8_t>(a.relation) < static_cast<uint8_t>(b.relation);
    });
    return Result<void>::success();
}

Result<void> HcsrGraphIndex::write_node_chunks_db_locked(
    uint8_t direction, uint32_t node_id, const std::vector<HcsrNeighbor>& edges) {
    const uint32_t partition = partition_for(node_id, cfg_.partition_nodes);
    Statement remove;
    if (sqlite3_prepare_v2(db_,
            "DELETE FROM graph_csr_dir WHERE direction=? AND partition_id=? AND node_id=?",
            -1, &remove.value, nullptr) != SQLITE_OK) {
        return Result<void>::error(MemoriaStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    sqlite3_bind_int(remove.value, 1, direction);
    bind_int64(remove.value, 2, partition);
    bind_int64(remove.value, 3, node_id);
    if (sqlite3_step(remove.value) != SQLITE_DONE) {
        return Result<void>::error(MemoriaStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    if (edges.empty()) return Result<void>::success();

    Statement insert_dir;
    if (sqlite3_prepare_v2(db_,
            "INSERT INTO graph_csr_dir(direction,partition_id,node_id,chunk_seq,edge_count,relation_mask) "
            "VALUES(?,?,?,?,?,?)", -1, &insert_dir.value, nullptr) != SQLITE_OK) {
        return Result<void>::error(MemoriaStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    Statement insert_chunk;
    if (sqlite3_prepare_v2(db_,
            "INSERT INTO graph_csr_chunks(chunk_id,csr_blob) VALUES(?,?)",
            -1, &insert_chunk.value, nullptr) != SQLITE_OK) {
        return Result<void>::error(MemoriaStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }

    const size_t chunk_count = (edges.size() + cfg_.max_chunk_edges - 1) / cfg_.max_chunk_edges;
    for (size_t sequence = 0; sequence < chunk_count; ++sequence) {
        const size_t begin = sequence * cfg_.max_chunk_edges;
        const size_t end = std::min(edges.size(), begin + cfg_.max_chunk_edges);
        std::vector<HcsrNeighbor> chunk_edges(edges.begin() + static_cast<std::ptrdiff_t>(begin),
                                              edges.begin() + static_cast<std::ptrdiff_t>(end));
        uint16_t relation_mask = 0;
        for (const auto& edge : chunk_edges) {
            relation_mask = static_cast<uint16_t>(relation_mask | relation_bit(edge.relation));
        }
        auto blob = encode_chunk(node_id, chunk_edges);
        if (blob.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
            return Result<void>::error(MemoriaStatus::ErrorDatabaseFull, "H-CSR chunk exceeds SQLite blob limit");
        }

        sqlite3_reset(insert_dir.value);
        sqlite3_clear_bindings(insert_dir.value);
        sqlite3_bind_int(insert_dir.value, 1, direction);
        bind_int64(insert_dir.value, 2, partition);
        bind_int64(insert_dir.value, 3, node_id);
        bind_int64(insert_dir.value, 4, static_cast<int64_t>(sequence));
        bind_int64(insert_dir.value, 5, static_cast<int64_t>(chunk_edges.size()));
        sqlite3_bind_int(insert_dir.value, 6, relation_mask);
        if (sqlite3_step(insert_dir.value) != SQLITE_DONE) {
            return Result<void>::error(MemoriaStatus::ErrorStorageIo, sqlite3_errmsg(db_));
        }
        const int64_t chunk_id = sqlite3_last_insert_rowid(db_);

        sqlite3_reset(insert_chunk.value);
        sqlite3_clear_bindings(insert_chunk.value);
        bind_int64(insert_chunk.value, 1, chunk_id);
        sqlite3_bind_blob(insert_chunk.value, 2, blob.data(), static_cast<int>(blob.size()), SQLITE_TRANSIENT);
        if (sqlite3_step(insert_chunk.value) != SQLITE_DONE) {
            return Result<void>::error(MemoriaStatus::ErrorStorageIo, sqlite3_errmsg(db_));
        }
    }
    return Result<void>::success();
}

Result<void> HcsrGraphIndex::reload_directory_after_mutation_locked() {
    directory_.clear();
    chunk_cache_.clear();
    cache_lru_.clear();
    return load_directory_locked();
}

Result<bool> HcsrGraphIndex::add_edge(uint32_t src_node_id, uint32_t dst_node_id,
                                      RelationType relation, uint32_t origin_ep_node_id,
                                      int64_t created_at) {
    const uint8_t relation_code = static_cast<uint8_t>(relation);
    if (src_node_id == 0 || dst_node_id == 0 || src_node_id == dst_node_id ||
        relation_code == 0 || relation_code >= 16) {
        return Result<bool>::error(MemoriaStatus::ErrorGraphInvalid,
                                   "Edge endpoints/relation are invalid");
    }
    std::lock_guard<std::mutex> graph_lock(graph_mutex_);
    if (!initialized_) return Result<bool>::error(MemoriaStatus::ErrorNotOpen, "HcsrGraphIndex is not open");

    std::unique_lock<std::mutex> db_lock(*db_mutex_);
    std::vector<HcsrNeighbor> outgoing;
    std::vector<HcsrNeighbor> incoming;
    if (auto result = collect_node_edges_locked(DirOut, src_node_id, 0xFFFFu, outgoing, true); !result)
        return Result<bool>::error(result.status, result.error_message);
    if (auto result = collect_node_edges_locked(DirIn, dst_node_id, 0xFFFFu, incoming, true); !result)
        return Result<bool>::error(result.status, result.error_message);

    const auto found = std::find_if(outgoing.begin(), outgoing.end(), [&](const HcsrNeighbor& edge) {
        return edge.neighbor_node_id == dst_node_id && edge.relation == relation;
    });
    const bool inserted = found == outgoing.end();
    HcsrNeighbor replacement{dst_node_id, relation, origin_ep_node_id, created_at};
    if (inserted) outgoing.push_back(replacement);
    else *found = replacement;
    const auto incoming_found = std::find_if(incoming.begin(), incoming.end(), [&](const HcsrNeighbor& edge) {
        return edge.neighbor_node_id == src_node_id && edge.relation == relation;
    });
    if (incoming_found == incoming.end()) incoming.push_back({src_node_id, relation, origin_ep_node_id, created_at});
    else *incoming_found = {src_node_id, relation, origin_ep_node_id, created_at};
    const auto sort_edges = [](std::vector<HcsrNeighbor>& edges) {
        std::sort(edges.begin(), edges.end(), [](const HcsrNeighbor& a, const HcsrNeighbor& b) {
            if (a.neighbor_node_id != b.neighbor_node_id) return a.neighbor_node_id < b.neighbor_node_id;
            return static_cast<uint8_t>(a.relation) < static_cast<uint8_t>(b.relation);
        });
    };
    sort_edges(outgoing);
    sort_edges(incoming);

    if (auto result = exec_db(db_, "SAVEPOINT hcsr_add_edge"); !result)
        return Result<bool>::error(result.status, result.error_message);
    auto out_write = write_node_chunks_db_locked(DirOut, src_node_id, outgoing);
    auto in_write = out_write ? write_node_chunks_db_locked(DirIn, dst_node_id, incoming) : out_write;
    if (!in_write) {
        exec_db(db_, "ROLLBACK TO SAVEPOINT hcsr_add_edge");
        exec_db(db_, "RELEASE SAVEPOINT hcsr_add_edge");
        return Result<bool>::error(in_write.status, in_write.error_message);
    }
    if (auto result = exec_db(db_, "RELEASE SAVEPOINT hcsr_add_edge"); !result)
        return Result<bool>::error(result.status, result.error_message);
    db_lock.unlock();
    if (auto result = reload_directory_after_mutation_locked(); !result)
        return Result<bool>::error(result.status, result.error_message);
    return Result<bool>::success(inserted);
}

Result<bool> HcsrGraphIndex::remove_edge(uint32_t src_node_id, uint32_t dst_node_id,
                                         RelationType relation) {
    if (src_node_id == 0 || dst_node_id == 0 || src_node_id == dst_node_id) {
        return Result<bool>::error(MemoriaStatus::ErrorGraphInvalid, "Edge endpoints are invalid");
    }
    std::lock_guard<std::mutex> graph_lock(graph_mutex_);
    if (!initialized_) return Result<bool>::error(MemoriaStatus::ErrorNotOpen, "HcsrGraphIndex is not open");

    std::unique_lock<std::mutex> db_lock(*db_mutex_);
    std::vector<HcsrNeighbor> outgoing;
    std::vector<HcsrNeighbor> incoming;
    if (auto result = collect_node_edges_locked(DirOut, src_node_id, 0xFFFFu, outgoing, true); !result)
        return Result<bool>::error(result.status, result.error_message);
    if (auto result = collect_node_edges_locked(DirIn, dst_node_id, 0xFFFFu, incoming, true); !result)
        return Result<bool>::error(result.status, result.error_message);
    const auto remove_match = [&](std::vector<HcsrNeighbor>& edges, uint32_t neighbor) {
        const size_t previous = edges.size();
        edges.erase(std::remove_if(edges.begin(), edges.end(), [&](const HcsrNeighbor& edge) {
            return edge.neighbor_node_id == neighbor && edge.relation == relation;
        }), edges.end());
        return edges.size() != previous;
    };
    const bool removed_out = remove_match(outgoing, dst_node_id);
    const bool removed_in = remove_match(incoming, src_node_id);
    if (!removed_out && !removed_in) return Result<bool>::success(false);

    if (auto result = exec_db(db_, "SAVEPOINT hcsr_remove_edge"); !result)
        return Result<bool>::error(result.status, result.error_message);
    auto out_write = write_node_chunks_db_locked(DirOut, src_node_id, outgoing);
    auto in_write = out_write ? write_node_chunks_db_locked(DirIn, dst_node_id, incoming) : out_write;
    if (!in_write) {
        exec_db(db_, "ROLLBACK TO SAVEPOINT hcsr_remove_edge");
        exec_db(db_, "RELEASE SAVEPOINT hcsr_remove_edge");
        return Result<bool>::error(in_write.status, in_write.error_message);
    }
    if (auto result = exec_db(db_, "RELEASE SAVEPOINT hcsr_remove_edge"); !result)
        return Result<bool>::error(result.status, result.error_message);
    db_lock.unlock();
    if (auto result = reload_directory_after_mutation_locked(); !result)
        return Result<bool>::error(result.status, result.error_message);
    return Result<bool>::success(true);
}

Result<size_t> HcsrGraphIndex::remove_all_for_node(uint32_t node_id) {
    if (node_id == 0) return Result<size_t>::success(0);
    std::lock_guard<std::mutex> graph_lock(graph_mutex_);
    if (!initialized_) return Result<size_t>::error(MemoriaStatus::ErrorNotOpen, "HcsrGraphIndex is not open");

    std::unique_lock<std::mutex> db_lock(*db_mutex_);
    std::vector<HcsrNeighbor> outgoing;
    std::vector<HcsrNeighbor> incoming;
    if (auto result = collect_node_edges_locked(DirOut, node_id, 0xFFFFu, outgoing, true); !result)
        return Result<size_t>::error(result.status, result.error_message);
    if (auto result = collect_node_edges_locked(DirIn, node_id, 0xFFFFu, incoming, true); !result)
        return Result<size_t>::error(result.status, result.error_message);
    if (outgoing.empty() && incoming.empty()) return Result<size_t>::success(0);

    std::map<NodeKey, std::vector<HcsrNeighbor>> updates;
    const auto key_for = [&](uint8_t direction, uint32_t node) {
        return NodeKey{direction, partition_for(node, cfg_.partition_nodes), node};
    };
    updates[key_for(DirOut, node_id)] = outgoing;
    updates[key_for(DirIn, node_id)] = incoming;
    const auto ensure_update = [&](uint8_t direction, uint32_t node,
                                   std::map<NodeKey, std::vector<HcsrNeighbor>>& pending)
                                   -> Result<std::vector<HcsrNeighbor>*> {
        const NodeKey key = key_for(direction, node);
        auto found = pending.find(key);
        if (found != pending.end()) return Result<std::vector<HcsrNeighbor>*>::success(&found->second);
        std::vector<HcsrNeighbor> edges;
        if (auto result = collect_node_edges_locked(direction, node, 0xFFFFu, edges, true); !result)
            return Result<std::vector<HcsrNeighbor>*>::error(result.status, result.error_message);
        auto inserted = pending.emplace(key, std::move(edges));
        return Result<std::vector<HcsrNeighbor>*>::success(&inserted.first->second);
    };

    for (const auto& edge : outgoing) {
        auto target_in = ensure_update(DirIn, edge.neighbor_node_id, updates);
        if (!target_in) return Result<size_t>::error(target_in.status, target_in.error_message);
        auto& edges = *target_in.value;
        edges.erase(std::remove_if(edges.begin(), edges.end(), [&](const HcsrNeighbor& item) {
            return item.neighbor_node_id == node_id && item.relation == edge.relation;
        }), edges.end());
    }
    for (const auto& edge : incoming) {
        auto source_out = ensure_update(DirOut, edge.neighbor_node_id, updates);
        if (!source_out) return Result<size_t>::error(source_out.status, source_out.error_message);
        auto& edges = *source_out.value;
        edges.erase(std::remove_if(edges.begin(), edges.end(), [&](const HcsrNeighbor& item) {
            return item.neighbor_node_id == node_id && item.relation == edge.relation;
        }), edges.end());
    }
    updates[key_for(DirOut, node_id)].clear();
    updates[key_for(DirIn, node_id)].clear();

    if (auto result = exec_db(db_, "SAVEPOINT hcsr_remove_node"); !result)
        return Result<size_t>::error(result.status, result.error_message);
    for (const auto& update : updates) {
        const auto& key = update.first;
        auto result = write_node_chunks_db_locked(std::get<0>(key), std::get<2>(key), update.second);
        if (!result) {
            exec_db(db_, "ROLLBACK TO SAVEPOINT hcsr_remove_node");
            exec_db(db_, "RELEASE SAVEPOINT hcsr_remove_node");
            return Result<size_t>::error(result.status, result.error_message);
        }
    }
    if (auto result = exec_db(db_, "RELEASE SAVEPOINT hcsr_remove_node"); !result)
        return Result<size_t>::error(result.status, result.error_message);
    const size_t removed_count = outgoing.size() + incoming.size();
    db_lock.unlock();
    if (auto result = reload_directory_after_mutation_locked(); !result)
        return Result<size_t>::error(result.status, result.error_message);
    return Result<size_t>::success(removed_count);
}

Result<std::vector<HcsrNeighbor>> HcsrGraphIndex::get_neighbors(
    uint32_t node_id, TraverseDirection direction, uint16_t relation_mask) const {
    std::lock_guard<std::mutex> lock(graph_mutex_);
    if (!initialized_) {
        return Result<std::vector<HcsrNeighbor>>::error(MemoriaStatus::ErrorNotOpen,
                                                        "HcsrGraphIndex is not open");
    }
    std::vector<HcsrNeighbor> neighbors;
    if (direction == TraverseDirection::Outgoing || direction == TraverseDirection::Both) {
        if (auto result = collect_node_edges_locked(DirOut, node_id, relation_mask, neighbors); !result)
            return Result<std::vector<HcsrNeighbor>>::error(result.status, result.error_message);
    }
    if (direction == TraverseDirection::Incoming || direction == TraverseDirection::Both) {
        if (auto result = collect_node_edges_locked(DirIn, node_id, relation_mask, neighbors); !result)
            return Result<std::vector<HcsrNeighbor>>::error(result.status, result.error_message);
    }
    return Result<std::vector<HcsrNeighbor>>::success(std::move(neighbors));
}

Result<bool> HcsrGraphIndex::has_any_edge(uint32_t node_id, TraverseDirection direction,
                                          uint16_t relation_mask) const {
    auto neighbors = get_neighbors(node_id, direction, relation_mask);
    if (!neighbors) return Result<bool>::error(neighbors.status, neighbors.error_message);
    return Result<bool>::success(!neighbors.value.empty());
}

Result<HcsrTraverseOutput> HcsrGraphIndex::traverse_nodes(
    const std::vector<uint32_t>& start_node_ids, TraverseDirection direction,
    uint16_t relation_mask, int max_depth, size_t max_nodes, bool include_start) const {
    std::lock_guard<std::mutex> lock(graph_mutex_);
    if (!initialized_) {
        return Result<HcsrTraverseOutput>::error(MemoriaStatus::ErrorNotOpen,
                                                 "HcsrGraphIndex is not open");
    }
    HcsrTraverseOutput output;
    if (start_node_ids.empty() || max_depth < 0 || max_nodes == 0) {
        return Result<HcsrTraverseOutput>::success(std::move(output));
    }

    struct QueueItem { uint32_t node; int depth; uint32_t anchor; };
    std::queue<QueueItem> queue;
    std::set<uint32_t> visited;
    std::set<uint32_t> admitted;
    std::set<std::tuple<uint32_t, uint32_t, uint8_t>> seen_edges;
    for (uint32_t start : start_node_ids) {
        if (start == 0 || !visited.insert(start).second) continue;
        if (include_start && output.nodes.size() >= max_nodes) continue;
        admitted.insert(start);
        queue.push({start, 0, start});
        if (include_start) {
            output.nodes.push_back({start, 0, RelationType::RelatedTo, start, start});
        }
    }

    const auto expand = [&](uint8_t direction_code, const QueueItem& current,
                            std::queue<QueueItem>& pending,
                            std::set<uint32_t>& seen,
                            std::set<uint32_t>& included,
                            HcsrTraverseOutput& result,
                            std::set<std::tuple<uint32_t, uint32_t, uint8_t>>& edge_set) -> Result<void> {
        std::vector<HcsrNeighbor> neighbors;
        if (auto loaded = collect_node_edges_locked(direction_code, current.node, relation_mask, neighbors); !loaded)
            return loaded;
        for (const auto& neighbor : neighbors) {
            const uint32_t src = direction_code == DirOut ? current.node : neighbor.neighbor_node_id;
            const uint32_t dst = direction_code == DirOut ? neighbor.neighbor_node_id : current.node;
            if (!seen.count(neighbor.neighbor_node_id) && result.nodes.size() < max_nodes) {
                seen.insert(neighbor.neighbor_node_id);
                included.insert(neighbor.neighbor_node_id);
                const int next_depth = current.depth + 1;
                result.nodes.push_back({neighbor.neighbor_node_id, next_depth, neighbor.relation,
                                        current.node, current.anchor});
                if (next_depth < max_depth) pending.push({neighbor.neighbor_node_id, next_depth, current.anchor});
            }
            if (included.count(current.node) && included.count(neighbor.neighbor_node_id)) {
                const auto key = std::make_tuple(src, dst, static_cast<uint8_t>(neighbor.relation));
                if (edge_set.insert(key).second) {
                    result.edges.push_back({src, dst, neighbor.relation,
                                            neighbor.origin_ep_node_id, neighbor.created_at});
                }
            }
        }
        return Result<void>::success();
    };

    while (!queue.empty()) {
        const QueueItem current = queue.front();
        queue.pop();
        if (current.depth >= max_depth) continue;
        if (direction == TraverseDirection::Outgoing || direction == TraverseDirection::Both) {
            if (auto result = expand(DirOut, current, queue, visited, admitted, output, seen_edges); !result)
                return Result<HcsrTraverseOutput>::error(result.status, result.error_message);
        }
        if (direction == TraverseDirection::Incoming || direction == TraverseDirection::Both) {
            if (auto result = expand(DirIn, current, queue, visited, admitted, output, seen_edges); !result)
                return Result<HcsrTraverseOutput>::error(result.status, result.error_message);
        }
    }
    return Result<HcsrTraverseOutput>::success(std::move(output));
}

HcsrGraphStats HcsrGraphIndex::stats() const {
    std::lock_guard<std::mutex> lock(graph_mutex_);
    HcsrGraphStats stats;
    for (const auto& directory_entry : directory_) {
        const uint8_t direction = std::get<0>(directory_entry.first);
        stats.total_chunks += directory_entry.second.size();
        if (direction == DirOut) {
            for (const auto& entry : directory_entry.second) stats.total_directed_edges += entry.edge_count;
        }
    }
    stats.cached_chunks = chunk_cache_.size();
    return stats;
}

} // namespace simulacrum::memoria
