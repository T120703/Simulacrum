#include "memory_pipeline.hpp"
#include <sqlite3.h>
#include <algorithm>
#include <cctype>
#include <filesystem>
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

std::string lower_ascii(const std::string& text) {
    std::string out = text;
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::set<std::string> tokenize_content(const std::string& text) {
    static const std::set<std::string> stopwords = {
        "apa", "apakah", "berapa", "siapa", "kapan", "dimana", "kemana", "kenapa",
        "mengapa", "bagaimana", "gimana", "yang", "dan", "atau", "dari", "untuk",
        "dengan", "pada", "ini", "itu", "saya", "aku", "kamu", "anda", "dia",
        "kita", "kami", "ada", "adalah", "tidak", "bukan", "sudah", "belum",
        "akan", "bisa", "boleh", "tolong", "ya", "iya", "the", "and", "for",
        "with", "from", "what", "who", "when", "where", "why", "how", "are",
        "was", "were", "have", "has", "had", "this", "that", "you", "your"
    };
    std::set<std::string> tokens;
    std::string cur;
    auto flush = [&]() {
        if (cur.size() >= 3 && !stopwords.count(cur)) tokens.insert(cur);
        cur.clear();
    };
    for (unsigned char c : text) {
        if (std::isalnum(c) || c == '_' || c == '-') cur.push_back(static_cast<char>(std::tolower(c)));
        else flush();
    }
    flush();
    return tokens;
}

double lexical_overlap(const std::set<std::string>& query_tokens, const std::string& candidate) {
    if (query_tokens.empty()) return 0.0;
    const auto cand_tokens = tokenize_content(candidate);
    if (cand_tokens.empty()) return 0.0;
    size_t matched = 0;
    for (const auto& t : query_tokens) {
        if (cand_tokens.count(t)) ++matched;
    }
    if (matched == 0) return 0.0;
    return static_cast<double>(matched) / static_cast<double>(query_tokens.size());
}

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
    sql_exec(db_,
        "CREATE TABLE IF NOT EXISTS session_history ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  session_id TEXT NOT NULL,"
        "  turn_no INTEGER NOT NULL,"
        "  event_id TEXT NOT NULL UNIQUE,"
        "  timestamp_ms INTEGER NOT NULL,"
        "  user_text TEXT NOT NULL,"
        "  speaker_text TEXT NOT NULL,"
        "  status TEXT NOT NULL DEFAULT 'active'"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_sh_session_status ON session_history(session_id, status, turn_no);"
        "CREATE TABLE IF NOT EXISTS episode_ledger ("
        "  episode_id TEXT PRIMARY KEY,"
        "  session_id TEXT NOT NULL,"
        "  from_turn INTEGER NOT NULL,"
        "  to_turn INTEGER NOT NULL,"
        "  created_at_ms INTEGER NOT NULL,"
        "  state TEXT NOT NULL DEFAULT 'unassociated',"
        "  title TEXT NOT NULL,"
        "  summary TEXT NOT NULL,"
        "  events_json TEXT NOT NULL"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_ep_state_time ON episode_ledger(state, created_at_ms);");
}

MemoryLedger::~MemoryLedger() {
    if (db_) sqlite3_close(db_);
}

void MemoryLedger::append_history(const std::string& session_id, uint64_t turn_no,
                                  const std::string& event_id, int64_t timestamp_ms,
                                  const std::string& user_text, const std::string& speaker_text) {
    std::lock_guard lock(mutex_);
    Stmt s(db_, "INSERT OR IGNORE INTO session_history"
                "(session_id,turn_no,event_id,timestamp_ms,user_text,speaker_text,status) "
                "VALUES(?,?,?,?,?,?,'active')");
    s.bind_text(1, session_id);
    s.bind_i64(2, static_cast<int64_t>(turn_no));
    s.bind_text(3, event_id);
    s.bind_i64(4, timestamp_ms);
    s.bind_text(5, user_text);
    s.bind_text(6, speaker_text);
    s.step_row();
}

bool MemoryLedger::mark_segment_pending(const std::string& session_id, size_t segment_turns) {
    if (segment_turns == 0) return false;
    std::lock_guard lock(mutex_);
    Stmt cnt(db_, "SELECT COUNT(*) FROM session_history WHERE session_id=? AND status='active'");
    cnt.bind_text(1, session_id);
    int64_t n = 0;
    if (cnt.step_row()) n = sqlite3_column_int64(cnt.s, 0);
    if (n < static_cast<int64_t>(segment_turns)) return false;
    Stmt upd(db_, "UPDATE session_history SET status='pending_compress' "
                  "WHERE id IN (SELECT id FROM session_history WHERE session_id=? AND status='active' "
                  "ORDER BY turn_no ASC LIMIT ?)");
    upd.bind_text(1, session_id);
    upd.bind_i64(2, static_cast<int64_t>(segment_turns));
    upd.step_row();
    return sqlite3_changes(db_) > 0;
}

bool MemoryLedger::close_session(const std::string& session_id) {
    if (session_id.empty()) return false;
    std::lock_guard lock(mutex_);
    Stmt upd(db_, "UPDATE session_history SET status='pending_compress' "
                  "WHERE session_id=? AND status='active'");
    upd.bind_text(1, session_id);
    upd.step_row();
    return sqlite3_changes(db_) > 0;
}

bool MemoryLedger::recover_stale_sessions(const std::string& current_session) {
    std::lock_guard lock(mutex_);
    Stmt upd(db_, "UPDATE session_history SET status='pending_compress' "
                  "WHERE session_id!=? AND status='active'");
    upd.bind_text(1, current_session);
    upd.step_row();
    return sqlite3_changes(db_) > 0;
}

std::optional<HistorySegment> MemoryLedger::next_pending_segment() const {
    std::lock_guard lock(mutex_);
    Stmt first(db_, "SELECT session_id FROM session_history WHERE status='pending_compress' "
                    "ORDER BY id ASC LIMIT 1");
    if (!first.step_row()) return std::nullopt;
    HistorySegment seg;
    seg.session_id = first.col_text(0);
    Stmt rows(db_, "SELECT id,turn_no,event_id,timestamp_ms,user_text,speaker_text "
                   "FROM session_history WHERE session_id=? AND status='pending_compress' "
                   "ORDER BY turn_no ASC, id ASC LIMIT 12");
    rows.bind_text(1, seg.session_id);
    while (rows.step_row()) {
        HistoryRow r;
        r.id = sqlite3_column_int64(rows.s, 0);
        r.session_id = seg.session_id;
        r.turn_no = static_cast<uint64_t>(sqlite3_column_int64(rows.s, 1));
        r.event_id = rows.col_text(2);
        r.timestamp_ms = sqlite3_column_int64(rows.s, 3);
        r.user_text = rows.col_text(4);
        r.speaker_text = rows.col_text(5);
        if (seg.rows.empty()) seg.from_turn = r.turn_no;
        seg.to_turn = r.turn_no;
        seg.rows.push_back(std::move(r));
    }
    if (seg.rows.empty()) return std::nullopt;
    return seg;
}

void MemoryLedger::mark_history_compressed(const std::vector<int64_t>& row_ids) {
    if (row_ids.empty()) return;
    std::lock_guard lock(mutex_);
    sql_exec(db_, "BEGIN IMMEDIATE;");
    try {
        Stmt upd(db_, "UPDATE session_history SET status='compressed' WHERE id=?");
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

std::vector<contextus::Entry> MemoryLedger::search_history(const std::string& session_id,
                                                           const std::string& query,
                                                           size_t max_hits) const {
    const auto qtokens = tokenize_content(query);
    if (qtokens.empty() || max_hits == 0) return {};
    std::lock_guard lock(mutex_);
    Stmt q(db_, "SELECT event_id,turn_no,user_text FROM session_history "
                "WHERE session_id=? ORDER BY turn_no DESC, id DESC");
    q.bind_text(1, session_id);
    struct Hit { double score; uint64_t turn; std::string id; std::string text; };
    std::vector<Hit> hits;
    while (q.step_row()) {
        const auto id = q.col_text(0);
        const auto turn = static_cast<uint64_t>(sqlite3_column_int64(q.s, 1));
        const auto user_text = q.col_text(2);
        const double sc = lexical_overlap(qtokens, user_text);
        if (sc >= 0.34) hits.push_back({sc, turn, id, user_text});
    }
    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.turn > b.turn;
    });
    std::vector<contextus::Entry> out;
    for (const auto& h : hits) {
        const std::string content = "[Riwayat sesi ini] " + h.text;
        out.push_back({"hist:" + h.id, {}, content, content.size() + 32, -int(out.size())});
        if (out.size() >= max_hits) break;
    }
    return out;
}

void MemoryLedger::record_episode(const EpisodeEntry& ep) {
    std::lock_guard lock(mutex_);
    Stmt s(db_, "INSERT OR REPLACE INTO episode_ledger"
                "(episode_id,session_id,from_turn,to_turn,created_at_ms,state,title,summary,events_json) "
                "VALUES(?,?,?,?,?,?,?,?,?)");
    s.bind_text(1, ep.episode_id);
    s.bind_text(2, ep.session_id);
    s.bind_i64(3, static_cast<int64_t>(ep.from_turn));
    s.bind_i64(4, static_cast<int64_t>(ep.to_turn));
    s.bind_i64(5, ep.created_at_ms);
    s.bind_text(6, ep.state.empty() ? "unassociated" : ep.state);
    s.bind_text(7, ep.title);
    s.bind_text(8, ep.summary);
    s.bind_text(9, Json(ep.events).dump());
    s.step_row();
}

std::string MemoryLedger::latest_episode_id() const {
    std::lock_guard lock(mutex_);
    Stmt q(db_, "SELECT episode_id FROM episode_ledger ORDER BY created_at_ms DESC, rowid DESC LIMIT 1");
    return q.step_row() ? q.col_text(0) : "";
}

std::optional<EpisodeEntry> MemoryLedger::next_unassociated_episode() const {
    std::lock_guard lock(mutex_);
    Stmt q(db_, "SELECT episode_id,session_id,from_turn,to_turn,created_at_ms,state,title,summary,events_json "
                "FROM episode_ledger WHERE state='unassociated' ORDER BY created_at_ms ASC, rowid ASC LIMIT 1");
    if (!q.step_row()) return std::nullopt;
    EpisodeEntry ep;
    ep.episode_id = q.col_text(0);
    ep.session_id = q.col_text(1);
    ep.from_turn = static_cast<uint64_t>(sqlite3_column_int64(q.s, 2));
    ep.to_turn = static_cast<uint64_t>(sqlite3_column_int64(q.s, 3));
    ep.created_at_ms = sqlite3_column_int64(q.s, 4);
    ep.state = q.col_text(5);
    ep.title = q.col_text(6);
    ep.summary = q.col_text(7);
    auto ev = Json::parse(q.col_text(8), nullptr, false);
    if (ev.is_array()) {
        for (const auto& item : ev) if (item.is_string()) ep.events.push_back(item.get<std::string>());
    }
    return ep;
}

void MemoryLedger::mark_episode_state(const std::string& episode_id, const std::string& state) {
    std::lock_guard lock(mutex_);
    Stmt upd(db_, "UPDATE episode_ledger SET state=? WHERE episode_id=?");
    upd.bind_text(1, state);
    upd.bind_text(2, episode_id);
    upd.step_row();
}

std::vector<std::string> MemoryLedger::episodes_exceeding_limit(size_t max_active) const {
    std::lock_guard lock(mutex_);
    Stmt cnt(db_, "SELECT COUNT(*) FROM episode_ledger WHERE state IN ('unassociated','associated')");
    int64_t total = cnt.step_row() ? sqlite3_column_int64(cnt.s, 0) : 0;
    if (total <= static_cast<int64_t>(max_active)) return {};
    const int64_t excess = total - static_cast<int64_t>(max_active);
    // Prefer archiving already-associated episodes first, oldest first.
    Stmt sel(db_, "SELECT episode_id FROM episode_ledger "
                  "WHERE state IN ('unassociated','associated') "
                  "ORDER BY CASE state WHEN 'associated' THEN 0 ELSE 1 END ASC, "
                  "created_at_ms ASC, rowid ASC LIMIT ?");
    sel.bind_i64(1, excess);
    std::vector<std::string> ids;
    while (sel.step_row()) ids.push_back(sel.col_text(0));
    return ids;
}

std::vector<contextus::Entry> MemoryLedger::search_episodes(const std::string& query,
                                                            size_t max_hits) const {
    const auto qtokens = tokenize_content(query);
    if (qtokens.empty() || max_hits == 0) return {};
    std::lock_guard lock(mutex_);
    Stmt q(db_, "SELECT episode_id,created_at_ms,title,summary,events_json "
                "FROM episode_ledger WHERE state IN ('unassociated','associated') "
                "ORDER BY created_at_ms DESC, rowid DESC");
    struct Hit { double score; int64_t ts; std::string id; std::string text; };
    std::vector<Hit> hits;
    while (q.step_row()) {
        const auto id = q.col_text(0);
        const auto ts = sqlite3_column_int64(q.s, 1);
        const auto title = q.col_text(2);
        const auto summary = q.col_text(3);
        std::string combined = title + ": " + summary;
        auto ev = Json::parse(q.col_text(4), nullptr, false);
        if (ev.is_array()) {
            for (const auto& item : ev)
                if (item.is_string() && !item.get<std::string>().empty())
                    combined += " | " + item.get<std::string>();
        }
        const double sc = lexical_overlap(qtokens, combined);
        if (sc >= 0.34) hits.push_back({sc, ts, id, combined});
    }
    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.ts > b.ts;
    });
    std::vector<contextus::Entry> out;
    for (const auto& h : hits) {
        const std::string content = "[Episode] " + h.text;
        out.push_back({"ep:" + h.id, {}, content, content.size() + 32, -int(out.size())});
        if (out.size() >= max_hits) break;
    }
    return out;
}

size_t MemoryLedger::active_episode_count() const {
    std::lock_guard lock(mutex_);
    Stmt cnt(db_, "SELECT COUNT(*) FROM episode_ledger WHERE state IN ('unassociated','associated')");
    return cnt.step_row() ? static_cast<size_t>(sqlite3_column_int64(cnt.s, 0)) : 0;
}

LedgerStats MemoryLedger::stats() const {
    std::lock_guard lock(mutex_);
    LedgerStats st;
    auto count_sql = [&](const char* q) -> size_t {
        Stmt s(db_, q);
        return s.step_row() ? static_cast<size_t>(sqlite3_column_int64(s.s, 0)) : 0;
    };
    st.active_history = count_sql("SELECT COUNT(*) FROM session_history WHERE status='active'");
    st.pending_history = count_sql("SELECT COUNT(*) FROM session_history WHERE status='pending_compress'");
    st.unassociated_episodes = count_sql("SELECT COUNT(*) FROM episode_ledger WHERE state='unassociated'");
    st.associated_episodes = count_sql("SELECT COUNT(*) FROM episode_ledger WHERE state='associated'");
    st.archived_episodes = count_sql("SELECT COUNT(*) FROM episode_ledger WHERE state='archived'");
    return st;
}

namespace consolidation {

void configure_compress(machina::ChatInput& chat, const HistorySegment& segment) {
    chat.messages.push_back({"system",
        "Tugas internal privat konsolidasi memori (History -> Episode). "
        "Saring basa-basi kosong dan kompresi catatan sesi berikut menjadi ringkasan episodik padat. "
        "Hanya ambil fakta, preferensi, keputusan, status, atau identitas yang benar-benar diucapkan pengguna. "
        "Jangan menambah atau mengarang informasi yang tidak ada. "
        "Panggil tepat satu fungsi compress_episode."});
    Json turns = Json::array();
    for (const auto& r : segment.rows) {
        turns.push_back({{"turn", r.turn_no}, {"user", r.user_text}, {"speaker", r.speaker_text}});
    }
    chat.messages.push_back({"user", Json{
        {"session", segment.session_id},
        {"from_turn", segment.from_turn},
        {"to_turn", segment.to_turn},
        {"history", turns}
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
                          "Saring dan kompresi segmen history menjadi satu episode ringkas.",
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
