#include "storage/shard_store_manager.hpp"

#include <sqlite3.h>

#include <cctype>
#include <filesystem>

namespace simulacrum::memory {

namespace {

MemoryRecord read_record_row(sqlite3_stmt* stmt) {
    auto col_str = [&](int idx) -> std::string {
        const char* p = reinterpret_cast<const char*>(sqlite3_column_text(stmt, idx));
        const int len = sqlite3_column_bytes(stmt, idx);
        return (p && len > 0) ? std::string(p, static_cast<size_t>(len)) : std::string();
    };

    MemoryRecord rec;
    rec.system.memory_id        = col_str(0);
    rec.system.node_id          = static_cast<uint32_t>(sqlite3_column_int64(stmt, 1));
    rec.system.template_id      = col_str(2);
    rec.system.storage_group    = col_str(3);
    MemoryLayer l               = MemoryLayer::Surface;
    (void)parse_layer(col_str(4), l);
    rec.system.layer            = l;
    rec.system.lifecycle_status = col_str(5);
    rec.system.supersede_depth  = sqlite3_column_int(stmt, 6);
    rec.system.has_conflict     = sqlite3_column_int(stmt, 7) != 0;
    EpistemicLevel ep           = EpistemicLevel::None;
    (void)parse_epistemic(col_str(8), ep);
    rec.system.epistemic        = ep;

    const std::string meta_str = col_str(9);
    const std::string llm_str  = col_str(10);
    rec.metadata    = meta_str.empty() ? Json::object() : Json::parse(meta_str);
    rec.llm_content = llm_str.empty()  ? Json::object() : Json::parse(llm_str);

    rec.system.created_at         = sqlite3_column_int64(stmt, 11);
    rec.system.updated_at         = sqlite3_column_int64(stmt, 12);
    rec.system.last_reinforced_at = sqlite3_column_int64(stmt, 13);
    return rec;
}

} // namespace

ShardStoreManager::~ShardStoreManager() {
    close();
}

std::string ShardStoreManager::sanitize_group_name(const std::string& group) {
    std::string out;
    out.reserve(group.size());
    for (char c : group) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (std::isalnum(uc) || c == '_' || c == '-') out.push_back(c);
        else out.push_back('_');
    }
    return out.empty() ? "general" : out;
}

std::string ShardStoreManager::shard_file_path(const std::string& storage_group) const {
    return (std::filesystem::path(shards_dir_) / (sanitize_group_name(storage_group) + ".sqlite")).string();
}

Result<void> ShardStoreManager::open(const std::string& shards_dir, const MemoryConfig& cfg) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [_, db] : shards_) {
        if (db) sqlite3_close_v2(db);
    }
    shards_.clear();

    std::error_code ec;
    std::filesystem::create_directories(shards_dir, ec);
    if (ec) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo,
                                   "Gagal membuat folder shards: " + ec.message());
    }

    shards_dir_ = shards_dir;
    cfg_        = cfg;
    open_       = true;
    return Result<void>::success();
}

void ShardStoreManager::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [_, db] : shards_) {
        if (db) sqlite3_close_v2(db);
    }
    shards_.clear();
    open_ = false;
}

Result<sqlite3*> ShardStoreManager::get_or_open_shard_locked(const std::string& storage_group) {
    if (!open_) {
        return Result<sqlite3*>::error(MemoryStatus::ErrorNotOpen, "ShardStoreManager belum dibuka");
    }
    const std::string key = sanitize_group_name(storage_group);
    auto it = shards_.find(key);
    if (it != shards_.end() && it->second != nullptr) {
        return Result<sqlite3*>::success(it->second);
    }

    const std::string path = shard_file_path(key);
    sqlite3* raw = nullptr;
    const int rc = sqlite3_open_v2(
        path.c_str(), &raw,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
        nullptr);
    if (rc != SQLITE_OK || !raw) {
        std::string err = raw ? sqlite3_errmsg(raw) : "sqlite3_open_v2 shard gagal";
        if (raw) sqlite3_close_v2(raw);
        return Result<sqlite3*>::error(MemoryStatus::ErrorStorageIo, std::move(err));
    }

    sqlite3_busy_timeout(raw, cfg_.sqlite_busy_timeout_ms);

    const std::string init_sql =
        "PRAGMA foreign_keys = ON;"
        "PRAGMA temp_store = FILE;"
        "PRAGMA synchronous = NORMAL;"
        "PRAGMA cache_size = -" + std::to_string(cfg_.sqlite_cache_kb) + ";"
        "PRAGMA journal_mode = " + (cfg_.journal_mode == "wal" ? "WAL;" : "TRUNCATE;") +
        "CREATE TABLE IF NOT EXISTS memory_records ("
        "  memory_id          TEXT PRIMARY KEY,"
        "  node_id            INTEGER NOT NULL,"
        "  template_id        TEXT NOT NULL,"
        "  storage_group      TEXT NOT NULL,"
        "  layer              TEXT NOT NULL,"
        "  lifecycle_status   TEXT NOT NULL,"
        "  supersede_depth    INTEGER NOT NULL DEFAULT 0,"
        "  has_conflict       INTEGER NOT NULL DEFAULT 0,"
        "  epistemic          TEXT NOT NULL DEFAULT 'none',"
        "  metadata_json      TEXT NOT NULL,"
        "  llm_content_json   TEXT NOT NULL,"
        "  created_at         INTEGER NOT NULL,"
        "  updated_at         INTEGER NOT NULL,"
        "  last_reinforced_at INTEGER NOT NULL"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_rec_status ON memory_records(lifecycle_status);"
        "CREATE INDEX IF NOT EXISTS idx_rec_tpl ON memory_records(template_id, lifecycle_status);";

    char* errmsg = nullptr;
    if (sqlite3_exec(raw, init_sql.c_str(), nullptr, nullptr, &errmsg) != SQLITE_OK) {
        std::string err = errmsg ? errmsg : "Gagal inisialisasi skema shard";
        sqlite3_free(errmsg);
        sqlite3_close_v2(raw);
        return Result<sqlite3*>::error(MemoryStatus::ErrorStorageIo, std::move(err));
    }

    shards_[key] = raw;
    return Result<sqlite3*>::success(raw);
}

Result<void> ShardStoreManager::put_record(const std::string& storage_group,
                                           const MemoryRecord& record) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto db_res = get_or_open_shard_locked(storage_group);
    if (!db_res) return Result<void>::error(db_res.status, db_res.error_message);
    sqlite3* db = db_res.value;

    const std::string meta_str = record.metadata.is_object() ? record.metadata.dump() : "{}";
    const std::string llm_str  = record.llm_content.is_object() ? record.llm_content.dump() : "{}";
    const char* lstr           = layer_name(record.system.layer);
    const char* epstr          = epistemic_name(record.system.epistemic);

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "INSERT OR REPLACE INTO memory_records "
        "(memory_id, node_id, template_id, storage_group, layer, lifecycle_status, "
        " supersede_depth, has_conflict, epistemic, metadata_json, llm_content_json, "
        " created_at, updated_at, last_reinforced_at) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }

    const auto& s = record.system;
    sqlite3_bind_text(stmt, 1, s.memory_id.c_str(), static_cast<int>(s.memory_id.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, static_cast<int64_t>(s.node_id));
    sqlite3_bind_text(stmt, 3, s.template_id.c_str(), static_cast<int>(s.template_id.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, s.storage_group.c_str(), static_cast<int>(s.storage_group.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, lstr, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, s.lifecycle_status.c_str(), static_cast<int>(s.lifecycle_status.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 7, s.supersede_depth);
    sqlite3_bind_int(stmt, 8, s.has_conflict ? 1 : 0);
    sqlite3_bind_text(stmt, 9, epstr, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 10, meta_str.c_str(), static_cast<int>(meta_str.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 11, llm_str.c_str(), static_cast<int>(llm_str.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 12, s.created_at);
    sqlite3_bind_int64(stmt, 13, s.updated_at);
    sqlite3_bind_int64(stmt, 14, s.last_reinforced_at);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }
    return Result<void>::success();
}

Result<MemoryRecord> ShardStoreManager::get_record(const std::string& storage_group,
                                                   const std::string& memory_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto db_res = get_or_open_shard_locked(storage_group);
    if (!db_res) return Result<MemoryRecord>::error(db_res.status, db_res.error_message);
    sqlite3* db = db_res.value;

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "SELECT memory_id, node_id, template_id, storage_group, layer, lifecycle_status, "
        "       supersede_depth, has_conflict, epistemic, metadata_json, llm_content_json, "
        "       created_at, updated_at, last_reinforced_at "
        "FROM memory_records WHERE memory_id = ?;";
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<MemoryRecord>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }
    sqlite3_bind_text(stmt, 1, memory_id.c_str(), static_cast<int>(memory_id.size()), SQLITE_TRANSIENT);

    const int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        try {
            MemoryRecord rec = read_record_row(stmt);
            sqlite3_finalize(stmt);
            return Result<MemoryRecord>::success(std::move(rec));
        } catch (const std::exception& e) {
            sqlite3_finalize(stmt);
            return Result<MemoryRecord>::error(MemoryStatus::ErrorStorageIo,
                                               std::string("JSON record korup di shard: ") + e.what());
        }
    }
    sqlite3_finalize(stmt);
    if (rc == SQLITE_DONE) {
        return Result<MemoryRecord>::error(MemoryStatus::ErrorNotFound,
                                           "Record tidak ditemukan di shard '" + storage_group + "': " + memory_id);
    }
    return Result<MemoryRecord>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
}

Result<bool> ShardStoreManager::remove_record(const std::string& storage_group,
                                              const std::string& memory_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto db_res = get_or_open_shard_locked(storage_group);
    if (!db_res) return Result<bool>::error(db_res.status, db_res.error_message);
    sqlite3* db = db_res.value;

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, "DELETE FROM memory_records WHERE memory_id = ?;",
                           -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<bool>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }
    sqlite3_bind_text(stmt, 1, memory_id.c_str(), static_cast<int>(memory_id.size()), SQLITE_TRANSIENT);
    const int rc = sqlite3_step(stmt);
    const int changed = sqlite3_changes(db);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return Result<bool>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }
    return Result<bool>::success(changed > 0);
}

Result<void> ShardStoreManager::update_system_fields(const std::string& storage_group,
                                                     const SystemFields& sys) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto db_res = get_or_open_shard_locked(storage_group);
    if (!db_res) return Result<void>::error(db_res.status, db_res.error_message);
    sqlite3* db = db_res.value;

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "UPDATE memory_records SET lifecycle_status = ?, supersede_depth = ?, has_conflict = ?, "
        "       epistemic = ?, updated_at = ?, last_reinforced_at = ? "
        "WHERE memory_id = ?;";
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }
    const char* epstr = epistemic_name(sys.epistemic);
    sqlite3_bind_text(stmt, 1, sys.lifecycle_status.c_str(), static_cast<int>(sys.lifecycle_status.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 2, sys.supersede_depth);
    sqlite3_bind_int(stmt, 3, sys.has_conflict ? 1 : 0);
    sqlite3_bind_text(stmt, 4, epstr, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 5, sys.updated_at);
    sqlite3_bind_int64(stmt, 6, sys.last_reinforced_at);
    sqlite3_bind_text(stmt, 7, sys.memory_id.c_str(), static_cast<int>(sys.memory_id.size()), SQLITE_TRANSIENT);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }
    return Result<void>::success();
}

Result<void> ShardStoreManager::move_record(const std::string& old_group,
                                            const std::string& new_group,
                                            const MemoryRecord& updated_record) {
    if (sanitize_group_name(old_group) == sanitize_group_name(new_group)) {
        return put_record(new_group, updated_record);
    }
    if (auto r = put_record(new_group, updated_record); !r) return r;
    auto rm = remove_record(old_group, updated_record.system.memory_id);
    if (!rm) return Result<void>::error(rm.status, rm.error_message);
    return Result<void>::success();
}

Result<std::vector<MemoryRecord>> ShardStoreManager::list_records(const std::string& storage_group,
                                                                  const std::string& status_filter) {
    std::lock_guard<std::mutex> lock(mutex_);
    // Jika file shard belum pernah dibuat, kembalikan list kosong tanpa membuat file kosong
    const std::string fpath = shard_file_path(storage_group);
    std::error_code ec;
    if (!shards_.count(sanitize_group_name(storage_group)) && !std::filesystem::is_regular_file(fpath, ec)) {
        return Result<std::vector<MemoryRecord>>::success({});
    }

    auto db_res = get_or_open_shard_locked(storage_group);
    if (!db_res) return Result<std::vector<MemoryRecord>>::error(db_res.status, db_res.error_message);
    sqlite3* db = db_res.value;

    std::string sql =
        "SELECT memory_id, node_id, template_id, storage_group, layer, lifecycle_status, "
        "       supersede_depth, has_conflict, epistemic, metadata_json, llm_content_json, "
        "       created_at, updated_at, last_reinforced_at "
        "FROM memory_records";
    if (!status_filter.empty()) sql += " WHERE lifecycle_status = ?";
    sql += " ORDER BY node_id ASC;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<std::vector<MemoryRecord>>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }
    if (!status_filter.empty()) {
        sqlite3_bind_text(stmt, 1, status_filter.c_str(), static_cast<int>(status_filter.size()), SQLITE_TRANSIENT);
    }

    std::vector<MemoryRecord> out;
    int rc = SQLITE_OK;
    try {
        while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
            out.push_back(read_record_row(stmt));
        }
    } catch (const std::exception& e) {
        sqlite3_finalize(stmt);
        return Result<std::vector<MemoryRecord>>::error(MemoryStatus::ErrorStorageIo,
                                                        std::string("JSON korup saat list_records: ") + e.what());
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return Result<std::vector<MemoryRecord>>::error(MemoryStatus::ErrorStorageIo, sqlite3_errmsg(db));
    }
    return Result<std::vector<MemoryRecord>>::success(std::move(out));
}

} // namespace simulacrum::memory
