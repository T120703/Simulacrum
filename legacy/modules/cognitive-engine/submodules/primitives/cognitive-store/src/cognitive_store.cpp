#include "cognitive/store/cognitive_store.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <unordered_set>

namespace simulacrum::cognitive {

namespace {

int64_t now_epoch_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string col_text(sqlite3_stmt* stmt, int idx) {
    const unsigned char* p = sqlite3_column_text(stmt, idx);
    const int len = sqlite3_column_bytes(stmt, idx);
    return (p && len > 0) ? std::string(reinterpret_cast<const char*>(p), static_cast<size_t>(len))
                          : std::string();
}

nlohmann::json parse_json_obj(const std::string& raw) {
    if (raw.empty()) return nlohmann::json::object();
    try {
        auto j = nlohmann::json::parse(raw);
        return j.is_object() ? j : nlohmann::json::object();
    } catch (...) {
        return nlohmann::json::object();
    }
}

std::unordered_set<std::string> tokenize_lower(const std::string& s) {
    std::unordered_set<std::string> out;
    std::string cur;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c >= 0x80) {
            cur.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A'))
                                                 : static_cast<char>(c));
        } else {
            if (cur.size() >= 2) out.insert(cur);
            cur.clear();
        }
    }
    if (cur.size() >= 2) out.insert(cur);
    return out;
}

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE(TaskHandoff, from_agent, to_capability, to_agent, objective,
                                    success_criteria, input_artifacts, output_artifacts, created_at_ms, updated_at_ms)

GoalTask read_goal_row(sqlite3_stmt* stmt) {
    GoalTask g;
    g.goal_id          = sqlite3_column_int64(stmt, 0);
    g.parent_goal_id   = sqlite3_column_int64(stmt, 1);
    g.title            = col_text(stmt, 2);
    g.description      = col_text(stmt, 3);
    g.success_criteria = col_text(stmt, 4);
    g.topic_id         = col_text(stmt, 5);
    g.workspace_root   = col_text(stmt, 6);
    (void)parse_goal_source(col_text(stmt, 7), g.source);
    (void)parse_goal_status(col_text(stmt, 8), g.status);
    g.importance       = static_cast<float>(sqlite3_column_double(stmt, 9));
    g.ease             = static_cast<float>(sqlite3_column_double(stmt, 10));
    (void)parse_difficulty_class(col_text(stmt, 11), g.difficulty);
    g.branch_count     = sqlite3_column_int(stmt, 12);
    g.step_count       = sqlite3_column_int(stmt, 13);
    g.max_steps        = sqlite3_column_int(stmt, 14);
    g.deadline_ms      = sqlite3_column_int64(stmt, 15);
    g.result_summary   = col_text(stmt, 16);
    g.metadata         = parse_json_obj(col_text(stmt, 17));
    g.created_at_ms    = sqlite3_column_int64(stmt, 18);
    g.updated_at_ms    = sqlite3_column_int64(stmt, 19);
    const auto deps_raw = col_text(stmt, 20);
    if (!deps_raw.empty()) {
        try { g.depends_on = nlohmann::json::parse(deps_raw).get<std::vector<int64_t>>(); }
        catch (...) { g.depends_on.clear(); }
    }
    g.required_capability = col_text(stmt, 21);
    g.assigned_agent = col_text(stmt, 22);
    (void)parse_goal_role(col_text(stmt, 23), g.role);
    (void)parse_return_target(col_text(stmt, 24), g.return_target);
    (void)parse_work_visibility(col_text(stmt, 25), g.work_visibility);
    return g;
}

AgendaIntention read_intention_row(sqlite3_stmt* stmt) {
    AgendaIntention it;
    it.intention_id        = sqlite3_column_int64(stmt, 0);
    it.session_id          = col_text(stmt, 1);
    (void)parse_intention_kind(col_text(stmt, 2), it.kind);
    it.linked_goal_id      = sqlite3_column_int64(stmt, 3);
    it.cue_text            = col_text(stmt, 4);
    it.action_hint         = col_text(stmt, 5);
    it.urgency             = static_cast<float>(sqlite3_column_double(stmt, 6));
    it.social_expectation  = static_cast<float>(sqlite3_column_double(stmt, 7));
    it.ease_snapshot       = static_cast<float>(sqlite3_column_double(stmt, 8));
    (void)parse_intention_status(col_text(stmt, 9), it.status);
    it.defer_started_at_ms = sqlite3_column_int64(stmt, 10);
    it.defer_until_ms      = sqlite3_column_int64(stmt, 11);
    it.max_defer_ms        = sqlite3_column_int64(stmt, 12);
    it.defer_count         = sqlite3_column_int(stmt, 13);
    it.decision_reason     = col_text(stmt, 14);
    it.payload             = parse_json_obj(col_text(stmt, 15));
    it.created_at_ms       = sqlite3_column_int64(stmt, 16);
    it.updated_at_ms       = sqlite3_column_int64(stmt, 17);
    return it;
}

} // namespace

CognitiveStore::~CognitiveStore() {
    close();
}

float CognitiveStore::lexical_jaccard(const std::string& a, const std::string& b) {
    const auto sa = tokenize_lower(a);
    const auto sb = tokenize_lower(b);
    if (sa.empty() || sb.empty()) return 0.0f;
    size_t inter = 0;
    for (const auto& w : sa) {
        if (sb.count(w)) ++inter;
    }
    const size_t uni = sa.size() + sb.size() - inter;
    return uni > 0 ? static_cast<float>(inter) / static_cast<float>(uni) : 0.0f;
}

bool CognitiveStore::open(const std::string& db_path, std::string& error_out, CognitiveLogSink log_sink) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (db_) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
    log_sink_ = std::move(log_sink);

    std::error_code ec;
    const std::filesystem::path p(db_path);
    if (!p.parent_path().empty()) {
        std::filesystem::create_directories(p.parent_path(), ec);
        if (ec) {
            error_out = "Gagal membuat direktori cognitive.sqlite: " + ec.message();
            return false;
        }
    }

    sqlite3* raw = nullptr;
    if (sqlite3_open_v2(db_path.c_str(), &raw,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        nullptr) != SQLITE_OK || !raw) {
        error_out = raw ? sqlite3_errmsg(raw) : "sqlite3_open_v2 cognitive.sqlite gagal";
        if (raw) sqlite3_close_v2(raw);
        return false;
    }

    sqlite3_busy_timeout(raw, 3000);

    const char* schema =
        "PRAGMA synchronous = NORMAL;"
        "PRAGMA journal_mode = TRUNCATE;"
        "CREATE TABLE IF NOT EXISTS goal_tasks ("
        "  goal_id          INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  parent_goal_id   INTEGER NOT NULL DEFAULT 0,"
        "  title            TEXT NOT NULL,"
        "  description      TEXT NOT NULL DEFAULT '',"
        "  success_criteria TEXT NOT NULL DEFAULT '',"
        "  topic_id         TEXT NOT NULL DEFAULT '',"
        "  workspace_root   TEXT NOT NULL DEFAULT '',"
        "  source           TEXT NOT NULL DEFAULT 'user_request',"
        "  status           TEXT NOT NULL DEFAULT 'open',"
        "  importance       REAL NOT NULL DEFAULT 0.55,"
        "  ease             REAL NOT NULL DEFAULT 0.50,"
        "  difficulty       TEXT NOT NULL DEFAULT 'medium',"
        "  branch_count     INTEGER NOT NULL DEFAULT 0,"
        "  step_count       INTEGER NOT NULL DEFAULT 0,"
        "  max_steps        INTEGER NOT NULL DEFAULT 10,"
        "  deadline_ms      INTEGER NOT NULL DEFAULT 0,"
        "  result_summary   TEXT NOT NULL DEFAULT '',"
        "  metadata_json    TEXT NOT NULL DEFAULT '{}',"
        "  created_at_ms    INTEGER NOT NULL DEFAULT 0,"
        "  updated_at_ms    INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_gt_status ON goal_tasks(status, parent_goal_id);"
        "CREATE TABLE IF NOT EXISTS goal_steps ("
        "  step_id             INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  goal_id             INTEGER NOT NULL,"
        "  step_index          INTEGER NOT NULL DEFAULT 0,"
        "  action_kind         TEXT NOT NULL DEFAULT '',"
        "  tool_name           TEXT NOT NULL DEFAULT '',"
        "  tool_args           TEXT NOT NULL DEFAULT '',"
        "  observation_summary TEXT NOT NULL DEFAULT '',"
        "  succeeded           INTEGER NOT NULL DEFAULT 1,"
        "  created_at_ms       INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_gs_goal ON goal_steps(goal_id, step_id);"
        "CREATE TABLE IF NOT EXISTS agenda_intentions ("
        "  intention_id        INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  session_id          TEXT NOT NULL DEFAULT 'default',"
        "  kind                TEXT NOT NULL,"
        "  linked_goal_id      INTEGER NOT NULL DEFAULT 0,"
        "  cue_text            TEXT NOT NULL DEFAULT '',"
        "  action_hint         TEXT NOT NULL DEFAULT '',"
        "  urgency             REAL NOT NULL DEFAULT 0.50,"
        "  social_expectation  REAL NOT NULL DEFAULT 0.50,"
        "  ease_snapshot       REAL NOT NULL DEFAULT 0.50,"
        "  status              TEXT NOT NULL DEFAULT 'active',"
        "  defer_started_at_ms INTEGER NOT NULL DEFAULT 0,"
        "  defer_until_ms      INTEGER NOT NULL DEFAULT 0,"
        "  max_defer_ms        INTEGER NOT NULL DEFAULT 0,"
        "  defer_count         INTEGER NOT NULL DEFAULT 0,"
        "  decision_reason     TEXT NOT NULL DEFAULT '',"
        "  payload_json        TEXT NOT NULL DEFAULT '{}',"
        "  created_at_ms       INTEGER NOT NULL DEFAULT 0,"
        "  updated_at_ms       INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_ai_status ON agenda_intentions(status, session_id);"
        "CREATE INDEX IF NOT EXISTS idx_ai_work ON agenda_intentions(session_id,kind,linked_goal_id);"
        "CREATE TABLE IF NOT EXISTS conversation_work(session_id TEXT PRIMARY KEY,root_goal_id INTEGER NOT NULL);"
        "CREATE TABLE IF NOT EXISTS task_experiences ("
        "  exp_id        INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  goal_title    TEXT NOT NULL,"
        "  topic_id      TEXT NOT NULL DEFAULT '',"
        "  steps_taken   INTEGER NOT NULL DEFAULT 0,"
        "  branch_count  INTEGER NOT NULL DEFAULT 0,"
        "  succeeded     INTEGER NOT NULL DEFAULT 1,"
        "  duration_ms   INTEGER NOT NULL DEFAULT 0,"
        "  summary       TEXT NOT NULL DEFAULT '',"
        "  created_at_ms INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE TABLE IF NOT EXISTS proactive_outbox ("
        "  outbox_id      INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  session_id     TEXT NOT NULL DEFAULT 'default',"
        "  event_type     TEXT NOT NULL,"
        "  linked_goal_id INTEGER NOT NULL DEFAULT 0,"
        "  message        TEXT NOT NULL,"
        "  payload_json   TEXT NOT NULL DEFAULT '{}',"
        "  delivered      INTEGER NOT NULL DEFAULT 0,"
        "  created_at_ms  INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_po_deliv ON proactive_outbox(delivered, session_id);";

    char* errmsg = nullptr;
    if (sqlite3_exec(raw, schema, nullptr, nullptr, &errmsg) != SQLITE_OK) {
        error_out = errmsg ? errmsg : "Gagal membuat skema cognitive.sqlite";
        sqlite3_free(errmsg);
        sqlite3_close_v2(raw);
        return false;
    }

    if (!migrate_schema_locked(raw, error_out)) {
        sqlite3_close_v2(raw);
        return false;
    }
    db_ = raw;
    return true;
}

bool CognitiveStore::migrate_schema_locked(sqlite3* db, std::string& error) {
    auto run = [&](const std::string& sql) {
        if (sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK) return true;
        error = sqlite3_errmsg(db);
        return false;
    };
    if (!run("BEGIN IMMEDIATE")) return false;
    sqlite3_stmt* columns = nullptr;
    std::unordered_set<std::string> names;
    bool ok = sqlite3_prepare_v2(db, "PRAGMA table_info(goal_tasks)", -1, &columns, nullptr) == SQLITE_OK;
    if (ok) {
        int rc;
        while ((rc = sqlite3_step(columns)) == SQLITE_ROW) names.insert(col_text(columns, 1));
        ok = rc == SQLITE_DONE;
    }
    sqlite3_finalize(columns);
    for (std::string name : {"depends_on_json", "required_capability", "assigned_agent", "role", "return_target", "work_visibility"}) {
        if (ok && !names.count(name)) {
            const char* default_value = "''";
            if (name == "depends_on_json") default_value = "'[]'";
            else if (name == "role") default_value = "'auto'";
            else if (name == "return_target") default_value = "'none'";
            else if (name == "work_visibility") default_value = "'user_work'";
            ok = run("ALTER TABLE goal_tasks ADD COLUMN " + name + " TEXT NOT NULL DEFAULT " + default_value);
        }
    }
    if (ok) ok = run(
        "CREATE TABLE IF NOT EXISTS atomic_intents("
        "atomic_intent_id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "goal_id INTEGER NOT NULL,intention_id INTEGER NOT NULL DEFAULT 0,"
        "action TEXT NOT NULL,arguments_raw TEXT NOT NULL DEFAULT '',"
        "arguments_json TEXT NOT NULL DEFAULT '{}',memory_refs_json TEXT NOT NULL DEFAULT '[]',"
        "preconditions_json TEXT NOT NULL DEFAULT '[]',expected_outcome TEXT NOT NULL DEFAULT '',"
        "status TEXT NOT NULL DEFAULT 'pending',block_reason TEXT NOT NULL DEFAULT '',"
        "created_at_ms INTEGER NOT NULL DEFAULT 0,updated_at_ms INTEGER NOT NULL DEFAULT 0);"
        "CREATE INDEX IF NOT EXISTS idx_atint_goal ON atomic_intents(goal_id,atomic_intent_id);"
        "CREATE TABLE IF NOT EXISTS execution_observations("
        "observation_id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "atomic_intent_id INTEGER NOT NULL DEFAULT 0,goal_id INTEGER NOT NULL,"
        "action TEXT NOT NULL,succeeded INTEGER NOT NULL DEFAULT 0,"
        "outcome_summary TEXT NOT NULL DEFAULT '',error_kind TEXT NOT NULL DEFAULT '',"
        "memory_refs_json TEXT NOT NULL DEFAULT '[]',duration_ms INTEGER NOT NULL DEFAULT 0,"
        "created_at_ms INTEGER NOT NULL DEFAULT 0);"
        "CREATE INDEX IF NOT EXISTS idx_obs_goal ON execution_observations(goal_id,observation_id);");
    if (ok) ok = run("CREATE TABLE IF NOT EXISTS task_handoffs (handoff_id INTEGER PRIMARY KEY, "
                     "goal_id INTEGER NOT NULL UNIQUE, status TEXT NOT NULL, data TEXT NOT NULL);"
                     "CREATE INDEX IF NOT EXISTS idx_th_goal ON task_handoffs(goal_id,status)");
    if (ok && run("COMMIT")) return true;
    if (error.empty()) error = sqlite3_errmsg(db);
    run("ROLLBACK");
    return false;
}

int64_t CognitiveStore::create_atomic_intent(const AtomicIntent& ai) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_ || ai.goal_id <= 0 || ai.action.empty()) return 0;
    const int64_t now = now_epoch_ms();
    const char* sql =
        "INSERT INTO atomic_intents("
        "goal_id,intention_id,action,arguments_raw,arguments_json,memory_refs_json,"
        "preconditions_json,expected_outcome,status,block_reason,created_at_ms,updated_at_ms) "
        "VALUES(?,?,?,?,?,?,?,?,?,?,?,?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;
    const std::string arguments_json = ai.arguments_json.is_object() ? ai.arguments_json.dump() : "{}";
    const std::string memory_refs_json = nlohmann::json(ai.memory_refs).dump();
    const std::string preconditions_json = nlohmann::json(ai.preconditions).dump();
    sqlite3_bind_int64(stmt, 1, ai.goal_id);
    sqlite3_bind_int64(stmt, 2, ai.intention_id);
    sqlite3_bind_text(stmt, 3, ai.action.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, ai.arguments_raw.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, arguments_json.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, memory_refs_json.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 7, preconditions_json.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 8, ai.expected_outcome.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 9, atomic_intent_status_name(ai.status), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 10, ai.block_reason.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 11, ai.created_at_ms > 0 ? ai.created_at_ms : now);
    sqlite3_bind_int64(stmt, 12, ai.updated_at_ms > 0 ? ai.updated_at_ms : now);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE ? sqlite3_last_insert_rowid(db_) : 0;
}

bool CognitiveStore::update_atomic_intent(const AtomicIntent& ai) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_ || ai.atomic_intent_id <= 0) return false;
    const char* sql = "UPDATE atomic_intents SET status=?,block_reason=?,updated_at_ms=? WHERE atomic_intent_id=?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, atomic_intent_status_name(ai.status), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, ai.block_reason.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, ai.updated_at_ms > 0 ? ai.updated_at_ms : now_epoch_ms());
    sqlite3_bind_int64(stmt, 4, ai.atomic_intent_id);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

std::vector<AtomicIntent> CognitiveStore::list_atomic_intents(int64_t goal_id, size_t limit) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<AtomicIntent> out;
    if (!db_ || goal_id <= 0 || limit == 0) return out;
    const char* sql =
        "SELECT atomic_intent_id,goal_id,intention_id,action,arguments_raw,arguments_json,"
        "memory_refs_json,preconditions_json,expected_outcome,status,block_reason,created_at_ms,updated_at_ms "
        "FROM atomic_intents WHERE goal_id=? ORDER BY atomic_intent_id DESC LIMIT ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int64(stmt, 1, goal_id);
    sqlite3_bind_int64(stmt, 2, static_cast<int64_t>(limit));
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        AtomicIntent ai;
        ai.atomic_intent_id = sqlite3_column_int64(stmt, 0);
        ai.goal_id = sqlite3_column_int64(stmt, 1);
        ai.intention_id = sqlite3_column_int64(stmt, 2);
        ai.action = col_text(stmt, 3);
        ai.arguments_raw = col_text(stmt, 4);
        ai.arguments_json = parse_json_obj(col_text(stmt, 5));
        try { ai.memory_refs = nlohmann::json::parse(col_text(stmt, 6)).get<std::vector<std::string>>(); } catch (...) {}
        try { ai.preconditions = nlohmann::json::parse(col_text(stmt, 7)).get<std::vector<std::string>>(); } catch (...) {}
        ai.expected_outcome = col_text(stmt, 8);
        (void)parse_atomic_intent_status(col_text(stmt, 9), ai.status);
        ai.block_reason = col_text(stmt, 10);
        ai.created_at_ms = sqlite3_column_int64(stmt, 11);
        ai.updated_at_ms = sqlite3_column_int64(stmt, 12);
        out.push_back(std::move(ai));
    }
    sqlite3_finalize(stmt);
    std::reverse(out.begin(), out.end());
    return out;
}

int64_t CognitiveStore::record_observation(const ExecutionObservation& observation) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_ || observation.goal_id <= 0) return 0;
    const char* sql =
        "INSERT INTO execution_observations(atomic_intent_id,goal_id,action,succeeded,"
        "outcome_summary,error_kind,memory_refs_json,duration_ms,created_at_ms) VALUES(?,?,?,?,?,?,?,?,?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;
    const std::string memory_refs_json = nlohmann::json(observation.memory_refs).dump();
    sqlite3_bind_int64(stmt, 1, observation.atomic_intent_id);
    sqlite3_bind_int64(stmt, 2, observation.goal_id);
    sqlite3_bind_text(stmt, 3, observation.action.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 4, observation.succeeded ? 1 : 0);
    sqlite3_bind_text(stmt, 5, observation.outcome_summary.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, observation.error_kind.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 7, memory_refs_json.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 8, std::max<int64_t>(0, observation.duration_ms));
    sqlite3_bind_int64(stmt, 9, observation.created_at_ms > 0 ? observation.created_at_ms : now_epoch_ms());
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE ? sqlite3_last_insert_rowid(db_) : 0;
}

std::vector<ExecutionObservation> CognitiveStore::list_observations(int64_t goal_id, size_t limit) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<ExecutionObservation> out;
    if (!db_ || goal_id <= 0 || limit == 0) return out;
    const char* sql =
        "SELECT observation_id,atomic_intent_id,goal_id,action,succeeded,outcome_summary,"
        "error_kind,memory_refs_json,duration_ms,created_at_ms "
        "FROM execution_observations WHERE goal_id=? ORDER BY observation_id DESC LIMIT ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int64(stmt, 1, goal_id);
    sqlite3_bind_int64(stmt, 2, static_cast<int64_t>(limit));
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        ExecutionObservation observation;
        observation.observation_id = sqlite3_column_int64(stmt, 0);
        observation.atomic_intent_id = sqlite3_column_int64(stmt, 1);
        observation.goal_id = sqlite3_column_int64(stmt, 2);
        observation.action = col_text(stmt, 3);
        observation.succeeded = sqlite3_column_int(stmt, 4) != 0;
        observation.outcome_summary = col_text(stmt, 5);
        observation.error_kind = col_text(stmt, 6);
        try { observation.memory_refs = nlohmann::json::parse(col_text(stmt, 7)).get<std::vector<std::string>>(); } catch (...) {}
        observation.duration_ms = sqlite3_column_int64(stmt, 8);
        observation.created_at_ms = sqlite3_column_int64(stmt, 9);
        out.push_back(std::move(observation));
    }
    sqlite3_finalize(stmt);
    std::reverse(out.begin(), out.end());
    return out;
}

int64_t CognitiveStore::create_handoff(const TaskHandoff& h) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    sqlite3_stmt* stmt = nullptr;
    if (!db_ || sqlite3_prepare_v2(db_, "INSERT INTO task_handoffs(status,data,goal_id) VALUES (?,?,?)", -1, &stmt, nullptr) != SQLITE_OK) return 0;
    nlohmann::json data;
    to_json(data, h);
    sqlite3_bind_text(stmt, 1, h.status.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, data.dump().c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, h.goal_id);
    bool ok = sqlite3_step(stmt) == SQLITE_DONE;
    sqlite3_finalize(stmt);
    return ok ? sqlite3_last_insert_rowid(db_) : 0;
}

bool CognitiveStore::update_handoff(const TaskHandoff& h) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    sqlite3_stmt* stmt = nullptr;
    if (!db_ || sqlite3_prepare_v2(db_, "UPDATE task_handoffs SET status=?,data=? WHERE handoff_id=?", -1, &stmt, nullptr) != SQLITE_OK) return 0;
    nlohmann::json data;
    to_json(data, h);
    sqlite3_bind_text(stmt, 1, h.status.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, data.dump().c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, h.handoff_id);
    bool ok = sqlite3_step(stmt) == SQLITE_DONE;
    sqlite3_finalize(stmt);
    return ok && sqlite3_changes(db_) > 0;
}

std::vector<TaskHandoff> CognitiveStore::list_handoffs(int64_t goal_id) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<TaskHandoff> rows;
    sqlite3_stmt* stmt = nullptr;
    const char* sql = "SELECT handoff_id,goal_id,status,data FROM task_handoffs WHERE ?1=0 OR goal_id=?1 ORDER BY handoff_id";
    if (!db_ || sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return rows;
    sqlite3_bind_int64(stmt, 1, goal_id);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        TaskHandoff h;
        from_json(nlohmann::json::parse(col_text(stmt, 3)), h);
        h.handoff_id = sqlite3_column_int64(stmt, 0);
        h.goal_id = sqlite3_column_int64(stmt, 1);
        h.status = col_text(stmt, 2);
        rows.push_back(std::move(h));
    }
    sqlite3_finalize(stmt);
    return rows;
}

std::optional<TaskHandoff> CognitiveStore::get_handoff_for_goal(int64_t goal_id) const {
    if (goal_id <= 0) return std::nullopt;
    auto rows = list_handoffs(goal_id);
    if (rows.empty()) return std::nullopt;
    return rows.front();
}

bool CognitiveStore::transaction(const std::function<bool()>& operation) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_ || sqlite3_exec(db_, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) != SQLITE_OK) return false;
    try {
        if (operation() && sqlite3_exec(db_, "COMMIT", nullptr, nullptr, nullptr) == SQLITE_OK) return true;
    } catch (...) {
        sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
    sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
    return false;
}

void CognitiveStore::close() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (db_) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
}

int64_t CognitiveStore::create_goal(const GoalTask& g) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_ || g.title.empty()) return 0;

    const int64_t now     = now_epoch_ms();
    const int64_t created = g.created_at_ms > 0 ? g.created_at_ms : now;
    const int64_t updated = g.updated_at_ms > 0 ? g.updated_at_ms : now;
    const std::string mj  = g.metadata.is_object() ? g.metadata.dump() : "{}";
    const float clamped_ease = std::clamp(g.ease, 0.0f, 1.0f);
    const DifficultyClass dc = classify_ease(clamped_ease, g.branch_count);

    const char* sql =
        "INSERT INTO goal_tasks("
        "  parent_goal_id, title, description, success_criteria, topic_id, workspace_root,"
        "  source, status, importance, ease, difficulty, branch_count, step_count, max_steps,"
        "  deadline_ms, result_summary, metadata_json, created_at_ms, updated_at_ms, depends_on_json, required_capability, assigned_agent, role, return_target, work_visibility"
        ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;

    sqlite3_bind_int64(stmt, 1, g.parent_goal_id);
    sqlite3_bind_text(stmt, 2, g.title.c_str(), static_cast<int>(g.title.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, g.description.c_str(), static_cast<int>(g.description.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, g.success_criteria.c_str(), static_cast<int>(g.success_criteria.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, g.topic_id.c_str(), static_cast<int>(g.topic_id.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, g.workspace_root.c_str(), static_cast<int>(g.workspace_root.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 7, goal_source_name(g.source), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 8, goal_status_name(g.status), -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 9, std::clamp(g.importance, 0.0f, 1.0f));
    sqlite3_bind_double(stmt, 10, clamped_ease);
    sqlite3_bind_text(stmt, 11, difficulty_class_name(dc), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 12, std::max(0, g.branch_count));
    sqlite3_bind_int(stmt, 13, std::max(0, g.step_count));
    sqlite3_bind_int(stmt, 14, std::max(1, g.max_steps));
    sqlite3_bind_int64(stmt, 15, g.deadline_ms);
    sqlite3_bind_text(stmt, 16, g.result_summary.c_str(), static_cast<int>(g.result_summary.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 17, mj.c_str(), static_cast<int>(mj.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 18, created);
    sqlite3_bind_int64(stmt, 19, updated);
    sqlite3_bind_text(stmt, 20, nlohmann::json(g.depends_on).dump().c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 21, g.required_capability.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 22, g.assigned_agent.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 23, goal_role_name(g.role), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 24, return_target_name(g.return_target), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 25, work_visibility_name(g.work_visibility), -1, SQLITE_TRANSIENT);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return (rc == SQLITE_DONE) ? sqlite3_last_insert_rowid(db_) : 0;
}

bool CognitiveStore::update_goal(const GoalTask& g) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_ || g.goal_id <= 0) return false;

    const int64_t updated    = g.updated_at_ms > 0 ? g.updated_at_ms : now_epoch_ms();
    const std::string mj     = g.metadata.is_object() ? g.metadata.dump() : "{}";
    const float clamped_ease = std::clamp(g.ease, 0.0f, 1.0f);
    const DifficultyClass dc = classify_ease(clamped_ease, g.branch_count);

    const char* sql =
        "UPDATE goal_tasks SET "
        "  title = ?, description = ?, success_criteria = ?, topic_id = ?, workspace_root = ?,"
        "  status = ?, importance = ?, ease = ?, difficulty = ?, branch_count = ?, step_count = ?,"
        "  max_steps = ?, deadline_ms = ?, result_summary = ?, metadata_json = ?, updated_at_ms = ?, depends_on_json = ?, required_capability = ?, assigned_agent = ?, role = ?, return_target = ?, work_visibility = ? "
        "WHERE goal_id = ?;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, g.title.c_str(), static_cast<int>(g.title.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, g.description.c_str(), static_cast<int>(g.description.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, g.success_criteria.c_str(), static_cast<int>(g.success_criteria.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, g.topic_id.c_str(), static_cast<int>(g.topic_id.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, g.workspace_root.c_str(), static_cast<int>(g.workspace_root.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, goal_status_name(g.status), -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 7, std::clamp(g.importance, 0.0f, 1.0f));
    sqlite3_bind_double(stmt, 8, clamped_ease);
    sqlite3_bind_text(stmt, 9, difficulty_class_name(dc), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 10, std::max(0, g.branch_count));
    sqlite3_bind_int(stmt, 11, std::max(0, g.step_count));
    sqlite3_bind_int(stmt, 12, std::max(1, g.max_steps));
    sqlite3_bind_int64(stmt, 13, g.deadline_ms);
    sqlite3_bind_text(stmt, 14, g.result_summary.c_str(), static_cast<int>(g.result_summary.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 15, mj.c_str(), static_cast<int>(mj.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 16, updated);
    sqlite3_bind_text(stmt, 17, nlohmann::json(g.depends_on).dump().c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 18, g.required_capability.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 19, g.assigned_agent.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 20, goal_role_name(g.role), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 21, return_target_name(g.return_target), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 22, work_visibility_name(g.work_visibility), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 23, g.goal_id);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

std::optional<GoalTask> CognitiveStore::get_goal(int64_t goal_id) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_ || goal_id <= 0) return std::nullopt;

    const char* sql =
        "SELECT goal_id, parent_goal_id, title, description, success_criteria, topic_id,"
        "       workspace_root, source, status, importance, ease, difficulty, branch_count,"
        "       step_count, max_steps, deadline_ms, result_summary, metadata_json,"
        "       created_at_ms, updated_at_ms, depends_on_json, required_capability, assigned_agent, role, return_target, work_visibility "
        "FROM goal_tasks WHERE goal_id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return std::nullopt;
    sqlite3_bind_int64(stmt, 1, goal_id);

    std::optional<GoalTask> out;
    if (sqlite3_step(stmt) == SQLITE_ROW) out = read_goal_row(stmt);
    sqlite3_finalize(stmt);
    return out;
}

std::vector<GoalTask> CognitiveStore::list_goals(bool active_only, int64_t parent_goal_id, bool user_work_only) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<GoalTask> out;
    if (!db_) return out;

    std::string sql =
        "SELECT goal_id, parent_goal_id, title, description, success_criteria, topic_id,"
        "       workspace_root, source, status, importance, ease, difficulty, branch_count,"
        "       step_count, max_steps, deadline_ms, result_summary, metadata_json,"
        "       created_at_ms, updated_at_ms, depends_on_json, required_capability, assigned_agent, role, return_target, work_visibility "
        "FROM goal_tasks WHERE 1=1";
    if (active_only)         sql += " AND status IN ('open','in_progress','blocked','waiting_approval','waiting_children')";
    if (parent_goal_id >= 0) sql += " AND parent_goal_id = ?";
    if (user_work_only) sql += " AND work_visibility = 'user_work'";
    sql += " ORDER BY importance DESC, goal_id ASC;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return out;
    if (parent_goal_id >= 0) sqlite3_bind_int64(stmt, 1, parent_goal_id);
    while (sqlite3_step(stmt) == SQLITE_ROW) out.push_back(read_goal_row(stmt));
    sqlite3_finalize(stmt);
    return out;
}

std::vector<GoalTask> CognitiveStore::session_work_roots(const std::string& session) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<GoalTask> roots;
    const char* sql = "SELECT DISTINCT g.goal_id FROM agenda_intentions i JOIN goal_tasks g "
                      "ON g.goal_id=i.linked_goal_id WHERE i.session_id=? AND i.kind='advance_goal' "
                      "AND g.parent_goal_id=0 AND g.work_visibility='user_work' ORDER BY g.goal_id DESC";
    sqlite3_stmt* stmt = nullptr;
    if (!db_ || sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return roots;
    sqlite3_bind_text(stmt, 1, session.c_str(), -1, SQLITE_TRANSIENT);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        if (auto goal = get_goal(sqlite3_column_int64(stmt, 0))) roots.push_back(std::move(*goal));
    }
    sqlite3_finalize(stmt);
    return roots;
}

int64_t CognitiveStore::referenced_work(const std::string& session) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    sqlite3_stmt* stmt = nullptr;
    const char* sql = "SELECT root_goal_id FROM conversation_work WHERE session_id=?";
    if (!db_ || sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;
    sqlite3_bind_text(stmt, 1, session.c_str(), -1, SQLITE_TRANSIENT);
    const auto id = sqlite3_step(stmt) == SQLITE_ROW ? sqlite3_column_int64(stmt, 0) : 0;
    sqlite3_finalize(stmt);
    return id;
}

bool CognitiveStore::select_work(const std::string& session, int64_t goal_id) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const char* sql = "WITH RECURSIVE ancestors(goal_id,parent_goal_id,work_visibility) AS "
                      "(SELECT goal_id,parent_goal_id,work_visibility FROM goal_tasks WHERE goal_id=?2 UNION "
                      "SELECT g.goal_id,g.parent_goal_id,g.work_visibility FROM goal_tasks g JOIN ancestors a ON a.parent_goal_id=g.goal_id) "
                      "INSERT INTO conversation_work(session_id,root_goal_id) SELECT ?1,g.goal_id "
                      "FROM ancestors g WHERE g.parent_goal_id=0 AND g.work_visibility='user_work' AND EXISTS "
                      "(SELECT 1 FROM agenda_intentions WHERE session_id=?1 AND kind='advance_goal' "
                      "AND linked_goal_id=g.goal_id) ON CONFLICT(session_id) DO UPDATE SET root_goal_id=excluded.root_goal_id";
    sqlite3_stmt* stmt = nullptr;
    if (!db_ || sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, session.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, goal_id);
    bool ok = sqlite3_step(stmt) == SQLITE_DONE && sqlite3_changes(db_) == 1;
    sqlite3_finalize(stmt);
    return ok;
}

int64_t CognitiveStore::append_step(const GoalStep& s) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_ || s.goal_id <= 0) return 0;

    const int64_t ts = s.created_at_ms > 0 ? s.created_at_ms : now_epoch_ms();
    const char* sql =
        "INSERT INTO goal_steps("
        "  goal_id, step_index, action_kind, tool_name, tool_args, observation_summary, succeeded, created_at_ms"
        ") VALUES (?, ?, ?, ?, ?, ?, ?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;

    sqlite3_bind_int64(stmt, 1, s.goal_id);
    sqlite3_bind_int(stmt, 2, s.step_index);
    sqlite3_bind_text(stmt, 3, s.action_kind.c_str(), static_cast<int>(s.action_kind.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, s.tool_name.c_str(), static_cast<int>(s.tool_name.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, s.tool_args.c_str(), static_cast<int>(s.tool_args.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, s.observation_summary.c_str(), static_cast<int>(s.observation_summary.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 7, s.succeeded ? 1 : 0);
    sqlite3_bind_int64(stmt, 8, ts);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return (rc == SQLITE_DONE) ? sqlite3_last_insert_rowid(db_) : 0;
}

std::vector<GoalStep> CognitiveStore::list_steps(int64_t goal_id, size_t limit) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<GoalStep> out;
    if (!db_ || goal_id <= 0 || limit == 0) return out;

    const char* sql =
        "SELECT step_id, goal_id, step_index, action_kind, tool_name, tool_args,"
        "       observation_summary, succeeded, created_at_ms "
        "FROM goal_steps WHERE goal_id = ? ORDER BY step_id DESC LIMIT ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_int64(stmt, 1, goal_id);
    sqlite3_bind_int64(stmt, 2, static_cast<int64_t>(limit));

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        GoalStep s;
        s.step_id             = sqlite3_column_int64(stmt, 0);
        s.goal_id             = sqlite3_column_int64(stmt, 1);
        s.step_index          = sqlite3_column_int(stmt, 2);
        s.action_kind         = col_text(stmt, 3);
        s.tool_name           = col_text(stmt, 4);
        s.tool_args           = col_text(stmt, 5);
        s.observation_summary = col_text(stmt, 6);
        s.succeeded           = sqlite3_column_int(stmt, 7) != 0;
        s.created_at_ms       = sqlite3_column_int64(stmt, 8);
        out.push_back(std::move(s));
    }
    sqlite3_finalize(stmt);
    std::reverse(out.begin(), out.end());
    return out;
}

int64_t CognitiveStore::create_intention(const AgendaIntention& it) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return 0;

    const int64_t now     = now_epoch_ms();
    const int64_t created = it.created_at_ms > 0 ? it.created_at_ms : now;
    const int64_t updated = it.updated_at_ms > 0 ? it.updated_at_ms : now;
    const std::string sid = it.session_id.empty() ? "default" : it.session_id;
    const std::string pj  = it.payload.is_object() ? it.payload.dump() : "{}";

    const char* sql =
        "INSERT INTO agenda_intentions("
        "  session_id, kind, linked_goal_id, cue_text, action_hint, urgency, social_expectation,"
        "  ease_snapshot, status, defer_started_at_ms, defer_until_ms, max_defer_ms, defer_count,"
        "  decision_reason, payload_json, created_at_ms, updated_at_ms"
        ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;

    sqlite3_bind_text(stmt, 1, sid.c_str(), static_cast<int>(sid.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, intention_kind_name(it.kind), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, it.linked_goal_id);
    sqlite3_bind_text(stmt, 4, it.cue_text.c_str(), static_cast<int>(it.cue_text.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, it.action_hint.c_str(), static_cast<int>(it.action_hint.size()), SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 6, std::clamp(it.urgency, 0.0f, 1.0f));
    sqlite3_bind_double(stmt, 7, std::clamp(it.social_expectation, 0.0f, 1.0f));
    sqlite3_bind_double(stmt, 8, std::clamp(it.ease_snapshot, 0.0f, 1.0f));
    sqlite3_bind_text(stmt, 9, intention_status_name(it.status), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 10, it.defer_started_at_ms);
    sqlite3_bind_int64(stmt, 11, it.defer_until_ms);
    sqlite3_bind_int64(stmt, 12, it.max_defer_ms);
    sqlite3_bind_int(stmt, 13, std::max(0, it.defer_count));
    sqlite3_bind_text(stmt, 14, it.decision_reason.c_str(), static_cast<int>(it.decision_reason.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 15, pj.c_str(), static_cast<int>(pj.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 16, created);
    sqlite3_bind_int64(stmt, 17, updated);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return (rc == SQLITE_DONE) ? sqlite3_last_insert_rowid(db_) : 0;
}

bool CognitiveStore::update_intention(const AgendaIntention& it) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_ || it.intention_id <= 0) return false;

    const int64_t updated = it.updated_at_ms > 0 ? it.updated_at_ms : now_epoch_ms();
    const std::string pj  = it.payload.is_object() ? it.payload.dump() : "{}";

    const char* sql =
        "UPDATE agenda_intentions SET "
        "  action_hint = ?, urgency = ?, social_expectation = ?, ease_snapshot = ?, status = ?,"
        "  defer_started_at_ms = ?, defer_until_ms = ?, max_defer_ms = ?, defer_count = ?,"
        "  decision_reason = ?, payload_json = ?, updated_at_ms = ? "
        "WHERE intention_id = ?;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, it.action_hint.c_str(), static_cast<int>(it.action_hint.size()), SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 2, std::clamp(it.urgency, 0.0f, 1.0f));
    sqlite3_bind_double(stmt, 3, std::clamp(it.social_expectation, 0.0f, 1.0f));
    sqlite3_bind_double(stmt, 4, std::clamp(it.ease_snapshot, 0.0f, 1.0f));
    sqlite3_bind_text(stmt, 5, intention_status_name(it.status), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 6, it.defer_started_at_ms);
    sqlite3_bind_int64(stmt, 7, it.defer_until_ms);
    sqlite3_bind_int64(stmt, 8, it.max_defer_ms);
    sqlite3_bind_int(stmt, 9, std::max(0, it.defer_count));
    sqlite3_bind_text(stmt, 10, it.decision_reason.c_str(), static_cast<int>(it.decision_reason.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 11, pj.c_str(), static_cast<int>(pj.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 12, updated);
    sqlite3_bind_int64(stmt, 13, it.intention_id);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

std::optional<AgendaIntention> CognitiveStore::get_intention(int64_t intention_id) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_ || intention_id <= 0) return std::nullopt;

    const char* sql =
        "SELECT intention_id, session_id, kind, linked_goal_id, cue_text, action_hint,"
        "       urgency, social_expectation, ease_snapshot, status, defer_started_at_ms,"
        "       defer_until_ms, max_defer_ms, defer_count, decision_reason, payload_json,"
        "       created_at_ms, updated_at_ms "
        "FROM agenda_intentions WHERE intention_id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return std::nullopt;
    sqlite3_bind_int64(stmt, 1, intention_id);

    std::optional<AgendaIntention> out;
    if (sqlite3_step(stmt) == SQLITE_ROW) out = read_intention_row(stmt);
    sqlite3_finalize(stmt);
    return out;
}

std::vector<AgendaIntention> CognitiveStore::list_intentions(bool active_or_deferred_only,
                                                             const std::string& session_id) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<AgendaIntention> out;
    if (!db_) return out;

    std::string sql =
        "SELECT intention_id, session_id, kind, linked_goal_id, cue_text, action_hint,"
        "       urgency, social_expectation, ease_snapshot, status, defer_started_at_ms,"
        "       defer_until_ms, max_defer_ms, defer_count, decision_reason, payload_json,"
        "       created_at_ms, updated_at_ms "
        "FROM agenda_intentions WHERE 1=1";
    if (active_or_deferred_only) sql += " AND status IN ('active','deferred','executing')";
    if (!session_id.empty())     sql += " AND session_id = ?";
    sql += " ORDER BY intention_id ASC;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return out;
    if (!session_id.empty()) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), static_cast<int>(session_id.size()), SQLITE_TRANSIENT);
    }
    while (sqlite3_step(stmt) == SQLITE_ROW) out.push_back(read_intention_row(stmt));
    sqlite3_finalize(stmt);
    return out;
}

int64_t CognitiveStore::record_experience(const TaskExperience& e) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_ || e.goal_title.empty()) return 0;

    const int64_t ts = e.created_at_ms > 0 ? e.created_at_ms : now_epoch_ms();
    const char* sql =
        "INSERT INTO task_experiences("
        "  goal_title, topic_id, steps_taken, branch_count, succeeded, duration_ms, summary, created_at_ms"
        ") VALUES (?, ?, ?, ?, ?, ?, ?, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;

    sqlite3_bind_text(stmt, 1, e.goal_title.c_str(), static_cast<int>(e.goal_title.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, e.topic_id.c_str(), static_cast<int>(e.topic_id.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 3, std::max(0, e.steps_taken));
    sqlite3_bind_int(stmt, 4, std::max(0, e.branch_count));
    sqlite3_bind_int(stmt, 5, e.succeeded ? 1 : 0);
    sqlite3_bind_int64(stmt, 6, std::max<int64_t>(0, e.duration_ms));
    sqlite3_bind_text(stmt, 7, e.summary.c_str(), static_cast<int>(e.summary.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 8, ts);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return (rc == SQLITE_DONE) ? sqlite3_last_insert_rowid(db_) : 0;
}

std::vector<TaskExperience> CognitiveStore::find_similar_experiences(const std::string& query_text,
                                                                     const std::string& topic_id,
                                                                     size_t limit) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_ || limit == 0) return {};

    const char* sql =
        "SELECT exp_id, goal_title, topic_id, steps_taken, branch_count, succeeded, duration_ms, summary, created_at_ms "
        "FROM task_experiences ORDER BY exp_id DESC LIMIT 200;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return {};

    struct ScoredExp {
        float          score;
        TaskExperience exp;
    };
    std::vector<ScoredExp> scored;

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        TaskExperience e;
        e.exp_id        = sqlite3_column_int64(stmt, 0);
        e.goal_title    = col_text(stmt, 1);
        e.topic_id      = col_text(stmt, 2);
        e.steps_taken   = sqlite3_column_int(stmt, 3);
        e.branch_count  = sqlite3_column_int(stmt, 4);
        e.succeeded     = sqlite3_column_int(stmt, 5) != 0;
        e.duration_ms   = sqlite3_column_int64(stmt, 6);
        e.summary       = col_text(stmt, 7);
        e.created_at_ms = sqlite3_column_int64(stmt, 8);

        float sim = lexical_jaccard(query_text, e.goal_title + " " + e.summary);
        if (!topic_id.empty() && e.topic_id == topic_id) sim += 0.25f;
        if (sim >= 0.18f) scored.push_back({sim, std::move(e)});
    }
    sqlite3_finalize(stmt);

    std::sort(scored.begin(), scored.end(), [](const ScoredExp& a, const ScoredExp& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.exp.created_at_ms > b.exp.created_at_ms;
    });

    std::vector<TaskExperience> out;
    const size_t n = std::min(limit, scored.size());
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) out.push_back(std::move(scored[i].exp));
    return out;
}

int64_t CognitiveStore::push_outbox(const ProactiveOutboxItem& item) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_ || item.message.empty()) return 0;

    const std::string sid = item.session_id.empty() ? "default" : item.session_id;
    const std::string pj  = item.payload.is_object() ? item.payload.dump() : "{}";
    const int64_t ts      = item.created_at_ms > 0 ? item.created_at_ms : now_epoch_ms();

    const char* sql =
        "INSERT INTO proactive_outbox("
        "  session_id, event_type, linked_goal_id, message, payload_json, delivered, created_at_ms"
        ") VALUES (?, ?, ?, ?, ?, 0, ?);";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;

    sqlite3_bind_text(stmt, 1, sid.c_str(), static_cast<int>(sid.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, item.event_type.c_str(), static_cast<int>(item.event_type.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 3, item.linked_goal_id);
    sqlite3_bind_text(stmt, 4, item.message.c_str(), static_cast<int>(item.message.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, pj.c_str(), static_cast<int>(pj.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 6, ts);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return (rc == SQLITE_DONE) ? sqlite3_last_insert_rowid(db_) : 0;
}

std::vector<ProactiveOutboxItem> CognitiveStore::pop_undelivered_outbox(const std::string& session_id,
                                                                        size_t limit) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<ProactiveOutboxItem> out;
    if (!db_ || limit == 0) return out;

    std::string sql =
        "SELECT outbox_id, session_id, event_type, linked_goal_id, message, payload_json, created_at_ms "
        "FROM proactive_outbox WHERE delivered = 0";
    if (!session_id.empty()) sql += " AND session_id = ?";
    sql += " ORDER BY outbox_id ASC LIMIT ?;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return out;
    int bind_idx = 1;
    if (!session_id.empty()) {
        sqlite3_bind_text(stmt, bind_idx++, session_id.c_str(), static_cast<int>(session_id.size()), SQLITE_TRANSIENT);
    }
    sqlite3_bind_int64(stmt, bind_idx, static_cast<int64_t>(limit));

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        ProactiveOutboxItem it;
        it.outbox_id      = sqlite3_column_int64(stmt, 0);
        it.session_id     = col_text(stmt, 1);
        it.event_type     = col_text(stmt, 2);
        it.linked_goal_id = sqlite3_column_int64(stmt, 3);
        it.message        = col_text(stmt, 4);
        it.payload        = parse_json_obj(col_text(stmt, 5));
        it.delivered      = true;
        it.created_at_ms  = sqlite3_column_int64(stmt, 6);
        out.push_back(std::move(it));
    }
    sqlite3_finalize(stmt);

    if (!out.empty()) {
        sqlite3_stmt* upd = nullptr;
        if (sqlite3_prepare_v2(db_, "UPDATE proactive_outbox SET delivered = 1 WHERE outbox_id = ?;",
                               -1, &upd, nullptr) == SQLITE_OK) {
            for (const auto& it : out) {
                sqlite3_reset(upd);
                sqlite3_bind_int64(upd, 1, it.outbox_id);
                (void)sqlite3_step(upd);
            }
            sqlite3_finalize(upd);
        }
    }
    return out;
}

size_t CognitiveStore::undelivered_outbox_count(const std::string& session_id) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!db_) return 0;
    std::string sql = "SELECT COUNT(*) FROM proactive_outbox WHERE delivered = 0";
    if (!session_id.empty()) sql += " AND session_id = ?";
    sql += ";";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return 0;
    if (!session_id.empty()) {
        sqlite3_bind_text(stmt, 1, session_id.c_str(), static_cast<int>(session_id.size()), SQLITE_TRANSIENT);
    }
    size_t count = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) count = static_cast<size_t>(sqlite3_column_int64(stmt, 0));
    sqlite3_finalize(stmt);
    return count;
}

} // namespace simulacrum::cognitive
