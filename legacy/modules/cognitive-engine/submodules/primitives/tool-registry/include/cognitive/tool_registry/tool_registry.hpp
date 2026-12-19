#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::cognitive {

enum class ToolRiskTier : uint8_t {
    ReadOnly = 0,
    WorkspaceWrite = 1,
    SideEffectExec = 2,
    Privileged = 3,
};

inline const char* tool_risk_tier_name(ToolRiskTier tier) {
    switch (tier) {
        case ToolRiskTier::ReadOnly: return "read_only";
        case ToolRiskTier::WorkspaceWrite: return "workspace_write";
        case ToolRiskTier::SideEffectExec: return "side_effect_exec";
        case ToolRiskTier::Privileged:     return "privileged";
    }
    return "privileged";
}

struct ToolPolicy {
    bool allow_workspace_write_auto = false;
    bool allow_side_effect_auto = false;
    size_t default_max_output_chars = 1500;
};

struct ToolResult {
    bool ok = false;
    std::string output;
    std::string error;
    bool truncated = false;
};

using ToolHandler = std::function<ToolResult(const std::string& args_raw,
                                             const std::string& workspace_root)>;

struct ToolSpec {
    std::string name;
    std::string description;
    std::string args_hint;
    ToolRiskTier risk_tier = ToolRiskTier::ReadOnly;
    size_t max_output_chars = 0;
    ToolHandler handler;
};

class ToolRegistry {
public:
    bool register_tool(ToolSpec spec);
    bool register_tool_if_absent(ToolSpec spec);
    bool unregister_tool(const std::string& name);

    const ToolSpec* find(const std::string& name) const;
    std::optional<ToolSpec> get_spec(const std::string& name) const;
    std::vector<ToolSpec> list_specs() const;

    bool requires_approval(const std::string& name, const ToolPolicy& policy) const;

    ToolResult execute(const std::string& name,
                       const std::string& args_raw,
                       const std::string& workspace_root,
                       const ToolPolicy& policy = {}) const;

    void register_builtin_workspace_tools();
    std::string render_tools_prompt() const;

    static bool resolve_sandboxed_path(const std::string& workspace_root,
                                       const std::string& rel_or_abs,
                                       std::string& canonical_out,
                                       std::string& error_out);

private:
    mutable std::mutex mutex_;
    std::unordered_map<std::string, std::shared_ptr<const ToolSpec>> tools_;
    std::vector<std::shared_ptr<const ToolSpec>> retired_specs_;
};

} // namespace simulacrum::cognitive
