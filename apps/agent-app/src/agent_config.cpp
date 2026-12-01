#include "agent/agent_config.hpp"

#include <nlohmann/json.hpp>

#include <fstream>
#include <sstream>
#include <stdexcept>

namespace simulacrum::agent {

AgentConfig parse_agent_config(const std::string& json_text) {
    auto root = nlohmann::json::parse(json_text);
    if (!root.is_object()) {
        throw std::runtime_error("AgentConfig root harus JSON object");
    }
    const auto& obj = root.contains("agent") && root["agent"].is_object()
                          ? root["agent"]
                          : root;

    AgentConfig cfg;
    if (obj.contains("paths") && obj["paths"].is_object()) {
        const auto& p = obj["paths"];
        cfg.runtime_config_path    = p.value("runtime",    cfg.runtime_config_path);
        cfg.llm_chat_config_path   = p.value("llm_chat",   cfg.llm_chat_config_path);
        cfg.llm_writer_config_path = p.value("llm_writer", cfg.llm_writer_config_path);
        cfg.embedding_config_path  = p.value("embedding",  cfg.embedding_config_path);
        cfg.intent_config_path     = p.value("intent",     cfg.intent_config_path);
        cfg.memory_config_path     = p.value("memory",     cfg.memory_config_path);
    }

    cfg.chat_session_id       = obj.value("chat_session_id",       cfg.chat_session_id);
    cfg.writer_session_id     = obj.value("writer_session_id",     cfg.writer_session_id);
    cfg.strip_thinking          = obj.value("strip_thinking",          cfg.strip_thinking);
    cfg.enable_startup_greeting = obj.value("enable_startup_greeting", cfg.enable_startup_greeting);
    cfg.agent_identity_prompt   = obj.value("agent_identity_prompt",   cfg.agent_identity_prompt);

    if (obj.contains("context_budget") && obj["context_budget"].is_object()) {
        const auto& b = obj["context_budget"];
        cfg.budget.hard_n_ctx                    = b.value("hard_n_ctx",                    cfg.budget.hard_n_ctx);
        cfg.budget.soft_budget_tokens            = b.value("soft_budget_tokens",            cfg.budget.soft_budget_tokens);
        cfg.budget.pos3_shallow_max_tokens       = b.value("pos3_shallow_max_tokens",       cfg.budget.pos3_shallow_max_tokens);
        cfg.budget.pos3_expansion_max_tokens     = b.value("pos3_expansion_max_tokens",     cfg.budget.pos3_expansion_max_tokens);
        cfg.budget.working_memory_trigger_tokens = b.value("working_memory_trigger_tokens", cfg.budget.working_memory_trigger_tokens);
        cfg.budget.sliding_block_turns           = b.value("sliding_block_turns",           cfg.budget.sliding_block_turns);
        cfg.budget.max_response_tokens           = b.value("max_response_tokens",           cfg.budget.max_response_tokens);
    }

    if (obj.contains("recall") && obj["recall"].is_object()) {
        const auto& r = obj["recall"];
        cfg.recall.warm_topic_threshold     = r.value("warm_topic_threshold",     cfg.recall.warm_topic_threshold);
        cfg.recall.global_threshold         = r.value("global_threshold",         cfg.recall.global_threshold);
        cfg.recall.dormant_wake_threshold   = r.value("dormant_wake_threshold",   cfg.recall.dormant_wake_threshold);
        cfg.recall.dormant_margin_over_warm = r.value("dormant_margin_over_warm", cfg.recall.dormant_margin_over_warm);
        cfg.recall.entity_exact_boost       = r.value("entity_exact_boost",       cfg.recall.entity_exact_boost);
        cfg.recall.focus_cooldown_sec       = r.value("focus_cooldown_sec",       cfg.recall.focus_cooldown_sec);
        cfg.recall.shallow_top_k            = r.value("shallow_top_k",            cfg.recall.shallow_top_k);
        cfg.recall.max_expanded_episodes    = r.value("max_expanded_episodes",    cfg.recall.max_expanded_episodes);
        cfg.recall.max_expanded_doc_anchors = r.value("max_expanded_doc_anchors", cfg.recall.max_expanded_doc_anchors);
        cfg.recall.max_expanded_neighbors   = r.value("max_expanded_neighbors",   cfg.recall.max_expanded_neighbors);
        cfg.recall.max_superseded_chain     = r.value("max_superseded_chain",     cfg.recall.max_superseded_chain);
        cfg.recall.max_conflict_items       = r.value("max_conflict_items",       cfg.recall.max_conflict_items);
    }

    if (obj.contains("consolidation") && obj["consolidation"].is_object()) {
        const auto& c = obj["consolidation"];
        cfg.consolidation.enabled                     = c.value("enabled",                     cfg.consolidation.enabled);
        cfg.consolidation.idle_trigger_sec            = c.value("idle_trigger_sec",            cfg.consolidation.idle_trigger_sec);
        cfg.consolidation.min_turns_for_consolidation = c.value("min_turns_for_consolidation", cfg.consolidation.min_turns_for_consolidation);
        cfg.consolidation.max_turns_per_batch         = c.value("max_turns_per_batch",         cfg.consolidation.max_turns_per_batch);
        cfg.consolidation.candidate_top_k             = c.value("candidate_top_k",             cfg.consolidation.candidate_top_k);
        cfg.consolidation.dedup_cosine_threshold      = c.value("dedup_cosine_threshold",      cfg.consolidation.dedup_cosine_threshold);
        cfg.consolidation.max_atomic_sentences        = c.value("max_atomic_sentences",        cfg.consolidation.max_atomic_sentences);
        cfg.consolidation.gatekeeper_max_retries      = c.value("gatekeeper_max_retries",      cfg.consolidation.gatekeeper_max_retries);
        if (c.contains("domains") && c["domains"].is_array() && !c["domains"].empty()) {
            cfg.consolidation.domains = c["domains"].get<std::vector<std::string>>();
        }
    }

    if (obj.contains("debug") && obj["debug"].is_object()) {
        const auto& d = obj["debug"];
        cfg.debug.enabled               = d.value("enabled",               cfg.debug.enabled);
        cfg.debug.log_file              = d.value("log_file",              cfg.debug.log_file);
        cfg.debug.log_full_prompt       = d.value("log_full_prompt",       cfg.debug.log_full_prompt);
        cfg.debug.log_llm_reasoning     = d.value("log_llm_reasoning",     cfg.debug.log_llm_reasoning);
        cfg.debug.log_consolidation_raw = d.value("log_consolidation_raw", cfg.debug.log_consolidation_raw);
        cfg.debug.ring_buffer_size      = d.value("ring_buffer_size",      cfg.debug.ring_buffer_size);
    }

    if (cfg.budget.hard_n_ctx < 512 || cfg.budget.soft_budget_tokens > cfg.budget.hard_n_ctx) {
        throw std::runtime_error("context_budget tidak valid (pastikan soft_budget_tokens <= hard_n_ctx)");
    }
    return cfg;
}

AgentConfig load_agent_config(const std::string& json_path) {
    std::ifstream f(json_path, std::ios::binary);
    if (!f) throw std::runtime_error("Tidak dapat membuka AgentConfig: " + json_path);
    std::ostringstream ss;
    ss << f.rdbuf();
    return parse_agent_config(ss.str());
}

} // namespace simulacrum::agent
