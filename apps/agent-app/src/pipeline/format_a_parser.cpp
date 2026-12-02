#include "agent/pipeline/format_a_parser.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace simulacrum::agent {

namespace {

std::string trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string to_lower(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 'A' && uc <= 'Z') c = static_cast<char>(uc + ('a' - 'A'));
    }
    return out;
}

std::string to_upper_slug(const std::string& s) {
    std::string out;
    bool prev_dash = false;
    for (char c : s) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (std::isalnum(uc)) {
            out.push_back(static_cast<char>(std::toupper(uc)));
            prev_dash = false;
        } else if (!out.empty() && !prev_dash) {
            out.push_back('-');
            prev_dash = true;
        }
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    return out.empty() ? "UMUM" : out;
}

int parse_candidate_num(const std::string& s) {
    const size_t hash = s.find('#');
    size_t pos = (hash == std::string::npos) ? 0 : hash + 1;
    while (pos < s.size() && !std::isdigit(static_cast<unsigned char>(s[pos]))) ++pos;
    if (pos >= s.size()) return 0;
    int val = 0;
    while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) {
        val = val * 10 + (s[pos] - '0');
        ++pos;
    }
    return val;
}

std::vector<std::string> split_csv(const std::string& s) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= s.size()) {
        size_t comma = s.find(',', start);
        std::string part = (comma == std::string::npos) ? s.substr(start) : s.substr(start, comma - start);
        part = trim(part);
        if (!part.empty()) out.push_back(std::move(part));
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return out;
}

bool split_kv(const std::string& line, std::string& key_upper, std::string& val) {
    const size_t colon = line.find(':');
    if (colon == std::string::npos || colon == 0) return false;
    key_upper = trim(line.substr(0, colon));
    for (char& c : key_upper) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 'a' && uc <= 'z') c = static_cast<char>(uc - ('a' - 'A'));
    }
    val = trim(line.substr(colon + 1));
    return true;
}

} // namespace

const char* atomic_op_kind_name(AtomicOpKind k) {
    switch (k) {
        case AtomicOpKind::Add:        return "ADD";
        case AtomicOpKind::Reinforce:  return "REINFORCE";
        case AtomicOpKind::Supersede:  return "SUPERSEDE";
        case AtomicOpKind::Contradict: return "CONTRADICT";
        case AtomicOpKind::None:       return "NONE";
    }
    return "NONE";
}

std::string FormatAParser::make_topic_id(const std::string& domain, const std::string& topic_name) {
    return "T-" + to_upper_slug(domain) + "-" + to_upper_slug(topic_name);
}

std::vector<ParsedEpisodeDraft> FormatAParser::parse_episodes(const std::string& raw_output) {
    std::vector<ParsedEpisodeDraft> out;
    std::istringstream iss(raw_output);
    std::string raw_line;

    bool in_block  = false;
    bool in_events = false;
    ParsedEpisodeDraft cur;

    auto flush_cur = [&]() {
        if (!in_block) return;
        if (!cur.title.empty() && !cur.summary.empty()) {
            out.push_back(cur);
        }
        cur       = ParsedEpisodeDraft{};
        in_block  = false;
        in_events = false;
    };

    while (std::getline(iss, raw_line)) {
        const std::string line = trim(raw_line);
        if (line.empty() || line.rfind("```", 0) == 0) continue;

        const std::string low = to_lower(line);
        if (low == "skip" || low == "none") {
            flush_cur();
            continue;
        }
        if (low == "episode" || low.rfind("episode ", 0) == 0 || line == "---") {
            flush_cur();
            if (line != "---") in_block = true;
            continue;
        }

        if (in_events && (line[0] == '-' || line[0] == '*')) {
            std::string ev = trim(line.substr(1));
            if (!ev.empty()) cur.events.push_back(std::move(ev));
            continue;
        }

        std::string key, val;
        if (!split_kv(line, key, val)) continue;

        if (!in_block && (key == "TOPIC" || key == "TITLE")) {
            in_block = true;
        }
        if (!in_block) continue;

        in_events = false;
        if (key == "TOPIC") {
            const size_t slash = val.find('/');
            if (slash != std::string::npos) {
                cur.domain     = trim(val.substr(0, slash));
                cur.topic_name = trim(val.substr(slash + 1));
            } else {
                cur.domain     = "Umum";
                cur.topic_name = val;
            }
            if (cur.domain.empty()) cur.domain = "Umum";
            if (cur.topic_name.empty()) cur.topic_name = "Umum";
            cur.topic_label = cur.domain + "/" + cur.topic_name;
        } else if (key == "TURNS") {
            const size_t dash = val.find('-');
            try {
                if (dash != std::string::npos) {
                    cur.from_turn = std::stoll(trim(val.substr(0, dash)));
                    cur.to_turn   = std::stoll(trim(val.substr(dash + 1)));
                } else {
                    cur.from_turn = std::stoll(val);
                    cur.to_turn   = cur.from_turn;
                }
            } catch (...) {}
        } else if (key == "TITLE") {
            cur.title = val;
        } else if (key == "SUMMARY") {
            cur.summary = val;
        } else if (key == "EVENTS") {
            in_events = true;
            if (!val.empty()) {
                for (auto& ev : split_csv(val)) cur.events.push_back(std::move(ev));
            }
        } else if (key == "EXTRACT") {
            const std::string lv = to_lower(val);
            cur.extract_atomic = (lv != "no" && lv != "false" && lv != "0");
        }
    }

    flush_cur();
    return out;
}

std::vector<ParsedAtomicOp> FormatAParser::parse_atomic_ops(const std::string& raw_output) {
    std::vector<ParsedAtomicOp> out;
    std::istringstream iss(raw_output);
    std::string raw_line;

    bool in_block = false;
    ParsedAtomicOp cur;

    auto flush_cur = [&]() {
        if (!in_block) return;
        if (cur.action != AtomicOpKind::None) {
            out.push_back(cur);
        }
        cur      = ParsedAtomicOp{};
        in_block = false;
    };

    auto parse_action_header = [&](const std::string& val) {
        const std::string lv = to_lower(val);
        if (lv.rfind("add", 0) == 0) {
            cur.action = AtomicOpKind::Add;
        } else if (lv.rfind("reinforce", 0) == 0) {
            cur.action     = AtomicOpKind::Reinforce;
            cur.target_num = parse_candidate_num(val);
            if (lv.find("promote") != std::string::npos) cur.promote = true;
        } else if (lv.rfind("supersede", 0) == 0) {
            cur.action     = AtomicOpKind::Supersede;
            cur.target_num = parse_candidate_num(val);
        } else if (lv.rfind("contradict", 0) == 0) {
            cur.action     = AtomicOpKind::Contradict;
            cur.target_num = parse_candidate_num(val);
        } else {
            cur.action = AtomicOpKind::None;
        }
    };

    while (std::getline(iss, raw_line)) {
        const std::string line = trim(raw_line);
        if (line.empty() || line.rfind("```", 0) == 0) continue;
        if (line == "---") {
            flush_cur();
            continue;
        }

        const std::string low = to_lower(line);
        if (low == "none") {
            flush_cur();
            continue;
        }

        // Izinkan header singkat tanpa "ACTION:" seperti "ADD", "SUPERSEDE #2", "REINFORCE #1 PROMOTE"
        if (low == "add" || low.rfind("reinforce ", 0) == 0 ||
            low.rfind("supersede ", 0) == 0 || low.rfind("contradict ", 0) == 0) {
            flush_cur();
            in_block = true;
            parse_action_header(line);
            continue;
        }

        std::string key, val;
        if (!split_kv(line, key, val)) continue;

        if (key == "ACTION" || key == "OP") {
            flush_cur();
            in_block = true;
            parse_action_header(val);
            continue;
        }
        if (!in_block) continue;

        if (key == "SCOPE") {
            const std::string lv = to_lower(val);
            cur.scope = (lv == "global") ? "global" : "topic";
        } else if (key == "KIND") {
            const std::string lv = to_lower(val);
            if (lv == "decision" || lv == "preference" || lv == "fact" ||
                lv == "state" || lv == "procedure" || lv == "doc_anchor") {
                cur.kind = lv;
            }
        } else if (key == "EPISTEMIC") {
            memory::EpistemicLevel ep = memory::EpistemicLevel::Observation;
            if (memory::parse_epistemic(to_lower(val), ep) && ep != memory::EpistemicLevel::None) {
                cur.epistemic = ep;
            }
        } else if (key == "PROMOTE") {
            const std::string lv = to_lower(val);
            cur.promote = (lv == "true" || lv == "yes" || lv == "1");
        } else if (key == "TEXT") {
            cur.text = val;
        } else if (key == "ENTITIES") {
            cur.entities = split_csv(val);
        } else if (key == "LINK") {
            for (const auto& item : split_csv(val)) {
                const int num = parse_candidate_num(item);
                if (num <= 0) continue;
                const std::string li = to_lower(item);
                memory::RelationType rel = memory::RelationType::RelatedTo;
                if (li.find("depends_on") != std::string::npos)      rel = memory::RelationType::DependsOn;
                else if (li.find("supports") != std::string::npos)   rel = memory::RelationType::Supports;
                else if (li.find("contradicts") != std::string::npos) rel = memory::RelationType::Contradicts;
                cur.links.push_back({rel, num});
            }
        }
    }

    flush_cur();
    return out;
}

} // namespace simulacrum::agent
