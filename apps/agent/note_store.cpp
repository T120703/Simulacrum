#include "note_store.hpp"
#include "agent_roles.hpp"
#include "memory_retriever.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <set>
#include <sqlite3.h>
#include <stdexcept>

namespace simulacrum::agent {
namespace {
using Json = nlohmann::json;

int64_t wall_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string trim_ws(const std::string& s) {
    const auto l = s.find_first_not_of(" \t\r\n");
    if (l == std::string::npos) return {};
    const auto r = s.find_last_not_of(" \t\r\n");
    return s.substr(l, r - l + 1);
}

std::string normalize_note_newlines(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '\\' && i + 1 < raw.size()) {
            if (raw[i + 1] == 'r' && i + 3 < raw.size() && raw[i + 2] == '\\' && raw[i + 3] == 'n') {
                out.push_back('\n');
                i += 3;
                continue;
            }
            if (raw[i + 1] == 'n') {
                out.push_back('\n');
                ++i;
                continue;
            }
        }
        if (raw[i] == '\r') {
            if (i + 1 < raw.size() && raw[i + 1] == '\n') continue;
            out.push_back('\n');
            continue;
        }
        out.push_back(raw[i]);
    }
    return trim_ws(out);
}

std::string to_lower_copy(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string derive_title(const std::string& title, const std::string& content) {
    const std::string clean_title = trim_ws(title);
    if (!clean_title.empty()) return truncate_utf8_safe(clean_title, 120);
    const std::string clean_body = trim_ws(content);
    const auto nl = clean_body.find('\n');
    const std::string first_line = (nl == std::string::npos) ? clean_body : clean_body.substr(0, nl);
    return first_line.empty() ? std::string("Catatan Tanpa Judul") : truncate_utf8_safe(first_line, 72);
}

std::string vec_to_json(const std::vector<std::string>& items) {
    Json arr = Json::array();
    std::set<std::string> seen;
    for (const auto& s : items) {
        const auto t = trim_ws(s);
        if (!t.empty() && seen.insert(t).second) arr.push_back(t);
    }
    return arr.dump();
}

std::vector<std::string> json_to_vec(const std::string& raw) {
    std::vector<std::string> out;
    if (raw.empty()) return out;
    try {
        const auto j = Json::parse(raw);
        if (j.is_array()) {
            for (const auto& item : j) {
                if (item.is_string() && !item.get<std::string>().empty()) {
                    out.push_back(item.get<std::string>());
                }
            }
        }
    } catch (...) {}
    return out;
}

std::string join_tags(const std::vector<std::string>& tags) {
    std::string out;
    for (const auto& t : tags) {
        if (!out.empty()) out.push_back(' ');
        out += t;
    }
    return out;
}

bool has_tag_ci(const std::vector<std::string>& tags, const std::string& needle) {
    if (needle.empty()) return true;
    const auto low = to_lower_copy(trim_ws(needle));
    for (const auto& t : tags) {
        if (to_lower_copy(t) == low) return true;
    }
    return false;
}

std::vector<std::string> tokenize_query(const std::string& query) {
    std::vector<std::string> terms;
    std::set<std::string> seen;
    size_t i = 0;
    while (i < query.size()) {
        while (i < query.size() && !(std::isalnum(static_cast<unsigned char>(query[i])) ||
                                     static_cast<unsigned char>(query[i]) >= 0x80 ||
                                     query[i] == '-' || query[i] == '.')) {
            ++i;
        }
        const size_t start = i;
        while (i < query.size() && (std::isalnum(static_cast<unsigned char>(query[i])) ||
                                    static_cast<unsigned char>(query[i]) >= 0x80 ||
                                    query[i] == '-' || query[i] == '.')) {
            ++i;
        }
        if (i - start >= 2) {
            auto tok = to_lower_copy(query.substr(start, i - start));
            if (seen.insert(tok).second) terms.push_back(std::move(tok));
        }
    }
    return terms;
}

size_t utf8_advance(const std::string& s, size_t pos) {
    while (pos < s.size() && (static_cast<unsigned char>(s[pos]) & 0xC0) == 0x80) ++pos;
    return pos;
}

size_t utf8_retreat(const std::string& s, size_t pos) {
    if (pos > s.size()) pos = s.size();
    while (pos > 0 && (static_cast<unsigned char>(s[pos]) & 0xC0) == 0x80) --pos;
    return pos;
}

void exec_sql(sqlite3* db, const char* sql) {
    char* err = nullptr;
    const int rc = sqlite3_exec(db, sql, nullptr, nullptr, &err);
    if (rc != SQLITE_OK) {
        std::string msg = err ? err : sqlite3_errmsg(db);
        if (err) sqlite3_free(err);
        throw std::runtime_error("NoteStore SQL error: " + msg);
    }
}

std::string col_text(sqlite3_stmt* st, int idx) {
    const auto* p = sqlite3_column_text(st, idx);
    return p ? reinterpret_cast<const char*>(p) : std::string();
}
} // namespace

NoteStore::NoteStore(const std::string& db_path) {
    const auto parent = std::filesystem::path(db_path).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent);
    if (sqlite3_open_v2(db_path.c_str(), &db_,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        nullptr) != SQLITE_OK) {
        std::string msg = db_ ? sqlite3_errmsg(db_) : "cannot open notes.sqlite";
        if (db_) { sqlite3_close(db_); db_ = nullptr; }
        throw std::runtime_error("NoteStore open failed: " + msg);
    }
    sqlite3_busy_timeout(db_, 3000);
    exec_sql(db_, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;");
    init_schema();
}

NoteStore::~NoteStore() {
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

void NoteStore::init_schema() {
    exec_sql(db_, R"SQL(
        CREATE TABLE IF NOT EXISTS note_meta (
            key TEXT PRIMARY KEY,
            value TEXT NOT NULL
        );
        CREATE TABLE IF NOT EXISTS notes (
            note_id TEXT PRIMARY KEY,
            title TEXT NOT NULL,
            content TEXT NOT NULL,
            tags TEXT NOT NULL,
            source_refs TEXT NOT NULL,
            created_at_ms INTEGER NOT NULL,
            updated_at_ms INTEGER NOT NULL
        );
        CREATE INDEX IF NOT EXISTS idx_notes_updated ON notes(updated_at_ms DESC);
    )SQL");
}

std::string NoteStore::next_note_id_locked() {
    int64_t seq = 0;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT value FROM note_meta WHERE key='next_seq'", -1, &st, nullptr) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) {
            try { seq = std::stoll(col_text(st, 0)); } catch (...) { seq = 0; }
        }
        sqlite3_finalize(st);
    }
    ++seq;
    if (sqlite3_prepare_v2(db_,
            "INSERT INTO note_meta(key, value) VALUES('next_seq', ?) "
            "ON CONFLICT(key) DO UPDATE SET value=excluded.value",
            -1, &st, nullptr) == SQLITE_OK) {
        const auto s = std::to_string(seq);
        sqlite3_bind_text(st, 1, s.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(st);
        sqlite3_finalize(st);
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "N-%06lld", static_cast<long long>(seq));
    return buf;
}

NoteRecord NoteStore::create(const std::string& title,
                             const std::string& content,
                             const std::vector<std::string>& tags,
                             const std::vector<std::string>& source_refs,
                             int64_t now_ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    NoteRecord rec;
    rec.note_id = next_note_id_locked();
    rec.content = normalize_note_newlines(content);
    rec.title = derive_title(title, rec.content);
    rec.tags = tags;
    rec.source_refs = source_refs;
    rec.created_at_ms = now_ms > 0 ? now_ms : wall_now_ms();
    rec.updated_at_ms = rec.created_at_ms;

    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_,
            "INSERT INTO notes(note_id, title, content, tags, source_refs, created_at_ms, updated_at_ms) "
            "VALUES(?, ?, ?, ?, ?, ?, ?)",
            -1, &st, nullptr) != SQLITE_OK) {
        throw std::runtime_error("NoteStore insert prepare failed");
    }
    const auto tags_j = vec_to_json(rec.tags);
    const auto refs_j = vec_to_json(rec.source_refs);
    sqlite3_bind_text(st, 1, rec.note_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, rec.title.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, rec.content.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 4, tags_j.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 5, refs_j.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 6, rec.created_at_ms);
    sqlite3_bind_int64(st, 7, rec.updated_at_ms);
    const int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) throw std::runtime_error("NoteStore insert failed");
    return rec;
}

std::optional<NoteRecord> NoteStore::update(const std::string& note_id,
                                            const std::string& content,
                                            const std::string& mode,
                                            const std::optional<std::string>& title,
                                            const std::optional<std::vector<std::string>>& tags,
                                            const std::optional<std::vector<std::string>>& source_refs,
                                            int64_t now_ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_,
            "SELECT note_id, title, content, tags, source_refs, created_at_ms, updated_at_ms "
            "FROM notes WHERE note_id=?",
            -1, &st, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    sqlite3_bind_text(st, 1, note_id.c_str(), -1, SQLITE_TRANSIENT);
    std::optional<NoteRecord> existing;
    if (sqlite3_step(st) == SQLITE_ROW) {
        NoteRecord r;
        r.note_id = col_text(st, 0);
        r.title = col_text(st, 1);
        r.content = col_text(st, 2);
        r.tags = json_to_vec(col_text(st, 3));
        r.source_refs = json_to_vec(col_text(st, 4));
        r.created_at_ms = sqlite3_column_int64(st, 5);
        r.updated_at_ms = sqlite3_column_int64(st, 6);
        existing = std::move(r);
    }
    sqlite3_finalize(st);
    if (!existing) return std::nullopt;

    const std::string clean_new = normalize_note_newlines(content);
    if (mode == "append") {
        if (!clean_new.empty()) {
            if (!existing->content.empty()) existing->content += "\n\n";
            existing->content += clean_new;
        }
    } else {
        existing->content = clean_new;
    }
    if (title && !trim_ws(*title).empty()) {
        existing->title = truncate_utf8_safe(trim_ws(*title), 120);
    }
    if (tags) existing->tags = *tags;
    if (source_refs) {
        if (mode == "append") {
            std::set<std::string> merged(existing->source_refs.begin(), existing->source_refs.end());
            for (const auto& ref : *source_refs) {
                if (merged.insert(ref).second) existing->source_refs.push_back(ref);
            }
        } else {
            existing->source_refs = *source_refs;
        }
    }
    existing->updated_at_ms = now_ms > 0 ? now_ms : wall_now_ms();

    if (sqlite3_prepare_v2(db_,
            "UPDATE notes SET title=?, content=?, tags=?, source_refs=?, updated_at_ms=? WHERE note_id=?",
            -1, &st, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    const auto tags_j = vec_to_json(existing->tags);
    const auto refs_j = vec_to_json(existing->source_refs);
    sqlite3_bind_text(st, 1, existing->title.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, existing->content.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, tags_j.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 4, refs_j.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 5, existing->updated_at_ms);
    sqlite3_bind_text(st, 6, existing->note_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_step(st);
    sqlite3_finalize(st);
    return existing;
}

std::optional<NoteRecord> NoteStore::get(const std::string& note_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_,
            "SELECT note_id, title, content, tags, source_refs, created_at_ms, updated_at_ms "
            "FROM notes WHERE note_id=?",
            -1, &st, nullptr) != SQLITE_OK) {
        return std::nullopt;
    }
    sqlite3_bind_text(st, 1, note_id.c_str(), -1, SQLITE_TRANSIENT);
    std::optional<NoteRecord> out;
    if (sqlite3_step(st) == SQLITE_ROW) {
        NoteRecord r;
        r.note_id = col_text(st, 0);
        r.title = col_text(st, 1);
        r.content = col_text(st, 2);
        r.tags = json_to_vec(col_text(st, 3));
        r.source_refs = json_to_vec(col_text(st, 4));
        r.created_at_ms = sqlite3_column_int64(st, 5);
        r.updated_at_ms = sqlite3_column_int64(st, 6);
        out = std::move(r);
    }
    sqlite3_finalize(st);
    return out;
}

bool NoteStore::remove(const std::string& note_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM notes WHERE note_id=?", -1, &st, nullptr) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(st, 1, note_id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_step(st);
    const int changed = sqlite3_changes(db_);
    sqlite3_finalize(st);
    return changed > 0;
}

std::vector<std::string> NoteStore::split_lines(const std::string& content) {
    std::vector<std::string> lines;
    if (content.empty()) return lines;
    size_t pos = 0;
    while (pos <= content.size()) {
        const auto nl = content.find('\n', pos);
        std::string line = (nl == std::string::npos)
            ? content.substr(pos)
            : content.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return lines;
}

std::string NoteStore::make_alias(const std::string& note_id,
                                  size_t start_line,
                                  size_t end_line,
                                  size_t total_lines) {
    if (note_id.empty()) return {};
    if (total_lines == 0 || start_line == 0) return "[[" + note_id + ":all]]";
    if (end_line < start_line) end_line = start_line;
    if (start_line == end_line) {
        return "[[" + note_id + ":L" + std::to_string(start_line) + "]]";
    }
    return "[[" + note_id + ":L" + std::to_string(start_line) + "-L" + std::to_string(end_line) + "]]";
}

std::vector<NoteSummary> NoteStore::list(size_t limit, const std::string& tag_filter) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<NoteSummary> out;
    const size_t cap = std::clamp<size_t>(limit, 1, 50);
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_,
            "SELECT note_id, title, tags, content, updated_at_ms "
            "FROM notes ORDER BY updated_at_ms DESC",
            -1, &st, nullptr) != SQLITE_OK) {
        return out;
    }
    while (sqlite3_step(st) == SQLITE_ROW && out.size() < cap) {
        auto tags = json_to_vec(col_text(st, 2));
        if (!has_tag_ci(tags, tag_filter)) continue;
        const std::string content = col_text(st, 3);
        const size_t lines = split_lines(content).size();
        NoteSummary s;
        s.note_id = col_text(st, 0);
        s.title = col_text(st, 1);
        s.tags = std::move(tags);
        s.total_chars = content.size();
        s.total_lines = lines;
        s.alias = make_alias(s.note_id, lines > 0 ? 1 : 0, lines, lines);
        s.updated_at_ms = sqlite3_column_int64(st, 4);
        out.push_back(std::move(s));
    }
    sqlite3_finalize(st);
    return out;
}

std::vector<NoteSearchHit> NoteStore::search(const std::string& query,
                                             const std::string& tag_filter,
                                             size_t max_hits,
                                             size_t snippet_chars) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<NoteSearchHit> out;
    const size_t cap = std::clamp<size_t>(max_hits, 1, 20);
    const size_t snip_cap = std::max<size_t>(80, snippet_chars);
    const std::string low_query = to_lower_copy(trim_ws(query));
    const auto terms = tokenize_query(query);
    if (low_query.empty() && tag_filter.empty()) return out;

    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_,
            "SELECT note_id, title, content, tags, updated_at_ms FROM notes ORDER BY updated_at_ms DESC",
            -1, &st, nullptr) != SQLITE_OK) {
        return out;
    }
    while (sqlite3_step(st) == SQLITE_ROW) {
        const std::string id = col_text(st, 0);
        const std::string title = col_text(st, 1);
        const std::string content = col_text(st, 2);
        auto tags = json_to_vec(col_text(st, 3));
        const int64_t updated_ms = sqlite3_column_int64(st, 4);
        if (!has_tag_ci(tags, tag_filter)) continue;

        const std::string low_title = to_lower_copy(title);
        const std::string low_content = to_lower_copy(content);
        const std::string low_tags = to_lower_copy(join_tags(tags));

        double score = 0.0;
        if (!low_query.empty()) {
            if (low_title.find(low_query) != std::string::npos) score += 2.5;
            if (low_content.find(low_query) != std::string::npos) score += 1.5;
            if (low_tags.find(low_query) != std::string::npos) score += 1.5;
            size_t matched_terms = 0;
            for (const auto& t : terms) {
                bool hit = false;
                if (low_title.find(t) != std::string::npos) { score += 1.2; hit = true; }
                if (low_tags.find(t) != std::string::npos) { score += 1.0; hit = true; }
                if (low_content.find(t) != std::string::npos) { score += 0.8; hit = true; }
                if (hit) ++matched_terms;
            }
            if (score <= 0.0) continue;
            if (!terms.empty()) {
                score *= (0.5 + 0.5 * static_cast<double>(matched_terms) / static_cast<double>(terms.size()));
            }
        } else {
            score = 1.0; // tag-only search
        }

        const size_t total_lines = split_lines(content).size();
        NoteSearchHit h;
        h.note_id = id;
        h.title = title;
        h.tags = std::move(tags);
        h.score = score;
        h.total_chars = content.size();
        h.total_lines = total_lines;
        h.alias = make_alias(id, total_lines > 0 ? 1 : 0, total_lines, total_lines);
        h.truncated = content.size() > snip_cap;
        h.snippet = h.truncated
            ? MemoryRetriever::extract_focused_excerpt(content, query, snip_cap)
            : content;
        h.updated_at_ms = updated_ms;
        out.push_back(std::move(h));
    }
    sqlite3_finalize(st);

    std::sort(out.begin(), out.end(), [](const NoteSearchHit& a, const NoteSearchHit& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.updated_at_ms > b.updated_at_ms;
    });
    if (out.size() > cap) out.resize(cap);
    return out;
}

std::optional<NoteReadResult> NoteStore::read_detail(const std::string& note_id,
                                                     const std::string& focus,
                                                     size_t offset,
                                                     size_t max_chars,
                                                     size_t start_line,
                                                     size_t end_line) const {
    auto rec = get(note_id);
    if (!rec) return std::nullopt;
    NoteReadResult out;
    out.note_id = rec->note_id;
    out.title = rec->title;
    out.tags = rec->tags;
    out.source_refs = rec->source_refs;
    out.total_chars = rec->content.size();
    out.updated_at_ms = rec->updated_at_ms;
    const size_t cap = std::max<size_t>(160, max_chars);

    const auto lines = split_lines(rec->content);
    out.total_lines = lines.size();
    if (lines.empty()) {
        out.start_line = 0;
        out.end_line = 0;
        out.alias = make_alias(rec->note_id, 0, 0, 0);
        return out;
    }

    auto emit_line_range = [&](size_t s_line, size_t e_line) {
        s_line = std::clamp<size_t>(s_line, 1, lines.size());
        e_line = (e_line == 0) ? lines.size() : std::clamp<size_t>(e_line, s_line, lines.size());
        std::string raw;
        std::string numbered;
        size_t actual_end = s_line;
        bool clipped = false;
        for (size_t ln = s_line; ln <= e_line; ++ln) {
            const std::string& text = lines[ln - 1];
            const std::string num_line = "L" + std::to_string(ln) + ": " + text;
            const size_t next_raw = raw.size() + (raw.empty() ? 0 : 1) + text.size();
            const size_t next_num = numbered.size() + (numbered.empty() ? 0 : 1) + num_line.size();
            if (ln > s_line && (next_raw > cap || next_num > cap + 64)) {
                clipped = true;
                break;
            }
            if (!raw.empty()) raw.push_back('\n');
            if (!numbered.empty()) numbered.push_back('\n');
            raw += text;
            numbered += num_line;
            actual_end = ln;
        }
        if (raw.size() > cap) {
            raw = truncate_utf8_safe(raw, cap);
            numbered = "L" + std::to_string(s_line) + ": " + raw;
            clipped = true;
        }
        out.start_line = s_line;
        out.end_line = actual_end;
        out.content = std::move(raw);
        out.numbered_content = std::move(numbered);
        out.alias = make_alias(rec->note_id, out.start_line, out.end_line, lines.size());
        out.has_more = clipped || (actual_end < lines.size());
    };

    if (start_line > 0) {
        emit_line_range(start_line, end_line);
        return out;
    }

    if (!trim_ws(focus).empty() && rec->content.size() > cap) {
        // Find the best line matching focus tokens, then emit a numbered line window around it.
        const auto terms = tokenize_query(focus);
        const std::string low_focus = to_lower_copy(trim_ws(focus));
        size_t best_line = 1;
        double best_score = -1.0;
        for (size_t idx = 0; idx < lines.size(); ++idx) {
            const std::string low = to_lower_copy(lines[idx]);
            double sc = 0.0;
            if (!low_focus.empty() && low.find(low_focus) != std::string::npos) sc += 5.0;
            for (const auto& t : terms) {
                if (low.find(t) != std::string::npos) sc += 1.0;
            }
            if (sc > best_score) {
                best_score = sc;
                best_line = idx + 1;
            }
        }
        if (best_score <= 0.0) {
            out.start_line = 1;
            out.end_line = 1;
            out.content = MemoryRetriever::extract_focused_excerpt(rec->content, focus, cap);
            out.numbered_content = "L1: " + out.content;
            out.alias = make_alias(rec->note_id, 1, lines.size(), lines.size());
            out.has_more = true;
            return out;
        }
        if (lines[best_line - 1].size() > cap) {
            out.start_line = best_line;
            out.end_line = best_line;
            out.content = MemoryRetriever::extract_focused_excerpt(lines[best_line - 1], focus, cap);
            out.numbered_content = "L" + std::to_string(best_line) + ": " + out.content;
            out.alias = make_alias(rec->note_id, best_line, best_line, lines.size());
            out.has_more = true;
            return out;
        }
        size_t s_line = best_line;
        if (best_line > 1 && lines[best_line - 2].size() + lines[best_line - 1].size() + 16 <= cap) {
            s_line = best_line - 1;
        }
        emit_line_range(s_line, lines.size());
        return out;
    }

    if (offset > 0) {
        size_t start = std::min(offset, rec->content.size());
        start = utf8_advance(rec->content, start);
        size_t end = std::min(rec->content.size(), start + cap);
        end = utf8_retreat(rec->content, end);
        if (end < start) end = start;
        out.offset = start;
        out.next_offset = end;
        out.has_more = end < rec->content.size();
        out.content = rec->content.substr(start, end - start);
        // Compute 1-based line range corresponding to [start, end)
        size_t s_line = 1 + static_cast<size_t>(std::count(rec->content.begin(), rec->content.begin() + static_cast<std::ptrdiff_t>(start), '\n'));
        size_t e_line = s_line + static_cast<size_t>(std::count(out.content.begin(), out.content.end(), '\n'));
        out.start_line = s_line;
        out.end_line = std::min(lines.size(), e_line);
        std::string numbered;
        const auto slice_lines = split_lines(out.content);
        for (size_t k = 0; k < slice_lines.size(); ++k) {
            if (!numbered.empty()) numbered.push_back('\n');
            numbered += "L" + std::to_string(s_line + k) + ": " + slice_lines[k];
        }
        out.numbered_content = std::move(numbered);
        out.alias = make_alias(rec->note_id, out.start_line, out.end_line, lines.size());
        return out;
    }

    // Default: read from line 1 up to max_chars with clean L1..Lx markers
    emit_line_range(1, lines.size());
    out.offset = 0;
    out.next_offset = out.content.size();
    return out;
}

std::string NoteStore::expand_aliases(const std::string& text) const {
    if (text.find("[[") == std::string::npos) return text;
    constexpr size_t kMaxExpansions = 32;
    constexpr size_t kMaxExpandedBytes = 64 * 1024;

    std::string out;
    out.reserve(text.size());
    size_t pos = 0;
    size_t expansions = 0;

    while (pos < text.size()) {
        const auto open = text.find("[[", pos);
        if (open == std::string::npos || expansions >= kMaxExpansions || out.size() >= kMaxExpandedBytes) {
            out.append(text, pos, text.size() - pos);
            break;
        }
        out.append(text, pos, open - pos);
        const auto close = text.find("]]", open + 2);
        if (close == std::string::npos) {
            out.append(text, open, text.size() - open);
            break;
        }

        const std::string raw_token = text.substr(open, close + 2 - open);
        std::string inner = trim_ws(text.substr(open + 2, close - (open + 2)));
        // Strip optional "note:" prefix
        if (inner.size() > 5 && to_lower_copy(inner.substr(0, 5)) == "note:") {
            inner = trim_ws(inner.substr(5));
        }

        std::string note_id = inner;
        std::string spec;
        const auto sep = inner.find_first_of(":#");
        if (sep != std::string::npos) {
            note_id = trim_ws(inner.substr(0, sep));
            spec = trim_ws(inner.substr(sep + 1));
        }

        bool replaced = false;
        if (note_id.size() >= 3 && (note_id[0] == 'N' || note_id[0] == 'n') && note_id[1] == '-') {
            note_id[0] = 'N';
            if (auto rec = get(note_id)) {
                const auto lines = split_lines(rec->content);
                std::string expanded;
                const std::string low_spec = to_lower_copy(spec);
                if (low_spec.empty() || low_spec == "all") {
                    expanded = rec->content;
                    replaced = true;
                } else {
                    // Parse L<n>, L<start>-L<end>, L<start>-<end>, or <start>-<end>
                    auto parse_line_num = [](std::string s) -> size_t {
                        s = trim_ws(s);
                        if (!s.empty() && (s[0] == 'l' || s[0] == 'L')) s.erase(s.begin());
                        if (s.empty()) return 0;
                        for (unsigned char c : s) {
                            if (!std::isdigit(c)) return 0;
                        }
                        try { return static_cast<size_t>(std::stoull(s)); } catch (...) { return 0; }
                    };
                    size_t s_line = 0;
                    size_t e_line = 0;
                    const auto dash = low_spec.find('-');
                    if (dash == std::string::npos) {
                        s_line = parse_line_num(low_spec);
                        e_line = s_line;
                    } else {
                        s_line = parse_line_num(low_spec.substr(0, dash));
                        e_line = parse_line_num(low_spec.substr(dash + 1));
                    }
                    if (s_line >= 1 && e_line >= s_line && !lines.empty()) {
                        s_line = std::min(s_line, lines.size());
                        e_line = std::min(e_line, lines.size());
                        for (size_t ln = s_line; ln <= e_line; ++ln) {
                            if (!expanded.empty()) expanded.push_back('\n');
                            expanded += lines[ln - 1];
                        }
                        replaced = true;
                    }
                }
                if (replaced) {
                    const size_t avail = kMaxExpandedBytes > out.size() ? (kMaxExpandedBytes - out.size()) : 0;
                    if (expanded.size() > avail) expanded = truncate_utf8_safe(expanded, avail);
                    out += expanded;
                    ++expansions;
                }
            }
        }
        if (!replaced) out += raw_token;
        pos = close + 2;
    }
    return out;
}

size_t NoteStore::count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    sqlite3_stmt* st = nullptr;
    size_t total = 0;
    if (sqlite3_prepare_v2(db_, "SELECT COUNT(*) FROM notes", -1, &st, nullptr) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) {
            total = static_cast<size_t>(std::max<int64_t>(0, sqlite3_column_int64(st, 0)));
        }
        sqlite3_finalize(st);
    }
    return total;
}

bool needs_notes_access(const std::string& input) {
    const std::string low = to_lower_copy(input);
    static const std::vector<std::string> kNoteCues = {
        "buka catatan", "cek catatan", "lihat catatan", "baca catatan", "daftar catatan",
        "cari di catatan", "cari catatan", "isi catatan", "dalam catatan", "pada catatan",
        "simpan ke catatan", "simpan catatan", "buat catatan", "tulis catatan",
        "perbarui catatan", "update catatan", "ubah catatan", "tambahkan ke catatan",
        "hapus catatan", "note_id", "n-000"
    };
    for (const auto& cue : kNoteCues) {
        if (low.find(cue) != std::string::npos) return true;
    }
    return false;
}

} // namespace simulacrum::agent
