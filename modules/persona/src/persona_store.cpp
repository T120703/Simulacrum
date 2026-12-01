#include "persona/persona_store.hpp"

#include <sqlite3.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <locale>
#include <random>
#include <sstream>
#include <unordered_set>

namespace simulacrum::persona {

namespace {

int64_t now_epoch_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string ascii_lower(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 'A' && uc <= 'Z') c = static_cast<char>(uc + ('a' - 'A'));
    }
    return out;
}

std::string col_text(sqlite3_stmt* stmt, int idx) {
    const unsigned char* p = sqlite3_column_text(stmt, idx);
    const int len = sqlite3_column_bytes(stmt, idx);
    return (p && len > 0) ? std::string(reinterpret_cast<const char*>(p), static_cast<size_t>(len))
                          : std::string();
}

std::vector<std::string> parse_json_str_array(const std::string& raw) {
    if (raw.empty()) return {};
    try {
        auto j = nlohmann::json::parse(raw);
        if (!j.is_array()) return {};
        std::vector<std::string> out;
        for (const auto& item : j) {
            if (item.is_string()) out.push_back(item.get<std::string>());
        }
        return out;
    } catch (...) {
        return {};
    }
}

std::string dump_json_str_array(const std::vector<std::string>& vec) {
    nlohmann::json j = nlohmann::json::array();
    for (const auto& s : vec) j.push_back(s);
    return j.dump();
}

nlohmann::json parse_json_object_safe(const std::string& raw) {
    if (raw.empty()) return nlohmann::json::object();
    try {
        auto j = nlohmann::json::parse(raw);
        return j.is_object() ? j : nlohmann::json::object();
    } catch (...) {
        return nlohmann::json::object();
    }
}

std::unordered_map<std::string, float> parse_dimensions_json(const std::string& raw) {
    std::unordered_map<std::string, float> out;
    auto obj = parse_json_object_safe(raw);
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        if (it.value().is_number()) {
            const float v = it.value().get<float>();
            if (std::isfinite(v)) out[it.key()] = v;
        }
    }
    return out;
}

std::string dump_dimensions_json(const std::unordered_map<std::string, float>& dims) {
    nlohmann::json obj = nlohmann::json::object();
    for (const auto& [k, v] : dims) {
        if (std::isfinite(v)) obj[k] = v;
    }
    return obj.dump();
}

float parse_float_classic(const std::string& s, float fallback) {
    if (s.empty()) return fallback;
    std::istringstream iss(s);
    iss.imbue(std::locale::classic());
    float v = fallback;
    if (!(iss >> v) || !std::isfinite(v)) return fallback;
    return v;
}

std::vector<float> decode_float_blob(const void* data, int bytes) {
    if (!data || bytes <= 0 || (bytes % static_cast<int>(sizeof(float))) != 0) return {};
    const size_t n = static_cast<size_t>(bytes) / sizeof(float);
    std::vector<float> out(n);
    std::memcpy(out.data(), data, static_cast<size_t>(bytes));
    return out;
}

std::unordered_set<std::string> tokenize_words_lower(const std::string& s) {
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

PersonaExemplar read_exemplar_row(sqlite3_stmt* stmt) {
    PersonaExemplar ex;
    ex.id               = col_text(stmt, 0);
    ex.origin           = col_text(stmt, 1);
    ex.intent_tag       = col_text(stmt, 2);
    ex.emotion          = ascii_lower(col_text(stmt, 3));
    ex.intensity        = ascii_lower(col_text(stmt, 4));
    ex.cue_text         = col_text(stmt, 5);
    ex.reply_text       = col_text(stmt, 6);
    ex.salience_weight  = static_cast<float>(sqlite3_column_double(stmt, 7));
    ex.satisfaction_avg = static_cast<float>(sqlite3_column_double(stmt, 8));
    ex.usage_count      = sqlite3_column_int64(stmt, 9);
    ex.last_used_turn   = sqlite3_column_int64(stmt, 10);
    ex.created_at       = sqlite3_column_int64(stmt, 11);
    ex.updated_at       = sqlite3_column_int64(stmt, 12);

    if (sqlite3_column_type(stmt, 13) == SQLITE_BLOB) {
        ex.cue_embedding = decode_float_blob(sqlite3_column_blob(stmt, 13),
                                             sqlite3_column_bytes(stmt, 13));
    }
    ex.embedding_fp = col_text(stmt, 14);
    return ex;
}

PersonaTriggerRule read_trigger_row(sqlite3_stmt* stmt) {
    PersonaTriggerRule r;
    r.trigger_id         = col_text(stmt, 0);
    r.trigger_kind       = col_text(stmt, 1);
    r.tag                = col_text(stmt, 2);
    r.context_flag       = col_text(stmt, 3);
    r.trigger_examples   = parse_json_str_array(col_text(stmt, 4));
    r.negative_examples  = parse_json_str_array(col_text(stmt, 5));
    r.target_emotion     = ascii_lower(col_text(stmt, 6));
    r.target_intensity   = ascii_lower(col_text(stmt, 7));
    r.valence_target     = static_cast<float>(sqlite3_column_double(stmt, 8));
    r.arousal_target     = static_cast<float>(sqlite3_column_double(stmt, 9));
    r.satisfaction_delta = static_cast<float>(sqlite3_column_double(stmt, 10));
    r.block_opposite     = sqlite3_column_int(stmt, 11) != 0;
    r.priority           = sqlite3_column_int(stmt, 12);
    r.target_dimensions  = parse_dimensions_json(col_text(stmt, 13));
    return r;
}

std::string state_key_for_session(const std::string& session_id) {
    return "session:" + (session_id.empty() ? std::string("default") : session_id) + ":emotion_state";
}

} // namespace

PersonaStore::~PersonaStore() {
    close();
}

void PersonaStore::set_log_sink(PersonaLogSink log_sink) {
    std::lock_guard<std::mutex> lock(mutex_);
    log_sink_ = std::move(log_sink);
}

void PersonaStore::emit_log(const std::string& summary, const std::string& detail) const {
    if (log_sink_) log_sink_("PERSONA", summary, detail);
}

float PersonaStore::lexical_jaccard(const std::string& a, const std::string& b) {
    const auto sa = tokenize_words_lower(a);
    const auto sb = tokenize_words_lower(b);
    if (sa.empty() || sb.empty()) return 0.0f;
    size_t inter = 0;
    for (const auto& w : sa) {
        if (sb.count(w)) ++inter;
    }
    const size_t uni = sa.size() + sb.size() - inter;
    return uni > 0 ? (static_cast<float>(inter) / static_cast<float>(uni)) : 0.0f;
}

float PersonaStore::cosine_similarity(const std::vector<float>& a, const std::vector<float>& b) {
    if (a.empty() || a.size() != b.size()) return 0.0f;
    float dot = 0.0f, na = 0.0f, nb = 0.0f;
    for (size_t i = 0; i < a.size(); ++i) {
        dot += a[i] * b[i];
        na  += a[i] * a[i];
        nb  += b[i] * b[i];
    }
    const float denom = std::sqrt(na) * std::sqrt(nb);
    return denom > 1e-12f ? (dot / denom) : 0.0f;
}

bool PersonaStore::has_column_locked(const char* table, const char* col) const {
    if (!db_) return false;
    std::string sql = std::string("PRAGMA table_info(") + table + ");";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return false;
    bool found = false;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        if (col_text(stmt, 1) == col) {
            found = true;
            break;
        }
    }
    sqlite3_finalize(stmt);
    return found;
}

bool PersonaStore::migrate_schema_locked(std::string& error_out) {
    auto add_col = [&](const char* table, const char* col, const char* def_sql) -> bool {
        if (has_column_locked(table, col)) return true;
        std::string sql = std::string("ALTER TABLE ") + table + " ADD COLUMN " + col + " " + def_sql + ";";
        char* errmsg = nullptr;
        if (sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &errmsg) != SQLITE_OK) {
            error_out = errmsg ? errmsg : ("Gagal migrasi kolom " + std::string(table) + "." + col);
            sqlite3_free(errmsg);
            return false;
        }
        return true;
    };

    return add_col("persona_profile",  "emotion_model_id", "TEXT NOT NULL DEFAULT 'plutchik'") &&
           add_col("persona_profile",  "extensions_json",  "TEXT NOT NULL DEFAULT '{}'") &&
           add_col("persona_triggers", "dimensions_json",  "TEXT NOT NULL DEFAULT '{}'") &&
           add_col("persona_staging",  "session_id",       "TEXT NOT NULL DEFAULT 'default'");
}

bool PersonaStore::open(const std::string& db_path, std::string& error_out, PersonaLogSink log_sink) {
    std::lock_guard<std::mutex> lock(mutex_);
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
            error_out = "Gagal membuat direktori persona.sqlite: " + ec.message();
            return false;
        }
    }

    sqlite3* raw = nullptr;
    if (sqlite3_open_v2(db_path.c_str(), &raw,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
                        nullptr) != SQLITE_OK || !raw) {
        error_out = raw ? sqlite3_errmsg(raw) : "sqlite3_open_v2 persona.sqlite gagal";
        if (raw) sqlite3_close_v2(raw);
        return false;
    }

    sqlite3_busy_timeout(raw, 3000);

    // Bebas dari CHECK constraint enum Plutchik agar model emosi apa saja dapat dipakai.
    const char* schema =
        "PRAGMA synchronous = NORMAL;"
        "PRAGMA journal_mode = TRUNCATE;"
        "CREATE TABLE IF NOT EXISTS persona_profile ("
        "  id                         INTEGER PRIMARY KEY CHECK (id = 1),"
        "  persona_id                 TEXT NOT NULL DEFAULT 'lam-default',"
        "  name                       TEXT NOT NULL DEFAULT 'LAM',"
        "  language                   TEXT NOT NULL DEFAULT 'id',"
        "  emotion_model_id           TEXT NOT NULL DEFAULT 'plutchik',"
        "  identity_line              TEXT NOT NULL,"
        "  hard_constraints_json      TEXT NOT NULL DEFAULT '[]',"
        "  forbidden_phrases_json     TEXT NOT NULL DEFAULT '[]',"
        "  baseline_emotion           TEXT NOT NULL DEFAULT 'neutral' CHECK (length(trim(baseline_emotion)) > 0),"
        "  baseline_intensity         TEXT NOT NULL DEFAULT 'low' CHECK (length(trim(baseline_intensity)) > 0),"
        "  inertia_weight             REAL NOT NULL DEFAULT 0.45 CHECK (inertia_weight >= 0.0 AND inertia_weight <= 0.9),"
        "  high_intensity_cooldown    INTEGER NOT NULL DEFAULT 2 CHECK (high_intensity_cooldown >= 0),"
        "  seed_weight_floor          REAL NOT NULL DEFAULT 0.35 CHECK (seed_weight_floor >= 0.0 AND seed_weight_floor <= 1.0),"
        "  max_exemplars              INTEGER NOT NULL DEFAULT 2 CHECK (max_exemplars BETWEEN 1 AND 3),"
        "  enforce_friction_grounding INTEGER NOT NULL DEFAULT 1 CHECK (enforce_friction_grounding IN (0, 1)),"
        "  extensions_json            TEXT NOT NULL DEFAULT '{}',"
        "  updated_at                 INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE TABLE IF NOT EXISTS persona_triggers ("
        "  trigger_id         TEXT PRIMARY KEY,"
        "  trigger_kind       TEXT NOT NULL CHECK (trigger_kind IN ('intent','reaction','system_event')),"
        "  tag                TEXT NOT NULL,"
        "  context_flag       TEXT NOT NULL DEFAULT '',"
        "  trigger_examples   TEXT NOT NULL DEFAULT '[]',"
        "  negative_examples  TEXT NOT NULL DEFAULT '[]',"
        "  target_emotion     TEXT NOT NULL CHECK (length(trim(target_emotion)) > 0),"
        "  target_intensity   TEXT NOT NULL DEFAULT 'low' CHECK (length(trim(target_intensity)) > 0),"
        "  valence_target     REAL NOT NULL DEFAULT 0.0,"
        "  arousal_target     REAL NOT NULL DEFAULT 0.35,"
        "  dimensions_json    TEXT NOT NULL DEFAULT '{}',"
        "  satisfaction_delta REAL NOT NULL DEFAULT 0.0,"
        "  block_opposite     INTEGER NOT NULL DEFAULT 0 CHECK (block_opposite IN (0, 1)),"
        "  priority           INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_pt_kind_tag ON persona_triggers(trigger_kind, tag, context_flag);"
        "CREATE TABLE IF NOT EXISTS persona_exemplars ("
        "  id               TEXT PRIMARY KEY,"
        "  origin           TEXT NOT NULL DEFAULT 'seed' CHECK (origin IN ('seed','evolved')),"
        "  intent_tag       TEXT NOT NULL,"
        "  emotion          TEXT NOT NULL CHECK (length(trim(emotion)) > 0),"
        "  intensity        TEXT NOT NULL DEFAULT 'low' CHECK (length(trim(intensity)) > 0),"
        "  cue_text         TEXT NOT NULL,"
        "  reply_text       TEXT NOT NULL,"
        "  salience_weight  REAL NOT NULL DEFAULT 0.70 CHECK (salience_weight >= 0.0 AND salience_weight <= 1.0),"
        "  satisfaction_avg REAL NOT NULL DEFAULT 0.70 CHECK (satisfaction_avg >= 0.0 AND satisfaction_avg <= 1.0),"
        "  usage_count      INTEGER NOT NULL DEFAULT 0,"
        "  last_used_turn   INTEGER NOT NULL DEFAULT 0,"
        "  created_at       INTEGER NOT NULL DEFAULT 0,"
        "  updated_at       INTEGER NOT NULL DEFAULT 0,"
        "  cue_embedding    BLOB NULL,"
        "  embedding_fp     TEXT NULL"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_pe_slot ON persona_exemplars(intent_tag, emotion, intensity, salience_weight DESC);"
        "CREATE TABLE IF NOT EXISTS persona_runtime_state ("
        "  key   TEXT PRIMARY KEY,"
        "  value TEXT NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS persona_staging ("
        "  staging_id        INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  session_id        TEXT NOT NULL DEFAULT 'default',"
        "  turn_id           INTEGER NOT NULL,"
        "  intent_tag        TEXT NOT NULL,"
        "  emotion           TEXT NOT NULL,"
        "  intensity         TEXT NOT NULL,"
        "  cue_text          TEXT NOT NULL,"
        "  reply_text        TEXT NOT NULL,"
        "  used_exemplar_ids TEXT NOT NULL DEFAULT '[]',"
        "  s_instant         REAL NOT NULL DEFAULT 0.0,"
        "  created_at        INTEGER NOT NULL DEFAULT 0"
        ");";

    char* errmsg = nullptr;
    if (sqlite3_exec(raw, schema, nullptr, nullptr, &errmsg) != SQLITE_OK) {
        error_out = errmsg ? errmsg : "Gagal membuat skema persona.sqlite";
        sqlite3_free(errmsg);
        sqlite3_close_v2(raw);
        return false;
    }

    db_ = raw;
    if (!migrate_schema_locked(error_out)) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
        return false;
    }
    return true;
}

void PersonaStore::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
}

bool PersonaStore::ensure_default_profile() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;

    sqlite3_stmt* chk = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT COUNT(*) FROM persona_profile WHERE id = 1;",
                           -1, &chk, nullptr) != SQLITE_OK) return false;
    int count = 0;
    if (sqlite3_step(chk) == SQLITE_ROW) count = sqlite3_column_int(chk, 0);
    sqlite3_finalize(chk);
    if (count > 0) return true;

    PersonaProfile def;
    def.updated_at = now_epoch_ms();

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "INSERT OR IGNORE INTO persona_profile("
        "  id, persona_id, name, language, emotion_model_id, identity_line, hard_constraints_json,"
        "  forbidden_phrases_json, baseline_emotion, baseline_intensity, inertia_weight,"
        "  high_intensity_cooldown, seed_weight_floor, max_exemplars, enforce_friction_grounding,"
        "  extensions_json, updated_at"
        ") VALUES (1, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    const std::string hc  = dump_json_str_array(def.hard_constraints);
    const std::string fp  = dump_json_str_array(def.forbidden_phrases);
    const std::string ext = def.extensions.is_object() ? def.extensions.dump() : "{}";

    sqlite3_bind_text(stmt, 1, def.persona_id.c_str(), static_cast<int>(def.persona_id.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, def.name.c_str(), static_cast<int>(def.name.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, def.language.c_str(), static_cast<int>(def.language.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, def.emotion_model_id.c_str(), static_cast<int>(def.emotion_model_id.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, def.identity_line.c_str(), static_cast<int>(def.identity_line.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, hc.c_str(), static_cast<int>(hc.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 7, fp.c_str(), static_cast<int>(fp.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 8, def.baseline_emotion.c_str(), static_cast<int>(def.baseline_emotion.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 9, def.baseline_intensity.c_str(), static_cast<int>(def.baseline_intensity.size()), SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 10, def.inertia_weight);
    sqlite3_bind_int(stmt, 11, def.high_intensity_cooldown);
    sqlite3_bind_double(stmt, 12, def.seed_weight_floor);
    sqlite3_bind_int(stmt, 13, def.max_exemplars);
    sqlite3_bind_int(stmt, 14, def.enforce_friction_grounding ? 1 : 0);
    sqlite3_bind_text(stmt, 15, ext.c_str(), static_cast<int>(ext.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 16, def.updated_at);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

PersonaProfile PersonaStore::load_profile_locked() const {
    PersonaProfile p;
    if (!db_) return p;

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "SELECT persona_id, name, language, emotion_model_id, identity_line, hard_constraints_json,"
        "       forbidden_phrases_json, baseline_emotion, baseline_intensity, inertia_weight,"
        "       high_intensity_cooldown, seed_weight_floor, max_exemplars, enforce_friction_grounding,"
        "       extensions_json, updated_at "
        "FROM persona_profile WHERE id = 1;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return p;

    if (sqlite3_step(stmt) == SQLITE_ROW) {
        p.persona_id                 = col_text(stmt, 0);
        p.name                       = col_text(stmt, 1);
        p.language                   = col_text(stmt, 2);
        p.emotion_model_id           = col_text(stmt, 3);
        if (p.emotion_model_id.empty()) p.emotion_model_id = "plutchik";
        p.identity_line              = col_text(stmt, 4);
        p.hard_constraints           = parse_json_str_array(col_text(stmt, 5));
        p.forbidden_phrases          = parse_json_str_array(col_text(stmt, 6));
        p.baseline_emotion           = ascii_lower(col_text(stmt, 7));
        if (p.baseline_emotion.empty()) p.baseline_emotion = "neutral";
        p.baseline_intensity         = ascii_lower(col_text(stmt, 8));
        if (p.baseline_intensity.empty()) p.baseline_intensity = "low";
        p.inertia_weight             = static_cast<float>(sqlite3_column_double(stmt, 9));
        p.high_intensity_cooldown    = sqlite3_column_int(stmt, 10);
        p.seed_weight_floor          = static_cast<float>(sqlite3_column_double(stmt, 11));
        p.max_exemplars              = sqlite3_column_int(stmt, 12);
        p.enforce_friction_grounding = sqlite3_column_int(stmt, 13) != 0;
        p.extensions                 = parse_json_object_safe(col_text(stmt, 14));
        p.updated_at                 = sqlite3_column_int64(stmt, 15);
    }
    sqlite3_finalize(stmt);
    return p;
}

PersonaProfile PersonaStore::load_profile() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return load_profile_locked();
}

bool PersonaStore::save_profile(const PersonaProfile& p) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "INSERT OR REPLACE INTO persona_profile("
        "  id, persona_id, name, language, emotion_model_id, identity_line, hard_constraints_json,"
        "  forbidden_phrases_json, baseline_emotion, baseline_intensity, inertia_weight,"
        "  high_intensity_cooldown, seed_weight_floor, max_exemplars, enforce_friction_grounding,"
        "  extensions_json, updated_at"
        ") VALUES (1, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    const std::string hc  = dump_json_str_array(p.hard_constraints);
    const std::string fp  = dump_json_str_array(p.forbidden_phrases);
    const std::string em  = p.baseline_emotion.empty() ? "neutral" : ascii_lower(p.baseline_emotion);
    const std::string in  = p.baseline_intensity.empty() ? "low" : ascii_lower(p.baseline_intensity);
    const std::string mid = p.emotion_model_id.empty() ? "plutchik" : ascii_lower(p.emotion_model_id);
    const std::string ext = p.extensions.is_object() ? p.extensions.dump() : "{}";
    const int64_t ts      = p.updated_at > 0 ? p.updated_at : now_epoch_ms();

    sqlite3_bind_text(stmt, 1, p.persona_id.c_str(), static_cast<int>(p.persona_id.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, p.name.c_str(), static_cast<int>(p.name.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, p.language.c_str(), static_cast<int>(p.language.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, mid.c_str(), static_cast<int>(mid.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, p.identity_line.c_str(), static_cast<int>(p.identity_line.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, hc.c_str(), static_cast<int>(hc.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 7, fp.c_str(), static_cast<int>(fp.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 8, em.c_str(), static_cast<int>(em.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 9, in.c_str(), static_cast<int>(in.size()), SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 10, std::clamp(p.inertia_weight, 0.0f, 0.9f));
    sqlite3_bind_int(stmt, 11, std::max(0, p.high_intensity_cooldown));
    sqlite3_bind_double(stmt, 12, std::clamp(p.seed_weight_floor, 0.0f, 1.0f));
    sqlite3_bind_int(stmt, 13, std::clamp(p.max_exemplars, 1, 3));
    sqlite3_bind_int(stmt, 14, p.enforce_friction_grounding ? 1 : 0);
    sqlite3_bind_text(stmt, 15, ext.c_str(), static_cast<int>(ext.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 16, ts);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

bool PersonaStore::upsert_trigger(const PersonaTriggerRule& r) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_ || r.trigger_id.empty() || r.tag.empty()) return false;

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "INSERT OR REPLACE INTO persona_triggers("
        "  trigger_id, trigger_kind, tag, context_flag, trigger_examples, negative_examples,"
        "  target_emotion, target_intensity, valence_target, arousal_target, dimensions_json,"
        "  satisfaction_delta, block_opposite, priority"
        ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    const std::string ex_j  = dump_json_str_array(r.trigger_examples);
    const std::string neg_j = dump_json_str_array(r.negative_examples);
    const std::string tem   = r.target_emotion.empty() ? "neutral" : ascii_lower(r.target_emotion);
    const std::string tin   = r.target_intensity.empty() ? "low" : ascii_lower(r.target_intensity);
    const std::string dim_j = dump_dimensions_json(r.target_dimensions);

    sqlite3_bind_text(stmt, 1, r.trigger_id.c_str(), static_cast<int>(r.trigger_id.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, r.trigger_kind.c_str(), static_cast<int>(r.trigger_kind.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, r.tag.c_str(), static_cast<int>(r.tag.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, r.context_flag.c_str(), static_cast<int>(r.context_flag.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, ex_j.c_str(), static_cast<int>(ex_j.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, neg_j.c_str(), static_cast<int>(neg_j.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 7, tem.c_str(), static_cast<int>(tem.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 8, tin.c_str(), static_cast<int>(tin.size()), SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 9, r.valence_target);
    sqlite3_bind_double(stmt, 10, r.arousal_target);
    sqlite3_bind_text(stmt, 11, dim_j.c_str(), static_cast<int>(dim_j.size()), SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 12, r.satisfaction_delta);
    sqlite3_bind_int(stmt, 13, r.block_opposite ? 1 : 0);
    sqlite3_bind_int(stmt, 14, r.priority);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

std::vector<PersonaTriggerRule> PersonaStore::list_triggers(const std::string& kind_filter) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<PersonaTriggerRule> out;
    if (!db_) return out;

    std::string sql =
        "SELECT trigger_id, trigger_kind, tag, context_flag, trigger_examples, negative_examples,"
        "       target_emotion, target_intensity, valence_target, arousal_target,"
        "       satisfaction_delta, block_opposite, priority, dimensions_json "
        "FROM persona_triggers";
    if (!kind_filter.empty()) sql += " WHERE trigger_kind = ?";
    sql += " ORDER BY priority DESC, trigger_id ASC;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return out;
    if (!kind_filter.empty()) {
        sqlite3_bind_text(stmt, 1, kind_filter.c_str(), static_cast<int>(kind_filter.size()), SQLITE_TRANSIENT);
    }

    while (sqlite3_step(stmt) == SQLITE_ROW) {
        out.push_back(read_trigger_row(stmt));
    }
    sqlite3_finalize(stmt);
    return out;
}

std::optional<PersonaTriggerRule> PersonaStore::find_best_trigger(
        const std::string& kind,
        const std::string& tag,
        const std::string& context_flag) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_ || kind.empty() || tag.empty()) return std::nullopt;

    const char* sql =
        "SELECT trigger_id, trigger_kind, tag, context_flag, trigger_examples, negative_examples,"
        "       target_emotion, target_intensity, valence_target, arousal_target,"
        "       satisfaction_delta, block_opposite, priority, dimensions_json "
        "FROM persona_triggers "
        "WHERE trigger_kind = ? AND tag = ? AND (context_flag = ? OR context_flag = '') "
        "ORDER BY CASE WHEN context_flag = ? AND context_flag != '' THEN 1 ELSE 0 END DESC,"
        "         priority DESC, trigger_id ASC "
        "LIMIT 1;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return std::nullopt;
    sqlite3_bind_text(stmt, 1, kind.c_str(), static_cast<int>(kind.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, tag.c_str(), static_cast<int>(tag.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, context_flag.c_str(), static_cast<int>(context_flag.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, context_flag.c_str(), static_cast<int>(context_flag.size()), SQLITE_TRANSIENT);

    std::optional<PersonaTriggerRule> res;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        res = read_trigger_row(stmt);
    }
    sqlite3_finalize(stmt);
    return res;
}

bool PersonaStore::remove_trigger(const std::string& trigger_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_ || trigger_id.empty()) return false;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM persona_triggers WHERE trigger_id = ?;",
                           -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, trigger_id.c_str(), static_cast<int>(trigger_id.size()), SQLITE_TRANSIENT);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

bool PersonaStore::upsert_exemplar(const PersonaExemplar& ex) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_ || ex.id.empty() || ex.intent_tag.empty() || ex.cue_text.empty() || ex.reply_text.empty()) {
        return false;
    }

    const int64_t now     = now_epoch_ms();
    const int64_t created = ex.created_at > 0 ? ex.created_at : now;
    const int64_t updated = ex.updated_at > 0 ? ex.updated_at : now;
    const std::string em  = ex.emotion.empty() ? "neutral" : ascii_lower(ex.emotion);
    const std::string in  = ex.intensity.empty() ? "low" : ascii_lower(ex.intensity);

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "INSERT OR REPLACE INTO persona_exemplars("
        "  id, origin, intent_tag, emotion, intensity, cue_text, reply_text,"
        "  salience_weight, satisfaction_avg, usage_count, last_used_turn,"
        "  created_at, updated_at, cue_embedding, embedding_fp"
        ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    sqlite3_bind_text(stmt, 1, ex.id.c_str(), static_cast<int>(ex.id.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, ex.origin.c_str(), static_cast<int>(ex.origin.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, ex.intent_tag.c_str(), static_cast<int>(ex.intent_tag.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, em.c_str(), static_cast<int>(em.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, in.c_str(), static_cast<int>(in.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, ex.cue_text.c_str(), static_cast<int>(ex.cue_text.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 7, ex.reply_text.c_str(), static_cast<int>(ex.reply_text.size()), SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 8, std::clamp(ex.salience_weight, 0.0f, 1.0f));
    sqlite3_bind_double(stmt, 9, std::clamp(ex.satisfaction_avg, 0.0f, 1.0f));
    sqlite3_bind_int64(stmt, 10, std::max<int64_t>(0, ex.usage_count));
    sqlite3_bind_int64(stmt, 11, std::max<int64_t>(0, ex.last_used_turn));
    sqlite3_bind_int64(stmt, 12, created);
    sqlite3_bind_int64(stmt, 13, updated);

    if (!ex.cue_embedding.empty()) {
        sqlite3_bind_blob(stmt, 14, ex.cue_embedding.data(),
                          static_cast<int>(ex.cue_embedding.size() * sizeof(float)), SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 15, ex.embedding_fp.c_str(),
                          static_cast<int>(ex.embedding_fp.size()), SQLITE_TRANSIENT);
    } else {
        sqlite3_bind_null(stmt, 14);
        sqlite3_bind_null(stmt, 15);
    }

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

std::optional<PersonaExemplar> PersonaStore::get_exemplar(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_ || id.empty()) return std::nullopt;

    const char* sql =
        "SELECT id, origin, intent_tag, emotion, intensity, cue_text, reply_text,"
        "       salience_weight, satisfaction_avg, usage_count, last_used_turn,"
        "       created_at, updated_at, cue_embedding, embedding_fp "
        "FROM persona_exemplars WHERE id = ?;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return std::nullopt;
    sqlite3_bind_text(stmt, 1, id.c_str(), static_cast<int>(id.size()), SQLITE_TRANSIENT);

    std::optional<PersonaExemplar> out;
    if (sqlite3_step(stmt) == SQLITE_ROW) out = read_exemplar_row(stmt);
    sqlite3_finalize(stmt);
    return out;
}

std::vector<PersonaExemplar> PersonaStore::load_all_exemplars_locked() const {
    std::vector<PersonaExemplar> out;
    if (!db_) return out;

    const char* sql =
        "SELECT id, origin, intent_tag, emotion, intensity, cue_text, reply_text,"
        "       salience_weight, satisfaction_avg, usage_count, last_used_turn,"
        "       created_at, updated_at, cue_embedding, embedding_fp "
        "FROM persona_exemplars ORDER BY salience_weight DESC, id ASC;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    while (sqlite3_step(stmt) == SQLITE_ROW) out.push_back(read_exemplar_row(stmt));
    sqlite3_finalize(stmt);
    return out;
}

std::vector<PersonaExemplar> PersonaStore::list_exemplars(const std::string& intent_filter) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<PersonaExemplar> out;
    if (!db_) return out;

    std::string sql =
        "SELECT id, origin, intent_tag, emotion, intensity, cue_text, reply_text,"
        "       salience_weight, satisfaction_avg, usage_count, last_used_turn,"
        "       created_at, updated_at, cue_embedding, embedding_fp "
        "FROM persona_exemplars";
    if (!intent_filter.empty()) sql += " WHERE intent_tag = ?";
    sql += " ORDER BY salience_weight DESC, id ASC;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return out;
    if (!intent_filter.empty()) {
        sqlite3_bind_text(stmt, 1, intent_filter.c_str(), static_cast<int>(intent_filter.size()), SQLITE_TRANSIENT);
    }
    while (sqlite3_step(stmt) == SQLITE_ROW) out.push_back(read_exemplar_row(stmt));
    sqlite3_finalize(stmt);
    return out;
}

bool PersonaStore::remove_exemplar(const std::string& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_ || id.empty()) return false;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM persona_exemplars WHERE id = ?;",
                           -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, id.c_str(), static_cast<int>(id.size()), SQLITE_TRANSIENT);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

size_t PersonaStore::backfill_embeddings(EmbeddingAdapter* embedder) {
    if (!embedder || !embedder->ready()) return 0;

    const std::string fp = embedder->identity_fingerprint();
    std::vector<std::pair<std::string, std::string>> pending;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!db_) return 0;
        const char* sql =
            "SELECT id, cue_text FROM persona_exemplars "
            "WHERE cue_embedding IS NULL OR embedding_fp IS NULL OR embedding_fp != ?;";
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;
        sqlite3_bind_text(stmt, 1, fp.c_str(), static_cast<int>(fp.size()), SQLITE_TRANSIENT);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            pending.emplace_back(col_text(stmt, 0), col_text(stmt, 1));
        }
        sqlite3_finalize(stmt);
    }

    if (pending.empty()) return 0;

    std::vector<std::string> texts;
    texts.reserve(pending.size());
    for (const auto& [_, cue] : pending) texts.push_back(cue);

    const auto embs = embedder->embed_batch(texts);
    if (embs.size() != pending.size()) return 0;

    size_t updated = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!db_) return 0;
        sqlite3_exec(db_, "BEGIN IMMEDIATE TRANSACTION;", nullptr, nullptr, nullptr);
        sqlite3_stmt* upd = nullptr;
        if (sqlite3_prepare_v2(db_,
                               "UPDATE persona_exemplars SET cue_embedding = ?, embedding_fp = ? WHERE id = ?;",
                               -1, &upd, nullptr) == SQLITE_OK) {
            for (size_t i = 0; i < pending.size(); ++i) {
                if (embs[i].empty()) continue;
                sqlite3_reset(upd);
                sqlite3_clear_bindings(upd);
                sqlite3_bind_blob(upd, 1, embs[i].data(),
                                  static_cast<int>(embs[i].size() * sizeof(float)), SQLITE_TRANSIENT);
                sqlite3_bind_text(upd, 2, fp.c_str(), static_cast<int>(fp.size()), SQLITE_TRANSIENT);
                sqlite3_bind_text(upd, 3, pending[i].first.c_str(),
                                  static_cast<int>(pending[i].first.size()), SQLITE_TRANSIENT);
                if (sqlite3_step(upd) == SQLITE_DONE) ++updated;
            }
            sqlite3_finalize(upd);
        }
        sqlite3_exec(db_, "COMMIT;", nullptr, nullptr, nullptr);
    }

    if (updated > 0) {
        emit_log("lazy_backfill_embeddings count=" + std::to_string(updated));
    }
    return updated;
}

std::vector<SelectedExemplar> PersonaStore::select_exemplars(
        const ExemplarQuery& query,
        const EmotionModel* emotion_model,
        EmbeddingAdapter* embedder) const {
    if (query.max_count == 0) return {};

    PersonaProfile profile;
    std::vector<PersonaExemplar> all;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!db_) return {};
        profile = load_profile_locked();
        all     = load_all_exemplars_locked();
    }
    if (all.empty()) return {};

    const std::string q_em = ascii_lower(query.emotion_tag.empty() ? "neutral" : query.emotion_tag);
    const std::string q_in = ascii_lower(query.intensity.empty() ? "low" : query.intensity);

    std::unordered_set<std::string> blocked_set;
    for (const auto& b : query.blocked_tags) blocked_set.insert(ascii_lower(b));

    auto tag_sim = [&](const std::string& a, const std::string& b) -> float {
        if (emotion_model) return emotion_model->tag_similarity(a, b);
        return (ascii_lower(a) == ascii_lower(b)) ? 1.0f : 0.0f;
    };

    std::vector<float> q_emb = query.cue_embedding;
    std::string active_fp;
    if (embedder && embedder->ready()) {
        active_fp = embedder->identity_fingerprint();
        if (q_emb.empty() && !query.cue_input.empty()) {
            q_emb = embedder->embed(query.cue_input);
        }
    }

    auto is_general_intent = [&](const std::string& tag) {
        return tag == "casual" || tag == "any" ||
               (query.intent_tag == "startup_greeting" && tag == "greeting");
    };

    struct Candidate {
        const PersonaExemplar* ex        = nullptr;
        int                    tier      = 4;
        float                  topic_sim = 0.0f;
        float                  weight    = 0.0f;
    };

    std::vector<Candidate> buckets[5];
    for (const auto& ex : all) {
        const std::string ex_em = ascii_lower(ex.emotion);
        const std::string ex_in = ascii_lower(ex.intensity);
        if (blocked_set.count(ex_em)) continue;

        const float em_sim = tag_sim(q_em, ex_em);
        if (em_sim < 0.0f) continue; // lawan emosi yang tidak kompatibel menurut EmotionModel

        const bool exact_em    = (ex_em == q_em);
        const bool neighbor_em = (!exact_em && em_sim >= 0.50f);

        int tier = -1;
        if (ex.intent_tag == query.intent_tag && exact_em && ex_in == q_in) {
            tier = 0;
        } else if (ex.intent_tag == query.intent_tag && exact_em) {
            tier = 1;
        } else if (ex.intent_tag == query.intent_tag && neighbor_em) {
            tier = 2;
        } else if (is_general_intent(ex.intent_tag) &&
                   (exact_em || neighbor_em || ex_em == "neutral")) {
            tier = 3;
        } else if (ex.origin == "seed" &&
                   (query.intent_tag == "startup_greeting" || ex.intent_tag != "startup_greeting")) {
            tier = 4;
        }
        if (tier < 0) continue;

        float tsim = 0.0f;
        bool can_cosine = false;
        if (!query.cue_input.empty()) {
            can_cosine = !q_emb.empty() &&
                         ex.cue_embedding.size() == q_emb.size() &&
                         (active_fp.empty() || ex.embedding_fp == active_fp);
            tsim = can_cosine ? std::max(0.0f, cosine_similarity(q_emb, ex.cue_embedding))
                              : lexical_jaccard(query.cue_input, ex.cue_text);
        }

        float ortho_factor = 1.0f;
        if (can_cosine) {
            if (tsim >= 0.90f)      ortho_factor = 0.15f;
            else if (tsim >= 0.84f) ortho_factor = 0.35f;
            else if (tsim >= 0.78f) ortho_factor = 0.70f;
        } else {
            if (tsim >= 0.75f)      ortho_factor = 0.15f;
            else if (tsim >= 0.55f) ortho_factor = 0.35f;
            else if (tsim >= 0.35f) ortho_factor = 0.70f;
        }

        float recency_factor = 1.0f;
        if (ex.last_used_turn > 0 && query.current_turn >= ex.last_used_turn) {
            const int64_t gap = query.current_turn - ex.last_used_turn;
            if (gap == 0)      recency_factor = 0.15f;
            else if (gap == 1) recency_factor = 0.30f;
            else if (gap == 2) recency_factor = 0.60f;
        }

        static constexpr float kTierFactor[5] = {1.00f, 0.85f, 0.72f, 0.60f, 0.45f};
        float base_sal = std::max(0.05f, ex.salience_weight);
        if (tier == 2) base_sal *= std::clamp(em_sim, 0.50f, 1.0f);
        if (tier == 4 && ex_em == ascii_lower(profile.baseline_emotion)) base_sal *= 1.25f;

        const float score = std::max(0.005f, base_sal * kTierFactor[tier] * ortho_factor * recency_factor);
        buckets[tier].push_back({&ex, tier, tsim, score});
    }

    std::vector<Candidate> pool;
    for (int t = 0; t < 5; ++t) {
        if (buckets[t].empty()) continue;
        pool.insert(pool.end(), buckets[t].begin(), buckets[t].end());
        if (pool.size() >= query.max_count) break;
    }
    if (pool.empty()) return {};

    std::mt19937_64 rng(query.rng_seed != 0
                            ? query.rng_seed
                            : static_cast<uint64_t>(std::random_device{}()));

    const size_t target_n = std::min(query.max_count, pool.size());
    std::vector<SelectedExemplar> chosen;
    chosen.reserve(target_n);

    for (size_t pick = 0; pick < target_n && !pool.empty(); ++pick) {
        double total_w = 0.0;
        for (const auto& c : pool) total_w += static_cast<double>(c.weight);

        std::uniform_real_distribution<double> dist(0.0, total_w);
        double r = dist(rng);
        size_t chosen_idx = pool.size() - 1;
        for (size_t i = 0; i < pool.size(); ++i) {
            r -= static_cast<double>(pool[i].weight);
            if (r <= 0.0) {
                chosen_idx = i;
                break;
            }
        }

        const auto& c = pool[chosen_idx];
        chosen.push_back({*c.ex, c.weight, c.topic_sim, c.tier});
        pool.erase(pool.begin() + static_cast<std::ptrdiff_t>(chosen_idx));
    }

    if (log_sink_) {
        std::ostringstream msg;
        msg.imbue(std::locale::classic());
        msg << "select_exemplars slot=(" << query.intent_tag << "," << q_em << "," << q_in
            << ") picked=" << chosen.size();
        for (const auto& ch : chosen) {
            msg << " [" << ch.exemplar.id << " tier=" << ch.fallback_tier
                << " sim=" << std::fixed << std::setprecision(2) << ch.topic_similarity << "]";
        }
        emit_log(msg.str());
    }

    return chosen;
}

bool PersonaStore::mark_exemplars_used(const std::vector<std::string>& ids, int64_t turn_counter) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_ || ids.empty()) return true;

    const int64_t now = now_epoch_ms();
    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "UPDATE persona_exemplars "
        "SET usage_count = usage_count + 1, last_used_turn = ?, updated_at = ? "
        "WHERE id = ?;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    bool all_ok = true;
    for (const auto& id : ids) {
        sqlite3_reset(stmt);
        sqlite3_clear_bindings(stmt);
        sqlite3_bind_int64(stmt, 1, turn_counter);
        sqlite3_bind_int64(stmt, 2, now);
        sqlite3_bind_text(stmt, 3, id.c_str(), static_cast<int>(id.size()), SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) != SQLITE_DONE) all_ok = false;
    }
    sqlite3_finalize(stmt);
    return all_ok;
}

bool PersonaStore::adjust_exemplar_weight(const std::string& id,
                                          float delta_weight,
                                          float satisfaction_sample) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_ || id.empty()) return false;

    const PersonaProfile prof = load_profile_locked();

    sqlite3_stmt* sel = nullptr;
    if (sqlite3_prepare_v2(db_,
                           "SELECT origin, salience_weight, satisfaction_avg, usage_count "
                           "FROM persona_exemplars WHERE id = ?;",
                           -1, &sel, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(sel, 1, id.c_str(), static_cast<int>(id.size()), SQLITE_TRANSIENT);

    if (sqlite3_step(sel) != SQLITE_ROW) {
        sqlite3_finalize(sel);
        return false;
    }
    const std::string origin = col_text(sel, 0);
    const float cur_w        = static_cast<float>(sqlite3_column_double(sel, 1));
    const float cur_sat      = static_cast<float>(sqlite3_column_double(sel, 2));
    const int64_t used       = sqlite3_column_int64(sel, 3);
    sqlite3_finalize(sel);

    const float floor_w = (origin == "seed") ? prof.seed_weight_floor : 0.0f;
    const float next_w  = std::clamp(cur_w + delta_weight, floor_w, 1.0f);

    float next_sat = cur_sat;
    if (satisfaction_sample >= 0.0f) {
        const float sample = std::clamp(satisfaction_sample, 0.0f, 1.0f);
        const float blend  = (used <= 2) ? 0.40f : 0.25f;
        next_sat = std::clamp((1.0f - blend) * cur_sat + blend * sample, 0.0f, 1.0f);
    }

    sqlite3_stmt* upd = nullptr;
    if (sqlite3_prepare_v2(db_,
                           "UPDATE persona_exemplars SET salience_weight = ?, satisfaction_avg = ?, updated_at = ? "
                           "WHERE id = ?;",
                           -1, &upd, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_double(upd, 1, next_w);
    sqlite3_bind_double(upd, 2, next_sat);
    sqlite3_bind_int64(upd, 3, now_epoch_ms());
    sqlite3_bind_text(upd, 4, id.c_str(), static_cast<int>(id.size()), SQLITE_TRANSIENT);
    const int rc = sqlite3_step(upd);
    sqlite3_finalize(upd);
    return rc == SQLITE_DONE;
}

size_t PersonaStore::prune_weak_evolved(float min_weight) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return 0;

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_,
                           "DELETE FROM persona_exemplars WHERE origin = 'evolved' AND salience_weight < ?;",
                           -1, &stmt, nullptr) != SQLITE_OK) return 0;
    sqlite3_bind_double(stmt, 1, min_weight);
    const int rc      = sqlite3_step(stmt);
    const int removed = (rc == SQLITE_DONE) ? sqlite3_changes(db_) : 0;
    sqlite3_finalize(stmt);
    return static_cast<size_t>(std::max(0, removed));
}

bool PersonaStore::set_runtime_kv_locked(const std::string& key, const std::string& value) {
    if (!db_) return false;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "INSERT OR REPLACE INTO persona_runtime_state(key, value) VALUES (?, ?);",
                           -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, key.c_str(), static_cast<int>(key.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, value.c_str(), static_cast<int>(value.size()), SQLITE_TRANSIENT);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

std::string PersonaStore::get_runtime_kv_locked(const std::string& key,
                                                const std::string& default_val) const {
    if (!db_) return default_val;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT value FROM persona_runtime_state WHERE key = ?;",
                           -1, &stmt, nullptr) != SQLITE_OK) return default_val;
    sqlite3_bind_text(stmt, 1, key.c_str(), static_cast<int>(key.size()), SQLITE_TRANSIENT);
    std::string out = default_val;
    if (sqlite3_step(stmt) == SQLITE_ROW) out = col_text(stmt, 0);
    sqlite3_finalize(stmt);
    return out;
}

bool PersonaStore::set_runtime_kv(const std::string& key, const std::string& value) {
    std::lock_guard<std::mutex> lock(mutex_);
    return set_runtime_kv_locked(key, value);
}

std::string PersonaStore::get_runtime_kv(const std::string& key,
                                         const std::string& default_val) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return get_runtime_kv_locked(key, default_val);
}

bool PersonaStore::save_emotion_state(const EmotionState& st, const std::string& session_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;

    nlohmann::json dims = nlohmann::json::object();
    for (const auto& [k, v] : st.dimensions) {
        if (std::isfinite(v)) dims[k] = v;
    }
    nlohmann::json j = {
        {"model_id",           st.model_id},
        {"primary_tag",        st.primary_tag},
        {"intensity",          st.intensity},
        {"dimensions",         dims},
        {"model_data",         st.model_data.is_object() ? st.model_data : nlohmann::json::object()},
        {"turn_counter",       st.turn_counter},
        {"last_updated_at_ms", st.last_updated_at_ms}
    };
    return set_runtime_kv_locked(state_key_for_session(session_id), j.dump());
}

EmotionState PersonaStore::load_emotion_state(const EmotionModel& model,
                                              const EmotionPolicy& fallback_policy,
                                              const std::string& session_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    EmotionState st = model.make_baseline(fallback_policy, 0);
    if (!db_) return st;

    const std::string raw = get_runtime_kv_locked(state_key_for_session(session_id), "");
    if (!raw.empty()) {
        auto j = parse_json_object_safe(raw);
        if (!j.empty()) {
            st.model_id    = j.value("model_id", model.model_id());
            st.primary_tag = ascii_lower(j.value("primary_tag", st.primary_tag));
            st.intensity   = ascii_lower(j.value("intensity", st.intensity));
            if (j.contains("dimensions") && j["dimensions"].is_object()) {
                for (auto it = j["dimensions"].begin(); it != j["dimensions"].end(); ++it) {
                    if (it.value().is_number()) st.dimensions[it.key()] = it.value().get<float>();
                }
            }
            if (j.contains("model_data") && j["model_data"].is_object()) {
                st.model_data = j["model_data"];
            }
            st.turn_counter       = std::max<int64_t>(0, j.value("turn_counter", int64_t{0}));
            st.last_updated_at_ms = j.value("last_updated_at_ms", int64_t{0});
            return st;
        }
    }

    // Kompatibilitas mundur: baca key datar lama untuk sesi "default"
    if (session_id.empty() || session_id == "default") {
        const std::string legacy_em = get_runtime_kv_locked("current_emotion", "");
        if (!legacy_em.empty()) {
            st.primary_tag = ascii_lower(legacy_em);
            st.intensity   = ascii_lower(get_runtime_kv_locked("current_intensity", st.intensity));
            st.dimensions["valence"] = parse_float_classic(get_runtime_kv_locked("valence", ""), st.dimension("valence", 0.0f));
            st.dimensions["arousal"] = parse_float_classic(get_runtime_kv_locked("arousal", ""), st.dimension("arousal", 0.3f));
            try {
                st.model_data["high_cooldown_remaining"] =
                    std::max(0, std::stoi(get_runtime_kv_locked("high_cooldown_remaining", "0")));
                st.turn_counter       = std::max<int64_t>(0, std::stoll(get_runtime_kv_locked("turn_counter", "0")));
                st.last_updated_at_ms = std::stoll(get_runtime_kv_locked("last_updated_at_ms", "0"));
            } catch (...) {}
        }
    }
    return st;
}

int64_t PersonaStore::push_staging(const PersonaStagingEntry& e) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return 0;

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "INSERT INTO persona_staging("
        "  session_id, turn_id, intent_tag, emotion, intensity, cue_text, reply_text,"
        "  used_exemplar_ids, s_instant, created_at"
        ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;

    const std::string sid = e.session_id.empty() ? "default" : e.session_id;
    const std::string em  = e.emotion.empty() ? "neutral" : ascii_lower(e.emotion);
    const std::string in  = e.intensity.empty() ? "low" : ascii_lower(e.intensity);
    const std::string ids = dump_json_str_array(e.used_exemplar_ids);
    const int64_t ts      = e.created_at > 0 ? e.created_at : now_epoch_ms();

    sqlite3_bind_text(stmt, 1, sid.c_str(), static_cast<int>(sid.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, e.turn_id);
    sqlite3_bind_text(stmt, 3, e.intent_tag.c_str(), static_cast<int>(e.intent_tag.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, em.c_str(), static_cast<int>(em.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, in.c_str(), static_cast<int>(in.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, e.cue_text.c_str(), static_cast<int>(e.cue_text.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 7, e.reply_text.c_str(), static_cast<int>(e.reply_text.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 8, ids.c_str(), static_cast<int>(ids.size()), SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 9, e.s_instant);
    sqlite3_bind_int64(stmt, 10, ts);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return (rc == SQLITE_DONE) ? sqlite3_last_insert_rowid(db_) : 0;
}

std::optional<PersonaStagingEntry> PersonaStore::peek_latest_staging(const std::string& session_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return std::nullopt;

    const std::string sid = session_id.empty() ? "default" : session_id;
    const char* sql =
        "SELECT staging_id, session_id, turn_id, intent_tag, emotion, intensity, cue_text,"
        "       reply_text, used_exemplar_ids, s_instant, created_at "
        "FROM persona_staging WHERE session_id = ? ORDER BY staging_id DESC LIMIT 1;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return std::nullopt;
    sqlite3_bind_text(stmt, 1, sid.c_str(), static_cast<int>(sid.size()), SQLITE_TRANSIENT);

    std::optional<PersonaStagingEntry> out;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        PersonaStagingEntry e;
        e.staging_id        = sqlite3_column_int64(stmt, 0);
        e.session_id        = col_text(stmt, 1);
        e.turn_id           = sqlite3_column_int64(stmt, 2);
        e.intent_tag        = col_text(stmt, 3);
        e.emotion           = ascii_lower(col_text(stmt, 4));
        e.intensity         = ascii_lower(col_text(stmt, 5));
        e.cue_text          = col_text(stmt, 6);
        e.reply_text        = col_text(stmt, 7);
        e.used_exemplar_ids = parse_json_str_array(col_text(stmt, 8));
        e.s_instant         = static_cast<float>(sqlite3_column_double(stmt, 9));
        e.created_at        = sqlite3_column_int64(stmt, 10);
        out = std::move(e);
    }
    sqlite3_finalize(stmt);
    return out;
}

bool PersonaStore::clear_staging(int64_t staging_id, const std::string& session_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    if (staging_id > 0) {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, "DELETE FROM persona_staging WHERE staging_id = ?;",
                               -1, &stmt, nullptr) != SQLITE_OK) return false;
        sqlite3_bind_int64(stmt, 1, staging_id);
        const int rc = sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        return rc == SQLITE_DONE;
    }
    if (!session_id.empty()) {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, "DELETE FROM persona_staging WHERE session_id = ?;",
                               -1, &stmt, nullptr) != SQLITE_OK) return false;
        sqlite3_bind_text(stmt, 1, session_id.c_str(), static_cast<int>(session_id.size()), SQLITE_TRANSIENT);
        const int rc = sqlite3_step(stmt);
        sqlite3_finalize(stmt);
        return rc == SQLITE_DONE;
    }
    return sqlite3_exec(db_, "DELETE FROM persona_staging;", nullptr, nullptr, nullptr) == SQLITE_OK;
}

PersonaStoreStats PersonaStore::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    PersonaStoreStats s;
    if (!db_) return s;

    auto count_sql = [&](const char* sql) -> size_t {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;
        size_t v = 0;
        if (sqlite3_step(stmt) == SQLITE_ROW) v = static_cast<size_t>(sqlite3_column_int64(stmt, 0));
        sqlite3_finalize(stmt);
        return v;
    };

    s.intent_triggers    = count_sql("SELECT COUNT(*) FROM persona_triggers WHERE trigger_kind = 'intent';");
    s.reaction_triggers  = count_sql("SELECT COUNT(*) FROM persona_triggers WHERE trigger_kind = 'reaction';");
    s.system_triggers    = count_sql("SELECT COUNT(*) FROM persona_triggers WHERE trigger_kind = 'system_event';");
    s.total_triggers     = s.intent_triggers + s.reaction_triggers + s.system_triggers;
    s.seed_exemplars     = count_sql("SELECT COUNT(*) FROM persona_exemplars WHERE origin = 'seed';");
    s.evolved_exemplars  = count_sql("SELECT COUNT(*) FROM persona_exemplars WHERE origin = 'evolved';");
    s.embedded_exemplars = count_sql("SELECT COUNT(*) FROM persona_exemplars WHERE cue_embedding IS NOT NULL;");
    s.staging_count      = count_sql("SELECT COUNT(*) FROM persona_staging;");
    return s;
}

} // namespace simulacrum::persona