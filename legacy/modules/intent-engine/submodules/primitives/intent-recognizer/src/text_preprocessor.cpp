#include "intent-recognizer/text_preprocessor.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

namespace simulacrum::intent {

namespace {

std::string ascii_lower(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 'A' && uc <= 'Z') c = static_cast<char>(uc + ('a' - 'A'));
    }
    return out;
}

std::string trim_ws(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

std::string collapse_ws(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    bool in_ws = true;
    for (char c : s) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!in_ws) {
                out.push_back(' ');
                in_ws = true;
            }
        } else {
            out.push_back(c);
            in_ws = false;
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

bool is_word_separator(unsigned char c) {
    if (c >= 0x80) return false; // UTF-8 multibyte character -> part of word
    return !std::isalnum(c) && c != '_';
}

bool has_word_boundaries(const std::string& text, size_t pos, size_t len) {
    const bool left_ok  = (pos == 0) || is_word_separator(static_cast<unsigned char>(text[pos - 1]));
    const bool right_ok = (pos + len >= text.size()) ||
                          is_word_separator(static_cast<unsigned char>(text[pos + len]));
    return left_ok && right_ok;
}

bool is_clause_punctuation(const std::string& text, size_t pos, const std::string& delim) {
    if (delim.empty() || pos + delim.size() > text.size()) return false;
    if (text.compare(pos, delim.size(), delim) != 0) return false;
    // Titik dan koma hanya memisah klausa bila diikuti spasi/akhir string
    // agar nama file/angka (main.cpp, v1.2, 1,000) tidak terpotong.
    if (delim == "." || delim == ",") {
        const size_t after = pos + delim.size();
        return after >= text.size() || std::isspace(static_cast<unsigned char>(text[after]));
    }
    return true;
}

struct SplitSegment {
    std::string text;
    bool        ended_with_qmark = false;
};

std::vector<SplitSegment> split_by_delimiters(const std::string& text,
                                              const std::vector<std::string>& delims) {
    std::vector<std::string> sorted = delims;
    std::sort(sorted.begin(), sorted.end(),
              [](const std::string& a, const std::string& b) { return a.size() > b.size(); });

    std::vector<SplitSegment> out;
    size_t start = 0;
    size_t i = 0;
    while (i < text.size()) {
        size_t matched_len = 0;
        bool is_qmark = false;
        for (const auto& d : sorted) {
            if (!d.empty() && is_clause_punctuation(text, i, d)) {
                matched_len = d.size();
                is_qmark = (d == "?");
                break;
            }
        }
        if (matched_len > 0) {
            std::string seg = trim_ws(text.substr(start, i - start));
            if (!seg.empty()) out.push_back({std::move(seg), is_qmark});
            i += matched_len;
            start = i;
        } else {
            ++i;
        }
    }
    std::string tail = trim_ws(text.substr(start));
    if (!tail.empty()) out.push_back({std::move(tail), false});
    return out;
}

std::vector<SplitSegment> split_by_connectors(const SplitSegment& seg,
                                              const std::vector<std::string>& connectors) {
    if (connectors.empty()) return {seg};

    const std::string& text = seg.text;
    std::vector<std::string> sorted;
    sorted.reserve(connectors.size());
    for (const auto& c : connectors) {
        std::string lc = ascii_lower(trim_ws(c));
        if (!lc.empty()) sorted.push_back(std::move(lc));
    }
    std::sort(sorted.begin(), sorted.end(),
              [](const std::string& a, const std::string& b) { return a.size() > b.size(); });

    const std::string lower = ascii_lower(text);
    std::vector<SplitSegment> out;
    size_t start = 0;
    size_t i = 0;
    while (i < text.size()) {
        size_t matched_len = 0;
        for (const auto& conn : sorted) {
            if (i + conn.size() <= lower.size() &&
                lower.compare(i, conn.size(), conn) == 0 &&
                has_word_boundaries(lower, i, conn.size())) {
                matched_len = conn.size();
                break;
            }
        }
        if (matched_len > 0) {
            std::string piece = trim_ws(text.substr(start, i - start));
            if (!piece.empty()) out.push_back({std::move(piece), false});
            i += matched_len;
            start = i;
        } else {
            ++i;
        }
    }
    std::string tail = trim_ws(text.substr(start));
    if (!tail.empty()) out.push_back({std::move(tail), seg.ended_with_qmark});
    else if (!out.empty()) out.back().ended_with_qmark = seg.ended_with_qmark;
    return out;
}

std::vector<std::string> normalize_lower_sorted(const std::vector<std::string>& list) {
    std::vector<std::string> sorted;
    sorted.reserve(list.size());
    for (const auto& s : list) {
        std::string ls = ascii_lower(trim_ws(s));
        if (!ls.empty()) sorted.push_back(std::move(ls));
    }
    std::sort(sorted.begin(), sorted.end(),
              [](const std::string& a, const std::string& b) { return a.size() > b.size(); });
    return sorted;
}

bool starts_with_word(const std::string& lower_text, const std::vector<std::string>& sorted_words) {
    for (const auto& w : sorted_words) {
        if (lower_text.size() >= w.size() &&
            lower_text.compare(0, w.size(), w) == 0 &&
            has_word_boundaries(lower_text, 0, w.size())) {
            return true;
        }
    }
    return false;
}

bool contains_word(const std::string& lower_text, const std::vector<std::string>& sorted_words) {
    for (const auto& w : sorted_words) {
        size_t pos = 0;
        while ((pos = lower_text.find(w, pos)) != std::string::npos) {
            if (has_word_boundaries(lower_text, pos, w.size())) return true;
            ++pos;
        }
    }
    return false;
}

std::vector<SplitSegment> split_question_conjunctions(const SplitSegment& seg,
                                                      const MultiQuestionConfig& mq) {
    if (!mq.enabled || mq.split_conjunctions.empty() || mq.question_markers.empty()) {
        return {seg};
    }
    const auto conjs   = normalize_lower_sorted(mq.split_conjunctions);
    const auto markers = normalize_lower_sorted(mq.question_markers);
    const std::string& text = seg.text;
    const std::string lower = ascii_lower(text);

    std::vector<SplitSegment> out;
    size_t start = 0;
    size_t i = 0;
    while (i < text.size()) {
        size_t matched_len = 0;
        for (const auto& c : conjs) {
            if (i + c.size() <= lower.size() &&
                lower.compare(i, c.size(), c) == 0 &&
                has_word_boundaries(lower, i, c.size())) {
                matched_len = c.size();
                break;
            }
        }
        if (matched_len > 0) {
            const std::string lhs_raw   = trim_ws(text.substr(start, i - start));
            const std::string rhs_lower = trim_ws(lower.substr(i + matched_len));
            const std::string lhs_lower = ascii_lower(lhs_raw);
            const bool split_here = !lhs_raw.empty() && !rhs_lower.empty() &&
                (starts_with_word(rhs_lower, markers) ||
                 (contains_word(lhs_lower, markers) && contains_word(rhs_lower, markers)));
            if (split_here) {
                out.push_back({lhs_raw, false});
                i += matched_len;
                start = i;
                continue;
            }
        }
        ++i;
    }
    std::string tail = trim_ws(text.substr(start));
    if (!tail.empty()) out.push_back({std::move(tail), seg.ended_with_qmark});
    else if (!out.empty()) out.back().ended_with_qmark = seg.ended_with_qmark;
    return out;
}

std::string strip_leading_word(const std::string& text,
                               const std::vector<std::string>& sorted_leading,
                               size_t min_chars) {
    if (sorted_leading.empty()) return text;
    std::string cur = trim_ws(text);
    bool stripped = true;
    while (stripped) {
        stripped = false;
        const std::string lower = ascii_lower(cur);
        for (const auto& w : sorted_leading) {
            if (lower.size() > w.size() &&
                lower.compare(0, w.size(), w) == 0 &&
                has_word_boundaries(lower, 0, w.size())) {
                std::string rest = trim_ws(cur.substr(w.size()));
                if (rest.size() >= min_chars) {
                    cur = std::move(rest);
                    stripped = true;
                }
                break;
            }
        }
    }
    return cur;
}

void apply_cues(ClauseInfo& clause, const std::vector<CueRule>& cues) {
    clause.clean_text = clause.raw_text;
    if (cues.empty()) return;

    std::string working = clause.raw_text;
    for (const auto& rule : cues) {
        std::vector<std::string> pats;
        pats.reserve(rule.patterns.size());
        for (const auto& p : rule.patterns) {
            std::string lp = ascii_lower(trim_ws(p));
            if (!lp.empty()) pats.push_back(std::move(lp));
        }
        std::sort(pats.begin(), pats.end(),
                  [](const std::string& a, const std::string& b) { return a.size() > b.size(); });

        std::string lower = ascii_lower(working);
        bool matched = false;
        for (const auto& pat : pats) {
            size_t pos = 0;
            while ((pos = lower.find(pat, pos)) != std::string::npos) {
                if (!has_word_boundaries(lower, pos, pat.size())) {
                    pos += 1;
                    continue;
                }
                matched = true;
                if (rule.strip_from_clause) {
                    working.replace(pos, pat.size(), " ");
                    lower.replace(pos, pat.size(), " ");
                } else {
                    pos += pat.size();
                }
            }
        }
        if (matched && !rule.key.empty()) {
            clause.extracted_cues[rule.key] = rule.value;
        }
    }
    std::string cleaned = collapse_ws(working);
    if (!cleaned.empty()) clause.clean_text = std::move(cleaned);
}

} // namespace

TextPreprocessor::TextPreprocessor(const PreprocessingConfig& cfg) : cfg_(cfg) {}

std::vector<ClauseInfo> TextPreprocessor::process(const std::string& text) const {
    const std::string trimmed = trim_ws(text);
    if (trimmed.empty()) return {};

    const auto qmarkers = normalize_lower_sorted(cfg_.multi_question.question_markers);
    const auto leading  = normalize_lower_sorted(cfg_.multi_question.strip_leading_conjunctions);

    std::vector<SplitSegment> parts;
    if (cfg_.clause_split.enabled || cfg_.multi_question.enabled) {
        const auto& delims = cfg_.clause_split.delimiters;
        auto first_pass = delims.empty()
            ? std::vector<SplitSegment>{{trimmed, false}}
            : split_by_delimiters(trimmed, delims);
        for (const auto& seg : first_pass) {
            auto sub = split_by_connectors(seg, cfg_.clause_split.connectors);
            for (const auto& s : sub) {
                auto qsub = split_question_conjunctions(s, cfg_.multi_question);
                for (auto& qp : qsub) {
                    if (parts.size() >= 1 && cfg_.multi_question.enabled) {
                        qp.text = strip_leading_word(qp.text, leading, cfg_.clause_split.min_clause_chars);
                    }
                    if (qp.text.size() >= cfg_.clause_split.min_clause_chars) {
                        parts.push_back(std::move(qp));
                    }
                }
            }
        }
        if (cfg_.clause_split.max_clauses > 0 && parts.size() > cfg_.clause_split.max_clauses) {
            const size_t keep = cfg_.clause_split.max_clauses;
            for (size_t i = keep; i < parts.size(); ++i) {
                parts[keep - 1].text += " " + parts[i].text;
                parts[keep - 1].ended_with_qmark = parts[keep - 1].ended_with_qmark || parts[i].ended_with_qmark;
            }
            parts.resize(keep);
        }
    }

    auto detect_question = [&](const SplitSegment& s) -> bool {
        if (s.ended_with_qmark || s.text.find('?') != std::string::npos) return true;
        return !qmarkers.empty() && contains_word(ascii_lower(s.text), qmarkers);
    };

    std::vector<ClauseInfo> out;
    if (parts.size() <= 1) {
        const SplitSegment single = parts.empty() ? SplitSegment{trimmed, trimmed.find('?') != std::string::npos} : parts[0];
        ClauseInfo full;
        full.index        = 0;
        full.raw_text     = single.text;
        full.is_full_text = true;
        full.is_question  = detect_question(single);
        apply_cues(full, cfg_.cues);
        out.push_back(std::move(full));
        return out;
    }

    if (cfg_.clause_split.include_full_text) {
        ClauseInfo full;
        full.index        = 0;
        full.raw_text     = trimmed;
        full.is_full_text = true;
        full.is_question  = detect_question({trimmed, trimmed.find('?') != std::string::npos});
        apply_cues(full, cfg_.cues);
        out.push_back(std::move(full));
    }
    for (auto& p : parts) {
        ClauseInfo c;
        c.index        = out.size();
        c.is_question  = detect_question(p);
        c.raw_text     = std::move(p.text);
        c.is_full_text = false;
        apply_cues(c, cfg_.cues);
        out.push_back(std::move(c));
    }
    return out;
}

} // namespace simulacrum::intent
