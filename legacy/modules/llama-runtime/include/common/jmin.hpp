#pragma once
#include <cctype>
#include <cstdlib>
#include <string>
#include <vector>
#include <unordered_map>
#include <fstream>
#include <sstream>

namespace agent::common::jmin {

inline void skip_ws(const std::string& s, size_t& pos) {
    while (pos < s.size() && (std::isspace(static_cast<unsigned char>(s[pos])) || s[pos] == '\r')) {
        pos++;
    }
}

inline bool scan_string(const std::string& s, size_t& pos, std::string& out) {
    if (pos >= s.size() || s[pos] != '"') return false;
    pos++;
    out.clear();
    while (pos < s.size() && s[pos] != '"') {
        if (s[pos] == '\\' && pos + 1 < s.size()) {
            char c = s[pos + 1];
            if (c == 'n') out += '\n';
            else if (c == 't') out += '\t';
            else if (c == 'r') out += '\r';
            else if (c == '"') out += '"';
            else if (c == '\\') out += '\\';
            else out += c;
            pos += 2;
        } else {
            out += s[pos++];
        }
    }
    if (pos >= s.size()) return false;
    pos++; // lewati quote penutup
    return true;
}

inline size_t find_key(const std::string& s, const std::string& key) {
    std::string pat = "\"" + key + "\"";
    size_t pos = s.find(pat);
    while (pos != std::string::npos) {
        size_t after = pos + pat.size();
        skip_ws(s, after);
        if (after < s.size() && s[after] == ':') {
            after++;
            skip_ws(s, after);
            return after;
        }
        pos = s.find(pat, pos + 1);
    }
    return std::string::npos;
}

inline std::string get_string(const std::string& json, const std::string& key, const std::string& def = "") {
    size_t pos = find_key(json, key);
    if (pos == std::string::npos) return def;
    std::string out;
    if (scan_string(json, pos, out)) return out;
    return def;
}

inline int get_int(const std::string& json, const std::string& key, int def = 0) {
    size_t pos = find_key(json, key);
    if (pos == std::string::npos) return def;
    size_t end = pos;
    while (end < json.size() && json[end] != ',' && json[end] != '}' && json[end] != ']' && !std::isspace(static_cast<unsigned char>(json[end]))) end++;
    try {
        return std::stoi(json.substr(pos, end - pos));
    } catch (...) {
        return def;
    }
}

inline float get_float(const std::string& json, const std::string& key, float def = 0.0f) {
    size_t pos = find_key(json, key);
    if (pos == std::string::npos) return def;
    size_t end = pos;
    while (end < json.size() && json[end] != ',' && json[end] != '}' && json[end] != ']' && !std::isspace(static_cast<unsigned char>(json[end]))) end++;
    try {
        return std::stof(json.substr(pos, end - pos));
    } catch (...) {
        return def;
    }
}

inline bool get_bool(const std::string& json, const std::string& key, bool def = false) {
    size_t pos = find_key(json, key);
    if (pos == std::string::npos) return def;
    if (json.compare(pos, 4, "true") == 0) return true;
    if (json.compare(pos, 5, "false") == 0) return false;
    return def;
}

inline std::vector<std::string> get_string_array(const std::string& json, const std::string& key) {
    std::vector<std::string> out;
    size_t pos = find_key(json, key);
    if (pos == std::string::npos || pos >= json.size() || json[pos] != '[') return out;
    pos++;
    while (pos < json.size()) {
        skip_ws(json, pos);
        if (pos >= json.size() || json[pos] == ']') break;
        if (json[pos] == ',') { pos++; continue; }
        std::string s;
        if (scan_string(json, pos, s)) {
            out.push_back(s);
        } else {
            pos++;
        }
    }
    return out;
}

inline std::string get_raw_object(const std::string& json, const std::string& key) {
    size_t pos = find_key(json, key);
    if (pos == std::string::npos || pos >= json.size() || json[pos] != '{') return "";
    int depth = 0;
    bool in_str = false;
    size_t start = pos;
    for (; pos < json.size(); ++pos) {
        char c = json[pos];
        if (in_str) {
            if (c == '\\') pos++;
            else if (c == '"') in_str = false;
            continue;
        }
        if (c == '"') in_str = true;
        else if (c == '{') depth++;
        else if (c == '}') {
            depth--;
            if (depth == 0) return json.substr(start, pos - start + 1);
        }
    }
    return "";
}

// Membaca seluruh key-value string dalam berkas JSON (Cocok untuk prompts.json)
inline std::unordered_map<std::string, std::string> parse_string_map(const std::string& json) {
    std::unordered_map<std::string, std::string> map;
    size_t pos = 0;
    skip_ws(json, pos);
    if (pos >= json.size() || json[pos] != '{') return map;
    pos++;

    while (pos < json.size()) {
        skip_ws(json, pos);
        if (pos >= json.size() || json[pos] == '}') break;
        if (json[pos] == ',') { pos++; continue; }

        std::string key;
        if (!scan_string(json, pos, key)) break;

        skip_ws(json, pos);
        if (pos >= json.size() || json[pos] != ':') break;
        pos++;
        skip_ws(json, pos);

        std::string val;
        if (scan_string(json, pos, val)) {
            // Abaikan key komentar
            if (key != "_comment") {
                map[key] = val;
            }
        } else {
            // Lewati value non-string jika ada
            while (pos < json.size() && json[pos] != ',' && json[pos] != '}') pos++;
        }
    }
    return map;
}

inline std::string read_file_to_string(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return "";
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

} // namespace agent::common::jmin