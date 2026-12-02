#include "agent/pipeline/turn_stream_store.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <filesystem>

namespace simulacrum::agent {

TurnStreamStore::~TurnStreamStore() {
    close();
}

bool TurnStreamStore::open(const std::string& db_path, std::string& error_out) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }

    std::error_code ec;
    const std::filesystem::path p(db_path);
    if (!p.parent_path().empty()) {
        std::filesystem::create_directories(p.parent_path(), ec);
        if (ec) {
            error_out = "Gagal membuat direktori turn_stream: " + ec.message();
            return false;
        }
    }

    sqlite3* raw = nullptr;
    if (sqlite3_open_v2(db_path.c_str(), &raw,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        nullptr) != SQLITE_OK || !raw) {
        error_out = raw ? sqlite3_errmsg(raw) : "sqlite3_open_v2 turn_stream gagal";
        if (raw) sqlite3_close_v2(raw);
        return false;
    }

    sqlite3_busy_timeout(raw, 3000);
    const char* schema =
        "PRAGMA synchronous = NORMAL;"
        "PRAGMA journal_mode = TRUNCATE;"
        "CREATE TABLE IF NOT EXISTS turn_stream ("
        "  turn_id         INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  role            TEXT NOT NULL,"
        "  content         TEXT NOT NULL,"
        "  priority_marked INTEGER NOT NULL DEFAULT 0,"
        "  consolidated    INTEGER NOT NULL DEFAULT 0,"
        "  created_at      INTEGER NOT NULL"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_ts_uncons ON turn_stream(consolidated, turn_id);"
        "CREATE TABLE IF NOT EXISTS agent_runtime_state ("
        "  key   TEXT PRIMARY KEY,"
        "  value TEXT NOT NULL"
        ");";

    char* errmsg = nullptr;
    if (sqlite3_exec(raw, schema, nullptr, nullptr, &errmsg) != SQLITE_OK) {
        error_out = errmsg ? errmsg : "Gagal buat skema turn_stream";
        sqlite3_free(errmsg);
        sqlite3_close_v2(raw);
        return false;
    }

    db_ = raw;
    return true;
}

void TurnStreamStore::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
}

int64_t TurnStreamStore::append_turn(const std::string& role,
                                     const std::string& content,
                                     bool priority_marked,
                                     int64_t created_at_ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return 0;

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "INSERT INTO turn_stream(role, content, priority_marked, consolidated, created_at) "
        "VALUES (?, ?, ?, 0, ?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;

    sqlite3_bind_text(stmt, 1, role.c_str(), static_cast<int>(role.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, content.c_str(), static_cast<int>(content.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 3, priority_marked ? 1 : 0);
    sqlite3_bind_int64(stmt, 4, created_at_ms);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) return 0;
    return sqlite3_last_insert_rowid(db_);
}

std::vector<WorkingTurn> TurnStreamStore::get_unconsolidated_turns(size_t limit) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<WorkingTurn> out;
    if (!db_ || limit == 0) return out;

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "SELECT turn_id, role, content, priority_marked "
        "FROM turn_stream WHERE consolidated = 0 ORDER BY turn_id ASC LIMIT ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int64(stmt, 1, static_cast<int64_t>(limit));

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const char* r = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        const char* c = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        WorkingTurn t;
        t.turn_id          = sqlite3_column_int64(stmt, 0);
        t.role             = r ? r : "";
        t.content          = c ? c : "";
        t.priority_marked  = sqlite3_column_int(stmt, 3) != 0;
        t.estimated_tokens = ContextAssembler::estimate_tokens(t.content);
        out.push_back(std::move(t));
    }
    sqlite3_finalize(stmt);
    return out;
}

size_t TurnStreamStore::unconsolidated_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return 0;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT COUNT(*) FROM turn_stream WHERE consolidated = 0;",
                           -1, &stmt, nullptr) != SQLITE_OK) return 0;
    size_t count = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        count = static_cast<size_t>(sqlite3_column_int64(stmt, 0));
    }
    sqlite3_finalize(stmt);
    return count;
}

bool TurnStreamStore::mark_consolidated(int64_t up_to_turn_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "UPDATE turn_stream SET consolidated = 1 WHERE turn_id <= ?;",
                           -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(stmt, 1, up_to_turn_id);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

std::vector<WorkingTurn> TurnStreamStore::get_recent_turns(size_t limit) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<WorkingTurn> out;
    if (!db_ || limit == 0) return out;

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "SELECT turn_id, role, content, priority_marked "
        "FROM turn_stream ORDER BY turn_id DESC LIMIT ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int64(stmt, 1, static_cast<int64_t>(limit));

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const char* r = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        const char* c = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
        WorkingTurn t;
        t.turn_id          = sqlite3_column_int64(stmt, 0);
        t.role             = r ? r : "";
        t.content          = c ? c : "";
        t.priority_marked  = sqlite3_column_int(stmt, 3) != 0;
        t.estimated_tokens = ContextAssembler::estimate_tokens(t.content);
        out.push_back(std::move(t));
    }
    sqlite3_finalize(stmt);
    std::reverse(out.begin(), out.end());
    return out;
}

bool TurnStreamStore::save_focus_state(const FocusState& state) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;

    auto set_kv = [&](const char* k, const std::string& v) -> bool {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, "INSERT OR REPLACE INTO agent_runtime_state(key, value) VALUES (?, ?);",
                               -1, &stmt, nullptr) != SQLITE_OK) return false;
        sqlite3_bind_text(stmt, 1, k, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, v.c_str(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
        const int rc = sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        return rc == SQLITE_DONE;
    };

    return set_kv("warm_topic_id", state.warm_topic_id) &&
           set_kv("warm_topic_label", state.warm_topic_label) &&
           set_kv("warm_domain", state.warm_domain) &&
           set_kv("last_active_at_ms", std::to_string(state.last_active_at_ms));
}

FocusState TurnStreamStore::load_focus_state() const {
    std::lock_guard<std::mutex> lock(mutex_);
    FocusState st;
    if (!db_) return st;

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT key, value FROM agent_runtime_state;",
                           -1, &stmt, nullptr) != SQLITE_OK) return st;

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const char* k = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        const char* v = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        if (!k || !v) continue;
        const std::string ks(k), vs(v);
        if (ks == "warm_topic_id")         st.warm_topic_id    = vs;
        else if (ks == "warm_topic_label") st.warm_topic_label = vs;
        else if (ks == "warm_domain")      st.warm_domain      = vs;
        else if (ks == "last_active_at_ms") {
            try { st.last_active_at_ms = std::stoll(vs); } catch (...) {}
        }
    }
    sqlite3_finalize(stmt);
    return st;
}

bool TurnStreamStore::clear_all() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    return sqlite3_exec(db_, "DELETE FROM turn_stream; DELETE FROM agent_runtime_state;",
                        nullptr, nullptr, nullptr) == SQLITE_OK;
}

} // namespace simulacrum::agent
