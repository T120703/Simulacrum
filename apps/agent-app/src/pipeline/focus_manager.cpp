#include "agent/pipeline/focus_manager.hpp"

#include <iomanip>
#include <locale>
#include <sstream>

namespace simulacrum::agent {

FocusManager::FocusManager(const RecallConfig& cfg, AgentDebugLogger* logger)
    : cfg_(cfg), logger_(logger) {}

void FocusManager::configure(const RecallConfig& cfg, AgentDebugLogger* logger) {
    cfg_    = cfg;
    logger_ = logger;
}

void FocusManager::restore(const FocusState& state) {
    state_ = state;
}

void FocusManager::clear() {
    state_ = FocusState{};
}

bool FocusManager::apply_cooldown(int64_t now_ms) {
    if (!state_.has_warm_topic() || cfg_.focus_cooldown_sec <= 0 || state_.last_active_at_ms <= 0) {
        return false;
    }
    const int64_t elapsed_ms = now_ms - state_.last_active_at_ms;
    if (elapsed_ms >= cfg_.focus_cooldown_sec * 1000) {
        const std::string old_topic = state_.warm_topic_id + "(" + state_.warm_topic_label + ")";
        state_.warm_topic_id.clear();
        state_.warm_topic_label.clear();
        state_.warm_domain.clear();
        if (logger_ && logger_->enabled()) {
            logger_->log(LogTag::Focus,
                         "cooldown=true cleared_warm=" + old_topic +
                         " idle_sec=" + std::to_string(elapsed_ms / 1000));
        }
        return true;
    }
    return false;
}

bool FocusManager::evaluate_focus_shift(float best_warm_score,
                                        float best_dormant_score,
                                        const std::string& dormant_topic_id,
                                        const std::string& dormant_topic_label,
                                        const std::string& dormant_domain,
                                        int64_t now_ms) {
    if (dormant_topic_id.empty()) return false;

    if (!state_.has_warm_topic()) {
        if (best_dormant_score >= cfg_.warm_topic_threshold) {
            state_.warm_topic_id     = dormant_topic_id;
            state_.warm_topic_label  = dormant_topic_label;
            state_.warm_domain       = dormant_domain;
            state_.last_active_at_ms = now_ms;
            if (logger_ && logger_->enabled()) {
                std::ostringstream oss;
                oss.imbue(std::locale::classic());
                oss << "warm_topic_acquired=" << dormant_topic_id
                    << "(" << dormant_topic_label << ") score="
                    << std::fixed << std::setprecision(2) << best_dormant_score;
                logger_->log(LogTag::Focus, oss.str());
            }
            return true;
        }
        return false;
    }

    if (dormant_topic_id == state_.warm_topic_id) {
        state_.last_active_at_ms = now_ms;
        return false;
    }

    const bool exceeds_wake   = (best_dormant_score >= cfg_.dormant_wake_threshold);
    const bool exceeds_margin = (best_dormant_score >= best_warm_score + cfg_.dormant_margin_over_warm);
    if (exceeds_wake && exceeds_margin) {
        const std::string prev = state_.warm_topic_id;
        state_.warm_topic_id     = dormant_topic_id;
        state_.warm_topic_label  = dormant_topic_label;
        state_.warm_domain       = dormant_domain;
        state_.last_active_at_ms = now_ms;
        if (logger_ && logger_->enabled()) {
            std::ostringstream oss;
            oss.imbue(std::locale::classic());
            oss << "focus_shift: " << prev << " -> " << dormant_topic_id
                << "(" << dormant_topic_label << ") dormant=" << std::fixed << std::setprecision(2)
                << best_dormant_score << " vs warm=" << best_warm_score;
            logger_->log(LogTag::Focus, oss.str());
        }
        return true;
    }
    return false;
}

void FocusManager::touch(int64_t now_ms) {
    state_.last_active_at_ms = now_ms;
}

} // namespace simulacrum::agent
