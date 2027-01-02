#pragma once

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace simulacrum::agent {

struct ComputeResult {
    bool ok = false;
    std::string summary;
    std::vector<std::pair<std::string, std::string>> entries;
    std::string error;
};

namespace compute_detail {

constexpr double kPi = 3.14159265358979323846;
constexpr double kE  = 2.71828182845904523536;
constexpr size_t kMaxBriefBytes = 4096;
constexpr size_t kMaxStatements = 64;
constexpr int kMaxDepth = 32;

inline std::string trim(const std::string& s) {
    const auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    const auto b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

inline std::string to_lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline bool is_ident_start(char c) {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalpha(u) || c == '_';
}

inline bool is_ident_char(char c) {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) || c == '_';
}

inline bool is_valid_identifier(const std::string& s) {
    if (s.empty() || !is_ident_start(s.front())) return false;
    for (char c : s) {
        if (!is_ident_char(c)) return false;
    }
    return true;
}

inline std::string format_number(double v) {
    if (!std::isfinite(v)) return "NaN";
    if (std::abs(v) < 1e-12 && v != 0.0) {
        // Preserve tiny non-zero scientific values; only snap -0.0 to 0.
    }
    if (v == 0.0) return "0";
    if (std::abs(v) < 1e15 && std::trunc(v) == v) {
        return std::to_string(static_cast<long long>(v));
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.10g", v);
    std::string out(buf);
    if (out == "-0") out = "0";
    return out;
}

inline double require_nonneg_int(double x, const std::string& fn, int max_n) {
    if (!std::isfinite(x) || x < 0.0 || std::trunc(x) != x || x > static_cast<double>(max_n)) {
        throw std::runtime_error("argumen " + fn + " harus bilangan bulat 0.." + std::to_string(max_n));
    }
    return x;
}

inline double factorial_val(int n) {
    double r = 1.0;
    for (int i = 2; i <= n; ++i) r *= static_cast<double>(i);
    return r;
}

class ExprParser {
public:
    ExprParser(const std::string& expr, const std::map<std::string, double>& vars)
        : s_(expr), vars_(vars) {}

    double parse() {
        double v = parse_add_sub(0);
        skip_ws();
        if (pos_ != s_.size()) {
            throw std::runtime_error(std::string("token tidak terduga '") + s_.substr(pos_, 16) + "'");
        }
        if (!std::isfinite(v)) {
            throw std::runtime_error("hasil bukan bilangan hingga (overflow/NaN)");
        }
        return v;
    }

private:
    const std::string& s_;
    const std::map<std::string, double>& vars_;
    size_t pos_ = 0;

    void skip_ws() {
        while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_]))) ++pos_;
    }

    bool match(char c) {
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == c) {
            ++pos_;
            return true;
        }
        return false;
    }

    double parse_add_sub(int depth) {
        if (depth > kMaxDepth) throw std::runtime_error("kedalaman ekspresi melebihi batas");
        double lhs = parse_mul_div(depth);
        for (;;) {
            skip_ws();
            if (pos_ >= s_.size()) break;
            const char op = s_[pos_];
            if (op != '+' && op != '-') break;
            ++pos_;
            const double rhs = parse_mul_div(depth);
            lhs = (op == '+') ? (lhs + rhs) : (lhs - rhs);
        }
        return lhs;
    }

    double parse_mul_div(int depth) {
        double lhs = parse_unary(depth);
        for (;;) {
            skip_ws();
            if (pos_ >= s_.size()) break;
            const char op = s_[pos_];
            if (op != '*' && op != '/' && op != '%') break;
            ++pos_;
            const double rhs = parse_unary(depth);
            if (op == '*') {
                lhs *= rhs;
            } else if (op == '/') {
                if (rhs == 0.0) throw std::runtime_error("pembagian dengan nol");
                lhs /= rhs;
            } else {
                if (rhs == 0.0) throw std::runtime_error("modulo dengan nol");
                lhs = std::fmod(lhs, rhs);
            }
        }
        return lhs;
    }

    double parse_unary(int depth) {
        if (depth > kMaxDepth) throw std::runtime_error("kedalaman ekspresi melebihi batas");
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == '+') {
            ++pos_;
            return parse_unary(depth + 1);
        }
        if (pos_ < s_.size() && s_[pos_] == '-') {
            ++pos_;
            return -parse_unary(depth + 1);
        }
        return parse_power(depth);
    }

    double parse_power(int depth) {
        double base = parse_primary(depth);
        skip_ws();
        if (pos_ < s_.size() && s_[pos_] == '^') {
            ++pos_;
            const double exp_v = parse_unary(depth + 1);
            if (base < 0.0 && std::trunc(exp_v) != exp_v) {
                throw std::runtime_error("pangkat pecahan dari bilangan negatif tidak didukung");
            }
            const double res = std::pow(base, exp_v);
            if (!std::isfinite(res)) throw std::runtime_error("overflow pada operasi pangkat");
            return res;
        }
        return base;
    }

    double parse_primary(int depth) {
        if (depth > kMaxDepth) throw std::runtime_error("kedalaman ekspresi melebihi batas");
        skip_ws();
        if (pos_ >= s_.size()) throw std::runtime_error("ekspresi tidak lengkap");

        if (s_[pos_] == '(') {
            ++pos_;
            const double v = parse_add_sub(depth + 1);
            if (!match(')')) throw std::runtime_error("kurung tutup ')' kurang");
            return v;
        }

        const unsigned char ch = static_cast<unsigned char>(s_[pos_]);
        if (std::isdigit(ch) || s_[pos_] == '.') {
            return parse_number();
        }

        if (is_ident_start(s_[pos_])) {
            const size_t start = pos_;
            while (pos_ < s_.size() && is_ident_char(s_[pos_])) ++pos_;
            const std::string ident = s_.substr(start, pos_ - start);
            const std::string low = to_lower(ident);

            skip_ws();
            if (pos_ < s_.size() && s_[pos_] == '(') {
                ++pos_;
                std::vector<double> args;
                skip_ws();
                if (pos_ < s_.size() && s_[pos_] != ')') {
                    for (;;) {
                        args.push_back(parse_add_sub(depth + 1));
                        if (!match(',')) break;
                    }
                }
                if (!match(')')) throw std::runtime_error("kurung tutup ')' fungsi " + ident + " kurang");
                return eval_function(low, args);
            }

            if (low == "pi") return kPi;
            if (low == "e") return kE;
            auto it = vars_.find(ident);
            if (it != vars_.end()) return it->second;
            throw std::runtime_error("variabel '" + ident + "' belum didefinisikan");
        }

        throw std::runtime_error(std::string("karakter tidak valid '") + s_[pos_] + "'");
    }

    double parse_number() {
        const size_t start = pos_;
        bool has_digit = false;
        while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
            has_digit = true;
            ++pos_;
        }
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                has_digit = true;
                ++pos_;
            }
        }
        if (!has_digit) throw std::runtime_error("angka tidak valid");
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            const size_t exp_pos = pos_;
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            bool exp_digit = false;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                exp_digit = true;
                ++pos_;
            }
            if (!exp_digit) pos_ = exp_pos;
        }
        const std::string token = s_.substr(start, pos_ - start);
        try {
            const double v = std::stod(token);
            if (!std::isfinite(v)) throw std::runtime_error("angka overflow: " + token);
            return v;
        } catch (const std::out_of_range&) {
            throw std::runtime_error("angka overflow: " + token);
        }
    }

    static double eval_function(const std::string& fn, const std::vector<double>& args) {
        auto need = [&](size_t n) {
            if (args.size() != n) {
                throw std::runtime_error("fungsi " + fn + " memerlukan " + std::to_string(n) + " argumen");
            }
        };
        if (fn == "sqrt") {
            need(1);
            if (args[0] < 0.0) throw std::runtime_error("domain sqrt memerlukan nilai >= 0");
            return std::sqrt(args[0]);
        }
        if (fn == "cbrt") { need(1); return std::cbrt(args[0]); }
        if (fn == "exp")  { need(1); return std::exp(args[0]); }
        if (fn == "ln") {
            need(1);
            if (args[0] <= 0.0) throw std::runtime_error("domain ln memerlukan nilai > 0");
            return std::log(args[0]);
        }
        if (fn == "log10") {
            need(1);
            if (args[0] <= 0.0) throw std::runtime_error("domain log10 memerlukan nilai > 0");
            return std::log10(args[0]);
        }
        if (fn == "log2") {
            need(1);
            if (args[0] <= 0.0) throw std::runtime_error("domain log2 memerlukan nilai > 0");
            return std::log2(args[0]);
        }
        if (fn == "log") {
            if (args.size() == 1) {
                if (args[0] <= 0.0) throw std::runtime_error("domain log memerlukan nilai > 0");
                return std::log10(args[0]);
            }
            if (args.size() == 2) {
                if (args[0] <= 0.0 || args[0] == 1.0 || args[1] <= 0.0) {
                    throw std::runtime_error("domain log(base, x) tidak valid");
                }
                return std::log(args[1]) / std::log(args[0]);
            }
            throw std::runtime_error("fungsi log memerlukan 1 atau 2 argumen");
        }
        if (fn == "abs")   { need(1); return std::abs(args[0]); }
        if (fn == "round") { need(1); return std::round(args[0]); }
        if (fn == "floor") { need(1); return std::floor(args[0]); }
        if (fn == "ceil")  { need(1); return std::ceil(args[0]); }
        if (fn == "sin")   { need(1); return std::sin(args[0]); }
        if (fn == "cos")   { need(1); return std::cos(args[0]); }
        if (fn == "tan")   { need(1); return std::tan(args[0]); }
        if (fn == "asin") {
            need(1);
            if (args[0] < -1.0 || args[0] > 1.0) throw std::runtime_error("domain asin harus dalam [-1, 1]");
            return std::asin(args[0]);
        }
        if (fn == "acos") {
            need(1);
            if (args[0] < -1.0 || args[0] > 1.0) throw std::runtime_error("domain acos harus dalam [-1, 1]");
            return std::acos(args[0]);
        }
        if (fn == "atan") { need(1); return std::atan(args[0]); }
        if (fn == "deg")  { need(1); return args[0] * (180.0 / kPi); }
        if (fn == "rad")  { need(1); return args[0] * (kPi / 180.0); }
        if (fn == "pow") {
            need(2);
            if (args[0] < 0.0 && std::trunc(args[1]) != args[1]) {
                throw std::runtime_error("pangkat pecahan dari bilangan negatif tidak didukung");
            }
            return std::pow(args[0], args[1]);
        }
        if (fn == "fact") {
            need(1);
            const int n = static_cast<int>(require_nonneg_int(args[0], "fact", 170));
            return factorial_val(n);
        }
        if (fn == "ncr") {
            need(2);
            const int n = static_cast<int>(require_nonneg_int(args[0], "ncr", 170));
            const int r = static_cast<int>(require_nonneg_int(args[1], "ncr", 170));
            if (r > n) throw std::runtime_error("ncr memerlukan r <= n");
            const int k = std::min(r, n - r);
            double res = 1.0;
            for (int i = 1; i <= k; ++i) {
                res = (res * static_cast<double>(n - k + i)) / static_cast<double>(i);
            }
            return std::round(res);
        }
        if (fn == "npr") {
            need(2);
            const int n = static_cast<int>(require_nonneg_int(args[0], "npr", 170));
            const int r = static_cast<int>(require_nonneg_int(args[1], "npr", 170));
            if (r > n) throw std::runtime_error("npr memerlukan r <= n");
            double res = 1.0;
            for (int i = 0; i < r; ++i) res *= static_cast<double>(n - i);
            return res;
        }
        if (fn == "min") {
            if (args.empty()) throw std::runtime_error("fungsi min memerlukan minimal 1 argumen");
            return *std::min_element(args.begin(), args.end());
        }
        if (fn == "max") {
            if (args.empty()) throw std::runtime_error("fungsi max memerlukan minimal 1 argumen");
            return *std::max_element(args.begin(), args.end());
        }
        if (fn == "sum") {
            if (args.empty()) throw std::runtime_error("fungsi sum memerlukan minimal 1 argumen");
            double total = 0.0;
            for (double v : args) total += v;
            return total;
        }
        if (fn == "avg") {
            if (args.empty()) throw std::runtime_error("fungsi avg memerlukan minimal 1 argumen");
            double total = 0.0;
            for (double v : args) total += v;
            return total / static_cast<double>(args.size());
        }
        throw std::runtime_error("fungsi '" + fn + "' tidak dikenal");
    }
};

inline std::string strip_comment(const std::string& line) {
    size_t cut = line.size();
    const auto hash = line.find('#');
    if (hash != std::string::npos) cut = std::min(cut, hash);
    const auto slash = line.find("//");
    if (slash != std::string::npos) cut = std::min(cut, slash);
    return trim(line.substr(0, cut));
}

} // namespace compute_detail

inline ComputeResult evaluate_compute_brief(const std::string& brief) {
    using namespace compute_detail;
    ComputeResult out;
    if (brief.empty() || brief.size() > kMaxBriefBytes || brief.find('\0') != std::string::npos) {
        out.error = "Input compute kosong atau melebihi batas ukuran.";
        return out;
    }

    // Split by newline and semicolon into individual statements.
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
        out.error = "Tidak ada ekspresi matematika yang dapat dihitung.";
        return out;
    }
    if (statements.size() > kMaxStatements) {
        out.error = "Jumlah baris perhitungan melebihi batas (" + std::to_string(kMaxStatements) + ").";
        return out;
    }

    std::map<std::string, double> vars;
    size_t anon_idx = 0;
    for (size_t i = 0; i < statements.size(); ++i) {
        const std::string& stmt = statements[i];
        std::string var_name;
        std::string expr_str = stmt;

        const auto eq = stmt.find('=');
        if (eq != std::string::npos) {
            const std::string lhs = trim(stmt.substr(0, eq));
            const std::string rhs = trim(stmt.substr(eq + 1));
            if (!is_valid_identifier(lhs)) {
                out.error = "Baris " + std::to_string(i + 1) + ": nama variabel '" + lhs + "' tidak valid.";
                return out;
            }
            const std::string low_lhs = to_lower(lhs);
            if (low_lhs == "pi" || low_lhs == "e") {
                out.error = "Baris " + std::to_string(i + 1) + ": konstanta '" + lhs + "' tidak boleh ditimpa.";
                return out;
            }
            if (rhs.empty()) {
                out.error = "Baris " + std::to_string(i + 1) + " (" + lhs + "): ekspresi kosong.";
                return out;
            }
            var_name = lhs;
            expr_str = rhs;
        } else {
            ++anon_idx;
            var_name = (statements.size() == 1) ? "result" : ("r" + std::to_string(anon_idx));
        }

        try {
            ExprParser parser(expr_str, vars);
            const double val = parser.parse();
            vars[var_name] = val;
            out.entries.emplace_back(var_name, format_number(val));
        } catch (const std::exception& ex) {
            out.error = "Baris " + std::to_string(i + 1) + " (" + var_name + "): " + ex.what();
            return out;
        }
    }

    std::string summary;
    for (size_t i = 0; i < out.entries.size(); ++i) {
        if (i > 0) summary += "; ";
        summary += out.entries[i].first + " = " + out.entries[i].second;
    }
    out.ok = true;
    out.summary = std::move(summary);
    return out;
}

} // namespace simulacrum::agent
