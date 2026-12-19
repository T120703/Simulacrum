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

void test_three_tier_action_protocols() {
    auto intent = WorkerActionParser::parse("ACTION: INTENT\nINTENT: baca file config/agent.json\nRETURN: tier1\n");
    require(intent.kind == WorkerActionKind::Intent && intent.intent_text == "baca file config/agent.json" &&
            intent.return_target == "tier1", "parse intent");
    require(WorkerActionParser::parse("ACTION: INTENT\n").kind == WorkerActionKind::Invalid,
            "empty intent invalid");
    auto plan = WorkerActionParser::parse(
        "PLAN\nTITLE: Audit modul\nSUCCESS: Semua lulus\nCAPABILITY: general\nIMPORTANCE: 0.8\n"
        "SUBGOALS:\n- [1 | researcher] Cek header\n- [2 | critic | after:1] Verifikasi\n");
    require(plan.kind == WorkerActionKind::Plan && plan.plan && plan.plan->subgoals.size() == 2 &&
            plan.plan->subgoals[1].after == std::vector<size_t>{1}, "parse PLAN and DAG");
    auto action_plan = WorkerActionParser::parse(
        "ACTION: PLAN\nTITLE: Fix cepat\nSUCCESS: Build hijau\nCAPABILITY: coder\nIMPORTANCE: 0.7\n");
    require(action_plan.kind == WorkerActionKind::Plan && action_plan.plan && action_plan.plan->capability == "coder",
            "parse ACTION PLAN");
    auto after_think = WorkerActionParser::parse(
        "<think>Bandingkan dulu.\nACTION: TOOL?</think>\nACTION: COMPLETE\nTEXT: Pilih opsi A.\n");
    require(after_think.kind == WorkerActionKind::Complete && after_think.text == "Pilih opsi A.", "strip think block");
    require(WorkerActionParser::parse("<think>truncated").kind == WorkerActionKind::Invalid,
            "truncated think invalid");
    const auto tier2 = WorkerActionParser::gbnf_grammar(ActionProtocolMode::ReasoningTier2);
    const auto tier3 = WorkerActionParser::gbnf_grammar(ActionProtocolMode::WorkerTier3);
    require(tier2.find("ACTION: INTENT") != std::string::npos && tier2.find("ACTION: TOOL") == std::string::npos,
            "tier2 grammar disallows direct tools");
    require(tier3.find("ACTION: TOOL") != std::string::npos && tier3.find("DECOMPOSE") == std::string::npos,
            "tier3 grammar restricts to single task actions");
}

} // namespace

int main() {
    try {
        test_worker_action_parser();
        std::cout << "[PASS] WorkerActionParser Format-A & GBNF\n";
        test_goal_plan_parser();
        std::cout << "[PASS] GoalPlanParser PLAN, DAG, & capabilities dinamis\n";
        test_three_tier_action_protocols();
        std::cout << "[PASS] Three-tier action protocols\n";
        return 0;
    } catch (const std::exception& error) {
        std::cout << "[FAIL] " << error.what() << "\n";
        return 1;
    }
}
