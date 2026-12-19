#pragma once

#include "agent/app/debug_logger.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace simulacrum::agent {

struct ContextBudgetConfig {
    int32_t hard_n_ctx                    = 8192;
    int32_t soft_budget_tokens            = 4096;
    int32_t pos3_shallow_max_tokens       = 500;
    int32_t pos3_expansion_max_tokens     = 900;
    int32_t working_memory_trigger_tokens = 2400;
    size_t  sliding_block_turns           = 6;
    int32_t max_response_tokens           = 512;
};

struct RecallConfig {
    float   warm_topic_threshold     = 0.42f;
    float   global_threshold         = 0.45f;
    float   dormant_wake_threshold   = 0.62f;
    float   dormant_margin_over_warm = 0.12f;
    float   strong_association_threshold = 0.62f;
    size_t  strong_association_max_items = 4;
    float   entity_exact_boost       = 0.15f;
    int64_t focus_cooldown_sec       = 1800;
    size_t  shallow_top_k            = 8;
    size_t  max_expanded_episodes    = 2;
    size_t  max_expanded_doc_anchors = 2;
    size_t  max_expanded_neighbors   = 4;
    int     max_superseded_chain     = 3;
    size_t  max_conflict_items       = 3;
};

struct ConsolidationConfig {
    bool                     enabled                     = true;
    int64_t                  idle_trigger_sec            = 60;
    size_t                   min_turns_for_consolidation = 4;
    size_t                   max_turns_per_batch         = 12;
    size_t                   candidate_top_k             = 10;
    float                    dedup_cosine_threshold      = 0.90f;
    size_t                   max_atomic_sentences        = 2;
    int                      gatekeeper_max_retries      = 2;
    std::vector<std::string> domains = {
        "Pribadi", "Proyek", "Teknis", "Pengetahuan", "Tugas", "Umum"
    };
};

struct PersonaRuntimeConfig {
    bool        enabled                     = false;
    std::string emotion_model               = "plutchik";
    int64_t     idle_decay_sec              = 1800;
    int64_t     quick_reply_max_sec         = 10;
    size_t      default_history_window      = 6;
    float       evolved_prune_min_weight    = 0.15f;
    bool        startup_greeting            = false;
    int32_t     startup_greeting_max_tokens = 128;
};

struct CognitiveRuntimeConfig {
    bool        enabled                    = true;
    std::string worker_session_id          = "lam-worker";
    std::string workspace_root             = ".";
    bool        use_gbnf_grammar           = true;
    bool        allow_workspace_write_auto = false;
    int         default_max_steps          = 10;
    int64_t     default_reply_max_defer_ms = 25000;
    bool        allow_deferred_reply       = true;
    bool        allow_silence              = true;
    bool        three_tier_enabled              = true;
    float       tier1_intent_confidence_min     = 0.42f;
    float       memory_persist_medium_threshold = 0.50f;
    float       memory_persist_high_threshold   = 0.75f;
};

struct TierModelConfig {
    std::string llm_config_path;
    std::string session_id;
    std::string thinking_mode = "inherit";
    int32_t max_tokens = 512;
    bool pin_in_memory = false;
    int eviction_priority = 1;
};

struct NexusAgentConfig {
    bool enabled = false;
    std::string config_path = "config/nexus.json";
    size_t max_pending_turns = 16;
    int64_t tui_clock_interval_ms = 250;
};

struct AgentConfig {
    std::string runtime_config_path    = "config/runtime.json";
    std::string llm_chat_config_path   = "config/llm.json";
    std::string llm_writer_config_path = "config/llm_writer.json";
    std::string embedding_config_path  = "config/embedding.machina.json";
    std::string intent_config_path     = "config/intents.lam.v5.json";
    std::string tool_intent_config_path = "config/intents.tool.v5.json";
    std::string memory_config_path     = "config/memory.json";
    std::string memory_activation_config_path = "config/memory_activation.json";
    size_t memory_activation_max_results = 5;
    double memory_activation_min_score = 0.0;
    double memory_activation_recency_weight = 0.0;
    bool memory_activation_enabled = true;

    std::string memory_storage_dir_override;
    std::string chat_session_id         = "lam-chat";
    std::string writer_session_id       = "lam-writer";
    bool        strip_thinking          = true;
    bool        strict_memory_grounding = true;
    bool        enable_startup_greeting = false; // disinkronkan dengan persona.startup_greeting
    std::string agent_identity_prompt =
        "Kamu adalah LAM (Simulacrum Associative Mind), asisten AI lokal yang ringkas, akurat, dan jujur secara epistemik.";

    ContextBudgetConfig  budget;
    RecallConfig         recall;
    ConsolidationConfig  consolidation;
    PersonaRuntimeConfig persona;
    CognitiveRuntimeConfig cognitive;
    TierModelConfig tier_chat;
    TierModelConfig tier_reasoning;
    TierModelConfig tier_worker;
    DebugLoggerConfig    debug;
    NexusAgentConfig nexus;
};

AgentConfig parse_agent_config(const std::string& json_text);
AgentConfig load_agent_config(const std::string& json_path);

} // namespace simulacrum::agent
