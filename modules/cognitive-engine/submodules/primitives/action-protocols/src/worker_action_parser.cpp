#include "cognitive/action_protocols/worker_action_parser.hpp"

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
    }
    return "INVALID";
}

ParsedWorkerAction WorkerActionParser::parse(const std::string& raw_output) {
    ParsedWorkerAction act;
    std::istringstream iss(raw_output);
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
        } else if (key == "TOOL") {
            act.tool_name = val;
        } else if (key == "ARGS") {
            act.tool_args = val;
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
    return
        "root ::= tool-act | decompose-act | sleep-act | ask-act | complete-act | fail-act\n"
        "tool-act      ::= \"ACTION: TOOL\\nTOOL: \" ident \"\\nARGS: \" line \"\\n\"\n"
        "decompose-act ::= \"ACTION: DECOMPOSE\\nSUBGOALS:\\n\" (\"- \" line \"\\n\")+\n"
        "sleep-act     ::= \"ACTION: SLEEP\\nSECONDS: \" [0-9]+ \"\\nREASON: \" line \"\\n\"\n"
        "ask-act       ::= \"ACTION: ASK_USER\\nTEXT: \" line \"\\n\"\n"
        "complete-act  ::= \"ACTION: COMPLETE\\nTEXT: \" line \"\\n\"\n"
        "fail-act      ::= \"ACTION: FAIL\\nTEXT: \" line \"\\n\"\n"
        "ident         ::= [a-zA-Z0-9_.-]+\n"
        "line          ::= [^\\n]+\n";
}

} // namespace simulacrum::cognitive
