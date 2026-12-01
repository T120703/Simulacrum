#include "storage/sqlite_backend.hpp"

#include "common/math_utils.hpp"
#include "common/metadata_eval.hpp"
#include "rag-store/store_config.hpp"
#include "vector/vector_codec.hpp"

#include <sqlite3.h>

#include <cstring>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace simulacrum::rag {

namespace {

bool parse_stored_precision(const std::string& s, VectorPrecision& out) {
    if (s == "float32") { out = VectorPrecision::Float32; return true; }
    if (s == "float16") { out = VectorPrecision::Float16; return true; }
    if (s == "int8")    { out = VectorPrecision::Int8;    return true; }
    return false;
}

bool parse_stored_metric(const std::string& s, DistanceMetric& out) {
    if (s == "cosine")    { out = DistanceMetric::Cosine;     return true; }
    if (s == "dot")       { out = DistanceMetric::DotProduct; return true; }
    if (s == "euclidean") { out = DistanceMetric::Euclidean;  return true; }
    return false;
}

} // namespace

Result<void> SqliteBackend::open(const StoreConfig& cfg, VectorTable& vec_table) {
    cfg_ = cfg;
    vec_table_ = &vec_table;

    sqlite3* raw_db = nullptr;
    const int rc = sqlite3_open_v2(
        cfg_.db_path.c_str(), &raw_db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
        nullptr);
    if (rc != SQLITE_OK || !raw_db) {
        std::string err = raw_db ? sqlite3_errmsg(raw_db) : "sqlite3_open_v2 failed";
        if (raw_db) sqlite3_close_v2(raw_db);
        return Result<void>::error(StoreStatus::ErrorDatabaseOpenFailed, std::move(err));
    }
    db_ = raw_db;
    sqlite3_busy_timeout(db_, cfg_.sqlite_busy_timeout_ms);

    if (auto r = apply_pragmas_and_schema(); !r) {
        close();
        return r;
    }
    if (auto r = load_or_init_metadata(); !r) {
        close();
        return r;
    }

    if (vec_table_->dimension() > 0) {
        const size_t fixed_overhead = sat_add(
            sat_mul(static_cast<size_t>(cfg_.sqlite_cache_kb), 1024),
            cfg_.flush_threshold_bytes);
        if (auto r = vec_table_->recompute_capacity(fixed_overhead); !r) {
            close();
            return r;
        }
        if (auto r = load_vectors_from_sqlite(); !r) {
            close();
            return r;
        }
    }

    is_open_ = true;
    return Result<void>::success();
}

void SqliteBackend::close() {
    if (db_) {
        std::lock_guard<std::mutex> dlock(db_mutex_);
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
    is_open_ = false;
    pending_upserts_.clear();
    pending_deletes_.clear();
    pending_ops_ = 0;
    dirty_bytes_ = 0;
}

void SqliteBackend::on_dimension_locked(int32_t dim) {
    cfg_.dimension = dim;
    if (auto r = write_meta_key("dimension", std::to_string(vec_table_->dimension())); !r) {
        // Non-fatal; meta write failure doesn't roll back dimension
    }
}

Result<void> SqliteBackend::prepare_upsert(const std::string& resolved_id,
                                            const UpsertRequest& req, uint32_t slot,
                                            bool is_insert, int64_t now) {
    (void)is_insert;
    PendingUpsert pu;
    pu.slot       = slot;
    pu.id         = resolved_id;
    pu.text       = req.text;
    pu.metadata   = req.metadata;
    pu.created_at = vec_table_->created_at_of_slot(slot);
    pu.updated_at = now;

    auto p_it = pending_upserts_.find(resolved_id);
    if (p_it != pending_upserts_.end()) {
        dirty_bytes_ -= compute_upsert_dirty_bytes(p_it->second);
        dirty_bytes_ += compute_upsert_dirty_bytes(pu);
        p_it->second = std::move(pu);
    } else {
        dirty_bytes_ += compute_upsert_dirty_bytes(pu);
        pending_upserts_.emplace(resolved_id, std::move(pu));
    }

    ++pending_ops_;
    return Result<void>::success();
}

void SqliteBackend::commit_upsert(uint32_t slot, bool is_insert) {
    // No-op: persistence is handled by flush()
    (void)slot;
    (void)is_insert;
}

void SqliteBackend::on_remove(uint32_t slot) {
    const std::string id = vec_table_->id_of_slot(slot);
    const int64_t seq = vec_table_->seq_of_slot(slot);

    if (seq > 0) {
        pending_deletes_.insert(id);
    }

    auto pu_it = pending_upserts_.find(id);
    if (pu_it != pending_upserts_.end()) {
        dirty_bytes_ -= compute_upsert_dirty_bytes(pu_it->second);
        pending_upserts_.erase(pu_it);
    }

    if (seq > 0) {
        ++pending_ops_;
    } else if (pending_upserts_.empty() && pending_deletes_.empty()) {
        pending_ops_ = 0;
        dirty_bytes_ = 0;
    }
}

Result<void> SqliteBackend::flush() {
    if (pending_deletes_.empty() && pending_upserts_.empty()) {
        pending_ops_ = 0;
        dirty_bytes_ = 0;
        return Result<void>::success();
    }

    std::lock_guard<std::mutex> dlock(db_mutex_);
    char* errmsg = nullptr;
    if (sqlite3_exec(db_, "BEGIN IMMEDIATE TRANSACTION;", nullptr, nullptr, &errmsg) != SQLITE_OK) {
        std::string msg = errmsg ? errmsg : "BEGIN TRANSACTION failed";
        sqlite3_free(errmsg);
        return Result<void>::error(StoreStatus::ErrorIo, std::move(msg));
    }

    auto rollback = [&]() {
        sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
    };

    if (!pending_deletes_.empty()) {
        sqlite3_stmt* del_stmt = nullptr;
        if (sqlite3_prepare_v2(db_, "DELETE FROM entries WHERE id = ?;", -1, &del_stmt, nullptr) != SQLITE_OK) {
            std::string err = sqlite3_errmsg(db_);
            rollback();
            return Result<void>::error(StoreStatus::ErrorIo, std::move(err));
        }
        for (const auto& id : pending_deletes_) {
            sqlite3_reset(del_stmt);
            sqlite3_clear_bindings(del_stmt);
            sqlite3_bind_text(del_stmt, 1, id.c_str(), static_cast<int>(id.size()), SQLITE_TRANSIENT);
            if (sqlite3_step(del_stmt) != SQLITE_DONE) {
                std::string err = sqlite3_errmsg(db_);
                sqlite3_finalize(del_stmt);
                rollback();
                return Result<void>::error(StoreStatus::ErrorIo, std::move(err));
            }
        }
        sqlite3_finalize(del_stmt);
    }

    if (!pending_upserts_.empty()) {
        sqlite3_stmt* ins_stmt = nullptr;
        sqlite3_stmt* upd_stmt = nullptr;
        sqlite3_stmt* del_meta_stmt = nullptr;
        sqlite3_stmt* ins_meta_stmt = nullptr;

        auto finalize_all = [&]() {
            if (ins_stmt) sqlite3_finalize(ins_stmt);
            if (upd_stmt) sqlite3_finalize(upd_stmt);
            if (del_meta_stmt) sqlite3_finalize(del_meta_stmt);
            if (ins_meta_stmt) sqlite3_finalize(ins_meta_stmt);
        };

        if (sqlite3_prepare_v2(
                db_,
                "INSERT INTO entries (id, text, vector, vector_scale, created_at, updated_at) "
                "VALUES (?, ?, ?, ?, ?, ?);",
                -1, &ins_stmt, nullptr) != SQLITE_OK ||
            sqlite3_prepare_v2(
                db_,
                "UPDATE entries SET text = ?, vector = ?, vector_scale = ?, updated_at = ? "
                "WHERE seq = ?;",
                -1, &upd_stmt, nullptr) != SQLITE_OK ||
            sqlite3_prepare_v2(
                db_, "DELETE FROM entry_metadata WHERE entry_seq = ?;",
                -1, &del_meta_stmt, nullptr) != SQLITE_OK ||
            sqlite3_prepare_v2(
                db_, "INSERT INTO entry_metadata (entry_seq, key, value) VALUES (?, ?, ?);",
                -1, &ins_meta_stmt, nullptr) != SQLITE_OK) {
            std::string err = sqlite3_errmsg(db_);
            finalize_all();
            rollback();
            return Result<void>::error(StoreStatus::ErrorIo, std::move(err));
        }

        const size_t blob_bytes = detail::vector_raw_bytes(vec_table_->dimension(), cfg_.precision);
        std::vector<std::pair<uint32_t, int64_t>> inserted_seqs;

        for (const auto& kv : pending_upserts_) {
            const PendingUpsert& u = kv.second;
            const void* vec_ptr = vec_table_->vector_raw_ptr(u.slot);
            double scale = static_cast<double>(vec_table_->vector_scale(u.slot));

            int64_t seq = vec_table_->seq_of_slot(u.slot);
            if (seq > 0) {
                sqlite3_reset(upd_stmt);
                sqlite3_clear_bindings(upd_stmt);
                if (u.text.has_value()) {
                    sqlite3_bind_text(upd_stmt, 1, u.text->c_str(),
                                      static_cast<int>(u.text->size()), SQLITE_TRANSIENT);
                } else {
                    sqlite3_bind_null(upd_stmt, 1);
                }
                sqlite3_bind_blob(upd_stmt, 2, vec_ptr, static_cast<int>(blob_bytes), SQLITE_TRANSIENT);
                sqlite3_bind_double(upd_stmt, 3, scale);
                sqlite3_bind_int64(upd_stmt, 4, u.updated_at);
                sqlite3_bind_int64(upd_stmt, 5, seq);
                if (sqlite3_step(upd_stmt) != SQLITE_DONE) {
                    std::string err = sqlite3_errmsg(db_);
                    finalize_all();
                    rollback();
                    return Result<void>::error(StoreStatus::ErrorIo, std::move(err));
                }

                sqlite3_reset(del_meta_stmt);
                sqlite3_clear_bindings(del_meta_stmt);
                sqlite3_bind_int64(del_meta_stmt, 1, seq);
                if (sqlite3_step(del_meta_stmt) != SQLITE_DONE) {
                    std::string err = sqlite3_errmsg(db_);
                    finalize_all();
                    rollback();
                    return Result<void>::error(StoreStatus::ErrorIo, std::move(err));
                }
            } else {
                sqlite3_reset(ins_stmt);
                sqlite3_clear_bindings(ins_stmt);
                sqlite3_bind_text(ins_stmt, 1, u.id.c_str(), static_cast<int>(u.id.size()), SQLITE_TRANSIENT);
                if (u.text.has_value()) {
                    sqlite3_bind_text(ins_stmt, 2, u.text->c_str(),
                                      static_cast<int>(u.text->size()), SQLITE_TRANSIENT);
                } else {
                    sqlite3_bind_null(ins_stmt, 2);
                }
                sqlite3_bind_blob(ins_stmt, 3, vec_ptr, static_cast<int>(blob_bytes), SQLITE_TRANSIENT);
                sqlite3_bind_double(ins_stmt, 4, scale);
                sqlite3_bind_int64(ins_stmt, 5, u.created_at);
                sqlite3_bind_int64(ins_stmt, 6, u.updated_at);
                if (sqlite3_step(ins_stmt) != SQLITE_DONE) {
                    std::string err = sqlite3_errmsg(db_);
                    finalize_all();
                    rollback();
                    return Result<void>::error(StoreStatus::ErrorIo, std::move(err));
                }
                seq = sqlite3_last_insert_rowid(db_);
                inserted_seqs.emplace_back(u.slot, seq);
            }

            for (const auto& mkv : u.metadata) {
                sqlite3_reset(ins_meta_stmt);
                sqlite3_clear_bindings(ins_meta_stmt);
                sqlite3_bind_int64(ins_meta_stmt, 1, seq);
                sqlite3_bind_text(ins_meta_stmt, 2, mkv.first.c_str(),
                                  static_cast<int>(mkv.first.size()), SQLITE_TRANSIENT);
                sqlite3_bind_text(ins_meta_stmt, 3, mkv.second.c_str(),
                                  static_cast<int>(mkv.second.size()), SQLITE_TRANSIENT);
                if (sqlite3_step(ins_meta_stmt) != SQLITE_DONE) {
                    std::string err = sqlite3_errmsg(db_);
                    finalize_all();
                    rollback();
                    return Result<void>::error(StoreStatus::ErrorIo, std::move(err));
                }
            }
        }
        finalize_all();

        // BUG-2 FIX: commit slot_to_seq_ / seq_to_slot_ mappings only after COMMIT succeeds
        for (const auto& [slot, seq] : inserted_seqs) {
            vec_table_->set_seq_of_slot(slot, seq);
        }
    }

    if (sqlite3_exec(db_, "COMMIT;", nullptr, nullptr, &errmsg) != SQLITE_OK) {
        std::string msg = errmsg ? errmsg : "COMMIT failed";
        sqlite3_free(errmsg);
        rollback();
        return Result<void>::error(StoreStatus::ErrorIo, std::move(msg));
    }

    pending_deletes_.clear();
    pending_upserts_.clear();
    pending_ops_ = 0;
    dirty_bytes_ = 0;
    return Result<void>::success();
}

bool SqliteBackend::should_auto_flush() const noexcept {
    if (cfg_.flush_threshold_ops > 0 && pending_ops_ >= cfg_.flush_threshold_ops) return true;
    if (cfg_.flush_threshold_bytes > 0 && dirty_bytes_ >= cfg_.flush_threshold_bytes) return true;
    return false;
}

size_t SqliteBackend::extra_ram_bytes() const noexcept {
    const size_t sqlite_bytes = sat_mul(static_cast<size_t>(cfg_.sqlite_cache_kb), 1024);
    return sat_add(sqlite_bytes, dirty_bytes_);
}

Result<void> SqliteBackend::load_record_for_slot(uint32_t slot, bool include_text,
                                                  bool include_metadata,
                                                  bool include_embedding,
                                                  RagRecord& out) const {
    const std::string& id = vec_table_->id_of_slot(slot);
    out.id = id;
    out.text.reset();
    out.metadata.clear();
    out.embedding.clear();

    auto p_it = pending_upserts_.find(id);
    if (p_it != pending_upserts_.end()) {
        const PendingUpsert& u = p_it->second;
        if (include_text) out.text = u.text;
        if (include_metadata) out.metadata = u.metadata;
        out.created_at = u.created_at;
        out.updated_at = u.updated_at;
    } else {
        const int64_t seq = vec_table_->seq_of_slot(slot);
        std::lock_guard<std::mutex> dlock(db_mutex_);
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(
                db_, "SELECT text, created_at, updated_at FROM entries WHERE seq = ?;",
                -1, &stmt, nullptr) != SQLITE_OK) {
            return Result<void>::error(StoreStatus::ErrorIo, sqlite3_errmsg(db_));
        }
        sqlite3_bind_int64(stmt, 1, seq);
        const int rc = sqlite3_step(stmt);
        if (rc != SQLITE_ROW) {
            std::string err = (rc == SQLITE_DONE)
                                  ? ("Missing entry row in SQLite for seq=" + std::to_string(seq))
                                  : sqlite3_errmsg(db_);
            sqlite3_finalize(stmt);
            return Result<void>::error(StoreStatus::ErrorIo, std::move(err));
        }
        if (include_text && sqlite3_column_type(stmt, 0) != SQLITE_NULL) {
            const char* txt = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
            const int len = sqlite3_column_bytes(stmt, 0);
            out.text = std::string(txt ? txt : "", static_cast<size_t>(std::max(0, len)));
        }
        out.created_at = sqlite3_column_int64(stmt, 1);
        out.updated_at = sqlite3_column_int64(stmt, 2);
        sqlite3_finalize(stmt);

        if (include_metadata) {
            sqlite3_stmt* mstmt = nullptr;
            if (sqlite3_prepare_v2(
                    db_, "SELECT key, value FROM entry_metadata WHERE entry_seq = ?;",
                    -1, &mstmt, nullptr) != SQLITE_OK) {
                return Result<void>::error(StoreStatus::ErrorIo, sqlite3_errmsg(db_));
            }
            sqlite3_bind_int64(mstmt, 1, seq);
            int mrc = SQLITE_OK;
            while ((mrc = sqlite3_step(mstmt)) == SQLITE_ROW) {
                const char* k = reinterpret_cast<const char*>(sqlite3_column_text(mstmt, 0));
                const int klen = sqlite3_column_bytes(mstmt, 0);
                const char* v = reinterpret_cast<const char*>(sqlite3_column_text(mstmt, 1));
                const int vlen = sqlite3_column_bytes(mstmt, 1);
                if (k && v) {
                    out.metadata.emplace(
                        std::string(k, static_cast<size_t>(std::max(0, klen))),
                        std::string(v, static_cast<size_t>(std::max(0, vlen))));
                }
            }
            sqlite3_finalize(mstmt);
            if (mrc != SQLITE_DONE) {
                return Result<void>::error(StoreStatus::ErrorIo, sqlite3_errmsg(db_));
            }
        }
    }

    if (include_embedding && vec_table_->dimension() > 0) {
        out.embedding = vec_table_->read_vector(slot);
    }
    return Result<void>::success();
}

Result<void> SqliteBackend::collect_matching_ids(const MetadataFilter& filter,
                                                  std::vector<std::string>& out_ids) const {
    out_ids.clear();

    std::unordered_set<std::string> matched;

    std::string sql = "SELECT e.seq, e.id FROM entries e WHERE 1=1";
    std::vector<std::string> binds;

    for (const auto& cond : filter.conditions) {
        if (cond.op == MetadataFilter::Condition::Op::Equals) {
            if (cond.values.empty()) {
                sql += " AND 1=0";
            } else {
                sql += " AND EXISTS (SELECT 1 FROM entry_metadata m "
                       "WHERE m.entry_seq = e.seq AND m.key = ? AND m.value = ?)";
                binds.push_back(cond.key);
                binds.push_back(cond.values[0]);
            }
        } else if (cond.op == MetadataFilter::Condition::Op::NotEquals) {
            if (!cond.values.empty()) {
                sql += " AND NOT EXISTS (SELECT 1 FROM entry_metadata m "
                       "WHERE m.entry_seq = e.seq AND m.key = ? AND m.value = ?)";
                binds.push_back(cond.key);
                binds.push_back(cond.values[0]);
            }
        } else if (cond.op == MetadataFilter::Condition::Op::In) {
            if (cond.values.empty()) {
                sql += " AND 1=0";
            } else {
                sql += " AND EXISTS (SELECT 1 FROM entry_metadata m "
                       "WHERE m.entry_seq = e.seq AND m.key = ? AND m.value IN (";
                binds.push_back(cond.key);
                for (size_t i = 0; i < cond.values.size(); ++i) {
                    if (i > 0) sql += ",";
                    sql += "?";
                    binds.push_back(cond.values[i]);
                }
                sql += "))";
            }
        }
    }

    {
        std::lock_guard<std::mutex> dlock(db_mutex_);
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) {
            return Result<void>::error(StoreStatus::ErrorIo, sqlite3_errmsg(db_));
        }
        for (size_t i = 0; i < binds.size(); ++i) {
            sqlite3_bind_text(stmt, static_cast<int>(i + 1), binds[i].c_str(),
                              static_cast<int>(binds[i].size()), SQLITE_TRANSIENT);
        }
        int rc = SQLITE_OK;
        while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
            const char* id_ptr = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
            if (!id_ptr) continue;
            std::string id(id_ptr);
            if (pending_deletes_.count(id) || pending_upserts_.count(id)) continue;
            if (vec_table_->contains(id)) matched.insert(std::move(id));
        }
        sqlite3_finalize(stmt);
        if (rc != SQLITE_DONE) {
            return Result<void>::error(StoreStatus::ErrorIo, sqlite3_errmsg(db_));
        }
    }

    for (const auto& kv : pending_upserts_) {
        if (metadata_matches(kv.second.metadata, filter)) {
            matched.insert(kv.first);
        }
    }

    out_ids.assign(matched.begin(), matched.end());
    std::sort(out_ids.begin(), out_ids.end());
    return Result<void>::success();
}

Result<void> SqliteBackend::exec_sql(const char* sql) {
    std::lock_guard<std::mutex> dlock(db_mutex_);
    char* errmsg = nullptr;
    if (sqlite3_exec(db_, sql, nullptr, nullptr, &errmsg) != SQLITE_OK) {
        std::string msg = errmsg ? errmsg : "SQLite exec failed";
        sqlite3_free(errmsg);
        return Result<void>::error(StoreStatus::ErrorIo, std::move(msg));
    }
    return Result<void>::success();
}

Result<void> SqliteBackend::apply_pragmas_and_schema() {
    std::string pragmas =
        "PRAGMA foreign_keys = ON;"
        "PRAGMA temp_store = FILE;"
        "PRAGMA synchronous = NORMAL;"
        "PRAGMA cache_size = -" + std::to_string(cfg_.sqlite_cache_kb) + ";"
        "PRAGMA journal_mode = " +
        std::string(cfg_.journal_mode == JournalMode::Wal ? "WAL;" : "TRUNCATE;");
    if (auto r = exec_sql(pragmas.c_str()); !r) return r;

    const char* schema =
        "CREATE TABLE IF NOT EXISTS store_meta ("
        "  key   TEXT PRIMARY KEY,"
        "  value TEXT NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS entries ("
        "  seq          INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  id           TEXT NOT NULL UNIQUE,"
        "  text         TEXT,"
        "  vector       BLOB NOT NULL,"
        "  vector_scale REAL NOT NULL DEFAULT 1.0,"
        "  created_at   INTEGER NOT NULL,"
        "  updated_at   INTEGER NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS entry_metadata ("
        "  entry_seq INTEGER NOT NULL REFERENCES entries(seq) ON DELETE CASCADE,"
        "  key       TEXT NOT NULL,"
        "  value     TEXT NOT NULL,"
        "  PRIMARY KEY (entry_seq, key)"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_meta_kv ON entry_metadata(key, value, entry_seq);";
    return exec_sql(schema);
}

Result<std::unordered_map<std::string, std::string>> SqliteBackend::read_store_meta() {
    std::lock_guard<std::mutex> dlock(db_mutex_);
    std::unordered_map<std::string, std::string> meta;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT key, value FROM store_meta;", -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<std::unordered_map<std::string, std::string>>::error(
            StoreStatus::ErrorIo, sqlite3_errmsg(db_));
    }
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        const char* k = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        const char* v = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        if (k && v) meta[k] = v;
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return Result<std::unordered_map<std::string, std::string>>::error(
            StoreStatus::ErrorIo, sqlite3_errmsg(db_));
    }
    return Result<std::unordered_map<std::string, std::string>>::success(std::move(meta));
}

Result<void> SqliteBackend::write_meta_key(const std::string& k, const std::string& v) {
    std::lock_guard<std::mutex> dlock(db_mutex_);
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(
            db_, "INSERT OR REPLACE INTO store_meta (key, value) VALUES (?, ?);",
            -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<void>::error(StoreStatus::ErrorIo, sqlite3_errmsg(db_));
    }
    sqlite3_bind_text(stmt, 1, k.c_str(), static_cast<int>(k.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, v.c_str(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return Result<void>::error(StoreStatus::ErrorIo, sqlite3_errmsg(db_));
    }
    return Result<void>::success();
}

Result<void> SqliteBackend::load_or_init_metadata() {
    auto meta_res = read_store_meta();
    if (!meta_res) return Result<void>::error(meta_res.status, meta_res.error_message);
    const auto& meta = meta_res.value;

    if (meta.empty()) {
        const size_t fixed_overhead = sat_add(
            sat_mul(static_cast<size_t>(cfg_.sqlite_cache_kb), 1024),
            cfg_.flush_threshold_bytes);
        if (auto r = vec_table_->recompute_capacity(fixed_overhead); !r) return r;
        if (auto r = write_meta_key("schema_version", "1"); !r) return r;
        if (auto r = write_meta_key("dimension", std::to_string(cfg_.dimension)); !r) return r;
        if (auto r = write_meta_key("precision", precision_name(cfg_.precision)); !r) return r;
        if (auto r = write_meta_key("metric", metric_name(cfg_.metric)); !r) return r;
        if (auto r = write_meta_key("space_id", cfg_.space_id); !r) return r;
        return Result<void>::success();
    }

    int32_t stored_dim = 0;
    if (auto dim_it = meta.find("dimension"); dim_it != meta.end()) {
        if (!parse_non_negative_int32(dim_it->second, stored_dim)) {
            return Result<void>::error(
                StoreStatus::ErrorIo,
                "Invalid stored dimension in store_meta: '" + dim_it->second + "'");
        }
    }

    if (stored_dim > 0) {
        if (cfg_.dimension > 0 && cfg_.dimension != stored_dim) {
            return Result<void>::error(
                StoreStatus::ErrorDimensionMismatch,
                "Configured dim=" + std::to_string(cfg_.dimension) +
                " mismatches DB dim=" + std::to_string(stored_dim));
        }
        cfg_.dimension = stored_dim;
        vec_table_->set_dimension(stored_dim);
    } else {
        cfg_.dimension = static_cast<int32_t>(cfg_.dimension);
        vec_table_->set_dimension(cfg_.dimension);
        if (cfg_.dimension > 0) {
            if (auto r = write_meta_key("dimension", std::to_string(cfg_.dimension)); !r) return r;
        }
    }

    if (auto it = meta.find("precision"); it != meta.end()) {
        VectorPrecision stored_prec = VectorPrecision::Float32;
        if (!parse_stored_precision(it->second, stored_prec) || stored_prec != cfg_.precision) {
            return Result<void>::error(
                StoreStatus::ErrorPrecisionMismatch,
                "Store precision mismatch: DB=" + it->second +
                ", config=" + precision_name(cfg_.precision));
        }
    }
    if (auto it = meta.find("metric"); it != meta.end()) {
        DistanceMetric stored_metric = DistanceMetric::Cosine;
        if (!parse_stored_metric(it->second, stored_metric) || stored_metric != cfg_.metric) {
            return Result<void>::error(
                StoreStatus::ErrorInvalidConfig,
                "Store metric mismatch: DB=" + it->second +
                ", config=" + metric_name(cfg_.metric));
        }
    }
    if (auto it = meta.find("space_id"); it != meta.end()) {
        if (!it->second.empty() && !cfg_.space_id.empty() && it->second != cfg_.space_id) {
            return Result<void>::error(
                StoreStatus::ErrorSpaceMismatch,
                "Space identity mismatch: DB=" + it->second + ", config=" + cfg_.space_id);
        }
        if (cfg_.space_id.empty()) cfg_.space_id = it->second;
    }
    return Result<void>::success();
}

Result<void> SqliteBackend::load_vectors_from_sqlite() {
    std::lock_guard<std::mutex> dlock(db_mutex_);
    sqlite3_stmt* count_stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT COUNT(*) FROM entries;", -1, &count_stmt, nullptr) != SQLITE_OK) {
        return Result<void>::error(StoreStatus::ErrorIo, sqlite3_errmsg(db_));
    }
    size_t db_count = 0;
    const int count_rc = sqlite3_step(count_stmt);
    if (count_rc == SQLITE_ROW) {
        db_count = static_cast<size_t>(sqlite3_column_int64(count_stmt, 0));
    } else if (count_rc != SQLITE_DONE) {
        std::string err = sqlite3_errmsg(db_);
        sqlite3_finalize(count_stmt);
        return Result<void>::error(StoreStatus::ErrorIo, std::move(err));
    }
    sqlite3_finalize(count_stmt);

    if (db_count > vec_table_->max_entries_limit()) {
        return Result<void>::error(
            StoreStatus::ErrorMemoryBudgetExceeded,
            "Existing DB entries (" + std::to_string(db_count) +
            ") exceed RAM budget capacity (" + std::to_string(vec_table_->max_entries_limit()) + ")");
    }
    if (db_count == 0) return Result<void>::success();

    if (auto cr = vec_table_->ensure_capacity(db_count); !cr) return cr;
    const size_t expected_blob_bytes = detail::vector_raw_bytes(vec_table_->dimension(), cfg_.precision);

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(
            db_, "SELECT seq, id, vector, vector_scale, created_at FROM entries ORDER BY seq ASC;",
            -1, &stmt, nullptr) != SQLITE_OK) {
        return Result<void>::error(StoreStatus::ErrorIo, sqlite3_errmsg(db_));
    }

    uint32_t slot = 0;
    int rc = SQLITE_OK;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        const int64_t seq = sqlite3_column_int64(stmt, 0);
        const char* id_ptr = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        const void* blob = sqlite3_column_blob(stmt, 2);
        const int blob_len = sqlite3_column_bytes(stmt, 2);
        const double scale = sqlite3_column_double(stmt, 3);
        const int64_t created_at = sqlite3_column_int64(stmt, 4);

        if (!id_ptr || !blob || static_cast<size_t>(blob_len) != expected_blob_bytes) {
            sqlite3_finalize(stmt);
            return Result<void>::error(StoreStatus::ErrorIo, "Corrupt vector row in SQLite");
        }

        std::string id(id_ptr);
        void* dst = vec_table_->vector_raw_ptr_mut(slot);
        std::memcpy(dst, blob, expected_blob_bytes);

        if (cfg_.precision == VectorPrecision::Int8) {
            vec_table_->set_vector_scale(slot, static_cast<float>(scale));
        }

        vec_table_->import_loaded_slot(slot, id, seq, created_at);
        ++slot;
    }
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        return Result<void>::error(StoreStatus::ErrorIo, sqlite3_errmsg(db_));
    }
    return Result<void>::success();
}

size_t SqliteBackend::compute_upsert_dirty_bytes(const PendingUpsert& u) {
    size_t b = 256 + u.id.size() + (u.text ? u.text->size() : 0);
    for (const auto& kv : u.metadata) {
        b += kv.first.size() + kv.second.size() + 32;
    }
    return b;
}

Result<void> SqliteBackend::clear() {
    std::lock_guard<std::mutex> dlock(db_mutex_);
    char* errmsg = nullptr;
    if (sqlite3_exec(db_, "DELETE FROM entries;", nullptr, nullptr, &errmsg) != SQLITE_OK) {
        std::string msg = errmsg ? errmsg : "Failed to clear entries";
        sqlite3_free(errmsg);
        return Result<void>::error(StoreStatus::ErrorIo, std::move(msg));
    }

    pending_upserts_.clear();
    pending_deletes_.clear();
    pending_ops_ = 0;
    dirty_bytes_ = 0;
    return Result<void>::success();
}

} // namespace simulacrum::rag
