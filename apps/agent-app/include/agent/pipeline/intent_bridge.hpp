#pragma once

#include "agent/app/debug_logger.hpp"
#include "cognitive/cognitive_types.hpp"
#include "intent-recognizer/intent_recognizer.hpp"

#include <memory>
#include <string>
#include <vector>

namespace simulacrum::agent {

struct ExpansionFlags {
    bool episodes            = false; // Arah 1: Kronologi / alasan / pengalaman -> Episode
    bool documents           = false; // Arah 2: Detail / kutipan sumber asli -> doc_anchor
    bool neighbors_or_domain = false; // Arah 3: Keterkaitan / dampak / cakupan luas -> tetangga
    bool superseded          = false; // Arah 4: Riwayat perubahan -> rantai superseded
    bool conflicts           = false; // Arah 5: Klarifikasi tanda !KONFLIK -> lawan konflik

    bool any() const noexcept {
        return episodes || documents || neighbors_or_domain || superseded || conflicts;
    }
    std::string summary_list() const;
};

struct AgentTurnSignals {
    bool needs_reasoning = false;
    cognitive::WorkCommand work_command = cognitive::WorkCommand::None;
    bool refers_to_work = false;
    bool asks_work_status = false;
    bool spawn_goal = false;
    bool needs_plan = false;
    bool                     suppress_recall   = false;
    bool                     priority_remember = false; // [!INGAT]
    std::vector<std::string> query_clauses;             // Query shaping dari Phase 0
    ExpansionFlags           expand;
    std::string              primary_intent;
    float                    confidence = 0.0f;
    double                   elapsed_ms = 0.0;
};

// Penerjemah IntentRecognizer (intent-injector) -> AgentTurnSignals LAM v2.
// Tetap aman dipakai tanpa IntentRecognizer (fallback heuristik ringan).
class IntentBridge {
public:
    explicit IntentBridge(std::shared_ptr<intent::IntentRecognizer> recognizer = nullptr,
                          AgentDebugLogger* logger = nullptr);

    void set_recognizer(std::shared_ptr<intent::IntentRecognizer> recognizer);
    void set_logger(AgentDebugLogger* logger) { logger_ = logger; }

    AgentTurnSignals analyze(const std::string& user_input,
                             const intent::SystemState& runtime_state = {}) const;

private:
    static bool heuristic_is_remember_cmd(const std::string& lower);
    static bool heuristic_is_pure_chitchat(const std::string& lower);

    std::shared_ptr<intent::IntentRecognizer> recognizer_;
    AgentDebugLogger*                         logger_ = nullptr;
};

} // namespace simulacrum::agent
