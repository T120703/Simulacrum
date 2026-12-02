#include "cognitive/cognitive_core.hpp"
#include <stdexcept>

using namespace simulacrum::cognitive;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

int main() {
    const std::string single = "PLAN\nTITLE: Fix\nSUCCESS: Tests pass\nCAPABILITY: general\nIMPORTANCE: 0.8";
    require(GoalPlanner::parse_plan(single).has_value(), "single plan");
    auto plan = GoalPlanner::parse_plan(single + "\nSUBGOALS:\n- [1 | researcher] Inspect\n- [2 | coder | after:1] Fix\n- [3 | critic | after:2] Verify");
    require(plan && plan->subgoals.size() == 3, "three planned steps");
    require(!GoalPlanner::parse_plan(single + "\nSUBGOALS:\n- [1 | coder | after:1] Loop"), "reject cycle");
    CognitiveCore core;
    CognitiveCoreConfig cfg;
    cfg.db_path = ":memory:";
    std::string err;
    require(core.open(cfg, err), "open store");
    auto root = GoalPlanner::materialize_plan(*plan, core.store(), core.estimator());
    auto parent = core.store().get_goal(root);
    require(parent && parent->difficulty == DifficultyClass::Hard &&
            parent->status == GoalStatus::WaitingChildren, "waiting parent");
    auto children = core.store().list_goals(false, root);
    require(children.size() == 3 && children[1].depends_on == std::vector<int64_t>{children[0].goal_id} &&
            children[2].depends_on == std::vector<int64_t>{children[1].goal_id}, "resolve dependencies");

    int research_calls = 0;
    auto research = [&](const std::string& sys, const std::string&, const std::string&,
                        const auto&, bool&, std::string&) -> std::string {
        require(sys.find("fs_write") == std::string::npos, "hide forbidden tool");
        if (++research_calls == 1) return "ACTION: TOOL\nTOOL: fs_write\nARGS: forbidden | x";
        return "ACTION: COMPLETE\nTEXT: Evidence A";
    };
    core.agents().register_agent({"researcher", {"researcher"}, {"fs_read"}, "", ToolRiskTier::ReadOnly, research});
    auto reviewer = [](const std::string&, const std::string& prompt, const std::string&,
                       const auto&, bool&, std::string&) -> std::string {
        require(prompt.find("Patch B") != std::string::npos, "critic receives patch artifact");
        return "ACTION: COMPLETE\nTEXT: Verified C";
    };
    auto coder = [](const std::string&, const std::string& prompt, const std::string&,
                    const auto&, bool&, std::string&) -> std::string {
        require(prompt.find("Evidence A") != std::string::npos, "coder receives evidence");
        return "ACTION: COMPLETE\nTEXT: Patch B";
    };
    core.agents().register_agent({"coder", {"coder"}, {"fs_write"}, "", ToolRiskTier::WorkspaceWrite, coder});
    core.agents().register_agent({"critic", {"critic"}, {"fs_read"}, "", ToolRiskTier::ReadOnly, reviewer});
    require(core.step_once(1000).executed, "research step");
    auto denied = core.store().list_steps(children[0].goal_id);
    require(denied.size() == 1 && !denied[0].succeeded && denied[0].tool_name == "fs_write", "deny write");
    for (size_t i = 0; i < children.size(); ++i) {
        auto outcome = core.step_once(2000 + i);
        auto child = core.store().get_goal(children[i].goal_id);
        require(outcome.executed && child->assigned_agent == child->required_capability &&
                child->status == GoalStatus::Achieved, "specialist finishes in order");
    }
    auto joined = core.store().list_steps(root);
    require(core.store().get_goal(root)->status == GoalStatus::InProgress && joined.size() == 1 &&
            joined[0].action_kind == "JOIN", "root resumes");
    for (auto artifact : {"Evidence A", "Patch B", "Verified C"})
        require(joined[0].observation_summary.find(artifact) != std::string::npos, "joined artifact");
}
