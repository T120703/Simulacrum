#include "cognitive/agent_registry/agent_registry.hpp"

#include <iostream>
#include <stdexcept>

using namespace simulacrum::cognitive;

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("TEST GAGAL: " + message);
}

void test_registration_and_lookup() {
    ToolRegistry tools;
    tools.register_builtin_workspace_tools();
    AgentRegistry agents(tools);

    require(agents.find_by_id("general").has_value(), "agen general tersedia");
    require(!agents.unregister_agent("general"), "agen general tidak boleh dihapus");
    require(!agents.register_agent({"", {"x"}, {}, "", ToolRiskTier::ReadOnly, {}}),
            "agent_id kosong ditolak");

    require(agents.register_agent({"researcher", {"researcher", "audit"}, {"fs_read", "fs_write"},
                                   "Baca bukti", ToolRiskTier::ReadOnly, {}}),
            "registrasi researcher berhasil");

    require(agents.find_for_capability("audit").agent_id == "researcher",
            "lookup capability menemukan researcher");
    require(agents.find_for_capability("unknown_cap").agent_id == "general",
            "capability tak dikenal fallback ke general");

    require(agents.unregister_agent("researcher") && !agents.find_by_id("researcher").has_value(),
            "unregister researcher berhasil");
}

void test_tool_acl_and_filtered_prompt() {
    ToolRegistry tools;
    tools.register_builtin_workspace_tools();
    AgentRegistry agents(tools);

    AgentProfile researcher{"researcher", {"researcher"}, {"fs_read", "fs_write"}, "", ToolRiskTier::ReadOnly, {}};
    agents.register_agent(researcher);

    require(agents.is_tool_allowed(researcher, "fs_read"), "fs_read diizinkan");
    require(!agents.is_tool_allowed(researcher, "fs_list"), "fs_list tidak masuk allowed_tools");
    require(!agents.is_tool_allowed(researcher, "fs_write"), "fs_write melewati max_risk_tier");

    tools.register_tool({"nexus.admin.root", "privileged", "", ToolRiskTier::Privileged, 64,
        [](const std::string&, const std::string&) -> ToolResult {
            return {true, "ok", "", false};
        }});
    AgentProfile ordinary{"ordinary", {"ordinary"}, {"nexus.admin.root"}, "",
                         ToolRiskTier::SideEffectExec, {}};
    AgentProfile privileged{"privileged", {"privileged"}, {"nexus.admin.root"}, "",
                            ToolRiskTier::Privileged, {}};
    require(!agents.is_tool_allowed(ordinary, "nexus.admin.root"),
            "non-privileged max tier blocks Privileged tool");
    require(agents.is_tool_allowed(privileged, "nexus.admin.root"),
            "Privileged profile allows Privileged tool");

    const std::string prompt = agents.render_filtered_tools_prompt(researcher, tools);
    require(prompt.find("fs_read") != std::string::npos, "prompt menampilkan fs_read");
    require(prompt.find("fs_write") == std::string::npos, "prompt menyembunyikan fs_write");
}

} // namespace

int main() {
    try {
        test_registration_and_lookup();
        std::cout << "[PASS] AgentRegistry registrasi dan lookup\n";
        test_tool_acl_and_filtered_prompt();
        std::cout << "[PASS] AgentRegistry filtering tool\n";
        return 0;
    } catch (const std::exception& error) {
        std::cout << "[FAIL] " << error.what() << "\n";
        return 1;
    }
}
