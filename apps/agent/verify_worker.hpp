#pragma once

#include "compute_worker.hpp"
#include <cmath>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace simulacrum::agent {

struct VerifyResult {
    bool ok = false;      // false only on syntax/parse/input error
    bool passed = false;  // true iff ok && all checks passed
    size_t total_checks = 0;
    size_t passed_checks = 0;
    std::string summary;
    std::vector<std::string> violations;
    std::vector<std::pair<std::string, std::string>> entries;
    std::string error;
};

namespace verify_detail {

using compute_detail::ExprParser;
using compute_detail::format_number;
using compute_detail::is_valid_identifier;
using compute_detail::strip_comment;
using compute_detail::to_lower;
using compute_detail::trim;

constexpr double kEps = 1e-9;

struct Comparison {
    std::string lhs;
    std::string op;
    std::string rhs;
};

inline bool split_comparison(const std::string& s, Comparison& out) {
    int paren = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '(') { ++paren; continue; }
        if (s[i] == ')') { --paren; continue; }
        if (paren != 0) continue;
        if (i + 1 < s.size()) {
            const std::string two = s.substr(i, 2);
            if (two == "<=" || two == ">=" || two == "==" || two == "!=") {
                out.lhs = trim(s.substr(0, i));
                out.op = two;
                out.rhs = trim(s.substr(i + 2));
                return !out.lhs.empty() && !out.rhs.empty();
            }
        }
        if (s[i] == '<' || s[i] == '>') {
            out.lhs = trim(s.substr(0, i));
            out.op = s.substr(i, 1);
            out.rhs = trim(s.substr(i + 1));
            return !out.lhs.empty() && !out.rhs.empty();
        }
    }
    return false;
}

inline bool compare_numbers(double a, const std::string& op, double b) {
    if (op == "==") return std::abs(a - b) <= kEps;
    if (op == "!=") return std::abs(a - b) > kEps;
    if (op == "<=") return a <= b + kEps;
    if (op == ">=") return a >= b - kEps;
    if (op == "<")  return a < b - kEps;
    if (op == ">")  return a > b + kEps;
    throw std::runtime_error("operator perbandingan tidak dikenal: " + op);
}

inline std::vector<std::string> split_csv(const std::string& s) {
    std::vector<std::string> parts;
    std::string cur;
    int paren = 0;
    for (char c : s) {
        if (c == '(') ++paren;
        else if (c == ')') --paren;
        if (c == ',' && paren == 0) {
            const std::string t = trim(cur);
            if (!t.empty()) parts.push_back(t);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    const std::string t = trim(cur);
    if (!t.empty()) parts.push_back(t);
    return parts;
}

inline bool parse_call_1(const std::string& expr, const std::string& fn_name, std::string& arg1) {
    const std::string t = trim(expr);
    if (t.size() < fn_name.size() + 3) return false;
    if (to_lower(t.substr(0, fn_name.size())) != fn_name) return false;
    if (t[fn_name.size()] != '(' || t.back() != ')') return false;
    arg1 = trim(t.substr(fn_name.size() + 1, t.size() - fn_name.size() - 2));
    return !arg1.empty();
}

inline bool parse_call_2(const std::string& expr, const std::string& fn_name,
                         std::string& arg1, std::string& arg2) {
    std::string inner;
    if (!parse_call_1(expr, fn_name, inner)) return false;
    const auto parts = split_csv(inner);
    if (parts.size() != 2) return false;
    arg1 = parts[0];
    arg2 = parts[1];
    return !arg1.empty() && !arg2.empty();
}

inline std::string strip_quotes(const std::string& s) {
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') ||
                          (s.front() == '\'' && s.back() == '\''))) {
        return s.substr(1, s.size() - 2);
    }
    return s;
}

} // namespace verify_detail

inline VerifyResult evaluate_verify_brief(const std::string& brief) {
    using namespace verify_detail;
    VerifyResult out;
    if (brief.empty() || brief.size() > compute_detail::kMaxBriefBytes || brief.find('\0') != std::string::npos) {
        out.error = "Input verify kosong atau melebihi batas ukuran.";
        return out;
    }

    std::vector<std::string> statements;
    std::istringstream iss(brief);
    std::string raw_line;
    while (std::getline(iss, raw_line)) {
        const std::string cleaned = strip_comment(raw_line);
        if (cleaned.empty()) continue;
        std::istringstream semi(cleaned);
        std::string part;
        while (std::getline(semi, part, ';')) {
            const std::string t = trim(part);
            if (!t.empty()) statements.push_back(t);
        }
    }

    if (statements.empty()) {
        out.error = "Tidak ada pernyataan verifikasi.";
        return out;
    }
    if (statements.size() > compute_detail::kMaxStatements) {
        out.error = "Jumlah baris verifikasi melebihi batas (" + std::to_string(compute_detail::kMaxStatements) + ").";
        return out;
    }

    std::map<std::string, double> vars;
    // item_name -> (attr_name -> value)
    std::map<std::string, std::map<std::string, double>> items;
    // item_name -> group_name
    std::map<std::string, std::string> assignments;
    std::set<std::string> groups;
    std::vector<std::pair<size_t, std::string>> checks;

    for (size_t i = 0; i < statements.size(); ++i) {
        const std::string& stmt = statements[i];
        const std::string low = to_lower(stmt);

        // 1. item <name>: attr=val, attr2=val2
        if (low.rfind("item ", 0) == 0) {
            const std::string rest = trim(stmt.substr(5));
            const auto colon = rest.find(':');
            if (colon == std::string::npos) {
                out.error = "Baris " + std::to_string(i + 1) + ": format item harus 'item NAMA: attr=nilai, ...'.";
                return out;
            }
            const std::string name = trim(rest.substr(0, colon));
            if (!is_valid_identifier(name)) {
                out.error = "Baris " + std::to_string(i + 1) + ": nama item '" + name + "' tidak valid.";
                return out;
            }
            const auto attrs = split_csv(rest.substr(colon + 1));
            if (attrs.empty()) {
                out.error = "Baris " + std::to_string(i + 1) + " (item " + name + "): atribut kosong.";
                return out;
            }
            for (const auto& kv : attrs) {
                const auto eq = kv.find('=');
                if (eq == std::string::npos) {
                    out.error = "Baris " + std::to_string(i + 1) + " (item " + name + "): atribut '" + kv + "' harus attr=nilai.";
                    return out;
                }
                const std::string attr = to_lower(trim(kv.substr(0, eq)));
                const std::string val_s = trim(kv.substr(eq + 1));
                if (!is_valid_identifier(attr)) {
                    out.error = "Baris " + std::to_string(i + 1) + " (item " + name + "): nama atribut '" + attr + "' tidak valid.";
                    return out;
                }
                try {
                    ExprParser p(val_s, vars);
                    items[name][attr] = p.parse();
                } catch (const std::exception& ex) {
                    out.error = "Baris " + std::to_string(i + 1) + " (item " + name + "." + attr + "): " + ex.what();
                    return out;
                }
            }
            continue;
        }

        // 2. assign A=S1, B=S3, ...
        if (low.rfind("assign ", 0) == 0) {
            const auto pairs = split_csv(stmt.substr(7));
            if (pairs.empty()) {
                out.error = "Baris " + std::to_string(i + 1) + ": assign tidak boleh kosong.";
                return out;
            }
            for (const auto& kv : pairs) {
                const auto eq = kv.find('=');
                if (eq == std::string::npos) {
                    out.error = "Baris " + std::to_string(i + 1) + ": format assign harus 'ITEM=GRUP'.";
                    return out;
                }
                const std::string item_name = trim(kv.substr(0, eq));
                const std::string group_name = strip_quotes(trim(kv.substr(eq + 1)));
                if (!is_valid_identifier(item_name) || group_name.empty()) {
                    out.error = "Baris " + std::to_string(i + 1) + ": pasangan assign '" + kv + "' tidak valid.";
                    return out;
                }
                assignments[item_name] = group_name;
                groups.insert(group_name);
            }
            continue;
        }

        // 3. check <condition>
        if (low.rfind("check ", 0) == 0) {
            const std::string cond = trim(stmt.substr(6));
            if (cond.empty()) {
                out.error = "Baris " + std::to_string(i + 1) + ": syarat check kosong.";
                return out;
            }
            checks.emplace_back(i + 1, cond);
            continue;
        }

        // 4. Direct comparison without 'check ' prefix, or scalar variable assignment 'name = expr'
        Comparison cmp;
        if (split_comparison(stmt, cmp)) {
            checks.emplace_back(i + 1, stmt);
            continue;
        }
        const auto eq = stmt.find('=');
        if (eq != std::string::npos) {
            const std::string lhs = trim(stmt.substr(0, eq));
            const std::string rhs = trim(stmt.substr(eq + 1));
            if (!is_valid_identifier(lhs)) {
                out.error = "Baris " + std::to_string(i + 1) + ": nama variabel '" + lhs + "' tidak valid.";
                return out;
            }
            try {
                ExprParser p(rhs, vars);
                vars[lhs] = p.parse();
            } catch (const std::exception& ex) {
                out.error = "Baris " + std::to_string(i + 1) + " (" + lhs + "): " + ex.what();
                return out;
            }
            continue;
        }

        out.error = "Baris " + std::to_string(i + 1) + ": pernyataan tidak dikenali '" + stmt + "'.";
        return out;
    }

    if (checks.empty()) {
        out.error = "Tidak ada syarat (check) yang diverifikasi.";
        return out;
    }

    auto group_count = [&](const std::string& g) -> double {
        double cnt = 0.0;
        for (const auto& [item, grp] : assignments) {
            if (grp == g) cnt += 1.0;
        }
        return cnt;
    };

    auto group_sum = [&](const std::string& g, const std::string& attr_raw) -> double {
        const std::string attr = to_lower(attr_raw);
        double total = 0.0;
        for (const auto& [item, grp] : assignments) {
            if (grp != g) continue;
            auto it = items.find(item);
            if (it == items.end()) {
                throw std::runtime_error("item '" + item + "' belum didefinisikan atributnya");
            }
            auto ait = it->second.find(attr);
            if (ait != it->second.end()) total += ait->second;
        }
        return total;
    };

    auto eval_numeric_term = [&](const std::string& term) -> double {
        std::string a1, a2;
        if (parse_call_1(term, "count", a1)) {
            return group_count(strip_quotes(a1));
        }
        if (parse_call_2(term, "sum", a1, a2)) {
            return group_sum(strip_quotes(a1), a2);
        }
        ExprParser p(term, vars);
        return p.parse();
    };

    for (const auto& [line_no, cond] : checks) {
        std::string inner;
        if (parse_call_1(cond, "each_group", inner)) {
            Comparison gcmp;
            if (!split_comparison(inner, gcmp) || !is_valid_identifier(gcmp.lhs)) {
                out.error = "Baris " + std::to_string(line_no) + ": format each_group harus 'each_group(attr <= batas)'.";
                return out;
            }
            if (groups.empty()) {
                out.error = "Baris " + std::to_string(line_no) + ": each_group memerlukan deklarasi assign.";
                return out;
            }
            double bound = 0.0;
            try {
                bound = eval_numeric_term(gcmp.rhs);
            } catch (const std::exception& ex) {
                out.error = "Baris " + std::to_string(line_no) + ": " + ex.what();
                return out;
            }
            ++out.total_checks;
            bool all_ok = true;
            for (const auto& g : groups) {
                double val = 0.0;
                try {
                    val = group_sum(g, gcmp.lhs);
                } catch (const std::exception& ex) {
                    out.error = "Baris " + std::to_string(line_no) + ": " + ex.what();
                    return out;
                }
                if (!compare_numbers(val, gcmp.op, bound)) {
                    all_ok = false;
                    out.violations.push_back(
                        g + " " + to_lower(gcmp.lhs) + "=" + format_number(val) +
                        " melanggar " + gcmp.op + " " + format_number(bound));
                }
            }
            if (all_ok) ++out.passed_checks;
            continue;
        }

        Comparison cmp;
        if (!split_comparison(cond, cmp)) {
            out.error = "Baris " + std::to_string(line_no) + ": syarat '" + cond + "' memerlukan operator (==, !=, <=, >=, <, >).";
            return out;
        }

        std::string loc_l, loc_r;
        const bool lhs_is_loc = parse_call_1(cmp.lhs, "loc", loc_l);
        const bool rhs_is_loc = parse_call_1(cmp.rhs, "loc", loc_r);
        if (lhs_is_loc || rhs_is_loc) {
            if (cmp.op != "==" && cmp.op != "!=") {
                out.error = "Baris " + std::to_string(line_no) + ": loc() hanya mendukung operator == atau !=.";
                return out;
            }
            auto resolve_loc = [&](bool is_loc, const std::string& arg, const std::string& raw) -> std::string {
                if (!is_loc) return strip_quotes(raw);
                auto it = assignments.find(arg);
                if (it == assignments.end()) {
                    throw std::runtime_error("item '" + arg + "' belum di-assign ke grup mana pun");
                }
                return it->second;
            };
            std::string vl, vr;
            try {
                vl = resolve_loc(lhs_is_loc, loc_l, cmp.lhs);
                vr = resolve_loc(rhs_is_loc, loc_r, cmp.rhs);
            } catch (const std::exception& ex) {
                out.error = "Baris " + std::to_string(line_no) + ": " + ex.what();
                return out;
            }
            ++out.total_checks;
            const bool ok_cmp = (cmp.op == "==") ? (vl == vr) : (vl != vr);
            if (ok_cmp) {
                ++out.passed_checks;
            } else {
                out.violations.push_back(cond + " gagal (" + vl + " vs " + vr + ")");
            }
            continue;
        }

        double vl = 0.0, vr = 0.0;
        try {
            vl = eval_numeric_term(cmp.lhs);
            vr = eval_numeric_term(cmp.rhs);
        } catch (const std::exception& ex) {
            out.error = "Baris " + std::to_string(line_no) + ": " + ex.what();
            return out;
        }
        ++out.total_checks;
        if (compare_numbers(vl, cmp.op, vr)) {
            ++out.passed_checks;
        } else {
            out.violations.push_back(cond + " gagal (" + format_number(vl) + " vs " + format_number(vr) + ")");
        }
    }

    // Build per-group summary entries when assignments exist.
    std::set<std::string> all_attrs;
    for (const auto& [_, amap] : items) {
        for (const auto& [aname, _v] : amap) all_attrs.insert(aname);
    }
    std::string group_summary;
    for (const auto& g : groups) {
        std::string item_list;
        for (const auto& [iname, grp] : assignments) {
            if (grp != g) continue;
            if (!item_list.empty()) item_list += ",";
            item_list += iname;
        }
        std::string ginfo = "items=(" + item_list + ")";
        for (const auto& attr : all_attrs) {
            double total = 0.0;
            for (const auto& [iname, grp] : assignments) {
                if (grp != g) continue;
                auto it = items.find(iname);
                if (it != items.end()) {
                    auto ait = it->second.find(attr);
                    if (ait != it->second.end()) total += ait->second;
                }
            }
            ginfo += ", " + attr + "=" + format_number(total);
        }
        out.entries.emplace_back(g, ginfo);
        if (!group_summary.empty()) group_summary += "; ";
        group_summary += g + ": " + ginfo;
    }

    out.ok = true;
    out.passed = out.violations.empty();
    if (out.passed) {
        out.summary = "PASS (" + std::to_string(out.passed_checks) + "/" + std::to_string(out.total_checks) + ")";
        if (!group_summary.empty()) out.summary += " | " + group_summary;
        out.entries.emplace_back("status", "PASS (" + std::to_string(out.passed_checks) + "/" + std::to_string(out.total_checks) + ")");
    } else {
        out.summary = "FAIL (" + std::to_string(out.passed_checks) + "/" + std::to_string(out.total_checks) + "): ";
        for (size_t i = 0; i < out.violations.size(); ++i) {
            if (i > 0) out.summary += "; ";
            out.summary += out.violations[i];
        }
        if (!group_summary.empty()) out.summary += " | " + group_summary;
    }
    return out;
}

} // namespace simulacrum::agent
