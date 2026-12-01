#include "storage/main_coordinator_db.hpp"

#include <sqlite3.h>

#include <filesystem>
#include <iomanip>
#include <locale>
#include <sstream>

namespace simulacrum::memory {

namespace {

MemoryLocation read_location_row(sqlite3_stmt* stmt) {
    auto col_str = [&](int idx) -> std::string {
        const char* p = reinterpret_cast<const char*>(sqlite3_column_text(stmt, idx));
        const int len = sqlite3_column_bytes(stmt, idx);
        return (p && len > 0) ? std::string(p, static_cast<size_t>(len)) : std::string();
    };

    MemoryLocation loc;
    loc.memory_id        = col_str(0);
    loc.node_id          = static_cast<uint32_t>(sqlite3_column_int64(stmt, 1));
    loc.template_id      = col_str(2);
    loc.storage_group    = col_str(3);
    MemoryLayer l        = MemoryLayer::Surface;
    (void)parse_layer(col_str(4), l);
    loc.layer            = l;
    loc.searchable       = sqlite3_column_int(stmt, 5) != 0;
    loc.lifecycle_status = col_str(6);
    loc.supersede_depth  = sqlite3_column_int(stmt, 7);
    loc.has_conflict     = sqlite3_column_int(stmt, 8) != 0;
    EpistemicLevel ep    = EpistemicLevel::None;
    (void)parse_epistemic(col_str(9), ep);
    loc.epistemic        = ep;
    loc.updated_at       = sqlite3_column_int64(stmt, 10);
    return loc;
}

std::string format_prefixed_id(const std::string& prefix, uint64_t seq) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << prefix << std::setw(6) << std::setfill('0') << seq;
    return oss.str();
}

} // namespace

MainCoordinatorDB::~MainCoordinatorDB() {
    close();
}

Result<void> MainCoordinatorDB::open(const std::string& db_path, const MemoryConfig& cfg) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }

    std::filesystem::path p(db_path);
    std::error_code ec;
    if (!p.parent_path().empty()) {
        std::filesystem::create_directories(p.parent_path(), ec);
        if (ec) {
            return Result<void>::error(MemoryStatus::ErrorStorageIo,
                                       "Gagal membuat direktori DB utama: " + ec.message());
        }
    }

    sqlite3* raw = nullptr;
    const int rc = sqlite3_open_v2(
        db_path.c_str(), &raw,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
        nullptr);
    if (rc != SQLITE_OK || !raw) {
        std::string err = raw ? sqlite3_errmsg(raw) : "sqlite3_open_v2 gagal";
        if (raw) sqlite3_close_v2(raw);
        return Result<void>::error(MemoryStatus::ErrorStorageIo, std::move(err));
    }

    db_ = raw;
    sqlite3_busy_timeout(db_, cfg.sqlite_busy_timeout_ms);

    if (auto r = init_pragmas_and_schema_locked(cfg); !r) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
        return r;
    }
    return Result<void>::success();
}

void MainCoordinatorDB::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
}

Result<void> MainCoordinatorDB::exec_locked(const char* sql) const {
    if (!db_) return Result<void>::error(MemoryStatus::ErrorNotOpen, "MainCoordinatorDB belum dibuka");
    char* errmsg = nullptr;
    if (sqlite3_exec(db_, sql, nullptr, nullptr, &errmsg) != SQLITE_OK) {
        std::string msg = errmsg ? errmsg : "SQLite exec gagal";
        sqlite3_free(errmsg);
        return Result<void>::error(MemoryStatus::ErrorStorageIo, std::move(msg));
    }
    return Result<void>::success();
}

Result<void> MainCoordinatorDB::init_pragmas_and_schema_locked(const MemoryConfig& cfg) {
    const std::string pragmas =
        "PRAGMA foreign_keys = ON;"
        "PRAGMA temp_store = FILE;"
        "PRAGMA synchronous = NORMAL;"
        "PRAGMA cache_size = -" + std::to_string(cfg.sqlite_cache_kb) + ";"
        "PRAGMA journal_mode = " + (cfg.journal_mode == "wal" ? "WAL;" : "TRUNCATE;");
    if (auto r = exec_locked(pragmas.c_str()); !r) return r;

    const char* schema =
        "CREATE TABLE IF NOT EXISTS memory_meta ("
        "  key   TEXT PRIMARY KEY,"
        "  value TEXT NOT NULL"
        ");"
        "INSERT OR IGNORE INTO memory_meta(key, value) VALUES ('schema_version', '1');"
        "INSERT OR IGNORE INTO memory_meta(key, value) VALUES ('node_id_seq', '0');"
        "CREATE TABLE IF NOT EXISTS memory_locations ("
        "  memory_id        TEXT PRIMARY KEY,"
        "  node_id          INTEGER NOT NULL UNIQUE,"
        "  template_id      TEXT NOT NULL,"
        "  storage_group    TEXT NOT NULL,"
        "  layer            TEXT NOT NULL,"
        "  searchable       INTEGER NOT NULL DEFAULT 1,"
        "  lifecycle_status TEXT NOT NULL,"
        "  supersede_depth  INTEGER NOT NULL DEFAULT 0,"
        "  has_conflict     INTEGER NOT NULL DEFAULT 0,"
        "  epistemic        TEXT NOT NULL DEFAULT 'none',"
        "  updated_at       INTEGER NOT NULL"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_loc_group_status "
        "  ON memory_locations(storage_group, lifecycle_status);"
        "CREATE INDEX IF NOT EXISTS idx_loc_tpl_status "
        "  ON memory_locations(template_id, lifecycle_status);"
        "CREATE INDEX IF NOT EXISTS idx_loc_node_id "
        "  ON memory_locations(node_id);";

    return exec_locked(schema);
}

Result<void> MainCoordinatorDB::begin_transaction() {
    std::lock_guard<std::mutex> lock(mutex_);
    return exec_locked("BEGIN IMMEDIATE TRANSACTION;");
}

Result<void> MainCoordinatorDB::commit_transaction() {
    std::lock_guard<std::mutex> lock(mutex_);
    return exec_locked("COMMIT;");
}

void MainCoordinatorDB::rollback_transaction() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) {
        sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
    }
}

Result<uint64_t> MainCoordinatorDB::next_sequence_locked(const std::string& meta_key) {
    sqlite3_stmt* sel = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT value FROM memory_meta WHERE key = ?;", -1, &sel, nullptr) != SQLITE_OK) {
        return Result<uint64_t>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    sqlite3_bind_text(sel, 1, meta_key.c_str(), static_cast<int>(meta_key.size()), SQLITE_TRANSIENT);
    uint64_t current = 0;
    const int rc = sqlite3_step(sel);
    if (rc == SQLITE_ROW) {
        const char* v = reinterpret_cast<const char*>(sqlite3_column_text(sel, 0));
        if (v) current = std::stoull(v);
    } else if (rc != SQLITE_DONE) {
        std::string err = sqlite3_errmsg(db_);
        sqlite3_finalize(sel);
        return Result<uint64_t>::error(MemoryStatus::ErrorStorageIo, std::move(err));
    }
    sqlite3_finalize(sel);

    const uint64_t next = current + 1;
    const std::string next_str = std::to_string(next);

    sqlite3_stmt* upd = nullptr;
    if (sqlite3_prepare_v2(db_, "INSERT OR REPLACE INTO memory_meta(key, value) VALUES (?, ?);",
                           -1, &upd, nullptr) != SQLITE_OK) {
        return Result<uint64_t>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    sqlite3_bind_text(upd, 1, meta_key.c_str(), static_cast<int>(meta_key.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(upd, 2, next_str.c_str(), static_cast<int>(next_str.size()), SQLITE_TRANSIENT);
    const int urc = sqlite3_step(upd);
    sqlite3_finalize(upd);
    if (urc != SQLITE_DONE) {
        return Result<uint64_t>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    return Result<uint64_t>::success(next);
}

Result<void> MainCoordinatorDB::allocate_ids(const std::string& id_prefix,
                                             std::string& out_memory_id,
                                             uint32_t& out_node_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return Result<void>::error(MemoryStatus::ErrorNotOpen, "MainCoordinatorDB belum dibuka");

    auto node_seq = next_sequence_locked("node_id_seq");
    if (!node_seq) return Result<void>::error(node_seq.status, node_seq.error_message);

    auto id_seq = next_sequence_locked("id_seq:" + id_prefix);
    if (!id_seq) return Result<void>::error(id_seq.status, id_seq.error_message);

    out_node_id   = static_cast<uint32_t>(node_seq.value);
    out_memory_id = format_prefixed_id(id_prefix, id_seq.value);
    return Result<void>::success();
}

Result<void> MainCoordinatorDB::upsert_location(const MemoryLocation& loc) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return Result<void>::error(MemoryStatus::ErrorNotOpen, "MainCoordinatorDB belum dibuka");

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "INSERT OR REPLACE INTO memory_locations "
        "(memory_id, node_id, template_id, storage_group, layer, searchable, "
        " lifecycle_status, supersede_depth, has_conflict, epistemic, updated_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }

    const char* lstr  = layer_name(loc.layer);
    const char* epstr = epistemic_name(loc.epistemic);

    sqlite3_bind_text(stmt, 1, loc.memory_id.c_str(), static_cast<int>(loc.memory_id.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, static_cast<int64_t>(loc.node_id));
    sqlite3_bind_text(stmt, 3, loc.template_id.c_str(), static_cast<int>(loc.template_id.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, loc.storage_group.c_str(), static_cast<int>(loc.storage_group.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, lstr, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 6, loc.searchable ? 1 : 0);
    sqlite3_bind_text(stmt, 7, loc.lifecycle_status.c_str(), static_cast<int>(loc.lifecycle_status.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 8, loc.supersede_depth);
    sqlite3_bind_int(stmt, 9, loc.has_conflict ? 1 : 0);
    sqlite3_bind_text(stmt, 10, epstr, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 11, loc.updated_at);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    return Result<void>::success();
}

Result<void> MainCoordinatorDB::update_status(const std::string& memory_id,
                                              const std::string& new_status,
                                              int32_t supersede_depth,
                                              int64_t updated_at) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return Result<void>::error(MemoryStatus::ErrorNotOpen, "MainCoordinatorDB belum dibuka");

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "UPDATE memory_locations SET lifecycle_status = ?, supersede_depth = ?, updated_at = ? "
        "WHERE memory_id = ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    sqlite3_bind_text(stmt, 1, new_status.c_str(), static_cast<int>(new_status.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 2, supersede_depth);
    sqlite3_bind_int64(stmt, 3, updated_at);
    sqlite3_bind_text(stmt, 4, memory_id.c_str(), static_cast<int>(memory_id.size()), SQLITE_TRANSIENT);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    return Result<void>::success();
}

Result<void> MainCoordinatorDB::set_has_conflict(const std::string& memory_id,
                                                 bool has_conflict,
                                                 int64_t updated_at) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return Result<void>::error(MemoryStatus::ErrorNotOpen, "MainCoordinatorDB belum dibuka");

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "UPDATE memory_locations SET has_conflict = ?, updated_at = ? WHERE memory_id = ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    sqlite3_bind_int(stmt, 1, has_conflict ? 1 : 0);
    sqlite3_bind_int64(stmt, 2, updated_at);
    sqlite3_bind_text(stmt, 3, memory_id.c_str(), static_cast<int>(memory_id.size()), SQLITE_TRANSIENT);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    return Result<void>::success();
}

Result<bool> MainCoordinatorDB::remove_location(const std::string& memory_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return Result<bool>::error(MemoryStatus::ErrorNotOpen, "MainCoordinatorDB belum dibuka");

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM memory_locations WHERE memory_id = ?;",
                           -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<bool>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    sqlite3_bind_text(stmt, 1, memory_id.c_str(), static_cast<int>(memory_id.size()), SQLITE_TRANSIENT);
    const int rc = sqlite3_step(stmt);
    const int changed = sqlite3_changes(db_);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return Result<bool>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    return Result<bool>::success(changed > 0);
}

Result<MemoryLocation> MainCoordinatorDB::find_location(const std::string& memory_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return Result<MemoryLocation>::error(MemoryStatus::ErrorNotOpen, "MainCoordinatorDB belum dibuka");

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "SELECT memory_id, node_id, template_id, storage_group, layer, searchable, "
        "       lifecycle_status, supersede_depth, has_conflict, epistemic, updated_at "
        "FROM memory_locations WHERE memory_id = ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<MemoryLocation>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    sqlite3_bind_text(stmt, 1, memory_id.c_str(), static_cast<int>(memory_id.size()), SQLITE_TRANSIENT);
    const int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        MemoryLocation loc = read_location_row(stmt);
        sqlite3_finalize(stmt);
        return Result<MemoryLocation>::success(std::move(loc));
    }
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) {
        return Result<MemoryLocation>::error(MemoryStatus::ErrorNotFound,
                                             "Memory tidak ditemukan: " + memory_id);
    }
    return Result<MemoryLocation>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
}

Result<MemoryLocation> MainCoordinatorDB::find_location_by_node_id(uint32_t node_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return Result<MemoryLocation>::error(MemoryStatus::ErrorNotOpen, "MainCoordinatorDB belum dibuka");

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "SELECT memory_id, node_id, template_id, storage_group, layer, searchable, "
        "       lifecycle_status, supersede_depth, has_conflict, epistemic, updated_at "
        "FROM memory_locations WHERE node_id = ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<MemoryLocation>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    sqlite3_bind_int64(stmt, 1, static_cast<int64_t>(node_id));
    const int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        MemoryLocation loc = read_location_row(stmt);
        sqlite3_finalize(stmt);
        return Result<MemoryLocation>::success(std::move(loc));
    }
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) {
        return Result<MemoryLocation>::error(MemoryStatus::ErrorNotFound,
                                             "Node tidak ditemukan: " + std::to_string(node_id));
    }
    return Result<MemoryLocation>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
}

Result<std::vector<MemoryLocation>> MainCoordinatorDB::list_locations(
        const std::string& storage_group,
        const std::string& status_filter) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) {
        return Result<std::vector<MemoryLocation>>::error(
            MemoryStatus::ErrorNotOpen, "MainCoordinatorDB belum dibuka");
    }

    std::string sql =
        "SELECT memory_id, node_id, template_id, storage_group, layer, searchable, "
        "       lifecycle_status, supersede_depth, has_conflict, epistemic, updated_at "
        "FROM memory_locations WHERE 1=1";
    std::vector<std::string> binds;
    if (!storage_group.empty()) {
        sql += " AND storage_group = ?";
        binds.push_back(storage_group);
    }
    if (!status_filter.empty()) {
        sql += " AND lifecycle_status = ?";
        binds.push_back(status_filter);
    }
    sql += " ORDER BY node_id ASC;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<std::vector<MemoryLocation>>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    for (size_t i = 0; i < binds.size(); ++i) {
        sqlite3_bind_text(stmt, static_cast<int>(i + 1), binds[i].c_str(),
                          static_cast<int>(binds[i].size()), SQLITE_TRANSIENT);
    }

    std::vector<MemoryLocation> out;
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        out.push_back(read_location_row(stmt));
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return Result<std::vector<MemoryLocation>>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    return Result<std::vector<MemoryLocation>>::success(std::move(out));
}

Result<void> MainCoordinatorDB::fill_stats(MemoryStats& stats) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return Result<void>::error(MemoryStatus::ErrorNotOpen, "MainCoordinatorDB belum dibuka");

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "SELECT storage_group, layer, lifecycle_status, COUNT(*) "
        "FROM memory_locations GROUP BY storage_group, layer, lifecycle_status;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }

    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        const char* grp = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        const char* lyr = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        const char* st  = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        const size_t cnt = static_cast<size_t>(sqlite3_column_int64(stmt, 3));

        const std::string g = grp ? grp : "";
        const std::string l = lyr ? lyr : "";
        const std::string s = st  ? st  : "";

        stats.total_records += cnt;
        stats.count_by_group[g] += cnt;

        if (s == "active" && l == "surface")       stats.active_surface_count += cnt;
        else if (s == "active_deep")               stats.active_deep_count += cnt;
        else if (s == "superseded")                stats.superseded_count += cnt;
        else if (s == "archived" || s == "archived_cold") stats.archived_count += cnt;
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db_));
    }
    return Result<void>::success();
}

} // namespace simulacrum::memory
