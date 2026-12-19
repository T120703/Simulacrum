#include "agent/app/debug_logger.hpp"

#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <exception>
#include <iomanip>
#include <locale>
#include <sstream>

namespace simulacrum::agent {

namespace fs = std::filesystem;

namespace {

struct ThreadTraceCtx {
    std::string    trace_id;
    std::string    parent_node;
    CognitiveDepth depth = CognitiveDepth::None;
};

thread_local ThreadTraceCtx g_tls_trace;

std::string format_seq_id(char prefix, uint64_t num) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << prefix << '-' << std::setw(6) << std::setfill('0') << num;
    return oss.str();
}

} // namespace

const char* log_tag_name(LogTag tag) {
    switch (tag) {
        case LogTag::System:      return "SYSTEM";
        case LogTag::UserInput:   return "USER_INPUT";
        case LogTag::Intent:      return "INTENT";
        case LogTag::Focus:       return "FOCUS";
        case LogTag::Persona:     return "PERSONA";
        case LogTag::Emotion:     return "EMOTION";
        case LogTag::MemoryL1:    return "MEMORY_L1";
        case LogTag::MemoryL2:    return "MEMORY_L2";
        case LogTag::Context:     return "CONTEXT";
        case LogTag::LlmChat:     return "LLM_CHAT";
        case LogTag::Consolidate: return "CONSOLIDATE";
        case LogTag::Error:       return "ERROR";
    }
    return "SYSTEM";
}

const char* cognitive_depth_name(CognitiveDepth depth) {
    switch (depth) {
        case CognitiveDepth::None:             return "";
        case CognitiveDepth::Chat:             return "chat";
        case CognitiveDepth::ReasoningPlanner: return "reasoning/planner";
        case CognitiveDepth::WorkerTool:       return "worker/tool";
    }
    return "";
}

AgentDebugLogger::ScopedTrace::ScopedTrace(AgentDebugLogger* logger,
                                           std::string trace_id,
                                           std::string default_parent_node,
                                           CognitiveDepth default_depth)
    : logger_(logger), trace_id_(std::move(trace_id)) {
    if (!logger_ || trace_id_.empty()) return;
    prev_trace_id_    = g_tls_trace.trace_id;
    prev_parent_node_ = g_tls_trace.parent_node;
    prev_depth_       = g_tls_trace.depth;
    g_tls_trace.trace_id    = trace_id_;
    g_tls_trace.parent_node = std::move(default_parent_node);
    g_tls_trace.depth       = default_depth;
    active_ = true;
}

AgentDebugLogger::ScopedTrace::ScopedTrace(AgentDebugLogger* logger, const std::string& kind,
                                           const std::string& session, CognitiveDepth depth,
                                           const std::string& label)
    : ScopedTrace(logger, logger ? logger->begin_trace(kind, session, depth, label) : "", "", depth) {
    owns_trace_ = true;
}

AgentDebugLogger::ScopedTrace::~ScopedTrace() {
    if (!active_) return;
    if (owns_trace_) logger_->end_trace(trace_id_, std::uncaught_exceptions() ? "error" : status);
    g_tls_trace.trace_id    = std::move(prev_trace_id_);
    g_tls_trace.parent_node = std::move(prev_parent_node_);
    g_tls_trace.depth       = prev_depth_;
}

void AgentDebugLogger::ScopedTrace::set_parent(const std::string& node_id) {
    if (active_) g_tls_trace.parent_node = node_id;
}

void AgentDebugLogger::ScopedTrace::set_depth(CognitiveDepth depth) {
    if (active_) g_tls_trace.depth = depth;
}

std::string AgentDebugLogger::current_trace_id() { return g_tls_trace.trace_id; }
std::string AgentDebugLogger::current_parent_node() { return g_tls_trace.parent_node; }
CognitiveDepth AgentDebugLogger::current_depth() { return g_tls_trace.depth; }

AgentDebugLogger::~AgentDebugLogger() { close(); }

int64_t AgentDebugLogger::now_epoch_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string AgentDebugLogger::format_timestamp_now() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto ms  = duration_cast<milliseconds>(now.time_since_epoch()) % 1000;
    const std::time_t tt = system_clock::to_time_t(now);
    std::tm tm_local{};
#if defined(_WIN32)
    localtime_s(&tm_local, &tt);
#else
    localtime_r(&tt, &tm_local);
#endif
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::put_time(&tm_local, "%Y-%m-%d %H:%M:%S")
        << '.' << std::setw(3) << std::setfill('0') << ms.count();
    return oss.str();
}

std::string AgentDebugLogger::default_artifact_category(LogTag tag, const std::string& summary) {
    switch (tag) {
        case LogTag::LlmChat:     return "prompts";
        case LogTag::Context:     return "contexts";
        case LogTag::Intent:
        case LogTag::Focus:
        case LogTag::Persona:
        case LogTag::Emotion:
        case LogTag::MemoryL1:
        case LogTag::MemoryL2:    return "selections";
        case LogTag::Consolidate: return "consolidations";
        case LogTag::System:
            if (summary.rfind("[COGNITIVE]", 0) == 0) return "selections";
            return "";
        case LogTag::UserInput:
        case LogTag::Error:       return "";
    }
    return "";
}

bool AgentDebugLogger::open_graph_db_locked() {
    if (db_) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
    if (!cfg_.enabled || !cfg_.split_long_logs || cfg_.graph_db.empty()) return true;

    std::error_code ec;
    const fs::path dbp(cfg_.graph_db);
    if (!dbp.parent_path().empty()) {
        fs::create_directories(dbp.parent_path(), ec);
        if (ec) return false;
    }

    sqlite3* raw = nullptr;
    if (sqlite3_open_v2(cfg_.graph_db.c_str(), &raw,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        nullptr) != SQLITE_OK || !raw) {
        if (raw) sqlite3_close_v2(raw);
        return false;
    }
    sqlite3_busy_timeout(raw, 3000);

    // Older trace graphs predate the depth indexes. Preserve their historical rows.
    for (const char* table : {"traces", "trace_nodes"}) {
        if (sqlite3_table_column_metadata(raw, nullptr, table, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr) == SQLITE_OK &&
            sqlite3_table_column_metadata(raw, nullptr, table, "cognitive_depth", nullptr, nullptr, nullptr, nullptr, nullptr) != SQLITE_OK) {
            const auto alter = std::string("ALTER TABLE ") + table + " ADD COLUMN cognitive_depth TEXT NOT NULL DEFAULT ''";
            if (sqlite3_exec(raw, alter.c_str(), nullptr, nullptr, nullptr) != SQLITE_OK) {
                sqlite3_close_v2(raw);
                return false;
            }
        }
    }
    const char* schema =
        "PRAGMA synchronous = NORMAL;"
        "PRAGMA journal_mode = TRUNCATE;"
        "BEGIN IMMEDIATE;"
        "CREATE TABLE IF NOT EXISTS trace_counters ("
        "  name TEXT PRIMARY KEY,"
        "  val  INTEGER NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS traces ("
        "  trace_id        TEXT PRIMARY KEY,"
        "  trace_kind      TEXT NOT NULL,"
        "  cognitive_depth TEXT NOT NULL DEFAULT '',"
        "  session_id      TEXT NOT NULL DEFAULT '',"
        "  started_ms      INTEGER NOT NULL,"
        "  ended_ms        INTEGER NOT NULL DEFAULT 0,"
        "  status          TEXT NOT NULL DEFAULT 'ok',"
        "  label           TEXT NOT NULL DEFAULT ''"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_traces_time    ON traces(started_ms, trace_kind);"
        "CREATE INDEX IF NOT EXISTS idx_traces_depth   ON traces(cognitive_depth, started_ms);"
        "CREATE INDEX IF NOT EXISTS idx_traces_session ON traces(session_id, started_ms);"
        "CREATE TABLE IF NOT EXISTS trace_nodes ("
        "  node_id         TEXT PRIMARY KEY,"
        "  trace_id        TEXT NOT NULL,"
        "  seq_in_trace    INTEGER NOT NULL DEFAULT 0,"
        "  ts_ms           INTEGER NOT NULL,"
        "  tag             TEXT NOT NULL,"
        "  cognitive_depth TEXT NOT NULL DEFAULT '',"
        "  node_kind       TEXT NOT NULL,"
        "  summary         TEXT NOT NULL,"
        "  route           TEXT NOT NULL DEFAULT '',"
        "  intent_tag      TEXT NOT NULL DEFAULT '',"
        "  emotion_tag     TEXT NOT NULL DEFAULT '',"
        "  topic_id        TEXT NOT NULL DEFAULT '',"
        "  token_count     INTEGER NOT NULL DEFAULT 0,"
        "  duration_ms     REAL NOT NULL DEFAULT 0.0,"
        "  attrs_json      TEXT NOT NULL DEFAULT '{}',"
        "  artifact_id     TEXT NOT NULL DEFAULT '',"
        "  artifact_cat    TEXT NOT NULL DEFAULT '',"
        "  artifact_file   TEXT NOT NULL DEFAULT '',"
        "  artifact_off    INTEGER NOT NULL DEFAULT 0,"
        "  artifact_len    INTEGER NOT NULL DEFAULT 0,"
        "  FOREIGN KEY(trace_id) REFERENCES traces(trace_id)"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_nodes_time   ON trace_nodes(ts_ms, tag);"
        "CREATE INDEX IF NOT EXISTS idx_nodes_depth  ON trace_nodes(cognitive_depth, tag, ts_ms);"
        "CREATE INDEX IF NOT EXISTS idx_nodes_trace  ON trace_nodes(trace_id, seq_in_trace);"
        "CREATE INDEX IF NOT EXISTS idx_nodes_facets ON trace_nodes(intent_tag, emotion_tag, topic_id);"
        "CREATE TABLE IF NOT EXISTS trace_edges ("
        "  edge_id   INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  trace_id  TEXT NOT NULL,"
        "  from_node TEXT NOT NULL,"
        "  to_node   TEXT NOT NULL,"
        "  rel       TEXT NOT NULL,"
        "  label     TEXT NOT NULL DEFAULT '',"
        "  ts_ms     INTEGER NOT NULL,"
        "  FOREIGN KEY(trace_id) REFERENCES traces(trace_id)"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_edges_trace ON trace_edges(trace_id);"
        "CREATE INDEX IF NOT EXISTS idx_edges_from  ON trace_edges(from_node, rel);"
        "CREATE INDEX IF NOT EXISTS idx_edges_to    ON trace_edges(to_node, rel);"
        "CREATE TABLE IF NOT EXISTS trace_item_refs ("
        "  id        INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  trace_id  TEXT NOT NULL,"
        "  node_id   TEXT NOT NULL,"
        "  ref_kind  TEXT NOT NULL,"
        "  ref_id    TEXT NOT NULL,"
        "  role      TEXT NOT NULL DEFAULT '',"
        "  score     REAL NOT NULL DEFAULT 0.0"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_refs_lookup ON trace_item_refs(ref_kind, ref_id, trace_id);"
        "CREATE INDEX IF NOT EXISTS idx_refs_node   ON trace_item_refs(node_id);"
        "COMMIT;";

    if (sqlite3_exec(raw, schema, nullptr, nullptr, nullptr) != SQLITE_OK) {
        sqlite3_exec(raw, "ROLLBACK;", nullptr, nullptr, nullptr);
        sqlite3_close_v2(raw);
        return false;
    }

    db_ = raw;
    return true;
}

bool AgentDebugLogger::open_outputs_locked() {
    close_outputs_locked();
    if (!cfg_.enabled) return true;

    std::error_code ec;
    if (!cfg_.log_file.empty()) {
        const fs::path p(cfg_.log_file);
        if (!p.parent_path().empty()) {
            fs::create_directories(p.parent_path(), ec);
            if (ec) return false;
        }
        file_.open(p, std::ios::out | std::ios::app | std::ios::binary);
        if (!file_.is_open()) return false;
    }

    if (cfg_.split_long_logs) {
        if (!cfg_.artifact_dir.empty()) {
            fs::create_directories(fs::path(cfg_.artifact_dir), ec);
            if (ec) return false;
        }
        if (!open_graph_db_locked()) return false;
    }
    return true;
}

void AgentDebugLogger::close_outputs_locked() {
    if (file_.is_open()) {
        file_.flush();
        file_.close();
    }
    for (auto& [_, as] : artifact_streams_) {
        if (as.stream.is_open()) {
            as.stream.flush();
            as.stream.close();
        }
    }
    artifact_streams_.clear();
    background_traces_.clear();
    if (db_) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
}

bool AgentDebugLogger::configure(const DebugLoggerConfig& cfg) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_ = cfg;
    if (cfg_.ring_buffer_size == 0) cfg_.ring_buffer_size = 50;
    return open_outputs_locked();
}

void AgentDebugLogger::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    close_outputs_locked();
}

void AgentDebugLogger::set_enabled(bool v) {
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.enabled = v;
    if (v) {
        (void)open_outputs_locked();
    } else {
        close_outputs_locked();
    }
}

bool AgentDebugLogger::enabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cfg_.enabled;
}

std::string AgentDebugLogger::next_id_locked(const char* counter_name, char prefix) {
    if (!db_) {
        auto& counter = prefix == 'N' ? node_seq_ : prefix == 'A' ? artifact_seq_ : trace_seq_;
        return format_seq_id(prefix, ++counter);
    }
    sqlite3_stmt* st = nullptr;
    const char* sql = "INSERT INTO trace_counters(name,val) VALUES (?,1) "
                      "ON CONFLICT(name) DO UPDATE SET val=val+1 RETURNING val";
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) != SQLITE_OK) return {};
    sqlite3_bind_text(st, 1, counter_name, -1, SQLITE_TRANSIENT);
    std::string id;
    if (sqlite3_step(st) == SQLITE_ROW) id = format_seq_id(prefix, sqlite3_column_int64(st, 0));
    if (sqlite3_finalize(st) != SQLITE_OK) id.clear();
    return id;
}

bool AgentDebugLogger::write_artifact_locked(const std::string& category,
                                             const std::string& artifact_id,
                                             const std::string& trace_id,
                                             const std::string& node_id,
                                             CognitiveDepth depth,
                                             int64_t ts_ms,
                                             const std::string& payload,
                                             bool payload_is_json,
                                             std::string& file_out,
                                             int64_t& offset_out,
                                             int64_t& len_out) {
    if (category.empty() || fs::path(category).filename() != category || cfg_.artifact_dir.empty()) return false;

    auto& slot = artifact_streams_[category];
    if (!slot.stream.is_open()) {
        slot.rel_file = category + ".jsonl";
        const fs::path full = fs::path(cfg_.artifact_dir) / slot.rel_file;
        slot.stream.open(full, std::ios::out | std::ios::app | std::ios::binary);
        if (!slot.stream.is_open()) return false;
    }

    nlohmann::json row;
    row["id"]              = artifact_id;
    row["trace_id"]        = trace_id;
    row["node_id"]         = node_id;
    row["ts_ms"]           = ts_ms;
    row["cognitive_depth"] = cognitive_depth_name(depth);
    if (payload_is_json) {
        auto parsed = nlohmann::json::parse(payload, nullptr, false);
        row["payload"] = parsed.is_discarded() ? nlohmann::json(payload) : parsed;
    } else {
        row["payload"] = payload;
    }

    const std::string line = row.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
    slot.stream.seekp(0, std::ios::end);
    offset_out = slot.stream.tellp();
    if (offset_out < 0) return false;
    len_out    = static_cast<int64_t>(line.size());
    file_out   = slot.rel_file;

    slot.stream.write(line.data(), static_cast<std::streamsize>(line.size()));
    slot.stream.flush();
    return slot.stream.good();
}

void AgentDebugLogger::append_main_log_locked(const std::string& line) {
    if (file_.is_open()) {
        file_ << line << "\n";
        file_.flush();
    }
    if (ring_.size() >= cfg_.ring_buffer_size) ring_.pop_front();
    ring_.push_back(line);
}

std::string AgentDebugLogger::ensure_fallback_trace_locked(CognitiveDepth depth, int64_t ts_ms) {
    auto& bg_trace_id_ = background_traces_[depth];
    if (!bg_trace_id_.empty()) return bg_trace_id_;
    bg_trace_id_ = next_id_locked("trace", 'B');
    if (db_) {
        sqlite3_stmt* st = nullptr;
        if (sqlite3_prepare_v2(db_,
                "INSERT OR IGNORE INTO traces(trace_id, trace_kind, cognitive_depth, session_id, started_ms, status, label) "
                "VALUES (?, 'background', ?, '', ?, 'ok', 'system/background');",
                -1, &st, nullptr) == SQLITE_OK) {
            const char* d = cognitive_depth_name(depth);
            sqlite3_bind_text(st, 1, bg_trace_id_.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 2, d, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(st, 3, ts_ms);
            (void)sqlite3_step(st);
            sqlite3_finalize(st);
        }
    }
    return bg_trace_id_;
}

std::string AgentDebugLogger::begin_trace(const std::string& trace_kind,
                                          const std::string& session_id,
                                          CognitiveDepth depth,
                                          const std::string& label) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!cfg_.enabled) return "";
    const int64_t ts = now_epoch_ms();
    const std::string tid = next_id_locked("trace", (trace_kind == "consolidation") ? 'C' : 'T');
    trace_seq_map_[tid] = 0;

    if (db_) {
        sqlite3_stmt* st = nullptr;
        if (sqlite3_prepare_v2(db_,
                "INSERT INTO traces(trace_id, trace_kind, cognitive_depth, session_id, started_ms, status, label) "
                "VALUES (?, ?, ?, ?, ?, 'running', ?);",
                -1, &st, nullptr) == SQLITE_OK) {
            const char* d = cognitive_depth_name(depth);
            sqlite3_bind_text(st, 1, tid.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 2, trace_kind.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 3, d, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 4, session_id.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(st, 5, ts);
            sqlite3_bind_text(st, 6, label.c_str(), -1, SQLITE_TRANSIENT);
            (void)sqlite3_step(st);
            sqlite3_finalize(st);
        }
    }
    return tid;
}

void AgentDebugLogger::update_trace_depth(const std::string& trace_id, CognitiveDepth depth) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!cfg_.enabled || !db_ || trace_id.empty()) return;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "UPDATE traces SET cognitive_depth = ? WHERE trace_id = ?;",
                           -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, cognitive_depth_name(depth), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 2, trace_id.c_str(), -1, SQLITE_TRANSIENT);
        (void)sqlite3_step(st);
        sqlite3_finalize(st);
    }
}

void AgentDebugLogger::end_trace(const std::string& trace_id,
                                 const std::string& status,
                                 CognitiveDepth final_depth) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!cfg_.enabled || trace_id.empty()) return;
    trace_seq_map_.erase(trace_id);
    if (!db_) return;

    sqlite3_stmt* st = nullptr;
    const char* sql = (final_depth == CognitiveDepth::None)
                          ? "UPDATE traces SET ended_ms = ?, status = ? WHERE trace_id = ?;"
                          : "UPDATE traces SET ended_ms = ?, status = ?, cognitive_depth = ? WHERE trace_id = ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &st, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, now_epoch_ms());
        sqlite3_bind_text(st, 2, status.c_str(), -1, SQLITE_TRANSIENT);
        if (final_depth == CognitiveDepth::None) {
            sqlite3_bind_text(st, 3, trace_id.c_str(), -1, SQLITE_TRANSIENT);
        } else {
            sqlite3_bind_text(st, 3, cognitive_depth_name(final_depth), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 4, trace_id.c_str(), -1, SQLITE_TRANSIENT);
        }
        (void)sqlite3_step(st);
        sqlite3_finalize(st);
    }
}

std::string AgentDebugLogger::log_node(const TraceNodeInput& in, const std::string& explicit_trace_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!cfg_.enabled) return "";

    const int64_t ts = now_epoch_ms();
    CognitiveDepth depth = (in.depth != CognitiveDepth::None) ? in.depth : g_tls_trace.depth;
    if (depth == CognitiveDepth::None && in.tag == LogTag::Consolidate) {
        depth = CognitiveDepth::WorkerTool;
    }

    if (depth == CognitiveDepth::None) depth = CognitiveDepth::Chat;

    if (db_ && sqlite3_exec(db_, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) != SQLITE_OK) {
        append_main_log_locked("[ERROR] trace graph busy: " + in.summary);
        return {};
    }
    std::string trace_id = !explicit_trace_id.empty() ? explicit_trace_id : g_tls_trace.trace_id;
    if (trace_id.empty() && cfg_.split_long_logs) {
        trace_id = ensure_fallback_trace_locked(depth, ts);
    }

    const std::string node_id = cfg_.split_long_logs ? next_id_locked("node", 'N') : "";
    const int seq = !trace_id.empty() ? (++trace_seq_map_[trace_id]) : 0;

    std::string art_id, art_file;
    int64_t art_off = 0, art_len = 0;
    const bool has_payload = !in.artifact_payload.empty();
    if (cfg_.split_long_logs && has_payload && !in.artifact_category.empty()) {
        art_id = next_id_locked("artifact", 'A');
        if (!write_artifact_locked(in.artifact_category, art_id, trace_id, node_id, depth, ts,
                                   in.artifact_payload, in.payload_is_json,
                                   art_file, art_off, art_len)) {
            art_id.clear();
        }
    }

    if (cfg_.split_long_logs && db_) {
        sqlite3_stmt* st = nullptr;
        if (sqlite3_prepare_v2(db_,
                "INSERT INTO trace_nodes("
                "  node_id, trace_id, seq_in_trace, ts_ms, tag, cognitive_depth, node_kind, summary,"
                "  route, intent_tag, emotion_tag, topic_id, token_count, duration_ms, attrs_json,"
                "  artifact_id, artifact_cat, artifact_file, artifact_off, artifact_len"
                ") VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?);",
                -1, &st, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, node_id.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 2, trace_id.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(st, 3, seq);
            sqlite3_bind_int64(st, 4, ts);
            sqlite3_bind_text(st, 5, log_tag_name(in.tag), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 6, cognitive_depth_name(depth), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 7, in.node_kind.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 8, in.summary.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 9, in.route.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 10, in.intent_tag.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 11, in.emotion_tag.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 12, in.topic_id.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(st, 13, in.token_count);
            sqlite3_bind_double(st, 14, in.duration_ms);
            sqlite3_bind_text(st, 15, in.attrs_json.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 16, art_id.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 17, art_id.empty() ? "" : in.artifact_category.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 18, art_file.c_str(), -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(st, 19, art_off);
            sqlite3_bind_int64(st, 20, art_len);
            (void)sqlite3_step(st);
            sqlite3_finalize(st);
        }

        const std::vector<std::string> parents =
            !in.parent_nodes.empty()
                ? in.parent_nodes
                : (!g_tls_trace.parent_node.empty() ? std::vector<std::string>{g_tls_trace.parent_node}
                                                    : std::vector<std::string>{});
        for (const auto& p : parents) {
            if (p.empty()) continue;
            sqlite3_stmt* est = nullptr;
            if (sqlite3_prepare_v2(db_,
                    "INSERT INTO trace_edges(trace_id, from_node, to_node, rel, label, ts_ms) "
                    "VALUES (?, ?, ?, ?, '', ?);", -1, &est, nullptr) == SQLITE_OK) {
                sqlite3_bind_text(est, 1, trace_id.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(est, 2, p.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(est, 3, node_id.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(est, 4, in.edge_rel.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(est, 5, ts);
                (void)sqlite3_step(est);
                sqlite3_finalize(est);
            }
        }

        for (const auto& ref : in.item_refs) {
            sqlite3_stmt* rst = nullptr;
            if (sqlite3_prepare_v2(db_,
                    "INSERT INTO trace_item_refs(trace_id, node_id, ref_kind, ref_id, role, score) "
                    "VALUES (?, ?, ?, ?, ?, ?);", -1, &rst, nullptr) == SQLITE_OK) {
                sqlite3_bind_text(rst, 1, trace_id.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(rst, 2, node_id.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(rst, 3, ref.ref_kind.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(rst, 4, ref.ref_id.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(rst, 5, ref.role.c_str(), -1, SQLITE_TRANSIENT);
                sqlite3_bind_double(rst, 6, static_cast<double>(ref.score));
                (void)sqlite3_step(rst);
                sqlite3_finalize(rst);
            }
        }
        (void)sqlite3_exec(db_, "COMMIT;", nullptr, nullptr, nullptr);
    }

    std::ostringstream entry;
    entry.imbue(std::locale::classic());
    entry << format_timestamp_now()
          << " [" << std::left << std::setw(11) << log_tag_name(in.tag) << "]";
    if (depth != CognitiveDepth::None) {
        entry << " [depth=" << cognitive_depth_name(depth) << "]";
    }
    if (!trace_id.empty() && !node_id.empty()) {
        entry << " [" << trace_id << "/" << node_id << "]";
    }
    entry << " " << in.summary;
    if (!art_id.empty()) {
        entry << " -> ref=" << in.artifact_category << "#" << art_id;
    } else if (has_payload) {
        std::istringstream iss(in.artifact_payload);
        std::string line;
        while (std::getline(iss, line)) entry << "\n    | " << line;
    }

    append_main_log_locked(entry.str());
    return node_id;
}

void AgentDebugLogger::link_nodes(const std::string& trace_id,
                                  const std::string& from_node,
                                  const std::string& to_node,
                                  const std::string& rel,
                                  const std::string& label) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!cfg_.enabled || !db_ || from_node.empty() || to_node.empty()) return;
    sqlite3_stmt* est = nullptr;
    if (sqlite3_prepare_v2(db_,
            "INSERT INTO trace_edges(trace_id, from_node, to_node, rel, label, ts_ms) "
            "VALUES (?, ?, ?, ?, ?, ?);", -1, &est, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(est, 1, trace_id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(est, 2, from_node.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(est, 3, to_node.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(est, 4, rel.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(est, 5, label.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(est, 6, now_epoch_ms());
        (void)sqlite3_step(est);
        sqlite3_finalize(est);
    }
}

void AgentDebugLogger::log(LogTag tag, const std::string& summary, const std::string& detail_block) {
    TraceNodeInput in;
    in.tag               = tag;
    in.node_kind         = log_tag_name(tag);
    in.summary           = summary;
    in.artifact_payload  = detail_block;
    in.artifact_category = detail_block.empty() ? "" : default_artifact_category(tag, summary);
    if (in.depth == CognitiveDepth::None && g_tls_trace.trace_id.empty() &&
        summary.rfind("[COGNITIVE]", 0) == 0) {
        in.depth = CognitiveDepth::WorkerTool; // log background dari CognitiveCore
    }
    (void)log_node(in);
}

std::vector<TraceNodeRecord> AgentDebugLogger::query_nodes(int64_t from_ms,
                                                           int64_t to_ms,
                                                           const std::string& depth,
                                                           const std::string& tag,
                                                           size_t limit) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<TraceNodeRecord> out;
    if (!db_ || limit == 0) return out;

    std::string sql =
        "SELECT node_id, trace_id, seq_in_trace, ts_ms, tag, cognitive_depth, node_kind, summary,"
        " route, intent_tag, emotion_tag, topic_id, token_count, duration_ms, attrs_json,"
        " artifact_id, artifact_cat, artifact_file, artifact_off, artifact_len"
        " FROM trace_nodes WHERE 1=1";
    if (from_ms > 0)    sql += " AND ts_ms >= ?";
    if (to_ms > 0)      sql += " AND ts_ms <= ?";
    if (!depth.empty()) sql += " AND cognitive_depth = ?";
    if (!tag.empty())   sql += " AND tag = ?";
    sql += " ORDER BY ts_ms ASC, seq_in_trace ASC LIMIT ?;";

    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK) return out;

    int idx = 1;
    if (from_ms > 0)    sqlite3_bind_int64(st, idx++, from_ms);
    if (to_ms > 0)      sqlite3_bind_int64(st, idx++, to_ms);
    if (!depth.empty()) sqlite3_bind_text(st, idx++, depth.c_str(), -1, SQLITE_TRANSIENT);
    if (!tag.empty())   sqlite3_bind_text(st, idx++, tag.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, idx++, static_cast<int64_t>(limit));

    auto col_str = [&](int c) -> std::string {
        const unsigned char* txt = sqlite3_column_text(st, c);
        return txt ? reinterpret_cast<const char*>(txt) : "";
    };

    while (sqlite3_step(st) == SQLITE_ROW) {
        TraceNodeRecord r;
        r.node_id         = col_str(0);
        r.trace_id        = col_str(1);
        r.seq_in_trace    = sqlite3_column_int(st, 2);
        r.ts_ms           = sqlite3_column_int64(st, 3);
        r.tag             = col_str(4);
        r.cognitive_depth = col_str(5);
        r.node_kind       = col_str(6);
        r.summary         = col_str(7);
        r.route           = col_str(8);
        r.intent_tag      = col_str(9);
        r.emotion_tag     = col_str(10);
        r.topic_id        = col_str(11);
        r.token_count     = sqlite3_column_int64(st, 12);
        r.duration_ms     = sqlite3_column_double(st, 13);
        r.attrs_json      = col_str(14);
        r.artifact_id     = col_str(15);
        r.artifact_cat    = col_str(16);
        r.artifact_file   = col_str(17);
        r.artifact_off    = sqlite3_column_int64(st, 18);
        r.artifact_len    = sqlite3_column_int64(st, 19);
        out.push_back(std::move(r));
    }
    sqlite3_finalize(st);
    return out;
}

std::vector<TraceEdgeRecord> AgentDebugLogger::query_edges(const std::string& trace_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<TraceEdgeRecord> out;
    if (!db_ || trace_id.empty()) return out;

    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_,
            "SELECT edge_id, trace_id, from_node, to_node, rel, label, ts_ms "
            "FROM trace_edges WHERE trace_id = ? ORDER BY edge_id ASC;",
            -1, &st, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_text(st, 1, trace_id.c_str(), -1, SQLITE_TRANSIENT);

    auto col_str = [&](int c) -> std::string {
        const unsigned char* txt = sqlite3_column_text(st, c);
        return txt ? reinterpret_cast<const char*>(txt) : "";
    };

    while (sqlite3_step(st) == SQLITE_ROW) {
        TraceEdgeRecord e;
        e.edge_id   = sqlite3_column_int64(st, 0);
        e.trace_id  = col_str(1);
        e.from_node = col_str(2);
        e.to_node   = col_str(3);
        e.rel       = col_str(4);
        e.label     = col_str(5);
        e.ts_ms     = sqlite3_column_int64(st, 6);
        out.push_back(std::move(e));
    }
    sqlite3_finalize(st);
    return out;
}

std::string AgentDebugLogger::read_artifact(const std::string& artifact_file,
                                            int64_t offset,
                                            int64_t length) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (artifact_file.empty() || cfg_.artifact_dir.empty() || offset < 0 || length <= 0) return "";
    if (fs::path(artifact_file).filename() != artifact_file || fs::path(artifact_file).extension() != ".jsonl") return {};
    const fs::path full = fs::path(cfg_.artifact_dir) / artifact_file;
    std::ifstream in(full, std::ios::binary);
    if (!in.is_open()) return "";
    in.seekg(0, std::ios::end);
    if (in.tellg() < offset || length > in.tellg() - offset) return {};
    in.seekg(offset, std::ios::beg);
    if (!in.good()) return "";
    std::string buf(static_cast<size_t>(length), '\0');
    in.read(&buf[0], static_cast<std::streamsize>(length));
    buf.resize(static_cast<size_t>(in.gcount()));
    return buf;
}

std::vector<std::string> AgentDebugLogger::recent_entries(size_t max_count) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (ring_.empty() || max_count == 0) return {};
    const size_t n = std::min(max_count, ring_.size());
    const size_t start = ring_.size() - n;
    return std::vector<std::string>(ring_.begin() + static_cast<std::ptrdiff_t>(start), ring_.end());
}

void AgentDebugLogger::clear_ring_buffer() {
    std::lock_guard<std::mutex> lock(mutex_);
    ring_.clear();
}

} // namespace simulacrum::agent
