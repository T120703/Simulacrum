#include "cognitive/action_protocols/goal_plan_parser.hpp"
#include "cognitive/action_protocols/worker_action_parser.hpp"

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace simulacrum::cognitive;

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("TEST GAGAL: " + message);
}

void test_worker_action_parser() {
    require(!WorkerActionParser::gbnf_grammar().empty(), "worker gbnf_grammar non-empty");
    require(std::string(worker_action_kind_name(WorkerActionKind::Decompose)) == "DECOMPOSE",
            "worker_action_kind_name DECOMPOSE");

    auto tool = WorkerActionParser::parse("```text\nACTION: TOOL\nTOOL: fs_read\nARGS: a.txt | 1 | 5\n```\n");
    require(tool.kind == WorkerActionKind::Tool && tool.tool_name == "fs_read" &&
            tool.tool_args == "a.txt | 1 | 5", "parse TOOL dalam blok markdown");

    auto decompose = WorkerActionParser::parse("ACTION: DECOMPOSE\nSUBGOALS:\n- Cek log\n* Patch bug\n");
    require(decompose.kind == WorkerActionKind::Decompose && decompose.subgoals.size() == 2,
            "parse DECOMPOSE multi-line");

    auto inline_decompose = WorkerActionParser::parse("ACTION: DECOMPOSE\nSUBGOALS: Langkah 1; Langkah 2\n");
    require(inline_decompose.kind == WorkerActionKind::Decompose &&
            inline_decompose.subgoals.size() == 2, "parse DECOMPOSE inline");

    auto sleep = WorkerActionParser::parse("ACTION: SLEEP\nSECONDS: 999999\nREASON: Tunggu build\n");
    require(sleep.kind == WorkerActionKind::Sleep && sleep.sleep_sec == 86400 &&
            sleep.text == "Tunggu build", "parse SLEEP dengan clamp");

    require(WorkerActionParser::parse("ACTION: TOOL\nARGS: x\n").kind == WorkerActionKind::Invalid,
            "TOOL tanpa nama Invalid");
    require(WorkerActionParser::parse("ACTION: COMPLETE\n").kind == WorkerActionKind::Invalid,
            "COMPLETE tanpa TEXT Invalid");
}

void test_goal_plan_parser() {
    const std::string base = "PLAN\nTITLE: Fix\nSUCCESS: Tests pass\nCAPABILITY: general\nIMPORTANCE: 0.8";

    auto single = GoalPlanParser::parse_plan(base);
    require(single.has_value() && single->subgoals.empty(), "single plan valid");

    auto multi = GoalPlanParser::parse_plan(
        base + "\nSUBGOALS:\n- [1 | researcher] Inspect\n- [2 | coder | after:1] Fix\n- [3 | critic | after:1,2] Verify");
    require(multi.has_value() && multi->subgoals.size() == 3,
            "multi-step plan valid");
    require(multi->subgoals[2].after == std::vector<size_t>({1, 2}),
            "multi-dependensi valid");

    require(!GoalPlanParser::parse_plan(base + "\nSUBGOALS:\n- [1 | coder | after:1] Self loop").has_value(),
            "self-cycle ditolak");
    require(!GoalPlanParser::parse_plan(base + "\nSUBGOALS:\n- [2 | coder] Loncat nomor").has_value(),
            "nomor tidak urut ditolak");
    require(!GoalPlanParser::parse_plan(base + "\nSUBGOALS:\n- [1 | unknown] Bad cap").has_value(),
            "capability tak dikenal ditolak");

    const std::vector<std::string> custom_caps = {"planner", "verifier"};
    const std::string grammar = GoalPlanParser::gbnf_grammar(true, custom_caps);
    require(grammar.find("\"planner\" | \"verifier\"") != std::string::npos,
            "GBNF memakai capabilities dinamis");
    require(!GoalPlanParser::system_prompt(custom_caps).empty(), "system_prompt non-empty");

    auto custom_plan = GoalPlanParser::parse_plan(
        "PLAN\nTITLE: Audit\nSUCCESS: Verified\nCAPABILITY: planner\nIMPORTANCE: 1.0\n"
        "SUBGOALS:\n- [1 | verifier] Cek laporan",
        custom_caps);
    require(custom_plan.has_value() && custom_plan->subgoals[0].capability == "verifier",
            "parse_plan mendukung capabilities dinamis");
}

} // namespace

int main() {
    try {
        test_worker_action_parser();
        std::cout << "[PASS] WorkerActionParser Format-A & GBNF\n";
        test_goal_plan_parser();
        std::cout << "[PASS] GoalPlanParser PLAN, DAG, & capabilities dinamis\n";
        return 0;
    } catch (const std::exception& error) {
        std::cout << "[FAIL] " << error.what() << "\n";
        return 1;
    }
}
