#pragma once
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::intent {

// =============================================================================
// SYSTEM STATE — key-value generik dengan akses typed
// =============================================================================
struct SystemState {
    std::unordered_map<std::string, std::string> data;

    void set(const std::string& k, const char* v)        { data[k] = v ? v : ""; }
    void set(const std::string& k, const std::string& v) { data[k] = v; }
    void set(const std::string& k, int v)                { data[k] = std::to_string(v); }
    void set(const std::string& k, float v) {
        std::ostringstream oss;
        oss.imbue(std::locale::classic());
        oss << std::setprecision(9) << v;
        data[k] = oss.str();
    }
    void set(const std::string& k, double v) {
        std::ostringstream oss;
        oss.imbue(std::locale::classic());
        oss << std::setprecision(17) << v;
        data[k] = oss.str();
    }
    void set(const std::string& k, bool v)               { data[k] = v ? "true" : "false"; }

    std::string get_string(const std::string& k, const std::string& def = "") const {
        auto it = data.find(k);
        return it != data.end() ? it->second : def;
    }
    int get_int(const std::string& k, int def = 0) const {
        auto it = data.find(k);
        if (it == data.end()) return def;
        try { return std::stoi(it->second); } catch (...) { return def; }
    }
    float get_float(const std::string& k, float def = 0.0f) const {
        auto it = data.find(k);
        if (it == data.end()) return def;
        std::istringstream iss(it->second);
        iss.imbue(std::locale::classic());
        float v = def;
        char extra = '\0';
        if (!(iss >> v) || (iss >> extra) || !std::isfinite(v)) return def;
        return v;
    }
    bool get_bool(const std::string& k, bool def = false) const {
        auto it = data.find(k);
        if (it == data.end()) return def;
        return it->second == "true" || it->second == "1";
    }
    bool has(const std::string& k) const { return data.find(k) != data.end(); }
};

// =============================================================================
// INPUT — semua field opsional
// =============================================================================
struct IntentQuery {
    std::string text;    // opsional
    SystemState state;   // opsional
    int top_k = 0;       // 0 = pakai default recognizer

    bool has_text()  const { return !text.empty(); }
    bool has_state() const { return !state.data.empty(); }
};

// =============================================================================
// OUTPUT — klasifikasi murni, tanpa injection
// =============================================================================
enum class IntentSource { Text, State, Hybrid };

inline const char* intent_source_name(IntentSource s) {
    switch (s) {
        case IntentSource::Text:   return "text";
        case IntentSource::State:  return "state";
        case IntentSource::Hybrid: return "hybrid";
    }
    return "unknown";
}

struct ClauseInfo {
    size_t      index = 0;
    std::string raw_text;
    std::string clean_text;
    bool        is_full_text = false;
    bool        is_question  = false;
    std::map<std::string, std::string> extracted_cues;
};

struct ClauseAttentionLink {
    size_t source_clause = 0; // indeks pada IntentResult::clauses
    float  similarity    = 0.0f;
    float  weight        = 0.0f;
};

struct ScoreAdjustment {
    std::string source_key;
    std::string source_type; // "intent" | "state"
    float       delta = 0.0f;
};

struct IntentMatch {
    std::string  key;
    float        raw_score      = 0.0f; // cosine mentah sebelum kalibrasi & modulasi
    float        base_score     = 0.0f; // skor setelah kalibrasi (sebelum modulasi)
    float        score          = 0.0f; // skor final (setelah modulasi)
    float        threshold      = 0.0f;
    bool         accepted       = false;
    IntentSource source         = IntentSource::Text;
    std::string  role           = "domain";
    int          matched_clause = -1;
    std::map<std::string, std::string> metadata;
    std::vector<ScoreAdjustment>       adjustments;
    int          stage     = 0;   // BARU: kedalaman tahap (0 = tanpa dependensi intent)
};

struct ClauseIntentResult {
    size_t      clause_index = 0; // indeks pada IntentResult::clauses
    size_t      order        = 0; // urutan sekuensial (0, 1, 2, ...)
    std::string raw_text;
    std::string clean_text;
    bool        is_question  = false;

    std::map<std::string, std::string> cues;
    std::vector<ClauseAttentionLink>   attentions;

    std::vector<IntentMatch> matches;
    std::vector<IntentMatch> state_matches;

    std::string primary_intent;
    float       confidence = 0.0f;
    SystemState state;
};
enum class IntentStatus { Success, Disabled, NotReady, EmbeddingFailed, Error };

inline const char* intent_status_name(IntentStatus s) {
    switch (s) {
        case IntentStatus::Success:         return "success";
        case IntentStatus::Disabled:        return "disabled";
        case IntentStatus::NotReady:        return "not_ready";
        case IntentStatus::EmbeddingFailed: return "embedding_failed";
        case IntentStatus::Error:           return "error";
    }
    return "unknown";
}

struct IntentResult {
    IntentStatus status = IntentStatus::Success;
    std::string  error_message;

    std::vector<IntentMatch>        matches;        // top-K teks/hybrid (agregasi global)
    std::vector<IntentMatch>        state_matches;  // trigger fires global, stage terdalam dulu
    std::vector<ClauseInfo>         clauses;        // hasil pemecahan tahap 1 (SPOK/klausa)
    std::vector<ClauseIntentResult> clause_results; // hasil intent berurutan per klausa/pertanyaan

    std::string primary_intent;
    float       confidence = 0.0f;

    SystemState state;
    double      elapsed_ms = 0.0;
    bool        enabled    = true;
    std::string mode;
    int         max_stage  = 0;   // BARU: stage terdalam di antara yang accepted

    bool ok() const { return status == IntentStatus::Success; }
};

} // namespace simulacrum::intent