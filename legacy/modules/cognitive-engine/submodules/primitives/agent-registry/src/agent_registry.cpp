#include "cognitive/agent_registry/agent_registry.hpp"
#include <algorithm>

namespace simulacrum::cognitive {

AgentRegistry::AgentRegistry(const ToolRegistry& tools) : tools_(tools) {
    register_agent({"general", {"general"}, {}, "", ToolRiskTier::SideEffectExec, {}});
}

bool AgentRegistry::register_agent(AgentProfile profile) {
    if (profile.agent_id.empty()) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    profiles_.insert_or_assign(profile.agent_id, std::move(profile));
    return true;
}

bool AgentRegistry::unregister_agent(const std::string& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    return id != "general" && profiles_.erase(id) != 0;
}

std::optional<AgentProfile> AgentRegistry::find_by_id(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = profiles_.find(id);
    if (it == profiles_.end()) return {};
    return it->second;
}

AgentProfile AgentRegistry::find_for_capability(const std::string& cap) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& entry : profiles_) {
        const auto& caps = entry.second.capabilities;
        if (std::find(caps.begin(), caps.end(), cap) != caps.end()) return entry.second;
    }
    return profiles_.at("general");
}

std::vector<AgentProfile> AgentRegistry::list() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<AgentProfile> result;
    for (const auto& entry : profiles_) result.push_back(entry.second);
    return result;
}

bool AgentRegistry::is_tool_allowed(const AgentProfile& p, const std::string& name) const {
    const auto* spec = tools_.find(name);
    return spec && spec->risk_tier <= p.max_risk_tier &&
           (p.allowed_tools.empty() || std::find(p.allowed_tools.begin(), p.allowed_tools.end(), name) != p.allowed_tools.end());
}

std::string AgentRegistry::render_filtered_tools_prompt(const AgentProfile& p, const ToolRegistry& tools) const {
    ToolRegistry filtered;
    for (auto spec : tools.list_specs())
        if (is_tool_allowed(p, spec.name)) filtered.register_tool(std::move(spec));
    return filtered.render_tools_prompt();
}
}
