#include "cognitive/goal_planner.hpp"
#include <algorithm>
#include <regex>
#include <sstream>

namespace simulacrum::cognitive {
std::string GoalPlanner::system_prompt(const std::vector<std::string>& capabilities) {
    std::string prompt = "Rumuskan tujuan dengan kriteria sukses objektif. Gunakan format PLAN, TITLE:, SUCCESS:, "
                         "CAPABILITY:, IMPORTANCE:, dan SUBGOALS: opsional. Contoh langkah: "
                         "- [2 | coder | after:1] Terapkan perbaikan. Nomori langkah dari 1. Kapabilitas:";
    for (const auto& cap : capabilities) prompt += " " + cap;
    return prompt;
}

std::string GoalPlanner::gbnf_grammar() {
    return R"(root ::= "PLAN\nTITLE: " line "\nSUCCESS: " line "\nCAPABILITY: " cap "\nIMPORTANCE: " importance ("\nSUBGOALS:" ("\n- [" number " | " cap (" | after:" number ("," number)*)? "] " line)*)? "\n"?
line ::= [^\r\n]+
cap ::= "general" | "researcher" | "coder" | "critic"
importance ::= "0." [1-9] [0-9]* | "1" (".0")?
number ::= [1-9] [0-9]*
)";
}

std::optional<ParsedGoalPlan> GoalPlanner::parse_plan(const std::string& raw) {
    std::istringstream input(raw);
    std::string line;
    auto field = [&](const std::string& key, std::string& value) {
        if (!std::getline(input, line) || line.compare(0, key.size(), key) != 0) return false;
        value = line.substr(key.size());
        return value.find_first_not_of(" \t\r") != std::string::npos;
    };
    ParsedGoalPlan p;
    std::string importance;
    if (!std::getline(input, line) || line != "PLAN" || !field("TITLE: ", p.title) ||
        !field("SUCCESS: ", p.success) || !field("CAPABILITY: ", p.capability) ||
        !field("IMPORTANCE: ", importance)) return {};
    static const std::regex cap("general|researcher|coder|critic");
    static const std::regex weight(R"(0\.[1-9][0-9]*|1(\.0)?)");
    if (!std::regex_match(p.capability, cap) || !std::regex_match(importance, weight)) return {};
    p.importance = std::stof(importance);
    if (!std::getline(input, line)) return p;
    if (line != "SUBGOALS:") return {};
    static const std::regex row(R"(^- \[([1-9][0-9]*) \| (general|researcher|coder|critic)( \| after:([1-9][0-9]*(,[1-9][0-9]*)*))?\] (.+)$)");
    while (std::getline(input, line)) {
        std::smatch m;
        if (!std::regex_match(line, m, row) || m[1].str() != std::to_string(p.subgoals.size()+1)) return {};
        PlannedSubgoal child{m[6], m[2], {}};
        std::istringstream deps(m[4].str());
        std::string id;
        while (std::getline(deps, id, ',')) {
            if (id.size() > std::to_string(p.subgoals.size()).size()) return {};
            auto index = std::stoull(id);
            if (index > p.subgoals.size()) return {};
            child.after.push_back(index);
        }
        p.subgoals.push_back(std::move(child));
    }
    return p;
}

int64_t GoalPlanner::materialize_plan(const ParsedGoalPlan& p, CognitiveStore& store, DifficultyEstimator& est,
                                      GoalTask base, const std::string& session, int64_t* root_intention_id) {
    int64_t root_id = 0, work_id = 0;
    bool ok = store.transaction([&] {
        base.title = p.title;
        base.success_criteria = p.success;
        base.required_capability = p.capability;
        base.importance = p.importance;
        base.ease = est.estimate_initial(base.title, base.description, base.topic_id).ease;
        if (!p.subgoals.empty()) {
            est.escalate_on_branch(base, static_cast<int>(p.subgoals.size()));
            base.status = GoalStatus::WaitingChildren;
        }
        auto persist = [&](GoalTask& g) {
            g.goal_id = store.create_goal(g);
            if (!g.goal_id) return false;
            TaskHandoff h;
            h.goal_id = g.goal_id;
            h.from_agent = "planner";
            h.to_capability = g.required_capability;
            h.objective = g.title;
            h.success_criteria = g.success_criteria;
            h.created_at_ms = h.updated_at_ms = g.created_at_ms;
            AgendaIntention work;
            work.kind = IntentionKind::AdvanceGoal;
            work.session_id = session;
            work.linked_goal_id = g.goal_id;
            work.cue_text = g.title;
            work.ease_snapshot = g.ease;
            work.created_at_ms = work.updated_at_ms = g.created_at_ms;
            if (!store.create_handoff(h)) return false;
            auto intention_id = store.create_intention(work);
            if (!g.parent_goal_id) work_id = intention_id;
            return intention_id > 0;
        };
        if (!persist(base)) return false;
        root_id = base.goal_id;
        std::vector<int64_t> ids;
        for (const auto& step : p.subgoals) {
            GoalTask child;
            child.parent_goal_id = root_id;
            child.importance = base.importance;
            child.source = GoalSource::SubGoal;
            child.title = child.success_criteria = step.title;
            child.workspace_root = base.workspace_root;
            child.topic_id = base.topic_id;
            child.max_steps = base.max_steps;
            child.required_capability = step.capability;
            child.ease = est.estimate_initial(step.title, "", base.topic_id).ease;
            child.created_at_ms = child.updated_at_ms = base.created_at_ms;
            for (auto dep : step.after) {
                if (dep == 0 || dep > ids.size()) return false;
                child.depends_on.push_back(ids[dep-1]);
            }
            if (!persist(child)) return false;
            ids.push_back(child.goal_id);
        }
        return true;
    });
    if (root_intention_id) *root_intention_id = ok ? work_id : 0;
    return ok ? root_id : 0;
}
}
