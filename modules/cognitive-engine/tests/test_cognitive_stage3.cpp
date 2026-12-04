#include "cognitive/cognitive_core.hpp"
#include <stdexcept>
#include <future>
#include <chrono>
#include <thread>

using namespace simulacrum::cognitive;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void test_foreground_boundary() {
    using namespace std::chrono_literals;
    CognitiveCore core;
    CognitiveCoreConfig cfg;
    cfg.db_path = ":memory:";
    cfg.tool_policy.allow_workspace_write_auto = true;
    std::string error;
    require(core.open(cfg, error), "open interruption store");
    auto plan = GoalPlanner::parse_plan("PLAN\nTITLE: Laporan\nSUCCESS: Lengkap\nCAPABILITY: general\nIMPORTANCE: 0.8"
                                       "\nSUBGOALS:\n- [1 | general] Bab kedua");
    auto root = GoalPlanner::materialize_plan(*plan, core.store(), core.estimator());
    const auto child = core.store().list_goals(false, root).at(0).goal_id;
    std::promise<void> started_write, finish_write;
    auto finish = finish_write.get_future();
    std::shared_ptr<std::atomic<bool>> signal;
    int writes = 0;
    core.tools().register_tool({"save_chapter", "save", "", ToolRiskTier::WorkspaceWrite, 256,
        [&](const auto&, const auto&) -> ToolResult {
            ++writes;
            started_write.set_value();
            finish.wait();
            return {true, "draft saved", {}};
        }});
    int calls = 0;
    core.set_worker_decide_fn([&](const auto&, const std::string& prompt, const auto&, const auto& abort,
                                  bool&, std::string&) -> std::string {
        signal = abort;
        if (++calls == 1) return "ACTION: TOOL\nTOOL: save_chapter\nARGS: draft";
        require(prompt.find("draft saved") != std::string::npos, "worker sees committed tool result");
        require(prompt.find("Pakai contoh embun") != std::string::npos, "worker sees latest revision");
        if (calls == 2) return "ACTION: TOOL\nTOOL: save_chapter\nARGS: draft";
        return "ACTION: COMPLETE\nTEXT: Bab direvisi";
    });

    auto work = std::async(std::launch::async, [&] { return core.step_once(1000); });
    require(started_write.get_future().wait_for(5s) == std::future_status::ready, "write started");
    auto foreground = std::async(std::launch::async, [&] { core.preempt_for_foreground(); });
    const auto timeout = std::chrono::steady_clock::now() + 5s;
    while (!signal->load() && std::chrono::steady_clock::now() < timeout) std::this_thread::yield();
    const bool waiting = signal->load() && foreground.wait_for(0s) != std::future_status::ready;
    finish_write.set_value();
    foreground.get();
    require(waiting && work.get().executed, "finish write before foreground starts");
    require(core.store().list_steps(child).size() == 1, "exactly one recorded write");
    auto command = [&](WorkCommand kind, const std::string& text) {
        IncomingMessageInput input;
        input.user_text = text;
        input.foreground_reply = true;
        input.referenced_goal_id = child;
        input.work_command = kind;
        auto result = core.submit_user_message(input);
        require(result.decision.kind == ReplyDecisionKind::ReplyNow, "foreground gets ReplyUser");
        require(core.mark_intention_fulfilled(result.reply_intention_id), "reply fulfilled");
        return result;
    };
    command(WorkCommand::None, "Kondensasi itu apa?");
    auto revision = command(WorkCommand::Revise, "Pakai contoh embun di bab kedua");
    require(!revision.work_confirmation.empty() && core.store().get_goal(root)->metadata.at("work_revisions").size() == 1,
            "revision persisted before confirmation");
    command(WorkCommand::Pause, "Tunda laporan itu dulu");
    core.release_foreground();
    require(!core.step_once(2000).executed && calls == 1, "paused root suppresses child");
    command(WorkCommand::Resume, "Lanjutkan laporan itu");
    require(core.step_once(3000).executed && writes == 1 && calls == 2, "resume without replay");
    require(core.step_once(4000).executed && writes == 1, "finish revised chapter without duplicate write");
    require(core.store().get_goal(child)->status == GoalStatus::Achieved, "revised child achieved");
}

void test_cancel_stale_decision() {
    using namespace std::chrono_literals;
    CognitiveCore core;
    CognitiveCoreConfig cfg;
    cfg.db_path = ":memory:";
    std::string error;
    require(core.open(cfg, error), "open store");
    auto goal = core.create_user_goal("Draft chapter");
    std::promise<void> generating;
    core.set_worker_decide_fn([&](const auto&, const auto&, const auto&, const auto& abort,
                                  bool&, std::string&) -> std::string {
        generating.set_value();
        auto until = std::chrono::steady_clock::now() + 5s;
        while (!abort->load() && std::chrono::steady_clock::now() < until) std::this_thread::yield();
        return "ACTION: COMPLETE\nTEXT: stale result";
    });
    auto started = generating.get_future();
    auto worker = std::async(std::launch::async, [&] { return core.step_once(1000); });
    require(started.wait_for(5s) == std::future_status::ready, "worker generating");
    core.preempt_for_foreground();
    require(worker.get().preempted && core.store().list_steps(goal).empty(), "discard decision after cancellation");
    require(core.step_once(2000).preempted, "worker cannot start while foreground owns slot");
    core.release_foreground();
}

int main() {
    test_foreground_boundary();
    test_cancel_stale_decision();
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
    GoalTask request;
    request.description = "Repair the failing build in module A";
    auto root = GoalPlanner::materialize_plan(*plan, core.store(), core.estimator(), request);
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
        require(prompt.find("Repair the failing build in module A") != std::string::npos, "coder receives original request");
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
