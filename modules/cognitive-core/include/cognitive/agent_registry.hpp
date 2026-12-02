#pragma once
#include "cognitive/tool_registry.hpp"
#include <atomic>
#include <map>
#include <memory>
#include <mutex>

namespace simulacrum::cognitive {
using WorkerDecideFn = std::function<std::string(
    const std::string& system_prompt,
    const std::string& user_prompt,
    const std::string& gbnf_grammar,
    const std::shared_ptr<std::atomic<bool>>& abort_signal,
    bool& cancelled_out,
    std::string& error_out)>;

struct AgentProfile {
    std::string agent_id;
    std::vector<std::string> capabilities, allowed_tools;
    std::string role_instruction;
    ToolRiskTier max_risk_tier = ToolRiskTier::SideEffectExec;
    WorkerDecideFn custom_worker_fn;
};
class AgentRegistry {
public:
    explicit AgentRegistry(const ToolRegistry& tools);
    bool register_agent(AgentProfile profile);
    bool unregister_agent(const std::string& id);
    std::optional<AgentProfile> find_by_id(const std::string& id) const;
    AgentProfile find_for_capability(const std::string& capability) const;
    bool is_tool_allowed(const AgentProfile&, const std::string& name) const;
    std::string render_filtered_tools_prompt(const AgentProfile&, const ToolRegistry&) const;
    std::vector<AgentProfile> list() const;
private:
    const ToolRegistry& tools_;
    mutable std::mutex mutex_;
    std::map<std::string, AgentProfile> profiles_;
};
}
