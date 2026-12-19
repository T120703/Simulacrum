#include <nlohmann/json.hpp>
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
        const std::string old_id = state_.warm_topic_id;
        const std::string old_topic = state_.warm_topic_id + "(" + state_.warm_topic_label + ")";
        state_.warm_topic_id.clear();
        state_.warm_topic_label.clear();
        state_.warm_domain.clear();
        if (logger_ && logger_->enabled()) {
            TraceNodeInput node;
            node.tag       = LogTag::Focus;
            node.node_kind = "focus_cooldown";
            node.edge_rel  = "shifted_focus";
            node.topic_id  = old_id;
            node.summary   = "cooldown=true cleared_warm=" + old_topic +
                             " idle_sec=" + std::to_string(elapsed_ms / 1000);
            if (logger_->config().split_long_logs) {
                node.artifact_category = "selections";
                node.artifact_payload  = nlohmann::json{
                    {"event", "cooldown"}, {"cleared_warm", old_topic}, {"idle_sec", elapsed_ms / 1000}
                }.dump();
                node.payload_is_json = true;
            }
            (void)logger_->log_node(node);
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

    auto log_shift = [&](const std::string& event, const std::string& previous, const std::string& summary) {
        TraceNodeInput node;
        node.tag = LogTag::Focus;
        node.node_kind = "focus_shift";
        node.edge_rel = "shifted_focus";
        node.topic_id = dormant_topic_id;
        node.summary = summary;
        if (logger_->config().split_long_logs) {
            node.artifact_category = "selections";
            node.payload_is_json = true;
            node.artifact_payload = nlohmann::json{{"event", event}, {"prev_topic_id", previous},
                {"topic_id", dormant_topic_id}, {"topic_label", dormant_topic_label}, {"domain", dormant_domain},
                {"best_warm_score", best_warm_score}, {"best_dormant_score", best_dormant_score}}.dump();
        }
        logger_->log_node(node);
    };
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
                log_shift("warm_topic_acquired", "", oss.str());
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
            log_shift("focus_shift", prev, oss.str());
        }
        return true;
    }
    return false;
}

void FocusManager::touch(int64_t now_ms) {
    state_.last_active_at_ms = now_ms;
}

} // namespace simulacrum::agent
