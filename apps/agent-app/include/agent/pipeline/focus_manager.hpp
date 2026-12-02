#pragma once

#include "agent/app/agent_config.hpp"
#include "agent/app/debug_logger.hpp"

#include <cstdint>
#include <string>

namespace simulacrum::agent {

struct FocusState {
    std::string warm_topic_id;
    std::string warm_topic_label;
    std::string warm_domain;
    int64_t     last_active_at_ms = 0;

    bool has_warm_topic() const noexcept { return !warm_topic_id.empty(); }
};

// Pengelola Dinamika Topik Hangat vs Dorman (Focus Shift & Cooldown — 100% Non-LLM).
class FocusManager {
public:
    explicit FocusManager(const RecallConfig& cfg = {}, AgentDebugLogger* logger = nullptr);

    void configure(const RecallConfig& cfg, AgentDebugLogger* logger = nullptr);
    void restore(const FocusState& state);
    void clear();

    const FocusState& state() const noexcept { return state_; }

    // Kembalikan true jika cooldown terpicu (Topik Hangat kembali netral -> hanya Global hangat)
    bool apply_cooldown(int64_t now_ms);

    // Evaluasi apakah kandidat Topik Dorman menang telak & menggeser Topik Hangat
    bool evaluate_focus_shift(float best_warm_score,
                              float best_dormant_score,
                              const std::string& dormant_topic_id,
                              const std::string& dormant_topic_label,
                              const std::string& dormant_domain,
                              int64_t now_ms);

    void touch(int64_t now_ms);

private:
    RecallConfig      cfg_;
    FocusState        state_;
    AgentDebugLogger* logger_ = nullptr;
};

} // namespace simulacrum::agent
