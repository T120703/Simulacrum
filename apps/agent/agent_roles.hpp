#pragma once
#include "memoria/memoria.hpp"
#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace simulacrum::agent {

struct SpeakerRoleConfig {
    size_t token_budget = 1024;
    size_t max_tokens = 256;
    size_t history_window_turns = 4;
    size_t max_evidence_hits = 4;
    size_t max_entry_chars = 220;
    bool dedupe_active_chat = true;
    std::string episode_render_mode = "compact"; // "compact" or "full"
    std::vector<std::string> allowed_tools = {"request_orchestrator", "manage_tasks"};
    std::vector<std::string> disallowed_grounding_modes = {
        "memory_miss", "social_unknown", "natural_statement", "explicit_note"
    };
    bool plain_text_fallback = false;
    bool concise_prompts = false;

    bool tool_allowed(const std::string& tool_name, const std::string& grounding_mode) const;
};

struct OrchestratorRoleConfig {
    size_t token_budget = 2048;
    size_t max_tokens = 384;
    size_t max_iterations = 4;
    size_t max_plan_iterations = 10;
    size_t max_parallel_workers = 1;
    std::vector<std::string> allowed_tools = {
        "manage_plan", "dispatch_worker", "report_to_speaker", "finish_background"
    };
    std::vector<std::string> closing_tools = {
        "report_to_speaker", "finish_background"
    };
    bool flat_plan_mode = false;

    std::vector<std::string> tools_for_step(size_t step_index, size_t max_steps = 0) const;
};

struct WorkerRoleConfig {
    size_t token_budget = 1536;
    size_t max_tokens = 256;
    size_t max_iterations = 3;
    size_t max_excerpt_chars = 360;
    bool read_only = true;
    std::vector<std::string> allowed_tools;
    std::vector<std::string> closing_tools;
    bool narrow_tools = false;

    std::vector<std::string> tools_for_step(size_t step_index, size_t max_steps = 0) const;
};

struct RoleProfileConfig {
    std::string name;
    SpeakerRoleConfig speaker;
    OrchestratorRoleConfig orchestrator;
    std::map<std::string, WorkerRoleConfig> workers;

    const WorkerRoleConfig* worker(const std::string& worker_type) const;
};

struct AgentRolesConfig {
    std::string default_profile = "auto";
    size_t tiny_threshold_context = 0;
    size_t compact_threshold_context = 8192;
    RoleProfileConfig tiny;
    RoleProfileConfig compact;
    RoleProfileConfig standard;

    static AgentRolesConfig defaults();
    static AgentRolesConfig from_json(const memoria::Json& j);

    std::string select_profile_name(size_t effective_context) const;
    const RoleProfileConfig& select_profile(size_t effective_context) const;
};

// Truncate UTF-8 text to at most max_bytes without splitting a multi-byte codepoint.
std::string truncate_utf8_safe(const std::string& text,
                               size_t max_bytes,
                               const std::string& ellipsis = "...");

} // namespace simulacrum::agent
