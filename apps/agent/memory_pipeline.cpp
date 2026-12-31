#include "memory_pipeline.hpp"
#include "memoria/lexical_index.hpp"
#include <sqlite3.h>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <queue>
#include <set>
#include <stdexcept>

namespace simulacrum::agent {
namespace {
using memoria::Json;

void sql_exec(sqlite3* db, const char* query) {
    if (sqlite3_exec(db, query, nullptr, nullptr, nullptr) != SQLITE_OK) {
        throw std::runtime_error(std::string("MemoryLedger SQL: ") + sqlite3_errmsg(db));
    }
}

struct Stmt {
    sqlite3* db = nullptr;
    sqlite3_stmt* s = nullptr;
    Stmt(sqlite3* d, const char* q) : db(d) {
        if (sqlite3_prepare_v2(db, q, -1, &s, nullptr) != SQLITE_OK) {
            throw std::runtime_error(std::string("MemoryLedger prepare: ") + sqlite3_errmsg(db));
        }
    }
    ~Stmt() { if (s) sqlite3_finalize(s); }
    void bind_text(int idx, const std::string& v) {
        if (sqlite3_bind_text(s, idx, v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT) != SQLITE_OK)
            throw std::runtime_error(sqlite3_errmsg(db));
    }
    void bind_i64(int idx, int64_t v) {
        if (sqlite3_bind_int64(s, idx, v) != SQLITE_OK)
            throw std::runtime_error(sqlite3_errmsg(db));
    }
    bool step_row() {
        int rc = sqlite3_step(s);
        if (rc == SQLITE_ROW) return true;
        if (rc != SQLITE_DONE) throw std::runtime_error(sqlite3_errmsg(db));
        return false;
    }
    std::string col_text(int idx) const {
        const auto* p = reinterpret_cast<const char*>(sqlite3_column_text(s, idx));
        return p ? std::string(p) : std::string();
    }
};

std::vector<std::string> json_string_array(const Json& obj, const char* key,
                                           const std::vector<std::string>& fallback) {
    if (!obj.contains(key) || !obj.at(key).is_array()) return fallback;
    std::vector<std::string> out;
    for (const auto& item : obj.at(key)) {
        if (item.is_string() && !item.get<std::string>().empty()) {
            out.push_back(item.get<std::string>());
        }
    }
    return out;
}
} // namespace

MemoryRetrievalConfig MemoryRetrievalConfig::from_json(const Json& j) {
    MemoryRetrievalConfig cfg;
    if (!j.is_object()) return cfg;
    cfg.early_stop = j.value("early_stop", cfg.early_stop);
    cfg.max_total_hits = std::max<size_t>(1, j.value("max_total_hits", cfg.max_total_hits));
    cfg.token_budget = std::max<size_t>(64, j.value("token_budget", cfg.token_budget));
    if (j.contains("tiers") && j.at("tiers").is_object()) {
        const auto& tiers = j.at("tiers");
        if (tiers.contains("history") && tiers.at("history").is_object()) {
            const auto& h = tiers.at("history");
            cfg.history.enabled = h.value("enabled", cfg.history.enabled);
            cfg.history.max_hits = h.value("max_hits", cfg.history.max_hits);
            cfg.history.min_score = h.value("min_score", cfg.history.min_score);
            cfg.history.include_related = h.value("include_related", cfg.history.include_related);
            cfg.history.max_related_per_hit = h.value("max_related_per_hit", cfg.history.max_related_per_hit);
            cfg.history.max_hops = h.value("max_hops", cfg.history.max_hops);
            cfg.history.label_prefix = h.value("label_prefix", cfg.history.label_prefix);
        }
        if (tiers.contains("episode") && tiers.at("episode").is_object()) {
            const auto& e = tiers.at("episode");
            cfg.episode.enabled = e.value("enabled", cfg.episode.enabled);
            cfg.episode.max_hits = e.value("max_hits", cfg.episode.max_hits);
            cfg.episode.min_score = e.value("min_score", cfg.episode.min_score);
            cfg.episode.token_budget = e.value("token_budget", cfg.episode.token_budget);
            cfg.episode.label_prefix = e.value("label_prefix", cfg.episode.label_prefix);
        }
        if (tiers.contains("atomic") && tiers.at("atomic").is_object()) {
            const auto& a = tiers.at("atomic");
            cfg.atomic.enabled = a.value("enabled", cfg.atomic.enabled);
            cfg.atomic.sectors = json_string_array(a, "sectors", cfg.atomic.sectors);
            cfg.atomic.template_ids = json_string_array(a, "template_ids", cfg.atomic.template_ids);
            cfg.atomic.domains = json_string_array(a, "domains", cfg.atomic.domains);
            cfg.atomic.max_hits = a.value("max_hits", cfg.atomic.max_hits);
            cfg.atomic.token_budget = a.value("token_budget", cfg.atomic.token_budget);
            cfg.atomic.allow_graph_expansion = a.value("allow_graph_expansion", cfg.atomic.allow_graph_expansion);
            cfg.atomic.max_graph_hops = a.value("max_graph_hops", cfg.atomic.max_graph_hops);
            cfg.atomic.label_prefix = a.value("label_prefix", cfg.atomic.label_prefix);
        }
    }
    if (j.contains("recall_config") && j.at("recall_config").is_object()) {
        cfg.recall_config = j.at("recall_config");
    }
    return cfg;
}

MemoryRetentionConfig MemoryRetentionConfig::from_json(const Json& j) {
    MemoryRetentionConfig cfg;
    if (!j.is_object()) return cfg;
    if (j.contains("history") && j.at("history").is_object()) {
        const auto& h = j.at("history");
        cfg.history.ttl_hours = h.value("ttl_hours", cfg.history.ttl_hours);
        cfg.history.prune_on_startup = h.value("prune_on_startup", cfg.history.prune_on_startup);
        cfg.history.prune_on_query = h.value("prune_on_query", cfg.history.prune_on_query);
        cfg.history.purge_links = h.value("purge_links", cfg.history.purge_links);
    }
    if (j.contains("episode") && j.at("episode").is_object()) {
        const auto& e = j.at("episode");
        cfg.episode.ttl_hours = e.value("ttl_hours", cfg.episode.ttl_hours);
        if (e.contains("max_active_episodes") && e.at("max_active_episodes").is_number_unsigned()) {
            cfg.episode.max_active_episodes = std::max<size_t>(1, e.at("max_active_episodes").get<size_t>());
            cfg.episode.has_max_active_episodes = true;
        }
        cfg.episode.archive_expired = e.value("archive_expired", cfg.episode.archive_expired);
        cfg.episode.prune_on_startup = e.value("prune_on_startup", cfg.episode.prune_on_startup);
        cfg.episode.prune_on_query = e.value("prune_on_query", cfg.episode.prune_on_query);
    }
    return cfg;
}

namespace {

bool valid_text(const Json& v) {
    if (!v.is_string()) return false;
    const auto& s = v.get_ref<const std::string&>();
    return s.find_first_not_of(" \t\r\n") != std::string::npos &&
           s.find('\0') == std::string::npos &&
           s.find("tool_call") == std::string::npos &&
           s.find_first_of("{}") == std::string::npos;
}

bool parse_link_relation(const std::string& name, memoria::RelationType& out) {
    if (name == "related_to") { out = memoria::RelationType::RelatedTo; return true; }
    if (name == "supports") { out = memoria::RelationType::Supports; return true; }
    if (name == "depends_on") { out = memoria::RelationType::DependsOn; return true; }
    if (name == "contradicts") { out = memoria::RelationType::Contradicts; return true; }
    return false;
}

// Parse <tool_call>{...}</tool_call> with per-object duplicate-key rejection and
// depth support for structured arrays (items[], links[]).
Json parse_tool_call_envelope(const std::string& raw, int max_depth = 8) {
    const auto start = raw.find_first_not_of(" \r\n\t");
    if (start == std::string::npos || raw.size() > 16384)
        throw std::runtime_error("Format keluaran konsolidasi tidak valid.");
    auto body = raw.substr(start, raw.find_last_not_of(" \r\n\t") - start + 1);
    if (body.size() >= 6 && body.rfind("```", 0) == 0 && body.rfind("```") == body.size() - 3) {
        const auto nl = body.find('\n');
        if (nl != std::string::npos && nl + 1 < body.size() - 3) {
            auto inner = body.substr(nl + 1, body.size() - 3 - (nl + 1));
            if (inner.find("```") == std::string::npos) {
                const auto a = inner.find_first_not_of(" \r\n\t");
                if (a != std::string::npos)
                    body = inner.substr(a, inner.find_last_not_of(" \r\n\t") - a + 1);
            }
        }
    }
    const std::string open = "<tool_call>", close = "</tool_call>";
    if (body.rfind(open, 0) != 0 || body.size() <= open.size() + close.size() ||
        body.find(close) != body.size() - close.size()) {
        throw std::runtime_error("Amplop tool_call konsolidasi tidak valid.");
    }
    body = body.substr(open.size(), body.size() - open.size() - close.size());
    std::vector<std::set<std::string>> key_stack;
    bool ok = true;
    auto obj = Json::parse(body, [&](int depth, Json::parse_event_t event, Json& value) {
        if (depth > max_depth) { ok = false; return false; }
        if (event == Json::parse_event_t::object_start) {
            key_stack.emplace_back();
        } else if (event == Json::parse_event_t::object_end) {
            if (!key_stack.empty()) key_stack.pop_back();
        } else if (event == Json::parse_event_t::key) {
            if (key_stack.empty() || !key_stack.back().insert(value.get<std::string>()).second) {
                ok = false;
                return false;
            }
        }
        return true;
    }, false);
    if (!ok || obj.is_discarded() || !obj.is_object() || obj.size() != 2) {
        throw std::runtime_error("JSON tool_call konsolidasi tidak valid.");
    }
    return obj;
}
} // namespace

namespace {
ConsiliumHistoryEntry read_consilium_row(Stmt& s) {
    ConsiliumHistoryEntry e;
    e.id = sqlite3_column_int64(s.s, 0);
    e.session_id = s.col_text(1);
    e.seq_no = static_cast<uint64_t>(sqlite3_column_int64(s.s, 2));
    e.event_id = s.col_text(3);
    e.timestamp_ms = sqlite3_column_int64(s.s, 4);
    e.voluntas_id = sqlite3_column_int64(s.s, 5);
    e.kind = s.col_text(6);
    e.status = s.col_text(7);
    e.visibility = s.col_text(8);
    e.route = s.col_text(9);
    e.summary = s.col_text(10);
    e.expression = s.col_text(11);
    auto intents = Json::parse(s.col_text(12), nullptr, false);
    if (intents.is_array()) {
        for (const auto& item : intents) {
            if (item.is_string()) e.intents.push_back(item.get<std::string>());
        }
    }
    auto ctx = Json::parse(s.col_text(13), nullptr, false);
    e.context = ctx.is_object() ? std::move(ctx) : Json::object();
    e.search_text = s.col_text(14);
    e.consolidation_status = s.col_text(15);
    return e;
}

std::string derive_search_text(const ConsiliumHistoryEntry& entry) {
    if (!entry.search_text.empty()) return entry.search_text;
    std::string out;
    if (entry.context.is_object()) {
        if (entry.context.contains("input") && entry.context.at("input").is_string()) {
            out = entry.context.at("input").get<std::string>();
        }
        if (out.empty() && entry.context.contains("focus") && entry.context.at("focus").is_string()) {
            out = entry.context.at("focus").get<std::string>();
        }
        if (out.empty() && entry.context.contains("outcome") && entry.context.at("outcome").is_string()) {
            out = entry.context.at("outcome").get<std::string>();
        }
    }
    if (out.empty()) out = entry.summary;
    return out;
}

std::string inverse_relation(const std::string& rel) {
    if (rel == "follows") return "precedes";
    if (rel == "precedes") return "follows";
    if (rel == "assists") return "assisted_by";
    if (rel == "assisted_by") return "assists";
    if (rel == "delegates_to") return "delegated_by";
    if (rel == "delegated_by") return "delegates_to";
    if (rel == "reports_to") return "reported_by";
    if (rel == "reported_by") return "reports_to";
    if (rel == "answers") return "answered_by";
    if (rel == "answered_by") return "answers";
    if (rel == "used_history") return "referenced_by";
    if (rel == "referenced_by") return "used_history";
    return rel;
}

int relation_priority(const std::string& rel) {
    if (rel == "answers" || rel == "answered_by") return 0;
    if (rel == "assists" || rel == "assisted_by" ||
        rel == "delegates_to" || rel == "delegated_by" ||
        rel == "reports_to" || rel == "reported_by") return 1;
    if (rel == "used_history" || rel == "referenced_by") return 2;
    if (rel == "shared_evidence" || rel == "related_to") return 3;
    return 4; // sequential: follows / precedes
}

std::string format_entry_brief(const ConsiliumHistoryEntry& entry) {
    std::string header = "[" + (entry.kind.empty() ? std::string("consilium") : entry.kind);
    if (!entry.route.empty()) header += "/" + entry.route;
    header += "] ";
    std::string body = derive_search_text(entry);
    if (body.empty()) body = entry.summary;
    return header + body;
}

std::string format_history_hit(const ConsiliumHistoryMatch& match,
                               const std::string& label_prefix,
                               size_t max_related) {
    std::string out = label_prefix + format_entry_brief(match.entry);
    size_t appended = 0;
    for (const auto& rel : match.related) {
        if (appended >= max_related) break;
        if (rel.entry.route == "memory-miss") continue;
        out += " | terkait(" + rel.relation + "): " + format_entry_brief(rel.entry);
        ++appended;
    }
    return out;
}

void load_outgoing_links_locked(sqlite3* db, const std::string& session_id,
                                std::vector<ConsiliumHistoryEntry>& entries) {
    if (entries.empty()) return;
    Stmt q(db, "SELECT source_event_id,target_event_id,relation FROM session_history_links "
               "WHERE session_id=? ORDER BY id ASC");
    q.bind_text(1, session_id);
    std::unordered_map<std::string, std::vector<ConsiliumLinkRef>> by_src;
    while (q.step_row()) {
        by_src[q.col_text(0)].push_back({q.col_text(2), q.col_text(1)});
    }
    for (auto& e : entries) {
        auto it = by_src.find(e.event_id);
        if (it != by_src.end()) e.links = std::move(it->second);
    }
}

void insert_link_locked(sqlite3* db, const std::string& session_id,
                        const std::string& src, const std::string& dst,
                        const std::string& relation) {
    if (session_id.empty() || src.empty() || dst.empty() || src == dst || relation.empty()) return;
    Stmt s(db, "INSERT OR IGNORE INTO session_history_links"
               "(session_id,source_event_id,target_event_id,relation) VALUES(?,?,?,?)");
    s.bind_text(1, session_id);
    s.bind_text(2, src);
    s.bind_text(3, dst);
    s.bind_text(4, relation);
    s.step_row();
}
} // namespace

MemoryLedger::MemoryLedger(const std::string& db_path) {
    const auto parent = std::filesystem::path(db_path).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent);
    if (sqlite3_open_v2(db_path.c_str(), &db_,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        nullptr) != SQLITE_OK) {
        std::string err = db_ ? sqlite3_errmsg(db_) : "sqlite open failed";
        if (db_) { sqlite3_close(db_); db_ = nullptr; }
        throw std::runtime_error("MemoryLedger open: " + err);
    }
    sqlite3_busy_timeout(db_, 3000);
    sql_exec(db_, "PRAGMA journal_mode=TRUNCATE;");

    // Detect legacy (user_text/speaker_text) schema and migrate cleanly to Consilium history format.
    bool has_legacy_table = false;
    bool has_consilium_schema = false;
    {
        Stmt info(db_, "PRAGMA table_info(session_history);");
        while (info.step_row()) {
            const auto col = info.col_text(1);
            if (col == "context_json") has_consilium_schema = true;
            if (col == "user_text") has_legacy_table = true;
        }
    }
    if (has_legacy_table && !has_consilium_schema) {
        sql_exec(db_, "ALTER TABLE session_history RENAME TO session_history_legacy;");
    }

    sql_exec(db_,
        "CREATE TABLE IF NOT EXISTS session_history ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  session_id TEXT NOT NULL,"
        "  seq_no INTEGER NOT NULL,"
        "  event_id TEXT NOT NULL UNIQUE,"
        "  timestamp_ms INTEGER NOT NULL,"
        "  voluntas_id INTEGER NOT NULL DEFAULT 0,"
        "  kind TEXT NOT NULL,"
        "  status TEXT NOT NULL DEFAULT 'completed',"
        "  visibility TEXT NOT NULL DEFAULT 'public',"
        "  route TEXT NOT NULL DEFAULT '',"
        "  summary TEXT NOT NULL DEFAULT '',"
        "  expression TEXT NOT NULL DEFAULT '',"
        "  intents_json TEXT NOT NULL DEFAULT '[]',"
        "  context_json TEXT NOT NULL DEFAULT '{}',"
        "  search_text TEXT NOT NULL DEFAULT '',"
        "  consolidation_status TEXT NOT NULL DEFAULT 'active'"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_sh_session_status "
        "  ON session_history(session_id, consolidation_status, seq_no);"
        "CREATE INDEX IF NOT EXISTS idx_sh_session_vis "
        "  ON session_history(session_id, visibility, seq_no);"
        "CREATE TABLE IF NOT EXISTS session_history_links ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  session_id TEXT NOT NULL,"
        "  source_event_id TEXT NOT NULL,"
        "  target_event_id TEXT NOT NULL,"
        "  relation TEXT NOT NULL,"
        "  UNIQUE(source_event_id, target_event_id, relation)"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_shl_src ON session_history_links(session_id, source_event_id);"
        "CREATE INDEX IF NOT EXISTS idx_shl_dst ON session_history_links(session_id, target_event_id);");

    if (has_legacy_table && !has_consilium_schema) {
        Stmt old(db_, "SELECT session_id,turn_no,event_id,timestamp_ms,user_text,speaker_text,status "
                      "FROM session_history_legacy ORDER BY id ASC");
        while (old.step_row()) {
            ConsiliumHistoryEntry e;
            e.session_id = old.col_text(0);
            e.seq_no = static_cast<uint64_t>(sqlite3_column_int64(old.s, 1));
            e.event_id = old.col_text(2);
            e.timestamp_ms = sqlite3_column_int64(old.s, 3);
            const auto u = old.col_text(4);
            const auto sp = old.col_text(5);
            e.kind = "reply";
            e.status = "completed";
            e.visibility = "public";
            e.route = "legacy";
            e.summary = "Migrated conversation turn";
            e.context = Json{{"input", u}, {"outcome", sp}};
            e.search_text = u;
            e.consolidation_status = old.col_text(6);
            append_consilium(e);
        }
        sql_exec(db_, "DROP TABLE session_history_legacy;");
    }
}

MemoryLedger::~MemoryLedger() {
    if (db_) sqlite3_close(db_);
}

void MemoryLedger::append_consilium(const ConsiliumHistoryEntry& entry) {
    std::lock_guard lock(mutex_);
    uint64_t seq = entry.seq_no;
    if (seq == 0) {
        Stmt mx(db_, "SELECT COALESCE(MAX(seq_no), 0) FROM session_history WHERE session_id=?");
        mx.bind_text(1, entry.session_id);
        seq = (mx.step_row() ? static_cast<uint64_t>(sqlite3_column_int64(mx.s, 0)) : 0) + 1;
    }
    const std::string visibility = entry.visibility.empty() ? "public" : entry.visibility;
    const std::string search_text = derive_search_text(entry);
    const std::string cons_status = entry.consolidation_status.empty() ? "active" : entry.consolidation_status;

    std::string prev_same_vis;
    {
        Stmt prev(db_, "SELECT event_id FROM session_history "
                       "WHERE session_id=? AND visibility=? AND seq_no<? "
                       "ORDER BY seq_no DESC, id DESC LIMIT 1");
        prev.bind_text(1, entry.session_id);
        prev.bind_text(2, visibility);
        prev.bind_i64(3, static_cast<int64_t>(seq));
        if (prev.step_row()) prev_same_vis = prev.col_text(0);
    }

    Stmt s(db_,
        "INSERT OR IGNORE INTO session_history("
        "  session_id,seq_no,event_id,timestamp_ms,voluntas_id,kind,status,visibility,"
        "  route,summary,expression,intents_json,context_json,search_text,consolidation_status"
        ") VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
    s.bind_text(1, entry.session_id);
    s.bind_i64(2, static_cast<int64_t>(seq));
    s.bind_text(3, entry.event_id);
    s.bind_i64(4, entry.timestamp_ms);
    s.bind_i64(5, entry.voluntas_id);
    s.bind_text(6, entry.kind.empty() ? "reply" : entry.kind);
    s.bind_text(7, entry.status.empty() ? "completed" : entry.status);
    s.bind_text(8, visibility);
    s.bind_text(9, entry.route);
    s.bind_text(10, entry.summary);
    s.bind_text(11, entry.expression);
    s.bind_text(12, Json(entry.intents).dump());
    s.bind_text(13, (entry.context.is_object() ? entry.context : Json::object()).dump());
    s.bind_text(14, search_text);
    s.bind_text(15, cons_status);
    s.step_row();

    // 1. Sequential link within same visibility stream.
    if (!prev_same_vis.empty()) {
        insert_link_locked(db_, entry.session_id, entry.event_id, prev_same_vis, "follows");
    }
    // 2. Explicit caller-provided links (e.g., assists, answers, related_to).
    for (const auto& lk : entry.links) {
        insert_link_locked(db_, entry.session_id, entry.event_id, lk.target_event_id, lk.relation);
    }
    // 3. Automatic causal links derived from grounding.evidence_ids (hist:<event_id> and shared evidence).
    if (entry.context.is_object() && entry.context.contains("grounding") &&
        entry.context.at("grounding").is_object() &&
        entry.context.at("grounding").contains("evidence_ids") &&
        entry.context.at("grounding").at("evidence_ids").is_array()) {
        std::set<std::string> non_hist_evidence;
        for (const auto& ev : entry.context.at("grounding").at("evidence_ids")) {
            if (!ev.is_string()) continue;
            const auto id = ev.get<std::string>();
            if (id.rfind("hist:", 0) == 0 && id.size() > 5) {
                insert_link_locked(db_, entry.session_id, entry.event_id, id.substr(5), "used_history");
            } else if (!id.empty()) {
                non_hist_evidence.insert(id);
            }
        }
        if (!non_hist_evidence.empty()) {
            Stmt peers(db_, "SELECT event_id,context_json FROM session_history "
                            "WHERE session_id=? AND event_id!=? ORDER BY seq_no DESC LIMIT 32");
            peers.bind_text(1, entry.session_id);
            peers.bind_text(2, entry.event_id);
            while (peers.step_row()) {
                const auto peer_id = peers.col_text(0);
                auto pctx = Json::parse(peers.col_text(1), nullptr, false);
                if (!pctx.is_object() || !pctx.contains("grounding") ||
                    !pctx.at("grounding").is_object() ||
                    !pctx.at("grounding").contains("evidence_ids") ||
                    !pctx.at("grounding").at("evidence_ids").is_array()) continue;
                for (const auto& pev : pctx.at("grounding").at("evidence_ids")) {
                    if (pev.is_string() && non_hist_evidence.count(pev.get<std::string>())) {
                        insert_link_locked(db_, entry.session_id, entry.event_id, peer_id, "shared_evidence");
                        break;
                    }
                }
            }
        }
    }
}

void MemoryLedger::link_consilium(const std::string& session_id,
                                  const std::string& source_event_id,
                                  const std::string& target_event_id,
                                  const std::string& relation) {
    std::lock_guard lock(mutex_);
    insert_link_locked(db_, session_id, source_event_id, target_event_id, relation);
}

size_t MemoryLedger::prune_expired(int64_t now_ms, int64_t ttl_ms, bool purge_links) {
    if (ttl_ms <= 0) return 0;
    const int64_t cutoff_ms = now_ms - ttl_ms;
    std::lock_guard lock(mutex_);
    sql_exec(db_, "BEGIN IMMEDIATE;");
    try {
        Stmt del(db_, "DELETE FROM session_history WHERE timestamp_ms <= ?");
        del.bind_i64(1, cutoff_ms);
        del.step_row();
        const size_t removed = static_cast<size_t>(std::max(0, sqlite3_changes(db_)));
        if (purge_links && removed > 0) {
            sql_exec(db_,
                "DELETE FROM session_history_links "
                "WHERE source_event_id NOT IN (SELECT event_id FROM session_history) "
                "   OR target_event_id NOT IN (SELECT event_id FROM session_history);");
        }
        sql_exec(db_, "COMMIT;");
        return removed;
    } catch (...) {
        sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
        throw;
    }
}

bool MemoryLedger::mark_segment_pending(const std::string& session_id, size_t segment_turns) {
    if (segment_turns == 0) return false;
    std::lock_guard lock(mutex_);
    Stmt cnt(db_, "SELECT COUNT(*) FROM session_history "
                  "WHERE session_id=? AND consolidation_status='active' AND visibility='public'");
    cnt.bind_text(1, session_id);
    int64_t n = 0;
    if (cnt.step_row()) n = sqlite3_column_int64(cnt.s, 0);
    if (n < static_cast<int64_t>(segment_turns)) return false;
    Stmt cutoff(db_, "SELECT MAX(seq_no) FROM ("
                     "  SELECT seq_no FROM session_history "
                     "  WHERE session_id=? AND consolidation_status='active' AND visibility='public' "
                     "  ORDER BY seq_no ASC LIMIT ?"
                     ")");
    cutoff.bind_text(1, session_id);
    cutoff.bind_i64(2, static_cast<int64_t>(segment_turns));
    int64_t max_seq = 0;
    if (cutoff.step_row()) max_seq = sqlite3_column_int64(cutoff.s, 0);
    if (max_seq <= 0) return false;
    Stmt upd(db_, "UPDATE session_history SET consolidation_status='pending_compress' "
                  "WHERE session_id=? AND consolidation_status='active' AND seq_no<=?");
    upd.bind_text(1, session_id);
    upd.bind_i64(2, max_seq);
    upd.step_row();
    return sqlite3_changes(db_) > 0;
}

bool MemoryLedger::close_session(const std::string& session_id) {
    if (session_id.empty()) return false;
    std::lock_guard lock(mutex_);
    Stmt upd(db_, "UPDATE session_history SET consolidation_status='pending_compress' "
                  "WHERE session_id=? AND consolidation_status='active'");
    upd.bind_text(1, session_id);
    upd.step_row();
    return sqlite3_changes(db_) > 0;
}

bool MemoryLedger::recover_stale_sessions(const std::string& current_session) {
    std::lock_guard lock(mutex_);
    Stmt upd(db_, "UPDATE session_history SET consolidation_status='pending_compress' "
                  "WHERE session_id!=? AND consolidation_status='active'");
    upd.bind_text(1, current_session);
    upd.step_row();
    return sqlite3_changes(db_) > 0;
}

std::optional<HistorySegment> MemoryLedger::next_pending_segment() const {
    std::lock_guard lock(mutex_);
    Stmt first(db_, "SELECT session_id FROM session_history WHERE consolidation_status='pending_compress' "
                    "ORDER BY id ASC LIMIT 1");
    if (!first.step_row()) return std::nullopt;
    HistorySegment seg;
    seg.session_id = first.col_text(0);
    Stmt rows(db_,
        "SELECT id,session_id,seq_no,event_id,timestamp_ms,voluntas_id,kind,status,visibility,"
        "       route,summary,expression,intents_json,context_json,search_text,consolidation_status "
        "FROM session_history WHERE session_id=? AND consolidation_status='pending_compress' "
        "ORDER BY seq_no ASC, id ASC LIMIT 24");
    rows.bind_text(1, seg.session_id);
    while (rows.step_row()) {
        auto e = read_consilium_row(rows);
        if (seg.entries.empty()) seg.from_seq = e.seq_no;
        seg.to_seq = e.seq_no;
        seg.entries.push_back(std::move(e));
    }
    if (seg.entries.empty()) return std::nullopt;
    load_outgoing_links_locked(db_, seg.session_id, seg.entries);
    return seg;
}

void MemoryLedger::mark_history_compressed(const std::vector<int64_t>& row_ids) {
    if (row_ids.empty()) return;
    std::lock_guard lock(mutex_);
    sql_exec(db_, "BEGIN IMMEDIATE;");
    try {
        Stmt upd(db_, "UPDATE session_history SET consolidation_status='compressed' WHERE id=?");
        for (int64_t id : row_ids) {
            sqlite3_reset(upd.s);
            sqlite3_clear_bindings(upd.s);
            upd.bind_i64(1, id);
            upd.step_row();
        }
        sql_exec(db_, "COMMIT;");
    } catch (...) {
        sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
        throw;
    }
}

std::vector<ConsiliumHistoryEntry> MemoryLedger::list_session_history(const std::string& session_id,
                                                                      bool include_private) const {
    std::lock_guard lock(mutex_);
    const char* sql = include_private
        ? "SELECT id,session_id,seq_no,event_id,timestamp_ms,voluntas_id,kind,status,visibility,"
          "       route,summary,expression,intents_json,context_json,search_text,consolidation_status "
          "FROM session_history WHERE session_id=? ORDER BY seq_no ASC, id ASC"
        : "SELECT id,session_id,seq_no,event_id,timestamp_ms,voluntas_id,kind,status,visibility,"
          "       route,summary,expression,intents_json,context_json,search_text,consolidation_status "
          "FROM session_history WHERE session_id=? AND visibility='public' ORDER BY seq_no ASC, id ASC";
    Stmt q(db_, sql);
    q.bind_text(1, session_id);
    std::vector<ConsiliumHistoryEntry> out;
    while (q.step_row()) out.push_back(read_consilium_row(q));
    load_outgoing_links_locked(db_, session_id, out);
    return out;
}

std::vector<ConsiliumHistoryLink> MemoryLedger::related_entries(const std::string& session_id,
                                                                const std::string& event_id,
                                                                bool include_private,
                                                                uint32_t max_hops,
                                                                size_t max_related) const {
    if (session_id.empty() || event_id.empty() || max_hops == 0 || max_related == 0) return {};
    std::lock_guard lock(mutex_);

    // Load all entries in session into a fast map (session size is bounded).
    std::unordered_map<std::string, ConsiliumHistoryEntry> entries;
    {
        Stmt q(db_,
            "SELECT id,session_id,seq_no,event_id,timestamp_ms,voluntas_id,kind,status,visibility,"
            "       route,summary,expression,intents_json,context_json,search_text,consolidation_status "
            "FROM session_history WHERE session_id=?");
        q.bind_text(1, session_id);
        while (q.step_row()) {
            auto e = read_consilium_row(q);
            entries.emplace(e.event_id, std::move(e));
        }
    }
    if (!entries.count(event_id)) return {};

    // Build bidirectional adjacency list from session_history_links.
    struct Edge { std::string target; std::string relation; std::string direction; };
    std::unordered_map<std::string, std::vector<Edge>> adj;
    {
        Stmt lq(db_, "SELECT source_event_id,target_event_id,relation FROM session_history_links "
                     "WHERE session_id=? ORDER BY id ASC");
        lq.bind_text(1, session_id);
        while (lq.step_row()) {
            const auto src = lq.col_text(0);
            const auto dst = lq.col_text(1);
            const auto rel = lq.col_text(2);
            adj[src].push_back({dst, rel, "outgoing"});
            adj[dst].push_back({src, inverse_relation(rel), "incoming"});
        }
    }

    std::set<std::string> visited;
    visited.insert(event_id);
    std::queue<std::pair<std::string, uint32_t>> frontier;
    frontier.push({event_id, 0});
    std::vector<ConsiliumHistoryLink> out;

    while (!frontier.empty()) {
        const auto [cur, depth] = frontier.front();
        frontier.pop();
        if (depth >= max_hops) continue;
        auto ait = adj.find(cur);
        if (ait == adj.end()) continue;
        for (const auto& edge : ait->second) {
            auto eit = entries.find(edge.target);
            if (eit == entries.end()) continue;
            if (!include_private && eit->second.visibility != "public") continue;
            if (!visited.insert(edge.target).second) continue;
            out.push_back({edge.relation, edge.direction, depth + 1, eit->second});
            if (depth + 1 < max_hops) frontier.push({edge.target, depth + 1});
        }
    }

    std::sort(out.begin(), out.end(), [](const ConsiliumHistoryLink& a, const ConsiliumHistoryLink& b) {
        if (a.hop != b.hop) return a.hop < b.hop;
        const int pa = relation_priority(a.relation);
        const int pb = relation_priority(b.relation);
        if (pa != pb) return pa < pb;
        return a.entry.seq_no > b.entry.seq_no;
    });
    if (out.size() > max_related) out.resize(max_related);
    return out;
}

std::vector<ConsiliumHistoryMatch> MemoryLedger::query_history(const std::string& session_id,
                                                               const HistoryQuery& query) const {
    if (session_id.empty() || query.max_hits == 0) return {};
    std::vector<ConsiliumHistoryEntry> all = list_session_history(session_id, query.include_private);
    if (all.empty()) return {};

    // Filter by structured criteria first.
    std::vector<ConsiliumHistoryEntry> candidates;
    for (auto& e : all) {
        if (query.min_timestamp_ms > 0 && e.timestamp_ms <= query.min_timestamp_ms) continue;
        if (!query.event_id.empty() && e.event_id != query.event_id) continue;
        if (query.voluntas_id > 0 && e.voluntas_id != query.voluntas_id) continue;
        if (!query.kind.empty() && e.kind != query.kind) continue;
        if (!query.route.empty() && e.route != query.route) continue;
        if (!query.intent.empty() &&
            std::find(e.intents.begin(), e.intents.end(), query.intent) == e.intents.end()) continue;
        candidates.push_back(std::move(e));
    }
    if (candidates.empty()) return {};

    std::vector<ConsiliumHistoryMatch> matches;
    if (query.query.empty()) {
        // Pure structured lookup: sort newest first.
        std::sort(candidates.begin(), candidates.end(),
                  [](const ConsiliumHistoryEntry& a, const ConsiliumHistoryEntry& b) {
                      return a.seq_no > b.seq_no;
                  });
        for (auto& e : candidates) {
            matches.push_back({1.0f, std::move(e), {}});
            if (matches.size() >= query.max_hits) break;
        }
    } else {
        memoria::LexicalIndex idx;
        if (!idx.open(":memory:")) return {};
        std::unordered_map<std::string, ConsiliumHistoryEntry> by_id;
        for (auto& e : candidates) {
            const auto text = derive_search_text(e);
            if (!text.empty() && idx.upsert_document(e.event_id, "history", text)) {
                by_id.emplace(e.event_id, std::move(e));
            }
        }
        if (by_id.empty()) return {};
        auto sr = idx.search_bm25(query.query, {"history"}, std::max<size_t>(query.max_hits * 4, query.max_hits));
        if (!sr || !sr.value.analysis.oov_identifiers.empty()) return {};
        for (const auto& cand : sr.value.hits) {
            if (cand.bm25_normalized < query.min_score) continue;
            auto it = by_id.find(cand.memory_id);
            if (it == by_id.end()) continue;
            matches.push_back({cand.bm25_normalized, it->second, {}});
        }
        std::sort(matches.begin(), matches.end(),
                  [](const ConsiliumHistoryMatch& a, const ConsiliumHistoryMatch& b) {
                      if (a.score != b.score) return a.score > b.score;
                      return a.entry.seq_no > b.entry.seq_no;
                  });
        if (matches.size() > query.max_hits) matches.resize(query.max_hits);
    }

    if (query.include_related && query.max_hops > 0 && query.max_related_per_hit > 0) {
        for (auto& m : matches) {
            m.related = related_entries(session_id, m.entry.event_id,
                                        query.include_private,
                                        query.max_hops,
                                        query.max_related_per_hit);
            if (query.min_timestamp_ms > 0) {
                m.related.erase(std::remove_if(m.related.begin(), m.related.end(),
                    [&](const ConsiliumHistoryLink& lk) {
                        return lk.entry.timestamp_ms <= query.min_timestamp_ms;
                    }), m.related.end());
            }
        }
    }
    return matches;
}

std::vector<contextus::Entry> MemoryLedger::search_history(const std::string& session_id,
                                                           const std::string& query,
                                                           size_t max_hits,
                                                           float min_score,
                                                           const std::string& label_prefix,
                                                           bool include_private,
                                                           bool include_related,
                                                           size_t max_related_per_hit,
                                                           uint32_t max_hops,
                                                           int64_t min_timestamp_ms) const {
    if (query.empty() || max_hits == 0) return {};
    HistoryQuery hq;
    hq.query = query;
    hq.min_timestamp_ms = min_timestamp_ms;
    hq.include_private = include_private;
    hq.include_related = include_related;
    hq.max_hops = max_hops;
    hq.max_related_per_hit = max_related_per_hit;
    hq.max_hits = max_hits;
    hq.min_score = min_score;
    const auto matches = query_history(session_id, hq);
    std::vector<contextus::Entry> out;
    out.reserve(matches.size());
    for (const auto& m : matches) {
        const std::string formatted = format_history_hit(m, label_prefix,
                                                         include_related ? max_related_per_hit : 0);
        out.push_back({"hist:" + m.entry.event_id, {}, formatted, formatted.size() + 32, -int(out.size())});
    }
    return out;
}

LedgerStats MemoryLedger::stats() const {
    std::lock_guard lock(mutex_);
    LedgerStats st;
    auto count_sql = [&](const char* q) -> size_t {
        Stmt s(db_, q);
        return s.step_row() ? static_cast<size_t>(sqlite3_column_int64(s.s, 0)) : 0;
    };
    st.active_history = count_sql("SELECT COUNT(*) FROM session_history WHERE consolidation_status='active'");
    st.pending_history = count_sql("SELECT COUNT(*) FROM session_history WHERE consolidation_status='pending_compress'");
    return st;
}

namespace consolidation {

void configure_compress(machina::ChatInput& chat, const HistorySegment& segment) {
    chat.messages.push_back({"system",
        "Tugas internal privat konsolidasi memori (History -> Episode). "
        "Masukan berupa daftar eksekusi Consilium (consilium_history) beserta konteks dan tautan hubungannya (links), bukan transkrip mentah LLM. "
        "Saring basa-basi kosong dan kompresi menjadi ringkasan episodik padat. "
        "Hanya ambil fakta, preferensi, keputusan, status, atau identitas yang benar-benar diucapkan pengguna pada entri visibility='public'. "
        "Jangan mengangkat spekulasi privat (visibility='private') menjadi fakta pengguna dan jangan mengarang informasi. "
        "Panggil tepat satu fungsi compress_episode."});
    Json items = Json::array();
    for (const auto& e : segment.entries) {
        Json links = Json::array();
        for (const auto& lk : e.links) {
            links.push_back({{"relation", lk.relation}, {"target_event_id", lk.target_event_id}});
        }
        items.push_back({
            {"seq", e.seq_no},
            {"event_id", e.event_id},
            {"voluntas_id", e.voluntas_id},
            {"kind", e.kind},
            {"status", e.status},
            {"visibility", e.visibility},
            {"route", e.route},
            {"summary", e.summary},
            {"expression", e.expression},
            {"intents", e.intents},
            {"links", std::move(links)},
            {"context", e.context}
        });
    }
    chat.messages.push_back({"user", Json{
        {"session", segment.session_id},
        {"from_seq", segment.from_seq},
        {"to_seq", segment.to_seq},
        {"consilium_history", items}
    }.dump()});
    Json schema = {
        {"type", "object"},
        {"properties", {
            {"keep", {{"type", "boolean"}}},
            {"title", {{"type", "string"}}},
            {"summary", {{"type", "string"}}},
            {"events", {{"type", "array"}, {"items", {{"type", "string"}}}}}
        }},
        {"required", Json::array({"keep", "title", "summary", "events"})},
        {"additionalProperties", false}
    };
    chat.tools.push_back({"compress_episode",
                          "Saring dan kompresi segmen history Consilium menjadi satu episode ringkas.",
                          schema.dump()});
}

CompressedEpisode parse_compress_result(const std::string& raw) {
    auto obj = parse_tool_call_envelope(raw);
    if (!obj.contains("name") || obj["name"] != "compress_episode" ||
        !obj.contains("arguments") || !obj["arguments"].is_object()) {
        throw std::runtime_error("Respons compress_episode tidak valid.");
    }
    const auto& args = obj["arguments"];
    if (!args.contains("keep") || !args["keep"].is_boolean()) {
        throw std::runtime_error("Field keep pada compress_episode tidak valid.");
    }
    CompressedEpisode out;
    out.keep = args["keep"].get<bool>();
    if (!out.keep) return out;
    if (!args.contains("title") || !valid_text(args["title"]) ||
        !args.contains("summary") || !valid_text(args["summary"]) ||
        !args.contains("events") || !args["events"].is_array()) {
        throw std::runtime_error("Isi episode terkompresi tidak valid.");
    }
    out.title = args["title"].get<std::string>();
    out.summary = args["summary"].get<std::string>();
    for (const auto& e : args["events"]) {
        if (!valid_text(e)) throw std::runtime_error("Event episode tidak valid.");
        out.events.push_back(e.get<std::string>());
        if (out.events.size() >= 12) break;
    }
    return out;
}

void configure_associate(machina::ChatInput& chat, const EpisodeEntry& episode,
                         const std::vector<memoria::MemoryRecord>& candidates,
                         bool allow_recall) {
    chat.messages.push_back({"system",
        "Tugas internal privat konsolidasi memori (Episode -> Atomic). "
        "Ekstrak catatan atomik dari episode terkompresi dan asosiasikan dengan catatan atomic yang sudah ada "
        "(related_to, supports, depends_on, contradicts, atau supersede jika meralat catatan lama). "
        "Gunakan epistemic='user_fact' hanya untuk pernyataan langsung pengguna, atau 'hypothesis' untuk dugaan. "
        "Setel interlocutor=true jika item berisi nama/identitas lawan bicara. "
        "Jika tidak ada pengetahuan atomik yang perlu disimpan, panggil commit_atomic dengan items=[]. "
        "Panggil tepat satu fungsi."});
    Json existing = Json::array();
    for (const auto& rec : candidates) {
        existing.push_back({
            {"id", rec.system.memory_id},
            {"template", rec.system.template_id},
            {"text", rec.llm_content.value("text", std::string())}
        });
    }
    chat.messages.push_back({"user", Json{
        {"episode_id", episode.episode_id},
        {"title", episode.title},
        {"summary", episode.summary},
        {"events", episode.events},
        {"existing_atomics", existing}
    }.dump()});
    if (allow_recall) {
        Json rschema = {
            {"type", "object"},
            {"properties", {{"query", {{"type", "string"}}}}},
            {"required", Json::array({"query"})},
            {"additionalProperties", false}
        };
        chat.tools.push_back({"recall", "Cari catatan atomic lama untuk diasosiasikan.", rschema.dump()});
    }
    Json link_schema = {
        {"type", "object"},
        {"properties", {
            {"target_id", {{"type", "string"}}},
            {"relation", {{"type", "string"}, {"enum", Json::array({"related_to", "supports", "depends_on", "contradicts"})}}}
        }},
        {"required", Json::array({"target_id", "relation"})},
        {"additionalProperties", false}
    };
    Json item_schema = {
        {"type", "object"},
        {"properties", {
            {"template", {{"type", "string"}, {"enum", Json::array({"atomic.fact", "atomic.preference", "atomic.decision", "atomic.state", "atomic.procedure"})}}},
            {"text", {{"type", "string"}}},
            {"epistemic", {{"type", "string"}, {"enum", Json::array({"user_fact", "hypothesis"})}}},
            {"action", {{"type", "string"}, {"enum", Json::array({"add", "supersede"})}}},
            {"target_id", {{"type", "string"}}},
            {"interlocutor", {{"type", "boolean"}}},
            {"links", {{"type", "array"}, {"items", link_schema}}}
        }},
        {"required", Json::array({"template", "text"})},
        {"additionalProperties", false}
    };
    Json cschema = {
        {"type", "object"},
        {"properties", {{"items", {{"type", "array"}, {"items", item_schema}}}}},
        {"required", Json::array({"items"})},
        {"additionalProperties", false}
    };
    chat.tools.push_back({"commit_atomic",
                          "Simpan item atomic terstruktur dan tautan asosiasinya.",
                          cschema.dump()});
}

AssociateCall parse_associate_call(const std::string& raw) {
    auto obj = parse_tool_call_envelope(raw);
    if (!obj.contains("name") || !obj["name"].is_string() ||
        !obj.contains("arguments") || !obj["arguments"].is_object()) {
        throw std::runtime_error("Respons asosiasi atomic tidak valid.");
    }
    AssociateCall out;
    out.name = obj["name"].get<std::string>();
    const auto& args = obj["arguments"];
    if (out.name == "recall") {
        if (!args.contains("query") || !valid_text(args["query"]))
            throw std::runtime_error("Query recall asosiasi tidak valid.");
        out.recall_query = args["query"].get<std::string>();
        return out;
    }
    if (out.name != "commit_atomic" || !args.contains("items") || !args["items"].is_array()) {
        throw std::runtime_error("Fungsi asosiasi atomic tidak dikenali.");
    }
    static const std::set<std::string> allowed_templates = {
        "atomic.fact", "atomic.preference", "atomic.decision", "atomic.state", "atomic.procedure"
    };
    for (const auto& item : args["items"]) {
        if (!item.is_object() || !item.contains("template") || !item["template"].is_string() ||
            !allowed_templates.count(item["template"].get<std::string>()) ||
            !item.contains("text") || !valid_text(item["text"])) {
            throw std::runtime_error("Item atomic tidak valid.");
        }
        AtomicItemSpec spec;
        spec.template_id = item["template"].get<std::string>();
        spec.text = item["text"].get<std::string>();
        spec.epistemic = item.value("epistemic", std::string("user_fact"));
        if (spec.epistemic != "user_fact" && spec.epistemic != "hypothesis")
            throw std::runtime_error("Epistemic atomic tidak valid.");
        spec.action = item.value("action", std::string("add"));
        if (spec.action != "add" && spec.action != "supersede")
            throw std::runtime_error("Action atomic tidak valid.");
        spec.target_id = item.value("target_id", std::string());
        if (spec.action == "supersede" && spec.target_id.empty())
            throw std::runtime_error("Action supersede memerlukan target_id.");
        spec.interlocutor = item.value("interlocutor", false);
        if (item.contains("links")) {
            if (!item["links"].is_array()) throw std::runtime_error("Field links harus array.");
            for (const auto& lk : item["links"]) {
                if (!lk.is_object() || !lk.contains("target_id") || !valid_text(lk["target_id"]) ||
                    !lk.contains("relation") || !lk["relation"].is_string())
                    throw std::runtime_error("Tautan asosiasi tidak valid.");
                AtomicLinkSpec lspec;
                lspec.target_id = lk["target_id"].get<std::string>();
                if (!parse_link_relation(lk["relation"].get<std::string>(), lspec.relation))
                    throw std::runtime_error("Jenis relasi asosiasi tidak valid.");
                spec.links.push_back(std::move(lspec));
            }
        }
        out.items.push_back(std::move(spec));
        if (out.items.size() >= 8) break;
    }
    return out;
}

} // namespace consolidation
} // namespace simulacrum::agent
