#include "agent_roles.hpp"
#include <algorithm>
#include <cctype>

namespace simulacrum::agent {
namespace {
using memoria::Json;

std::vector<std::string> read_string_array(const Json& obj,
                                           const char* key,
                                           const std::vector<std::string>& fallback) {
    if (!obj.contains(key) || !obj.at(key).is_array()) return fallback;
    std::vector<std::string> out;
    for (const auto& item : obj.at(key)) {
        if (item.is_string() && !item.get<std::string>().empty()) {
            out.push_back(item.get<std::string>());
        }
    }
    return out;
}

size_t read_min_size(const Json& obj, const char* key, size_t fallback, size_t min_val) {
    if (!obj.contains(key) || !obj.at(key).is_number_integer() && !obj.at(key).is_number_unsigned()) {
        return fallback;
    }
    if (obj.at(key).is_number_integer()) {
        const auto v = obj.at(key).get<int64_t>();
        if (v < 0) return min_val;
        return std::max<size_t>(min_val, static_cast<size_t>(v));
    }
    return std::max<size_t>(min_val, obj.at(key).get<size_t>());
}

std::vector<std::string> select_step_tools(size_t step_index,
                                           size_t max_steps,
                                           size_t default_max_iterations,
                                           const std::vector<std::string>& allowed_tools,
                                           const std::vector<std::string>& closing_tools) {
    const size_t effective_max = max_steps > 0 ? max_steps : default_max_iterations;
    if (effective_max > 0 && step_index + 1 >= effective_max && !closing_tools.empty()) {
        return closing_tools;
    }
    return allowed_tools;
}

SpeakerRoleConfig parse_speaker(const Json& j, SpeakerRoleConfig cfg) {
    if (!j.is_object()) return cfg;
    cfg.token_budget = read_min_size(j, "token_budget", cfg.token_budget, 64);
    cfg.max_tokens = read_min_size(j, "max_tokens", cfg.max_tokens, 16);
    cfg.history_window_turns = read_min_size(j, "history_window_turns", cfg.history_window_turns, 0);
    cfg.max_evidence_hits = read_min_size(j, "max_evidence_hits", cfg.max_evidence_hits, 1);
    cfg.max_entry_chars = read_min_size(j, "max_entry_chars", cfg.max_entry_chars, 16);
    cfg.dedupe_active_chat = j.value("dedupe_active_chat", cfg.dedupe_active_chat);
    if (j.contains("episode_render_mode") && j.at("episode_render_mode").is_string()) {
        const auto mode = j.at("episode_render_mode").get<std::string>();
        if (mode == "compact" || mode == "full") cfg.episode_render_mode = mode;
    }
    cfg.allowed_tools = read_string_array(j, "allowed_tools", cfg.allowed_tools);
    cfg.disallowed_grounding_modes =
        read_string_array(j, "disallowed_grounding_modes", cfg.disallowed_grounding_modes);
    cfg.plain_text_fallback = j.value("plain_text_fallback", cfg.plain_text_fallback);
    cfg.concise_prompts = j.value("concise_prompts", cfg.concise_prompts);
    return cfg;
}

OrchestratorRoleConfig parse_orchestrator(const Json& j, OrchestratorRoleConfig cfg) {
    if (!j.is_object()) return cfg;
    cfg.token_budget = read_min_size(j, "token_budget", cfg.token_budget, 64);
    cfg.max_tokens = read_min_size(j, "max_tokens", cfg.max_tokens, 16);
    cfg.max_iterations = read_min_size(j, "max_iterations", cfg.max_iterations, 1);
    cfg.max_plan_iterations = read_min_size(j, "max_plan_iterations", cfg.max_plan_iterations, cfg.max_iterations);
    cfg.max_parallel_workers = read_min_size(j, "max_parallel_workers", cfg.max_parallel_workers, 1);
    cfg.allowed_tools = read_string_array(j, "allowed_tools", cfg.allowed_tools);
    cfg.closing_tools = read_string_array(j, "closing_tools", cfg.closing_tools);
    cfg.flat_plan_mode = j.value("flat_plan_mode", cfg.flat_plan_mode);
    return cfg;
}

WorkerRoleConfig parse_worker(const Json& j, WorkerRoleConfig cfg) {
    if (!j.is_object()) return cfg;
    cfg.token_budget = read_min_size(j, "token_budget", cfg.token_budget, 64);
    cfg.max_tokens = read_min_size(j, "max_tokens", cfg.max_tokens, 16);
    cfg.max_iterations = read_min_size(j, "max_iterations", cfg.max_iterations, 1);
    cfg.max_excerpt_chars = read_min_size(j, "max_excerpt_chars", cfg.max_excerpt_chars, 32);
    cfg.read_only = j.value("read_only", cfg.read_only);
    cfg.allowed_tools = read_string_array(j, "allowed_tools", cfg.allowed_tools);
    cfg.closing_tools = read_string_array(j, "closing_tools", cfg.closing_tools);
    cfg.narrow_tools = j.value("narrow_tools", cfg.narrow_tools);
    return cfg;
}

RoleProfileConfig parse_profile(const Json& j, RoleProfileConfig cfg) {
    if (!j.is_object()) return cfg;
    if (j.contains("speaker")) cfg.speaker = parse_speaker(j.at("speaker"), std::move(cfg.speaker));
    if (j.contains("orchestrator")) {
        cfg.orchestrator = parse_orchestrator(j.at("orchestrator"), std::move(cfg.orchestrator));
    }
    if (j.contains("workers") && j.at("workers").is_object()) {
        for (const auto& [type, spec] : j.at("workers").items()) {
            WorkerRoleConfig base;
            if (auto it = cfg.workers.find(type); it != cfg.workers.end()) base = it->second;
            cfg.workers[type] = parse_worker(spec, std::move(base));
        }
    }
    return cfg;
}

bool is_utf8_continuation(unsigned char c) {
    return (c & 0xC0) == 0x80;
}

size_t utf8_safe_cut(const std::string& text, size_t max_bytes) {
    if (max_bytes >= text.size()) return text.size();
    size_t keep = max_bytes;
    while (keep > 0 && is_utf8_continuation(static_cast<unsigned char>(text[keep]))) {
        --keep;
    }
    return keep;
}
} // namespace

bool SpeakerRoleConfig::tool_allowed(const std::string& tool_name,
                                     const std::string& grounding_mode) const {
    if (tool_name.empty()) return false;
    if (!grounding_mode.empty() &&
        std::find(disallowed_grounding_modes.begin(),
                  disallowed_grounding_modes.end(),
                  grounding_mode) != disallowed_grounding_modes.end()) {
        return false;
    }
    return std::find(allowed_tools.begin(), allowed_tools.end(), tool_name) != allowed_tools.end();
}

std::vector<std::string> OrchestratorRoleConfig::tools_for_step(size_t step_index,
                                                                size_t max_steps) const {
    return select_step_tools(step_index, max_steps, max_iterations, allowed_tools, closing_tools);
}

std::vector<std::string> WorkerRoleConfig::tools_for_step(size_t step_index,
                                                          size_t max_steps) const {
    return select_step_tools(step_index, max_steps, max_iterations, allowed_tools, closing_tools);
}

const WorkerRoleConfig* RoleProfileConfig::worker(const std::string& worker_type) const {
    auto it = workers.find(worker_type);
    return it == workers.end() ? nullptr : &it->second;
}

AgentRolesConfig AgentRolesConfig::defaults() {
    AgentRolesConfig cfg;
    cfg.default_profile = "auto";
    cfg.tiny_threshold_context = 0;
    cfg.compact_threshold_context = 8192;

    cfg.tiny.name = "tiny";
    cfg.tiny.speaker = {
        768, 200, 2, 2, 160, true, "compact",
        {"request_orchestrator", "manage_tasks"},
        {"memory_miss", "social_unknown", "natural_statement", "explicit_note"},
        true, true
    };
    cfg.tiny.orchestrator = {
        1536, 256, 3, 6, 1,
        {"manage_plan", "dispatch_worker", "report_to_speaker", "finish_background"},
        {"report_to_speaker", "finish_background"},
        true
    };
    cfg.tiny.workers = {
        {"retrieval", {1024, 192, 3, 240, true,
            {"search_memory", "read_excerpt", "finish_worker"},
            {"finish_worker"}, true}},
        {"analysis", {1024, 192, 2, 240, true,
            {"recall", "finish_worker"},
            {"finish_worker"}, true}},
        {"consolidation", {1536, 256, 2, 360, false,
            {"compress_episode", "recall", "commit_atomic"},
            {"compress_episode", "commit_atomic"}, true}},
        {"exploration", {1024, 192, 2, 240, true,
            {"choose_focus", "report_result"},
            {"report_result"}, true}},
        {"web", {1536, 256, 3, 450, true,
            {"web_search", "web_fetch", "finish_worker"},
            {"finish_worker"}, true}},
        {"notes", {1536, 384, 3, 640, false,
            {"note_list", "note_search", "note_read", "note_create", "note_update", "note_delete", "finish_worker"},
            {"finish_worker"}, true}}
    };

    cfg.compact.name = "compact";
    cfg.compact.speaker = {
        1024, 256, 4, 4, 220, true, "compact",
        {"request_orchestrator", "manage_tasks"},
        {"memory_miss", "social_unknown", "natural_statement", "explicit_note"},
        false, false
    };
    cfg.compact.orchestrator = {
        2048, 384, 4, 10, 1,
        {"manage_plan", "dispatch_worker", "report_to_speaker", "finish_background"},
        {"report_to_speaker", "finish_background"},
        false
    };
    cfg.compact.workers = {
        {"retrieval", {1536, 256, 3, 360, true,
            {"search_memory", "read_excerpt", "traverse_links", "finish_worker"},
            {"finish_worker"}, false}},
        {"analysis", {1536, 256, 3, 360, true,
            {"recall", "finish_worker"},
            {"finish_worker"}, false}},
        {"consolidation", {2048, 384, 3, 512, false,
            {"compress_episode", "recall", "commit_atomic"},
            {"compress_episode", "commit_atomic"}, false}},
        {"exploration", {1536, 256, 3, 360, true,
            {"choose_focus", "report_result"},
            {"report_result"}, false}},
        {"web", {2048, 384, 4, 700, true,
            {"web_search", "web_fetch", "finish_worker"},
            {"finish_worker"}, false}},
        {"notes", {2048, 640, 4, 1200, false,
            {"note_list", "note_search", "note_read", "note_create", "note_update", "note_delete", "finish_worker"},
            {"finish_worker"}, false}}
    };

    cfg.standard.name = "standard";
    cfg.standard.speaker = {
        2048, 512, 6, 6, 480, true, "compact",
        {"request_orchestrator", "manage_tasks"},
        {"memory_miss", "social_unknown", "natural_statement", "explicit_note"},
        false, false
    };
    cfg.standard.orchestrator = {
        4096, 512, 6, 14, 3,
        {"manage_plan", "dispatch_worker", "report_to_speaker", "finish_background"},
        {"report_to_speaker", "finish_background"},
        false
    };
    cfg.standard.workers = {
        {"retrieval", {3072, 512, 4, 720, true,
            {"search_memory", "read_excerpt", "traverse_links", "finish_worker"},
            {"finish_worker"}, false}},
        {"analysis", {3072, 512, 4, 720, true,
            {"recall", "finish_worker"},
            {"finish_worker"}, false}},
        {"consolidation", {4096, 512, 4, 1024, false,
            {"compress_episode", "recall", "commit_atomic"},
            {"compress_episode", "commit_atomic"}, false}},
        {"exploration", {3072, 512, 4, 720, true,
            {"choose_focus", "report_result"},
            {"report_result"}, false}},
        {"web", {3072, 512, 6, 1400, true,
            {"web_search", "web_fetch", "finish_worker"},
            {"finish_worker"}, false}},
        {"notes", {3072, 640, 6, 2400, false,
            {"note_list", "note_search", "note_read", "note_create", "note_update", "note_delete", "finish_worker"},
            {"finish_worker"}, false}}
    };
    return cfg;
}

AgentRolesConfig AgentRolesConfig::from_json(const Json& j) {
    AgentRolesConfig cfg = defaults();
    if (!j.is_object()) return cfg;
    if (j.contains("default_profile") && j.at("default_profile").is_string()) {
        const auto p = j.at("default_profile").get<std::string>();
        if (p == "auto" || p == "tiny" || p == "compact" || p == "standard") cfg.default_profile = p;
    }
    if (j.contains("tiny_threshold_context") && j.at("tiny_threshold_context").is_number_unsigned()) {
        cfg.tiny_threshold_context = j.at("tiny_threshold_context").get<size_t>();
    }
    cfg.compact_threshold_context =
        read_min_size(j, "compact_threshold_context", cfg.compact_threshold_context, 256);
    if (j.contains("profiles") && j.at("profiles").is_object()) {
        const auto& profiles = j.at("profiles");
        if (profiles.contains("tiny")) {
            cfg.tiny = parse_profile(profiles.at("tiny"), std::move(cfg.tiny));
            cfg.tiny.name = "tiny";
        }
        if (profiles.contains("compact")) {
            cfg.compact = parse_profile(profiles.at("compact"), std::move(cfg.compact));
            cfg.compact.name = "compact";
        }
        if (profiles.contains("standard")) {
            cfg.standard = parse_profile(profiles.at("standard"), std::move(cfg.standard));
            cfg.standard.name = "standard";
        }
    }
    return cfg;
}

std::string AgentRolesConfig::select_profile_name(size_t effective_context) const {
    if (default_profile == "tiny" || default_profile == "compact" || default_profile == "standard") {
        return default_profile;
    }
    if (tiny_threshold_context > 0 && effective_context > 0 &&
        effective_context <= tiny_threshold_context) {
        return "tiny";
    }
    return (effective_context == 0 || effective_context <= compact_threshold_context)
        ? "compact"
        : "standard";
}

const RoleProfileConfig& AgentRolesConfig::select_profile(size_t effective_context) const {
    const auto name = select_profile_name(effective_context);
    if (name == "tiny") return tiny;
    return name == "standard" ? standard : compact;
}

std::string truncate_utf8_safe(const std::string& text,
                               size_t max_bytes,
                               const std::string& ellipsis) {
    if (text.size() <= max_bytes) return text;
    if (max_bytes == 0) return {};
    if (max_bytes <= ellipsis.size()) {
        return text.substr(0, utf8_safe_cut(text, max_bytes));
    }
    size_t keep = utf8_safe_cut(text, max_bytes - ellipsis.size());
    while (keep > 0) {
        const char ch = text[keep - 1];
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            --keep;
        } else {
            break;
        }
    }
    return text.substr(0, keep) + ellipsis;
}

} // namespace simulacrum::agent
