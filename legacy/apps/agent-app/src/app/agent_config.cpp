#include "agent/app/agent_config.hpp"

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
        cfg.tool_intent_config_path = p.value("tool_intent", cfg.tool_intent_config_path);
        cfg.memory_config_path     = p.value("memory",     cfg.memory_config_path);
        cfg.memory_activation_config_path = p.value("memory_activation", cfg.memory_activation_config_path);
        cfg.nexus.config_path = p.value("nexus", cfg.nexus.config_path);
    }

    cfg.chat_session_id         = obj.value("chat_session_id",         cfg.chat_session_id);
    if (obj.contains("memory_activation") && obj["memory_activation"].is_object()) {
        const auto& ma = obj["memory_activation"];
        cfg.memory_activation_enabled = ma.value("enabled", cfg.memory_activation_enabled);
        cfg.memory_activation_max_results = ma.value("max_results", cfg.memory_activation_max_results);
        cfg.memory_activation_min_score = ma.value("min_score", cfg.memory_activation_min_score);
        cfg.memory_activation_recency_weight = ma.value("recency_weight", cfg.memory_activation_recency_weight);
    }
    if (obj.contains("nexus") && obj["nexus"].is_object()) {
        const auto& nx = obj["nexus"];
        cfg.nexus.enabled = nx.value("enabled", cfg.nexus.enabled);
        cfg.nexus.config_path = nx.value("config_path", cfg.nexus.config_path);
        cfg.nexus.max_pending_turns = nx.value("max_pending_turns", cfg.nexus.max_pending_turns);
        cfg.nexus.tui_clock_interval_ms = nx.value("tui_clock_interval_ms", cfg.nexus.tui_clock_interval_ms);
        if (cfg.nexus.max_pending_turns == 0 || cfg.nexus.tui_clock_interval_ms <= 0)
            throw std::runtime_error("nexus.max_pending_turns and tui_clock_interval_ms must be positive");
    }
    cfg.writer_session_id       = obj.value("writer_session_id",       cfg.writer_session_id);
    cfg.strip_thinking          = obj.value("strip_thinking",          cfg.strip_thinking);
    cfg.strict_memory_grounding = obj.value("strict_memory_grounding", cfg.strict_memory_grounding);
    cfg.enable_startup_greeting = obj.value("enable_startup_greeting", cfg.enable_startup_greeting);
    cfg.persona.startup_greeting = cfg.enable_startup_greeting;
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
        cfg.recall.strong_association_threshold = r.value("strong_association_threshold", cfg.recall.strong_association_threshold);
        cfg.recall.strong_association_max_items = r.value("strong_association_max_items", cfg.recall.strong_association_max_items);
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

    if (obj.contains("persona") && obj["persona"].is_object()) {
        const auto& p = obj["persona"];
        cfg.persona.enabled                     = p.value("enabled",                     cfg.persona.enabled);
        cfg.persona.emotion_model               = p.value("emotion_model",               cfg.persona.emotion_model);
        cfg.persona.idle_decay_sec              = p.value("idle_decay_sec",              cfg.persona.idle_decay_sec);
        cfg.persona.quick_reply_max_sec         = p.value("quick_reply_max_sec",         cfg.persona.quick_reply_max_sec);
        cfg.persona.default_history_window      = p.value("default_history_window",      cfg.persona.default_history_window);
        cfg.persona.evolved_prune_min_weight    = p.value("evolved_prune_min_weight",    cfg.persona.evolved_prune_min_weight);
        cfg.persona.startup_greeting            = p.value("startup_greeting",            cfg.persona.startup_greeting);
        cfg.persona.startup_greeting_max_tokens = p.value("startup_greeting_max_tokens", cfg.persona.startup_greeting_max_tokens);
        cfg.enable_startup_greeting             = cfg.persona.startup_greeting;
    }

    if (obj.contains("cognitive") && obj["cognitive"].is_object()) {
        const auto& cg = obj["cognitive"];
        cfg.cognitive.enabled                    = cg.value("enabled",                    cfg.cognitive.enabled);
        cfg.cognitive.worker_session_id          = cg.value("worker_session_id",          cfg.cognitive.worker_session_id);
        cfg.cognitive.workspace_root             = cg.value("workspace_root",             cfg.cognitive.workspace_root);
        cfg.cognitive.use_gbnf_grammar           = cg.value("use_gbnf_grammar",           cfg.cognitive.use_gbnf_grammar);
        cfg.cognitive.allow_workspace_write_auto = cg.value("allow_workspace_write_auto", cfg.cognitive.allow_workspace_write_auto);
        cfg.cognitive.default_max_steps          = cg.value("default_max_steps",          cfg.cognitive.default_max_steps);
        cfg.cognitive.default_reply_max_defer_ms = cg.value("default_reply_max_defer_ms", cfg.cognitive.default_reply_max_defer_ms);
        cfg.cognitive.allow_deferred_reply       = cg.value("allow_deferred_reply",       cfg.cognitive.allow_deferred_reply);
        cfg.cognitive.allow_silence              = cg.value("allow_silence",              cfg.cognitive.allow_silence);
        cfg.cognitive.three_tier_enabled              = cg.value("three_tier_enabled",              cfg.cognitive.three_tier_enabled);
        cfg.cognitive.tier1_intent_confidence_min     = cg.value("tier1_intent_confidence_min",     cfg.cognitive.tier1_intent_confidence_min);
        cfg.cognitive.memory_persist_medium_threshold = cg.value("memory_persist_medium_threshold", cfg.cognitive.memory_persist_medium_threshold);
        cfg.cognitive.memory_persist_high_threshold   = cg.value("memory_persist_high_threshold",   cfg.cognitive.memory_persist_high_threshold);
    }

    cfg.tier_chat.llm_config_path = cfg.llm_chat_config_path;
    cfg.tier_chat.session_id = cfg.chat_session_id;
    cfg.tier_chat.thinking_mode = "disabled";
    cfg.tier_chat.max_tokens = cfg.budget.max_response_tokens;
    cfg.tier_chat.pin_in_memory = true;
    cfg.tier_chat.eviction_priority = 0;
    cfg.tier_reasoning.llm_config_path = cfg.llm_chat_config_path;
    cfg.tier_reasoning.session_id = "lam-reasoning";
    cfg.tier_reasoning.thinking_mode = "auto";
    cfg.tier_reasoning.max_tokens = 768;
    cfg.tier_reasoning.eviction_priority = 1;
    cfg.tier_worker.llm_config_path = cfg.llm_writer_config_path;
    cfg.tier_worker.session_id = cfg.cognitive.worker_session_id;
    cfg.tier_worker.thinking_mode = "disabled";
    cfg.tier_worker.max_tokens = 256;
    cfg.tier_worker.eviction_priority = 2;

    if (obj.contains("tiers") && obj["tiers"].is_object()) {
        const auto& tiers = obj["tiers"];
        auto read_tier = [](const nlohmann::json& value, TierModelConfig& tier) {
            if (!value.is_object()) return;
            tier.llm_config_path = value.value("llm_config", tier.llm_config_path);
            tier.session_id = value.value("session_id", tier.session_id);
            tier.thinking_mode = value.value("thinking_mode", tier.thinking_mode);
            tier.max_tokens = value.value("max_tokens", tier.max_tokens);
            tier.pin_in_memory = value.value("pin_in_memory", tier.pin_in_memory);
            tier.eviction_priority = value.value("eviction_priority", tier.eviction_priority);
        };
        if (tiers.contains("chat")) read_tier(tiers["chat"], cfg.tier_chat);
        if (tiers.contains("reasoning")) read_tier(tiers["reasoning"], cfg.tier_reasoning);
        if (tiers.contains("worker")) read_tier(tiers["worker"], cfg.tier_worker);
        if (!cfg.tier_chat.llm_config_path.empty()) cfg.llm_chat_config_path = cfg.tier_chat.llm_config_path;
        if (!cfg.tier_chat.session_id.empty()) cfg.chat_session_id = cfg.tier_chat.session_id;
        if (!cfg.tier_worker.session_id.empty()) cfg.cognitive.worker_session_id = cfg.tier_worker.session_id;
    }

    if (obj.contains("debug") && obj["debug"].is_object()) {
        const auto& d = obj["debug"];
        cfg.debug.enabled               = d.value("enabled",               cfg.debug.enabled);
        cfg.debug.log_file              = d.value("log_file",              cfg.debug.log_file);
        cfg.debug.split_long_logs       = d.value("split_long_logs",       cfg.debug.split_long_logs);
        cfg.debug.artifact_dir          = d.value("artifact_dir",          cfg.debug.artifact_dir);
        cfg.debug.graph_db              = d.value("graph_db",              cfg.debug.graph_db);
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
