#include <nlohmann/json.hpp>
#include <regex>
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
        if (st.get_bool("memory.suppress") && sig.primary_intent != "chat.chitchat") sig.suppress_recall = true;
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
        sig.suppress_recall = false;
    }

    if (sig.query_clauses.empty() && !trimmed.empty()) {
        sig.query_clauses.push_back(trimmed);
    }

    // A request to produce several chapters explicitly calls for a structured deliverable.
    static const std::regex chapters(R"(\b(multi[- ]?bab|beberapa bab|bab per bab|([2-9]|[1-9][0-9]+|dua|tiga|empat|lima|enam|tujuh|delapan|sembilan|sepuluh) bab)\b)");
    static const std::regex compose(R"(\b(buat(kan)?|tulis(kan)?|susun(kan)?|kerjakan)\b)");
    static const std::regex transform(R"(^(tolong |mohon |bisa |coba )*(ringkas(kan)?|rangkum(kan)?|terjemahkan|translate|summari[sz]e)\b)");
    static const std::regex compare(R"(^(tolong |mohon |coba )*(bandingkan|pertimbangkan|analisis|compare|weigh)\b)");
    static const std::regex status(R"(\b(sudah sampai mana|sampai mana|bagaimana (status|progres)|apa (status|progres)|status (goal|tugas|laporan)|progres (goal|tugas|laporan))\b)");
    static const std::regex followup(R"(\b(lalu|kemudian|setelah itu|dan) (kirim|simpan|periksa|terapkan|beri tahu|perbaiki|kerjakan|tulis)\b)");
    // The text after the colon in a transformation request is source material.
    const bool transformation = std::regex_search(lower, transform);
    const auto colon_pos = trimmed.find(':');
    const bool has_colon_payload = colon_pos != std::string::npos && trim_ws(trimmed.substr(colon_pos + 1)).size() >= 8;
    const bool has_newline_payload = trimmed.find('\n') != std::string::npos && trimmed.size() >= 20;
    static const std::regex quoted_payload(R"(["'`][^"'`]{5,}["'`])");
    const bool has_quoted_payload = std::regex_search(trimmed, quoted_payload);
    const auto instruction = transformation ? lower.substr(0, lower.find(':')) : lower;
    static const std::regex background(R"(\b(di latar belakang|beri tahu saya setelah|beri tahu saya saat|secara berkala)\b)");
    const bool explicit_work = std::regex_search(instruction, background) ||
                               (std::regex_search(instruction, chapters) && std::regex_search(instruction, compose)) ||
                               std::regex_search(instruction, followup);
    sig.asks_work_status = !transformation && !explicit_work && std::regex_search(instruction, status);
    static const std::regex work_ref(R"((^\s*#\d+|\b(kembali ke|lanjutkan pembahasan|bahas lagi) (laporan|proyek|tugas|pekerjaan)\b|\b(goal|tugas|langkah|laporan|pekerjaan)\s*#\d+|\b(tugas|laporan|pekerjaan) (itu|tadi|tersebut)|\b(pendekkan|revisi|ubah|perbaiki|panjangkan) (bagian|bab)\b))");
    sig.refers_to_work = sig.asks_work_status || (!transformation && std::regex_search(instruction, work_ref));
    static const std::regex pause(R"(^(?:tolong |mohon )?(?:tunda|jeda|jeda dulu|hentikan sementara)\s+(?:dulu\s+)?(?:laporan|tugas|pekerjaan|proyek|goal|#)\b)");
    static const std::regex resume(R"(^(?:tolong |mohon )?(?:lanjutkan|teruskan|resume)\s+(?:lagi\s+)?(?:laporan|tugas|pekerjaan|proyek|goal|#)\b)");
    static const std::regex revise(R"(^(?:tolong |mohon )?(?:pendekkan|panjangkan|revisi|ubah|pakai|gunakan|tambahkan|ganti|perbaiki)\b)");
    static const std::regex scope(R"(\b(bab|bagian|laporan|tugas|pekerjaan|proyek|goal)\b|#\d+)");
    if (std::regex_search(lower, pause)) sig.work_command = cognitive::WorkCommand::Pause;
    else if (std::regex_search(lower, resume)) sig.work_command = cognitive::WorkCommand::Resume;
    else if (std::regex_search(lower, revise) && std::regex_search(lower, scope))
        sig.work_command = cognitive::WorkCommand::Revise;
    sig.refers_to_work |= sig.work_command != cognitive::WorkCommand::None;
    const bool comparison = std::regex_search(lower, compare) || sig.primary_intent == "chat.reason";
    const bool direct = transformation || comparison || sig.refers_to_work || sig.primary_intent == "chat.direct";
    static const std::regex recall_reference(R"(\b(kemarin|minggu lalu|yang lalu|yang pernah|memori|keputusan kita)\b)");
    const bool uses_memory = transformation && std::regex_search(instruction, recall_reference);
    sig.has_inline_source = (transformation || comparison) && !uses_memory &&
                            (has_colon_payload || has_newline_payload || has_quoted_payload);
    if (explicit_work && !sig.refers_to_work) {
        sig.spawn_goal = true;
        sig.needs_plan = true;
    } else if (direct) {
        sig.spawn_goal = false;
        sig.needs_plan = false;
        if (transformation) sig.suppress_recall = sig.has_inline_source;
        if (sig.refers_to_work) sig.suppress_recall = true;
    }
    sig.needs_plan |= sig.spawn_goal && sig.query_clauses.size() >= 2;
    sig.needs_reasoning = comparison || sig.needs_plan || sig.expand.any();
    if (sig.asks_work_status || (transformation && !sig.spawn_goal)) sig.needs_reasoning = false;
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

        const CognitiveDepth depth =
            (sig.spawn_goal || sig.needs_plan || sig.needs_reasoning)
                ? CognitiveDepth::ReasoningPlanner
                : CognitiveDepth::Chat;

        TraceNodeInput node;
        node.tag         = LogTag::Intent;
        node.depth       = depth;
        node.node_kind   = "intent";
        node.summary     = oss.str();
        node.edge_rel    = "analyzed_by";
        node.intent_tag  = sig.primary_intent;
        node.duration_ms = sig.elapsed_ms;

        if (logger_->config().split_long_logs) {
            nlohmann::json j = {
                {"primary_intent", sig.primary_intent},
                {"confidence", sig.confidence},
                {"suppress_recall", sig.suppress_recall},
                {"priority_remember", sig.priority_remember},
                {"spawn_goal", sig.spawn_goal},
                {"needs_plan", sig.needs_plan},
                {"needs_reasoning", sig.needs_reasoning},
                {"asks_work_status", sig.asks_work_status},
                {"refers_to_work", sig.refers_to_work},
                {"query_clauses", sig.query_clauses},
                {"expand", {
                    {"episode", sig.expand.episodes},
                    {"document", sig.expand.documents},
                    {"neighbors", sig.expand.neighbors_or_domain},
                    {"superseded", sig.expand.superseded},
                    {"conflict", sig.expand.conflicts}
                }}
            };
            node.artifact_category = "selections";
            node.artifact_payload  = j.dump();
            node.payload_is_json   = true;
        }
        sig.log_node_id = logger_->log_node(node);
    }

    return sig;
}

} // namespace simulacrum::agent
