#include "utterance.hpp"
#include <algorithm>
#include <cctype>
#include <set>

namespace simulacrum::agent {
namespace {
using memoria::Json;

std::string trim_str(const std::string& s) {
    const auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    const auto b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string trim_punct(const std::string& s) {
    const auto a = s.find_first_not_of(" \t\r\n.,!?;:\"'()");
    if (a == std::string::npos) return {};
    const auto b = s.find_last_not_of(" \t\r\n.,!?;:\"'()");
    return s.substr(a, b - a + 1);
}

std::string to_lower_ascii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

std::vector<std::string> read_lower_array(const Json& obj,
                                          const char* key,
                                          const std::vector<std::string>& fallback) {
    if (!obj.contains(key) || !obj.at(key).is_array()) return fallback;
    std::vector<std::string> out;
    for (const auto& item : obj.at(key)) {
        if (item.is_string() && !item.get<std::string>().empty()) {
            out.push_back(to_lower_ascii(item.get<std::string>()));
        }
    }
    return out;
}

std::vector<std::string> read_raw_array(const Json& obj,
                                        const char* key,
                                        const std::vector<std::string>& fallback) {
    if (!obj.contains(key) || !obj.at(key).is_array()) return fallback;
    std::vector<std::string> out;
    for (const auto& item : obj.at(key)) {
        if (item.is_string() && !item.get<std::string>().empty()) {
            out.push_back(item.get<std::string>());
        }
    }
    return out;
}

struct WordSpan {
    std::string raw;
    std::string lower;
    size_t start = 0;
    size_t end = 0;
};

bool is_word_char(unsigned char c) {
    return std::isalnum(c) || c >= 0x80 || c == '\'' || c == '-';
}

std::vector<WordSpan> tokenize_words(const std::string& text) {
    std::vector<WordSpan> out;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && !is_word_char(static_cast<unsigned char>(text[i]))) ++i;
        if (i >= text.size()) break;
        const size_t start = i;
        while (i < text.size() && is_word_char(static_cast<unsigned char>(text[i]))) ++i;
        std::string raw = text.substr(start, i - start);
        out.push_back({raw, to_lower_ascii(raw), start, i});
    }
    return out;
}

bool compute_single_clause(const std::string& input) {
    const auto left = input.find_first_not_of(" \t\r\n");
    if (left == std::string::npos) return false;
    const auto right = input.find_last_not_of(" \t\r\n.!");
    if (right == std::string::npos || right < left) return false;
    const auto core = input.substr(left, right - left + 1);
    return core.find_first_of(",;?\n.!") == std::string::npos;
}

std::string strip_polite_prefix(const std::string& text,
                                const std::vector<std::string>& polite_prefixes) {
    std::string cur = trim_str(text);
    bool changed = true;
    while (changed && !cur.empty()) {
        changed = false;
        const std::string low = to_lower_ascii(cur);
        for (const auto& p : polite_prefixes) {
            if (p.empty() || low.size() <= p.size()) continue;
            if (low.rfind(p, 0) == 0) {
                const unsigned char next = static_cast<unsigned char>(low[p.size()]);
                if (std::isspace(next) || next == ',' || next == ':') {
                    cur = trim_str(cur.substr(p.size() + (next == ',' || next == ':' ? 1 : 0)));
                    changed = true;
                    break;
                }
            }
        }
    }
    return cur;
}

bool starts_with_phrase(const std::string& lower_text,
                        const std::vector<std::string>& phrases,
                        std::string* matched = nullptr) {
    for (const auto& p : phrases) {
        if (p.empty() || lower_text.size() < p.size()) continue;
        if (lower_text.rfind(p, 0) == 0) {
            if (lower_text.size() == p.size()) {
                if (matched) *matched = p;
                return true;
            }
            const unsigned char next = static_cast<unsigned char>(lower_text[p.size()]);
            if (!is_word_char(next)) {
                if (matched) *matched = p;
                return true;
            }
        }
    }
    return false;
}

bool extract_explicit_note_payload(const std::string& input,
                                   const UtteranceConfig& cfg,
                                   std::string& payload_out) {
    std::string cur = trim_str(input);
    if (cur.empty()) return false;

    // Allow optional leading polite word (e.g. "tolong ingat bahwa ...").
    std::string stripped = strip_polite_prefix(cur, cfg.polite_prefixes);
    for (const auto& candidate : {cur, stripped}) {
        const std::string low = to_lower_ascii(candidate);
        for (const auto& pref : cfg.explicit_note_prefixes) {
            if (pref.empty()) continue;
            const bool ends_colon = pref.back() == ':';
            if (ends_colon) {
                const std::string stem = trim_str(pref.substr(0, pref.size() - 1));
                if (low.size() > stem.size() && low.rfind(stem, 0) == 0) {
                    size_t pos = stem.size();
                    while (pos < low.size() && low[pos] == ' ') ++pos;
                    if (pos < low.size() && low[pos] == ':') {
                        const std::string rest = trim_str(candidate.substr(pos + 1));
                        if (!rest.empty()) {
                            payload_out = rest;
                            return true;
                        }
                    }
                }
            } else if (low.size() > pref.size() && low.rfind(pref, 0) == 0 &&
                       std::isspace(static_cast<unsigned char>(low[pref.size()]))) {
                const std::string rest = trim_str(candidate.substr(pref.size()));
                if (!rest.empty()) {
                    payload_out = rest;
                    return true;
                }
            }
        }
    }
    return false;
}

std::vector<std::string> split_clauses(const std::string& text,
                                       const std::vector<std::string>& delimiters,
                                       const std::vector<std::string>& connectors) {
    std::vector<std::string> rough;
    std::string cur;
    auto is_delim = [&](char c) {
        for (const auto& d : delimiters) {
            if (d.size() == 1 && d[0] == c) return true;
        }
        return false;
    };
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        const bool is_decimal_dot = (c == '.') && i > 0 && i + 1 < text.size() &&
            std::isdigit(static_cast<unsigned char>(text[i - 1])) &&
            std::isdigit(static_cast<unsigned char>(text[i + 1]));
        if (!is_decimal_dot && is_delim(c)) {
            const auto t = trim_str(cur);
            if (!t.empty()) rough.push_back(t);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    const auto tail = trim_str(cur);
    if (!tail.empty()) rough.push_back(tail);
    if (rough.empty()) return {};

    std::set<std::string> conn_set(connectors.begin(), connectors.end());
    std::vector<std::string> out;
    for (const auto& seg : rough) {
        const auto words = tokenize_words(seg);
        size_t piece_start = 0;
        bool split_any = false;
        for (const auto& w : words) {
            if (conn_set.count(w.lower) && w.start > piece_start) {
                const auto left = trim_punct(seg.substr(piece_start, w.start - piece_start));
                if (left.size() >= 2) {
                    out.push_back(left);
                    piece_start = w.end;
                    split_any = true;
                }
            }
        }
        if (split_any) {
            const auto right = trim_punct(seg.substr(piece_start));
            if (right.size() >= 2) out.push_back(right);
        } else {
            out.push_back(seg);
        }
    }
    return out;
}
} // namespace

Json UtteranceFrame::to_json() const {
    return Json{
        {"speech_act", speech_act},
        {"subject", subject},
        {"action", action},
        {"object", object},
        {"clauses", clauses},
        {"is_question", is_question},
        {"is_command", is_command},
        {"is_explicit_note", is_explicit_note},
        {"is_greeting", is_greeting},
        {"is_decline", is_decline},
        {"is_multi_clause", is_multi_clause}
    };
}

UtteranceConfig UtteranceConfig::defaults() {
    UtteranceConfig cfg;
    cfg.clause_delimiters = {";", ".", "?", "!", "\n"};
    cfg.clause_connectors = {"lalu", "kemudian", "terus", "serta", "then", "also"};
    cfg.explicit_note_prefixes = {
        "ingat bahwa", "remember that", "ingat ini:", "catat ini:", "ingat:", "catat:"
    };
    cfg.polite_prefixes = {
        "tolong", "coba", "mohon", "silakan", "silahkan",
        "bisa", "bisakah", "dapatkah", "please", "could you", "can you"
    };
    cfg.greeting_words = {
        "halo", "hai", "hello", "hi", "hey",
        "selamat pagi", "selamat siang", "selamat sore", "selamat malam",
        "permisi", "assalamualaikum"
    };
    cfg.decline_phrases = {
        "tidak tahu", "ga tahu", "gak tahu", "nggak tahu", "belum tahu",
        "entah", "lewati", "skip", "tidak jadi", "batal", "lupakan",
        "don't know", "no idea"
    };
    cfg.question_words = {
        "apa", "apakah", "siapa", "kapan", "di mana", "dimana",
        "mengapa", "kenapa", "bagaimana", "berapa", "mana",
        "what", "who", "when", "where", "why", "how", "which"
    };
    cfg.command_verbs = {
        "buat", "buatkan", "buatlah", "analisis", "analisa", "bandingkan",
        "hitung", "jelaskan", "susun", "pecah", "cari", "carikan", "cek",
        "periksa", "ringkas", "terjemahkan", "evaluasi", "rancang",
        "rencanakan", "verifikasi", "tampilkan", "sebutkan", "daftar",
        "daftarkan", "ubah", "perbarui", "tuliskan", "tulis",
        "analyze", "compare", "create", "build", "plan", "calculate",
        "explain", "check", "find", "summarize", "translate", "verify",
        "list", "design"
    };
    cfg.subject_pronouns = {
        "aku", "saya", "namaku", "gue", "gw", "kamu", "anda", "kau",
        "kita", "kami", "mereka", "dia", "ia", "beliau",
        "proyek", "sistem", "agen", "dokumen", "catatan",
        "i", "my", "you", "we", "they", "he", "she", "it", "project", "system"
    };
    cfg.action_verbs = {
        "adalah", "merupakan", "memiliki", "punya", "suka", "menyukai",
        "mengerjakan", "memasang", "menggunakan", "memakai", "berada",
        "disimpan", "diubah", "diperbarui", "diturunkan", "dinaikkan",
        "berjalan", "bekerja", "tinggal", "bernama", "menjadi", "diganti",
        "is", "are", "has", "have", "like", "likes", "use", "uses", "work", "works"
    };
    return cfg;
}

UtteranceConfig UtteranceConfig::from_json(const Json& j) {
    UtteranceConfig cfg = defaults();
    if (!j.is_object()) return cfg;
    cfg.clause_delimiters = read_raw_array(j, "clause_delimiters", cfg.clause_delimiters);
    cfg.clause_connectors = read_lower_array(j, "clause_connectors", cfg.clause_connectors);
    cfg.explicit_note_prefixes = read_lower_array(j, "explicit_note_prefixes", cfg.explicit_note_prefixes);
    cfg.polite_prefixes = read_lower_array(j, "polite_prefixes", cfg.polite_prefixes);
    cfg.greeting_words = read_lower_array(j, "greeting_words", cfg.greeting_words);
    cfg.decline_phrases = read_lower_array(j, "decline_phrases", cfg.decline_phrases);
    cfg.question_words = read_lower_array(j, "question_words", cfg.question_words);
    cfg.command_verbs = read_lower_array(j, "command_verbs", cfg.command_verbs);
    cfg.subject_pronouns = read_lower_array(j, "subject_pronouns", cfg.subject_pronouns);
    cfg.action_verbs = read_lower_array(j, "action_verbs", cfg.action_verbs);
    return cfg;
}

UtteranceAnalyzer::UtteranceAnalyzer(UtteranceConfig cfg) : cfg_(std::move(cfg)) {}

UtteranceFrame UtteranceAnalyzer::analyze(const std::string& input) const {
    UtteranceFrame f;
    f.raw_text = input;
    const std::string trimmed = trim_str(input);
    if (trimmed.empty()) return f;

    f.single_clause = compute_single_clause(trimmed);
    f.clauses = split_clauses(trimmed, cfg_.clause_delimiters, cfg_.clause_connectors);
    if (f.clauses.empty()) f.clauses.push_back(trimmed);
    f.is_multi_clause = f.clauses.size() > 1;

    // 1. Explicit note takes top precedence so "Catat: Apakah ...?" is still a note.
    if (extract_explicit_note_payload(trimmed, cfg_, f.note_payload)) {
        f.is_explicit_note = true;
        f.speech_act = "explicit_note";
        f.subject = "user";
        f.action = "catat";
        f.object = f.note_payload;
        return f;
    }

    const std::string lower_trimmed = to_lower_ascii(trimmed);
    const std::string core_no_punct = to_lower_ascii(trim_punct(trimmed));

    // 2. Question detection (?, or clause starts with question word).
    if (trimmed.find('?') != std::string::npos) {
        f.is_question = true;
    } else {
        for (const auto& cl : f.clauses) {
            const auto cl_low = to_lower_ascii(trim_str(cl));
            if (starts_with_phrase(cl_low, cfg_.question_words)) {
                f.is_question = true;
                break;
            }
        }
    }

    // 3. Greeting detection (single clause, not a question).
    if (f.single_clause && !f.is_question &&
        std::find(cfg_.greeting_words.begin(), cfg_.greeting_words.end(), core_no_punct) != cfg_.greeting_words.end()) {
        f.is_greeting = true;
    }

    // 4. Decline detection.
    if (!f.is_greeting) {
        for (const auto& dec : cfg_.decline_phrases) {
            if (dec.empty()) continue;
            if (core_no_punct == dec || lower_trimmed.find(dec) != std::string::npos) {
                f.is_decline = true;
                break;
            }
        }
    }

    // 5. Command / imperative detection across clauses (after skipping polite prefixes).
    std::string matched_command;
    std::string matched_command_clause;
    if (!f.is_greeting && !f.is_decline) {
        for (const auto& cl : f.clauses) {
            const std::string clean_cl = strip_polite_prefix(cl, cfg_.polite_prefixes);
            const std::string low_cl = to_lower_ascii(clean_cl);
            std::string verb;
            if (starts_with_phrase(low_cl, cfg_.command_verbs, &verb)) {
                f.is_command = true;
                if (matched_command.empty()) {
                    matched_command = verb;
                    matched_command_clause = clean_cl;
                }
            }
        }
    }

    // 6. Determine primary speech_act.
    if (f.is_greeting) {
        f.speech_act = "greeting";
    } else if (f.is_decline) {
        f.speech_act = "decline";
    } else if (f.is_command && !f.is_question) {
        f.speech_act = "command";
    } else if (f.is_question) {
        f.speech_act = "question";
    } else if (f.is_command) {
        f.speech_act = "command";
    } else {
        f.speech_act = "statement";
    }

    // 7. Extract subject, action, and object from primary clause.
    const std::string primary = f.clauses.front();
    if (f.speech_act == "greeting") {
        f.subject = "user";
        f.action = "greet";
        f.object = trim_punct(primary);
        return f;
    }
    if (f.speech_act == "decline") {
        f.subject = "user";
        f.action = "decline";
        f.object = trim_punct(primary);
        return f;
    }
    if (f.is_command && !matched_command.empty()) {
        f.subject = "user";
        f.action = matched_command;
        if (matched_command_clause.size() > matched_command.size()) {
            f.object = trim_punct(matched_command_clause.substr(matched_command.size()));
        }
        return f;
    }

    const auto words = tokenize_words(primary);
    std::set<std::string> verb_set(cfg_.action_verbs.begin(), cfg_.action_verbs.end());
    std::set<std::string> subj_set(cfg_.subject_pronouns.begin(), cfg_.subject_pronouns.end());

    size_t verb_idx = words.size();
    for (size_t i = 0; i < words.size(); ++i) {
        if (verb_set.count(words[i].lower)) {
            verb_idx = i;
            break;
        }
    }

    if (verb_idx < words.size()) {
        f.action = words[verb_idx].lower;
        if (verb_idx > 0) {
            f.subject = trim_punct(primary.substr(0, words[verb_idx].start));
        }
        if (words[verb_idx].end < primary.size()) {
            f.object = trim_punct(primary.substr(words[verb_idx].end));
        }
    } else if (!words.empty()) {
        if (subj_set.count(words.front().lower)) {
            f.subject = words.front().raw;
            if (words.front().end < primary.size()) {
                f.object = trim_punct(primary.substr(words.front().end));
            }
        } else {
            f.object = trim_punct(primary);
        }
    }
    return f;
}

} // namespace simulacrum::agent
