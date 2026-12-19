#include "cognitive/action_protocols/worker_action_parser.hpp"
#include "cognitive/action_protocols/goal_plan_parser.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace simulacrum::cognitive {

namespace {

std::string trim_ws(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string to_upper(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 'a' && uc <= 'z') c = static_cast<char>(uc - ('a' - 'A'));
    }
    return out;
}

bool split_kv(const std::string& line, std::string& key_up, std::string& val) {
    const size_t colon = line.find(':');
    if (colon == std::string::npos || colon == 0) return false;
    key_up = to_upper(trim_ws(line.substr(0, colon)));
    val    = trim_ws(line.substr(colon + 1));
    return true;
}

std::string strip_think_blocks(const std::string& input) {
    std::string output;
    size_t cursor = 0;
    while (cursor < input.size()) {
        const auto begin = input.find("<think>", cursor);
        if (begin == std::string::npos) { output.append(input, cursor); break; }
        output.append(input, cursor, begin - cursor);
        const auto end = input.find("</think>", begin + 7);
        if (end == std::string::npos) return output;
        cursor = end + 8;
    }
    return output;
}

std::string strip_code_fences(const std::string& input) {
    std::istringstream source(input);
    std::ostringstream output;
    std::string line;
    while (std::getline(source, line)) {
        if (trim_ws(line).rfind("```", 0) == 0) continue;
        output << line << '\n';
    }
    return output.str();
}

} // namespace

const char* worker_action_kind_name(WorkerActionKind k) {
    switch (k) {
        case WorkerActionKind::Invalid:   return "INVALID";
        case WorkerActionKind::Tool:      return "TOOL";
        case WorkerActionKind::Decompose: return "DECOMPOSE";
        case WorkerActionKind::Sleep:     return "SLEEP";
        case WorkerActionKind::AskUser:   return "ASK_USER";
        case WorkerActionKind::Complete:  return "COMPLETE";
        case WorkerActionKind::Fail:      return "FAIL";
        case WorkerActionKind::Intent:    return "INTENT";
        case WorkerActionKind::Plan:      return "PLAN";
    }
    return "INVALID";
}

ParsedWorkerAction WorkerActionParser::parse(const std::string& raw_output) {
    return parse(raw_output, {"general", "researcher", "coder", "critic"});
}

ParsedWorkerAction WorkerActionParser::parse(const std::string& raw_output,
                                               const std::vector<std::string>& allowed_capabilities) {
    ParsedWorkerAction act;
    const std::string cleaned = strip_code_fences(strip_think_blocks(raw_output));
    if (cleaned.empty()) return act;
    const size_t newline = cleaned.find('\n');
    const std::string first = trim_ws(newline == std::string::npos ? cleaned : cleaned.substr(0, newline));
    std::string plan_text;
    if (first == "PLAN") plan_text = cleaned;
    else {
        std::string key, value;
        if (split_kv(first, key, value) && key == "ACTION" && to_upper(value) == "PLAN" && newline != std::string::npos) {
            const std::string rest = trim_ws(cleaned.substr(newline + 1));
            plan_text = rest.rfind("PLAN\n", 0) == 0 || rest == "PLAN" ? rest : "PLAN\n" + rest;
        }
    }
    if (!plan_text.empty()) {
        auto parsed = GoalPlanParser::parse_plan(plan_text, allowed_capabilities);
        if (parsed) { act.kind = WorkerActionKind::Plan; act.plan = std::move(parsed); }
        return act;
    }
    std::istringstream iss(cleaned);
    std::string raw_line;
    bool in_subgoals = false;

    while (std::getline(iss, raw_line)) {
        const std::string line = trim_ws(raw_line);
        if (line.empty() || line.rfind("```", 0) == 0) continue;

        if (in_subgoals && (line[0] == '-' || line[0] == '*')) {
            std::string item = trim_ws(line.substr(1));
            if (!item.empty()) act.subgoals.push_back(std::move(item));
            continue;
        }

        std::string key, val;
        if (!split_kv(line, key, val)) continue;

        in_subgoals = false;
        if (key == "ACTION") {
            const std::string up = to_upper(val);
            if (up == "TOOL")           act.kind = WorkerActionKind::Tool;
            else if (up == "DECOMPOSE") act.kind = WorkerActionKind::Decompose;
            else if (up == "SLEEP")     act.kind = WorkerActionKind::Sleep;
            else if (up == "ASK_USER")  act.kind = WorkerActionKind::AskUser;
            else if (up == "COMPLETE")  act.kind = WorkerActionKind::Complete;
            else if (up == "FAIL")      act.kind = WorkerActionKind::Fail;
            else if (up == "INTENT")    act.kind = WorkerActionKind::Intent;
            else if (up == "PLAN")      act.kind = WorkerActionKind::Plan;
        } else if (key == "TOOL") {
            act.tool_name = val;
        } else if (key == "ARGS") {
            act.tool_args = val;
        } else if (key == "INTENT") {
            act.intent_text = val;
        } else if (key == "RETURN") {
            const std::string target = to_upper(val);
            if (target == "TIER1") act.return_target = "tier1";
            else if (target == "TIER2") act.return_target = "tier2";
        } else if (key == "TEXT" || key == "REASON" || key == "SUMMARY") {
            act.text = val;
        } else if (key == "SECONDS") {
            try { act.sleep_sec = std::clamp(std::stoi(val), 1, 86400); } catch (...) {}
        } else if (key == "SUBGOALS") {
            in_subgoals = true;
            if (!val.empty()) {
                // Izinkan format inline dipisah ';'
                size_t start = 0;
                while (start <= val.size()) {
                    const size_t sep = val.find(';', start);
                    std::string sg = trim_ws(sep == std::string::npos ? val.substr(start) : val.substr(start, sep - start));
                    if (!sg.empty()) act.subgoals.push_back(std::move(sg));
                    if (sep == std::string::npos) break;
                    start = sep + 1;
                }
            }
        }
    }

    // Validasi minimum per jenis aksi
    if (act.kind == WorkerActionKind::Tool && act.tool_name.empty()) {
        act.kind = WorkerActionKind::Invalid;
    } else if (act.kind == WorkerActionKind::Intent && act.intent_text.empty()) {
        act.kind = WorkerActionKind::Invalid;
    } else if (act.kind == WorkerActionKind::Plan) {
        act.kind = WorkerActionKind::Invalid;
    } else if (act.kind == WorkerActionKind::Decompose && act.subgoals.empty()) {
        act.kind = WorkerActionKind::Invalid;
    } else if ((act.kind == WorkerActionKind::AskUser ||
                act.kind == WorkerActionKind::Complete ||
                act.kind == WorkerActionKind::Fail) && act.text.empty()) {
        act.kind = WorkerActionKind::Invalid;
    } else if (act.kind == WorkerActionKind::Sleep && act.sleep_sec <= 0) {
        act.sleep_sec = 30;
    }

    return act;
}

std::string WorkerActionParser::gbnf_grammar() {
    return gbnf_grammar(ActionProtocolMode::LegacyWorker);
}

std::string WorkerActionParser::gbnf_grammar(ActionProtocolMode mode,
                                             const std::vector<std::string>& capabilities) {
    if (mode == ActionProtocolMode::LegacyWorker) return
        "root ::= tool-act | decompose-act | sleep-act | ask-act | complete-act | fail-act\n"
        "tool-act      ::= \"ACTION: TOOL\\nTOOL: \" ident \"\\nARGS: \" line \"\\n\"\n"
        "decompose-act ::= \"ACTION: DECOMPOSE\\nSUBGOALS:\\n\" (\"- \" line \"\\n\")+\n"
        "sleep-act     ::= \"ACTION: SLEEP\\nSECONDS: \" [0-9]+ \"\\nREASON: \" line \"\\n\"\n"
        "ask-act       ::= \"ACTION: ASK_USER\\nTEXT: \" line \"\\n\"\n"
        "complete-act  ::= \"ACTION: COMPLETE\\nTEXT: \" line \"\\n\"\n"
        "fail-act      ::= \"ACTION: FAIL\\nTEXT: \" line \"\\n\"\n"
        "ident         ::= [a-zA-Z0-9_.-]+\n"
        "line          ::= [^\\n]+\n";
    if (mode == ActionProtocolMode::WorkerTier3) {
        return R"gbnf(root ::= tool-act | complete-act | fail-act | ask-act
tool-act ::= "ACTION: TOOL\nTOOL: " ident "\nARGS: " line "\n"?
ask-act ::= "ACTION: ASK_USER\nTEXT: " line "\n"?
complete-act ::= "ACTION: COMPLETE\nTEXT: " line "\n"?
fail-act ::= "ACTION: FAIL\nTEXT: " line "\n"?
ident ::= [a-zA-Z0-9_.-]+
line ::= [^\r\n]+
)gbnf";
    }
    std::string cap_rule;
    if (capabilities.empty()) cap_rule = R"gbnf("general")gbnf";
    else {
        for (size_t i = 0; i < capabilities.size(); ++i) {
            if (i) cap_rule += " | ";
            cap_rule += "\"" + capabilities[i] + "\"";
        }
    }
    std::string grammar = R"gbnf(root ::= intent-act | plan-act | sleep-act | ask-act | complete-act | fail-act
intent-act ::= "ACTION: INTENT\nINTENT: " line "\n"?
plan-act ::= "PLAN\nTITLE: " line "\nSUCCESS: " line "\nCAPABILITY: " cap "\nIMPORTANCE: " importance ("\nSUBGOALS:" step+)?"\n"?
step ::= "\n- [" number " | " cap (" | after:" number ("," number)*)? "] " line
sleep-act ::= "ACTION: SLEEP\nSECONDS: " [0-9]+ "\nREASON: " line "\n"?
ask-act ::= "ACTION: ASK_USER\nTEXT: " line "\n"?
complete-act ::= "ACTION: COMPLETE\nTEXT: " line "\n"?
fail-act ::= "ACTION: FAIL\nTEXT: " line "\n"?
)gbnf";
    grammar += "cap ::= " + cap_rule + R"gbnf(
importance ::= "0." [1-9] [0-9]* | "1" (".0")?
number ::= [1-9] [0-9]*
line ::= [^\r\n]+
)gbnf";
    return grammar;
}

} // namespace simulacrum::cognitive
