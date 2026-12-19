#include "agent/pipeline/turn_stream_store.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <filesystem>

namespace simulacrum::agent {

TurnStreamStore::~TurnStreamStore() {
    close();
}

bool TurnStreamStore::open(const std::string& db_path, std::string& error_out, const std::string& session_id) {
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
        "BEGIN IMMEDIATE;"
        "CREATE TABLE IF NOT EXISTS turn_stream ("
        "  turn_id         INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  role            TEXT NOT NULL,"
        "  content         TEXT NOT NULL,"
        "  priority_marked INTEGER NOT NULL DEFAULT 0,"
        "  consolidated    INTEGER NOT NULL DEFAULT 0,"
        "  created_at      INTEGER NOT NULL,"
        "  session_id      TEXT NOT NULL DEFAULT 'lam-chat'"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_ts_uncons ON turn_stream(consolidated, turn_id);"
        "CREATE TABLE IF NOT EXISTS agent_runtime_state ("
        "  key   TEXT PRIMARY KEY,"
        "  value TEXT NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS session_runtime_state("
        "session_id TEXT NOT NULL,key TEXT NOT NULL,value TEXT NOT NULL,PRIMARY KEY(session_id,key));";

    char* errmsg = nullptr;
    if (sqlite3_exec(raw, schema, nullptr, nullptr, &errmsg) != SQLITE_OK) {
        error_out = errmsg ? errmsg : "Gagal buat skema turn_stream";
        sqlite3_free(errmsg);
        sqlite3_close_v2(raw);
        return false;
    }

    // Legacy streams carried no session identity. Keep unlabelled history with the original default chat.
    session_id_ = session_id.empty() ? "lam-chat" : session_id;
    sqlite3_stmt* info = nullptr;
    bool ok = sqlite3_prepare_v2(raw, "PRAGMA table_info(turn_stream)", -1, &info, nullptr) == SQLITE_OK;
    bool scoped = false;
    if (ok) {
        int rc;
        while ((rc = sqlite3_step(info)) == SQLITE_ROW)
            if (std::string(reinterpret_cast<const char*>(sqlite3_column_text(info, 1))) == "session_id") scoped = true;
        ok = rc == SQLITE_DONE;
    }
    sqlite3_finalize(info);
    if (ok && !scoped) {
        ok = sqlite3_exec(raw,
            "ALTER TABLE turn_stream ADD COLUMN session_id TEXT NOT NULL DEFAULT 'lam-chat';"
            "INSERT INTO session_runtime_state SELECT 'lam-chat',key,value FROM agent_runtime_state;",
            nullptr, nullptr, nullptr) == SQLITE_OK;
    }
    if (!ok || sqlite3_exec(raw, "CREATE INDEX IF NOT EXISTS idx_ts_session ON turn_stream(session_id,turn_id);"
                                 "COMMIT", nullptr, nullptr, nullptr) != SQLITE_OK) {
        error_out = sqlite3_errmsg(raw);
        sqlite3_exec(raw, "ROLLBACK", nullptr, nullptr, nullptr);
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
        "INSERT INTO turn_stream(role, content, priority_marked, consolidated, created_at, session_id) "
        "VALUES (?, ?, ?, 0, ?, ?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;

    sqlite3_bind_text(stmt, 1, role.c_str(), static_cast<int>(role.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, content.c_str(), static_cast<int>(content.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 3, priority_marked ? 1 : 0);
    sqlite3_bind_int64(stmt, 4, created_at_ms);
    sqlite3_bind_text(stmt, 5, session_id_.c_str(), -1, SQLITE_TRANSIENT);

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
        "FROM turn_stream WHERE session_id=?2 AND consolidated = 0 ORDER BY turn_id ASC LIMIT ?1;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int64(stmt, 1, static_cast<int64_t>(limit));
    sqlite3_bind_text(stmt, 2, session_id_.c_str(), -1, SQLITE_TRANSIENT);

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
    if (sqlite3_prepare_v2(db_, "SELECT COUNT(*) FROM turn_stream WHERE consolidated = 0 AND session_id=?;",
                           -1, &stmt, nullptr) != SQLITE_OK) return 0;
    sqlite3_bind_text(stmt, 1, session_id_.c_str(), -1, SQLITE_TRANSIENT);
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
    if (sqlite3_prepare_v2(db_, "UPDATE turn_stream SET consolidated = 1 WHERE turn_id <= ? AND session_id=?;",
                           -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(stmt, 1, up_to_turn_id);
    sqlite3_bind_text(stmt, 2, session_id_.c_str(), -1, SQLITE_TRANSIENT);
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
        "FROM turn_stream WHERE session_id=?2 ORDER BY turn_id DESC LIMIT ?1;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int64(stmt, 1, static_cast<int64_t>(limit));
    sqlite3_bind_text(stmt, 2, session_id_.c_str(), -1, SQLITE_TRANSIENT);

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
        if (sqlite3_prepare_v2(db_, "INSERT OR REPLACE INTO session_runtime_state(key, value, session_id) VALUES (?, ?, ?);",
                               -1, &stmt, nullptr) != SQLITE_OK) return false;
        sqlite3_bind_text(stmt, 3, session_id_.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 1, k, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, v.c_str(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
        const int rc = sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        return rc == SQLITE_DONE;
    };

    if (sqlite3_exec(db_, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) != SQLITE_OK) return false;
    const bool saved = set_kv("warm_topic_id", state.warm_topic_id) &&
           set_kv("warm_topic_label", state.warm_topic_label) &&
           set_kv("warm_domain", state.warm_domain) &&
           set_kv("last_active_at_ms", std::to_string(state.last_active_at_ms));
    if (saved && sqlite3_exec(db_, "COMMIT", nullptr, nullptr, nullptr) == SQLITE_OK) return true;
    sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
    return false;
}

FocusState TurnStreamStore::load_focus_state() const {
    std::lock_guard<std::mutex> lock(mutex_);
    FocusState st;
    if (!db_) return st;

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT key, value FROM session_runtime_state WHERE session_id=?;",
                           -1, &stmt, nullptr) != SQLITE_OK) return st;
    sqlite3_bind_text(stmt, 1, session_id_.c_str(), -1, SQLITE_TRANSIENT);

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
    char* sql = sqlite3_mprintf("BEGIN IMMEDIATE; DELETE FROM turn_stream WHERE session_id=%Q;"
                                "DELETE FROM session_runtime_state WHERE session_id=%Q; COMMIT;",
                                session_id_.c_str(), session_id_.c_str());
    bool ok = sql && sqlite3_exec(db_, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
    sqlite3_free(sql);
    if (!ok) sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
    return ok;
}

} // namespace simulacrum::agent
