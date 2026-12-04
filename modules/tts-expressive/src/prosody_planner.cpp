#include "tts-expressive/prosody_planner.hpp"

#include <algorithm>
#include <cctype>

namespace simulacrum::tts {

namespace {

std::string ascii_lower(std::string s) {
    for (char& c : s) {
        const auto uc = static_cast<unsigned char>(c);
        if (uc >= 'A' && uc <= 'Z') c = static_cast<char>(uc + ('a' - 'A'));
    }
    return s;
}

std::string trim_ws(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool parse_style_tag(const std::string& tag, ExpressionStyle& out) {
    const std::string t = ascii_lower(trim_ws(tag));
    if (t == "neutral")  { out = ExpressionStyle::Neutral;  return true; }
    if (t == "cheerful") { out = ExpressionStyle::Cheerful; return true; }
    if (t == "serious")  { out = ExpressionStyle::Serious;  return true; }
    if (t == "sad")      { out = ExpressionStyle::Sad;      return true; }
    if (t == "firm")     { out = ExpressionStyle::Firm;     return true; }
    if (t == "whisper")  { out = ExpressionStyle::Whisper;  return true; }
    if (t == "tsundere") { out = ExpressionStyle::Tsundere; return true; }
    return false;
}

void apply_style_modifiers(ExpressionStyle style, float base_speed,
                           float& speed_out, float& gain_out) {
    speed_out = base_speed;
    gain_out  = 1.0f;
    switch (style) {
        case ExpressionStyle::Neutral:
            break;
        case ExpressionStyle::Cheerful:
            speed_out *= 1.08f;
            gain_out   = 1.08f;
            break;
        case ExpressionStyle::Serious:
            speed_out *= 0.92f;
            gain_out   = 0.96f;
            break;
        case ExpressionStyle::Sad:
            speed_out *= 0.84f;
            gain_out   = 0.82f;
            break;
        case ExpressionStyle::Firm:
            speed_out *= 1.03f;
            gain_out   = 1.15f;
            break;
        case ExpressionStyle::Whisper:
            speed_out *= 0.90f;
            gain_out   = 0.55f;
            break;
        case ExpressionStyle::Tsundere:
            speed_out *= 1.06f;
            gain_out   = 1.05f;
            break;
    }
    speed_out = std::clamp(speed_out, 0.55f, 1.80f);
}

} // namespace

const char* expression_style_name(ExpressionStyle s) {
    switch (s) {
        case ExpressionStyle::Neutral:  return "neutral";
        case ExpressionStyle::Cheerful: return "cheerful";
        case ExpressionStyle::Serious:  return "serious";
        case ExpressionStyle::Sad:      return "sad";
        case ExpressionStyle::Firm:     return "firm";
        case ExpressionStyle::Whisper:  return "whisper";
        case ExpressionStyle::Tsundere: return "tsundere";
    }
    return "neutral";
}

ExpressionStyle ProsodyPlanner::map_emotion_to_style(const std::string& emotion_tag,
                                                     const std::string& intensity,
                                                     ExpressionStyle fallback) {
    const std::string emo = ascii_lower(trim_ws(emotion_tag));
    const std::string lvl = ascii_lower(trim_ws(intensity));
    if (emo.empty()) return fallback;

    if (emo == "joy" || emo == "surprise") return ExpressionStyle::Cheerful;
    if (emo == "sadness")                  return ExpressionStyle::Sad;
    if (emo == "fear")                     return ExpressionStyle::Whisper;
    if (emo == "anger") {
        return (lvl == "high") ? ExpressionStyle::Firm : ExpressionStyle::Tsundere;
    }
    if (emo == "trust" || emo == "anticipation") {
        return (lvl == "low") ? ExpressionStyle::Serious : ExpressionStyle::Neutral;
    }
    return fallback;
}

std::string ProsodyPlanner::normalize_for_cache(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    bool prev_space = true;
    for (unsigned char c : text) {
        if (std::isspace(c)) {
            if (!prev_space) {
                out.push_back(' ');
                prev_space = true;
            }
        } else {
            out.push_back(static_cast<char>(std::tolower(c)));
            prev_space = false;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::vector<ClausePlan> ProsodyPlanner::plan(const SpeakRequest& req, int32_t default_speaker_id) {
    std::vector<ClausePlan> out;
    const ExpressionStyle initial_style =
        map_emotion_to_style(req.emotion_tag, req.emotion_intensity, req.base_style);
    ExpressionStyle active_style = initial_style;

    const int32_t sid = (req.speaker_id >= 0) ? req.speaker_id : default_speaker_id;
    const std::string& s = req.text;

    std::string cur;
    auto push_clause = [&](int32_t pause_ms, bool punctuation_boost) {
        std::string cleaned = trim_ws(cur);
        cur.clear();
        if (cleaned.empty()) return;

        bool has_alnum = false;
        for (unsigned char c : cleaned) {
            if (std::isalnum(c)) { has_alnum = true; break; }
        }
        if (!has_alnum) return;

        ClausePlan cp;
        cp.text           = cleaned;
        cp.normalized_key = normalize_for_cache(cleaned);
        cp.style          = active_style;
        cp.speaker_id     = sid;
        cp.pause_after_ms = pause_ms;
        apply_style_modifiers(active_style, req.base_speed, cp.speed, cp.gain);

        const char last = cleaned.back();
        if (last == '!' && punctuation_boost) {
            cp.speed = std::clamp(cp.speed * 1.05f, 0.55f, 1.80f);
            cp.gain  = std::min(1.25f, cp.gain * 1.08f);
        } else if (last == '?') {
            cp.speed = std::clamp(cp.speed * 0.98f, 0.55f, 1.80f);
        }
        out.push_back(std::move(cp));
    };

    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '[') {
            const size_t close = s.find(']', i + 1);
            if (close != std::string::npos) {
                ExpressionStyle parsed_style;
                if (parse_style_tag(s.substr(i + 1, close - (i + 1)), parsed_style)) {
                    push_clause(140, false);
                    active_style = parsed_style;
                    i = close;
                    continue;
                }
            }
        }

        cur.push_back(s[i]);

        if (s[i] == '.' && i + 2 < s.size() && s[i + 1] == '.' && s[i + 2] == '.') {
            cur.push_back('.');
            cur.push_back('.');
            i += 2;
            push_clause(420, false);
            continue;
        }

        const bool is_end = (i + 1 == s.size());
        const bool next_ws = (!is_end && std::isspace(static_cast<unsigned char>(s[i + 1])));

        if (s[i] == '.' && (is_end || next_ws)) {
            push_clause(260, false);
        } else if ((s[i] == '!' || s[i] == '?') && (is_end || next_ws)) {
            push_clause(300, true);
        } else if ((s[i] == ',' || s[i] == ';') && cur.size() >= 18 && (is_end || next_ws)) {
            push_clause(130, false);
        } else if (s[i] == '\n') {
            push_clause(280, false);
        }
    }
    push_clause(180, false);

    return out;
}

} // namespace simulacrum::tts
