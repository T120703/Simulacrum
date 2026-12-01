#include "agent/persona_store.hpp"

#include <nlohmann/json.hpp>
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

namespace simulacrum::agent {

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

std::string format_float_classic(float v) {
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::setprecision(7) << v;
    return oss.str();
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
    ex.id         = col_text(stmt, 0);
    ex.origin     = col_text(stmt, 1);
    ex.intent_tag = col_text(stmt, 2);

    PlutchikEmotion em = PlutchikEmotion::Neutral;
    (void)parse_plutchik_emotion(col_text(stmt, 3), em);
    ex.emotion = em;

    EmotionIntensity in = EmotionIntensity::Low;
    (void)parse_emotion_intensity(col_text(stmt, 4), in);
    ex.intensity = in;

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
    r.trigger_id        = col_text(stmt, 0);
    r.trigger_kind      = col_text(stmt, 1);
    r.tag               = col_text(stmt, 2);
    r.context_flag      = col_text(stmt, 3);
    r.trigger_examples  = parse_json_str_array(col_text(stmt, 4));
    r.negative_examples = parse_json_str_array(col_text(stmt, 5));

    PlutchikEmotion em = PlutchikEmotion::Neutral;
    (void)parse_plutchik_emotion(col_text(stmt, 6), em);
    r.target_emotion = em;

    EmotionIntensity in = EmotionIntensity::Low;
    (void)parse_emotion_intensity(col_text(stmt, 7), in);
    r.target_intensity = in;

    r.valence_target     = static_cast<float>(sqlite3_column_double(stmt, 8));
    r.arousal_target     = static_cast<float>(sqlite3_column_double(stmt, 9));
    r.satisfaction_delta = static_cast<float>(sqlite3_column_double(stmt, 10));
    r.block_opposite     = sqlite3_column_int(stmt, 11) != 0;
    r.priority           = sqlite3_column_int(stmt, 12);
    return r;
}

} // namespace

PersonaStore::~PersonaStore() {
    close();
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

bool PersonaStore::open(const std::string& db_path, std::string& error_out, AgentDebugLogger* logger) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
    logger_ = logger;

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

    const char* schema =
        "PRAGMA synchronous = NORMAL;"
        "PRAGMA journal_mode = TRUNCATE;"
        "CREATE TABLE IF NOT EXISTS persona_profile ("
        "  id                         INTEGER PRIMARY KEY CHECK (id = 1),"
        "  persona_id                 TEXT NOT NULL DEFAULT 'lam-default',"
        "  name                       TEXT NOT NULL DEFAULT 'LAM',"
        "  language                   TEXT NOT NULL DEFAULT 'id',"
        "  identity_line              TEXT NOT NULL,"
        "  hard_constraints_json      TEXT NOT NULL DEFAULT '[]',"
        "  forbidden_phrases_json     TEXT NOT NULL DEFAULT '[]',"
        "  baseline_emotion           TEXT NOT NULL DEFAULT 'neutral'"
        "    CHECK (baseline_emotion IN ('neutral','joy','trust','fear','surprise','sadness','disgust','anger','anticipation')),"
        "  baseline_intensity         TEXT NOT NULL DEFAULT 'low'"
        "    CHECK (baseline_intensity IN ('low','medium','high')),"
        "  inertia_weight             REAL NOT NULL DEFAULT 0.45 CHECK (inertia_weight >= 0.0 AND inertia_weight <= 0.9),"
        "  high_intensity_cooldown    INTEGER NOT NULL DEFAULT 2 CHECK (high_intensity_cooldown >= 0),"
        "  seed_weight_floor          REAL NOT NULL DEFAULT 0.35 CHECK (seed_weight_floor >= 0.0 AND seed_weight_floor <= 1.0),"
        "  max_exemplars              INTEGER NOT NULL DEFAULT 2 CHECK (max_exemplars BETWEEN 1 AND 3),"
        "  enforce_friction_grounding INTEGER NOT NULL DEFAULT 1 CHECK (enforce_friction_grounding IN (0, 1)),"
        "  updated_at                 INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE TABLE IF NOT EXISTS persona_triggers ("
        "  trigger_id         TEXT PRIMARY KEY,"
        "  trigger_kind       TEXT NOT NULL CHECK (trigger_kind IN ('intent','reaction','system_event')),"
        "  tag                TEXT NOT NULL,"
        "  context_flag       TEXT NOT NULL DEFAULT '',"
        "  trigger_examples   TEXT NOT NULL DEFAULT '[]',"
        "  negative_examples  TEXT NOT NULL DEFAULT '[]',"
        "  target_emotion     TEXT NOT NULL"
        "    CHECK (target_emotion IN ('neutral','joy','trust','fear','surprise','sadness','disgust','anger','anticipation')),"
        "  target_intensity   TEXT NOT NULL DEFAULT 'low'"
        "    CHECK (target_intensity IN ('low','medium','high')),"
        "  valence_target     REAL NOT NULL DEFAULT 0.0 CHECK (valence_target >= -1.0 AND valence_target <= 1.0),"
        "  arousal_target     REAL NOT NULL DEFAULT 0.35 CHECK (arousal_target >= 0.0 AND arousal_target <= 1.0),"
        "  satisfaction_delta REAL NOT NULL DEFAULT 0.0,"
        "  block_opposite     INTEGER NOT NULL DEFAULT 0 CHECK (block_opposite IN (0, 1)),"
        "  priority           INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_pt_kind_tag ON persona_triggers(trigger_kind, tag, context_flag);"
        "CREATE TABLE IF NOT EXISTS persona_exemplars ("
        "  id               TEXT PRIMARY KEY,"
        "  origin           TEXT NOT NULL DEFAULT 'seed' CHECK (origin IN ('seed','evolved')),"
        "  intent_tag       TEXT NOT NULL,"
        "  emotion          TEXT NOT NULL"
        "    CHECK (emotion IN ('neutral','joy','trust','fear','surprise','sadness','disgust','anger','anticipation')),"
        "  intensity        TEXT NOT NULL DEFAULT 'low'"
        "    CHECK (intensity IN ('low','medium','high')),"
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
        "  id, persona_id, name, language, identity_line, hard_constraints_json,"
        "  forbidden_phrases_json, baseline_emotion, baseline_intensity, inertia_weight,"
        "  high_intensity_cooldown, seed_weight_floor, max_exemplars, enforce_friction_grounding, updated_at"
        ") VALUES (1, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    const std::string hc = dump_json_str_array(def.hard_constraints);
    const std::string fp = dump_json_str_array(def.forbidden_phrases);
    const char* bem = plutchik_emotion_name(def.baseline_emotion);
    const char* bin = emotion_intensity_name(def.baseline_intensity);

    sqlite3_bind_text(stmt, 1, def.persona_id.c_str(), static_cast<int>(def.persona_id.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, def.name.c_str(), static_cast<int>(def.name.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, def.language.c_str(), static_cast<int>(def.language.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, def.identity_line.c_str(), static_cast<int>(def.identity_line.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, hc.c_str(), static_cast<int>(hc.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, fp.c_str(), static_cast<int>(fp.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 7, bem, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 8, bin, -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 9, def.inertia_weight);
    sqlite3_bind_int(stmt, 10, def.high_intensity_cooldown);
    sqlite3_bind_double(stmt, 11, def.seed_weight_floor);
    sqlite3_bind_int(stmt, 12, def.max_exemplars);
    sqlite3_bind_int(stmt, 13, def.enforce_friction_grounding ? 1 : 0);
    sqlite3_bind_int64(stmt, 14, def.updated_at);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

PersonaProfile PersonaStore::load_profile_locked() const {
    PersonaProfile p;
    if (!db_) return p;

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "SELECT persona_id, name, language, identity_line, hard_constraints_json,"
        "       forbidden_phrases_json, baseline_emotion, baseline_intensity, inertia_weight,"
        "       high_intensity_cooldown, seed_weight_floor, max_exemplars, enforce_friction_grounding, updated_at "
        "FROM persona_profile WHERE id = 1;";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return p;

    if (sqlite3_step(stmt) == SQLITE_ROW) {
        p.persona_id        = col_text(stmt, 0);
        p.name              = col_text(stmt, 1);
        p.language          = col_text(stmt, 2);
        p.identity_line     = col_text(stmt, 3);
        p.hard_constraints  = parse_json_str_array(col_text(stmt, 4));
        p.forbidden_phrases = parse_json_str_array(col_text(stmt, 5));
        (void)parse_plutchik_emotion(col_text(stmt, 6), p.baseline_emotion);
        (void)parse_emotion_intensity(col_text(stmt, 7), p.baseline_intensity);
        p.inertia_weight             = static_cast<float>(sqlite3_column_double(stmt, 8));
        p.high_intensity_cooldown    = sqlite3_column_int(stmt, 9);
        p.seed_weight_floor          = static_cast<float>(sqlite3_column_double(stmt, 10));
        p.max_exemplars              = sqlite3_column_int(stmt, 11);
        p.enforce_friction_grounding = sqlite3_column_int(stmt, 12) != 0;
        p.updated_at                 = sqlite3_column_int64(stmt, 13);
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
        "  id, persona_id, name, language, identity_line, hard_constraints_json,"
        "  forbidden_phrases_json, baseline_emotion, baseline_intensity, inertia_weight,"
        "  high_intensity_cooldown, seed_weight_floor, max_exemplars, enforce_friction_grounding, updated_at"
        ") VALUES (1, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    const std::string hc  = dump_json_str_array(p.hard_constraints);
    const std::string fp  = dump_json_str_array(p.forbidden_phrases);
    const char* bem       = plutchik_emotion_name(p.baseline_emotion);
    const char* bin       = emotion_intensity_name(p.baseline_intensity);
    const int64_t ts      = p.updated_at > 0 ? p.updated_at : now_epoch_ms();

    sqlite3_bind_text(stmt, 1, p.persona_id.c_str(), static_cast<int>(p.persona_id.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, p.name.c_str(), static_cast<int>(p.name.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, p.language.c_str(), static_cast<int>(p.language.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, p.identity_line.c_str(), static_cast<int>(p.identity_line.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, hc.c_str(), static_cast<int>(hc.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, fp.c_str(), static_cast<int>(fp.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 7, bem, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 8, bin, -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 9, std::clamp(p.inertia_weight, 0.0f, 0.9f));
    sqlite3_bind_int(stmt, 10, std::max(0, p.high_intensity_cooldown));
    sqlite3_bind_double(stmt, 11, std::clamp(p.seed_weight_floor, 0.0f, 1.0f));
    sqlite3_bind_int(stmt, 12, std::clamp(p.max_exemplars, 1, 3));
    sqlite3_bind_int(stmt, 13, p.enforce_friction_grounding ? 1 : 0);
    sqlite3_bind_int64(stmt, 14, ts);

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
        "  target_emotion, target_intensity, valence_target, arousal_target,"
        "  satisfaction_delta, block_opposite, priority"
        ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    const std::string ex_j  = dump_json_str_array(r.trigger_examples);
    const std::string neg_j = dump_json_str_array(r.negative_examples);
    const char* tem = plutchik_emotion_name(r.target_emotion);
    const char* tin = emotion_intensity_name(r.target_intensity);

    sqlite3_bind_text(stmt, 1, r.trigger_id.c_str(), static_cast<int>(r.trigger_id.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, r.trigger_kind.c_str(), static_cast<int>(r.trigger_kind.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, r.tag.c_str(), static_cast<int>(r.tag.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, r.context_flag.c_str(), static_cast<int>(r.context_flag.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, ex_j.c_str(), static_cast<int>(ex_j.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, neg_j.c_str(), static_cast<int>(neg_j.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 7, tem, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 8, tin, -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 9, std::clamp(r.valence_target, -1.0f, 1.0f));
    sqlite3_bind_double(stmt, 10, std::clamp(r.arousal_target, 0.0f, 1.0f));
    sqlite3_bind_double(stmt, 11, r.satisfaction_delta);
    sqlite3_bind_int(stmt, 12, r.block_opposite ? 1 : 0);
    sqlite3_bind_int(stmt, 13, r.priority);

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
        "       satisfaction_delta, block_opposite, priority "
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

    // Utamakan context_flag persis cocok; fallback ke context_flag == ''
    const char* sql =
        "SELECT trigger_id, trigger_kind, tag, context_flag, trigger_examples, negative_examples,"
        "       target_emotion, target_intensity, valence_target, arousal_target,"
        "       satisfaction_delta, block_opposite, priority "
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

    const int64_t now = now_epoch_ms();
    const int64_t created = ex.created_at > 0 ? ex.created_at : now;
    const int64_t updated = ex.updated_at > 0 ? ex.updated_at : now;

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "INSERT OR REPLACE INTO persona_exemplars("
        "  id, origin, intent_tag, emotion, intensity, cue_text, reply_text,"
        "  salience_weight, satisfaction_avg, usage_count, last_used_turn,"
        "  created_at, updated_at, cue_embedding, embedding_fp"
        ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;

    const char* em = plutchik_emotion_name(ex.emotion);
    const char* in = emotion_intensity_name(ex.intensity);

    sqlite3_bind_text(stmt, 1, ex.id.c_str(), static_cast<int>(ex.id.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, ex.origin.c_str(), static_cast<int>(ex.origin.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, ex.intent_tag.c_str(), static_cast<int>(ex.intent_tag.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, em, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, in, -1, SQLITE_TRANSIENT);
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
                          static_cast<int>(ex.cue_embedding.size() * sizeof(float)),
                          SQLITE_TRANSIENT);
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
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        out = read_exemplar_row(stmt);
    }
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
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        out.push_back(read_exemplar_row(stmt));
    }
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
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        out.push_back(read_exemplar_row(stmt));
    }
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

size_t PersonaStore::backfill_embeddings(memory::MemoryEmbeddingAdapter* embedder) {
    if (!embedder || !embedder->ready()) return 0;

    const std::string fp = embedder->identity().canonical_string();
    std::vector<std::pair<std::string, std::string>> pending; // (id, cue_text)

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

    if (updated > 0 && logger_ && logger_->enabled()) {
        logger_->log(LogTag::Persona, "lazy_backfill_embeddings count=" + std::to_string(updated));
    }
    return updated;
}

std::vector<SelectedExemplar> PersonaStore::select_exemplars(
        const ExemplarQuery& query,
        memory::MemoryEmbeddingAdapter* embedder) const {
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

    auto is_blocked = [&](PlutchikEmotion e) {
        return std::find(query.blocked_emotions.begin(), query.blocked_emotions.end(), e) !=
               query.blocked_emotions.end();
    };

    // Siapkan embedding query bila tersedia untuk cek ortogonalitas topik
    std::vector<float> q_emb = query.user_embedding;
    std::string active_fp;
    if (embedder && embedder->ready()) {
        active_fp = embedder->identity().canonical_string();
        if (q_emb.empty() && !query.user_input.empty()) {
            q_emb = embedder->embed(query.user_input);
        }
    }

    const auto [nb1, nb2] = plutchik_neighbors(query.emotion);
    auto is_neighbor = [&](PlutchikEmotion e) {
        return e != PlutchikEmotion::Neutral && (e == nb1 || e == nb2);
    };
    auto is_general_intent = [&](const std::string& tag) {
        return tag == "casual" || tag == "any" ||
               (query.intent_tag == "startup_greeting" && tag == "greeting");
    };

    // Klasifikasikan tiap exemplar ke tier fallback 0..4 (lewati emosi yang diblokir)
    struct Candidate {
        const PersonaExemplar* ex = nullptr;
        int   tier                = 4;
        float topic_sim           = 0.0f;
        float weight              = 0.0f;
    };

    std::vector<Candidate> buckets[5];
    for (const auto& ex : all) {
        if (is_blocked(ex.emotion)) continue;

        int tier = -1;
        if (ex.intent_tag == query.intent_tag &&
            ex.emotion == query.emotion &&
            ex.intensity == query.intensity) {
            tier = 0;
        } else if (ex.intent_tag == query.intent_tag &&
                   ex.emotion == query.emotion) {
            tier = 1;
        } else if (ex.intent_tag == query.intent_tag &&
                   is_neighbor(ex.emotion)) {
            tier = 2;
        } else if (is_general_intent(ex.intent_tag) &&
                   (ex.emotion == query.emotion || is_neighbor(ex.emotion) || ex.emotion == PlutchikEmotion::Neutral)) {
            tier = 3;
        } else if (ex.origin == "seed" &&
                   (query.intent_tag == "startup_greeting" || ex.intent_tag != "startup_greeting")) {
            tier = 4;
        }

        if (tier < 0) continue;

        float tsim = 0.0f;
        bool can_cosine = false;
        if (!query.user_input.empty()) {
            can_cosine = !q_emb.empty() &&
                         ex.cue_embedding.size() == q_emb.size() &&
                         (active_fp.empty() || ex.embedding_fp == active_fp);
            tsim = can_cosine ? std::max(0.0f, cosine_similarity(q_emb, ex.cue_embedding))
                              : lexical_jaccard(query.user_input, ex.cue_text);
        }

        // Penalti kemiripan topik (bedakan skala cosine dense vs lexical jaccard)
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

        // Penalti pengulangan beruntun (anti-monoton)
        float recency_factor = 1.0f;
        if (ex.last_used_turn > 0 && query.current_turn >= ex.last_used_turn) {
            const int64_t gap = query.current_turn - ex.last_used_turn;
            if (gap == 0)      recency_factor = 0.15f;
            else if (gap == 1) recency_factor = 0.30f;
            else if (gap == 2) recency_factor = 0.60f;
        }

        static constexpr float kTierFactor[5] = {1.00f, 0.85f, 0.72f, 0.60f, 0.45f};
        float base_sal = std::max(0.05f, ex.salience_weight);
        if (tier == 4 && ex.emotion == profile.baseline_emotion) base_sal *= 1.25f;

        const float score = std::max(0.005f, base_sal * kTierFactor[tier] * ortho_factor * recency_factor);
        buckets[tier].push_back({&ex, tier, tsim, score});
    }

    // Utamakan tier paling spesifik: berhenti begitu pool sudah memenuhi max_count
    std::vector<Candidate> pool;
    for (int t = 0; t < 5; ++t) {
        if (buckets[t].empty()) continue;
        pool.insert(pool.end(), buckets[t].begin(), buckets[t].end());
        if (pool.size() >= query.max_count) break;
    }
    if (pool.empty()) return {};

    // Weighted sampling without replacement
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

    if (logger_ && logger_->enabled()) {
        std::ostringstream msg;
        msg.imbue(std::locale::classic());
        msg << "select_exemplars slot=(" << query.intent_tag << ","
            << plutchik_emotion_name(query.emotion) << ","
            << emotion_intensity_name(query.intensity) << ") picked=" << chosen.size();
        for (const auto& ch : chosen) {
            msg << " [" << ch.exemplar.id << " tier=" << ch.fallback_tier
                << " sim=" << std::fixed << std::setprecision(2) << ch.topic_similarity << "]";
        }
        logger_->log(LogTag::Persona, msg.str());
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
        // Exponential moving average ringan (stabil saat usage_count kecil maupun besar)
        const float blend = (used <= 2) ? 0.40f : 0.25f;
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
    const int rc = sqlite3_step(stmt);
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
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        out = col_text(stmt, 0);
    }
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

bool PersonaStore::save_emotion_state(const EmotionState& st) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    return set_runtime_kv_locked("current_emotion", plutchik_emotion_name(st.emotion)) &&
           set_runtime_kv_locked("current_intensity", emotion_intensity_name(st.intensity)) &&
           set_runtime_kv_locked("valence", format_float_classic(st.valence)) &&
           set_runtime_kv_locked("arousal", format_float_classic(st.arousal)) &&
           set_runtime_kv_locked("high_cooldown_remaining", std::to_string(st.high_cooldown_remaining)) &&
           set_runtime_kv_locked("turn_counter", std::to_string(st.turn_counter)) &&
           set_runtime_kv_locked("last_updated_at_ms", std::to_string(st.last_updated_at_ms));
}

EmotionState PersonaStore::load_emotion_state(const EmotionPolicy& fallback_policy) const {
    std::lock_guard<std::mutex> lock(mutex_);
    EmotionState st;
    st.emotion   = fallback_policy.baseline_emotion;
    st.intensity = fallback_policy.baseline_intensity;
    plutchik_default_va(st.emotion, st.intensity, st.valence, st.arousal);
    if (!db_) return st;

    const std::string em_s = get_runtime_kv_locked("current_emotion", "");
    if (em_s.empty()) return st;

    (void)parse_plutchik_emotion(em_s, st.emotion);
    (void)parse_emotion_intensity(get_runtime_kv_locked("current_intensity", "low"), st.intensity);
    st.valence = std::clamp(parse_float_classic(get_runtime_kv_locked("valence", ""), st.valence), -1.0f, 1.0f);
    st.arousal = std::clamp(parse_float_classic(get_runtime_kv_locked("arousal", ""), st.arousal), 0.0f, 1.0f);
    try {
        st.high_cooldown_remaining = std::max(0, std::stoi(get_runtime_kv_locked("high_cooldown_remaining", "0")));
        st.turn_counter            = std::max<int64_t>(0, std::stoll(get_runtime_kv_locked("turn_counter", "0")));
        st.last_updated_at_ms      = std::stoll(get_runtime_kv_locked("last_updated_at_ms", "0"));
    } catch (...) {}
    return st;
}

int64_t PersonaStore::push_staging(const PersonaStagingEntry& e) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return 0;

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "INSERT INTO persona_staging("
        "  turn_id, intent_tag, emotion, intensity, cue_text, reply_text, used_exemplar_ids, s_instant, created_at"
        ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?);";
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return 0;

    const char* em        = plutchik_emotion_name(e.emotion);
    const char* in        = emotion_intensity_name(e.intensity);
    const std::string ids = dump_json_str_array(e.used_exemplar_ids);
    const int64_t ts      = e.created_at > 0 ? e.created_at : now_epoch_ms();

    sqlite3_bind_int64(stmt, 1, e.turn_id);
    sqlite3_bind_text(stmt, 2, e.intent_tag.c_str(), static_cast<int>(e.intent_tag.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, em, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, in, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, e.cue_text.c_str(), static_cast<int>(e.cue_text.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, e.reply_text.c_str(), static_cast<int>(e.reply_text.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 7, ids.c_str(), static_cast<int>(ids.size()), SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 8, e.s_instant);
    sqlite3_bind_int64(stmt, 9, ts);

    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return (rc == SQLITE_DONE) ? sqlite3_last_insert_rowid(db_) : 0;
}

std::optional<PersonaStagingEntry> PersonaStore::peek_latest_staging() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return std::nullopt;

    const char* sql =
        "SELECT staging_id, turn_id, intent_tag, emotion, intensity, cue_text, reply_text, "
        "       used_exemplar_ids, s_instant, created_at "
        "FROM persona_staging ORDER BY staging_id DESC LIMIT 1;";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return std::nullopt;

    std::optional<PersonaStagingEntry> out;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        PersonaStagingEntry e;
        e.staging_id = sqlite3_column_int64(stmt, 0);
        e.turn_id    = sqlite3_column_int64(stmt, 1);
        e.intent_tag = col_text(stmt, 2);
        (void)parse_plutchik_emotion(col_text(stmt, 3), e.emotion);
        (void)parse_emotion_intensity(col_text(stmt, 4), e.intensity);
        e.cue_text          = col_text(stmt, 5);
        e.reply_text        = col_text(stmt, 6);
        e.used_exemplar_ids = parse_json_str_array(col_text(stmt, 7));
        e.s_instant         = static_cast<float>(sqlite3_column_double(stmt, 8));
        e.created_at        = sqlite3_column_int64(stmt, 9);
        out = std::move(e);
    }
    sqlite3_finalize(stmt);
    return out;
}

bool PersonaStore::clear_staging(int64_t staging_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    if (staging_id <= 0) {
        return sqlite3_exec(db_, "DELETE FROM persona_staging;", nullptr, nullptr, nullptr) == SQLITE_OK;
    }
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "DELETE FROM persona_staging WHERE staging_id = ?;",
                           -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(stmt, 1, staging_id);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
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

} // namespace simulacrum::agent
