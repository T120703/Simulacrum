#include "agent/pipeline/intent_bridge.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <iomanip>
#include <locale>
#include <sstream>

namespace simulacrum::agent {

namespace {

std::string ascii_lower(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 'A' && uc <= 'Z') c = static_cast<char>(uc + ('a' - 'A'));
    }
    return out;
}

std::string trim_ws(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

} // namespace

std::string ExpansionFlags::summary_list() const {
    std::vector<const char*> items;
    if (episodes)            items.push_back("episode");
    if (documents)           items.push_back("doc");
    if (neighbors_or_domain) items.push_back("neighbors");
    if (superseded)          items.push_back("superseded");
    if (conflicts)           items.push_back("conflict");
    std::string out = "[";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out += ",";
        out += items[i];
    }
    out += "]";
    return out;
}

IntentBridge::IntentBridge(std::shared_ptr<intent::IntentRecognizer> recognizer,
                           AgentDebugLogger* logger)
    : recognizer_(std::move(recognizer)), logger_(logger) {}

void IntentBridge::set_recognizer(std::shared_ptr<intent::IntentRecognizer> recognizer) {
    recognizer_ = std::move(recognizer);
}

bool IntentBridge::heuristic_is_remember_cmd(const std::string& lower) {
    static const std::vector<std::string> cues = {
        "[!ingat]", "ingat bahwa", "tolong ingat", "catat bahwa",
        "remember that", "please remember", "note that"
    };
    for (const auto& c : cues) {
        if (lower.find(c) != std::string::npos) return true;
    }
    return false;
}

bool IntentBridge::heuristic_is_pure_chitchat(const std::string& lower) {
    static const std::vector<std::string> exact = {
        "halo", "hai", "hello", "hi", "ok", "oke", "okey", "siap",
        "terima kasih", "makasih", "thanks", "thank you", "mantap", "sip", "baik"
    };
    std::string cleaned = trim_ws(lower);
    while (!cleaned.empty() && (cleaned.back() == '!' || cleaned.back() == '.' || cleaned.back() == ',')) {
        cleaned.pop_back();
    }
    return std::find(exact.begin(), exact.end(), cleaned) != exact.end();
}

static bool fallback_task_request(const std::string& lower) {
    static const std::vector<std::string> cues = {
        "tolong kerjakan", "buat rencana", "pecah tugas", "investigasi,", "kerjakan:", "tugas:", "tolong cek file", "tolong periksa file",
        "cek workspace", "cari di repo", "periksa build", "tolong audit"
    };
    for (const auto& c : cues) {
        if (lower.find(c) != std::string::npos) return true;
    }
    return false;
}

AgentTurnSignals IntentBridge::analyze(const std::string& user_input,
                                       const intent::SystemState& runtime_state) const {
    const auto t0 = std::chrono::steady_clock::now();
    AgentTurnSignals sig;
    const std::string trimmed = trim_ws(user_input);
    const std::string lower   = ascii_lower(trimmed);

    sig.priority_remember = heuristic_is_remember_cmd(lower);

    if (recognizer_ && recognizer_->enabled()) {
        intent::IntentQuery q;
        q.text  = trimmed;
        q.state = runtime_state;
        const auto res = recognizer_->process(q);

        sig.primary_intent = res.primary_intent;
        sig.confidence     = res.confidence;

        // 1. Query Shaping: ambil klausa bersih dari Phase 0/4
        if (!res.clause_results.empty()) {
            for (const auto& cr : res.clause_results) {
                const std::string txt = trim_ws(cr.clean_text.empty() ? cr.raw_text : cr.clean_text);
                if (!txt.empty()) sig.query_clauses.push_back(txt);
            }
        } else if (!res.clauses.empty()) {
            for (const auto& cl : res.clauses) {
                if (cl.is_full_text && res.clauses.size() > 1) continue;
                const std::string txt = trim_ws(cl.clean_text.empty() ? cl.raw_text : cl.clean_text);
                if (!txt.empty()) sig.query_clauses.push_back(txt);
            }
        }

        // 2. Baca sinyal dari enriched SystemState (konvensi intents.lam.v5.json)
        const auto& st = res.state;
        sig.spawn_goal = st.get_bool("cognitive.spawn_goal");
        sig.needs_plan = st.get_bool("cognitive.needs_plan");
        if (st.get_bool("memory.suppress"))             sig.suppress_recall = true;
        if (st.get_bool("memory.remember"))             sig.priority_remember = true;
        if (st.get_bool("memory.expand.episode"))       sig.expand.episodes = true;
        if (st.get_bool("memory.expand.document"))      sig.expand.documents = true;
        if (st.get_bool("memory.expand.neighbors"))     sig.expand.neighbors_or_domain = true;
        if (st.get_bool("memory.expand.superseded"))    sig.expand.superseded = true;
        if (st.get_bool("memory.expand.conflict"))      sig.expand.conflicts = true;

        // Juga periksa per-klausa (multi-question bisa memicu ekspansi hanya pada salah satu klausa!)
        for (const auto& cr : res.clause_results) {
            sig.spawn_goal |= cr.state.get_bool("cognitive.spawn_goal");
            sig.needs_plan |= cr.state.get_bool("cognitive.needs_plan");
            if (cr.state.get_bool("memory.remember"))          sig.priority_remember = true;
            if (cr.state.get_bool("memory.expand.episode"))    sig.expand.episodes = true;
            if (cr.state.get_bool("memory.expand.document"))   sig.expand.documents = true;
            if (cr.state.get_bool("memory.expand.neighbors"))  sig.expand.neighbors_or_domain = true;
            if (cr.state.get_bool("memory.expand.superseded")) sig.expand.superseded = true;
            if (cr.state.get_bool("memory.expand.conflict"))   sig.expand.conflicts = true;
        }

        // Jika ada perintah eksplisit ingat atau ekspansi aktif, jangan pernah suppress recall
        if (sig.priority_remember || sig.expand.any()) {
            sig.suppress_recall = false;
        }
    } else {
        sig.spawn_goal = fallback_task_request(lower);
        sig.needs_plan = sig.spawn_goal && (lower.find("lalu") != std::string::npos || lower.find("rencana") != std::string::npos || lower.find("pecah tugas") != std::string::npos);
        // Fallback ringan bila IntentRecognizer belum dikonfigurasi
        sig.suppress_recall = !sig.priority_remember && heuristic_is_pure_chitchat(lower);
    }

    if (sig.query_clauses.empty() && !trimmed.empty()) {
        sig.query_clauses.push_back(trimmed);
    }

    sig.needs_plan |= sig.spawn_goal && sig.query_clauses.size() >= 2;
    sig.elapsed_ms = std::chrono::duration<double, std::milli>(
                         std::chrono::steady_clock::now() - t0).count();

    if (logger_ && logger_->enabled()) {
        std::ostringstream oss;
        oss.imbue(std::locale::classic());
        oss << "suppress=" << (sig.suppress_recall ? "true" : "false")
            << " clauses=" << sig.query_clauses.size()
            << " expand=" << sig.expand.summary_list()
            << " remember=" << (sig.priority_remember ? "true" : "false")
            << " primary=" << (sig.primary_intent.empty() ? "-" : sig.primary_intent)
            << " (" << std::fixed << std::setprecision(2) << sig.confidence << ") "
            << std::setprecision(1) << sig.elapsed_ms << "ms";
        logger_->log(LogTag::Intent, oss.str());
    }

    return sig;
}

} // namespace simulacrum::agent
