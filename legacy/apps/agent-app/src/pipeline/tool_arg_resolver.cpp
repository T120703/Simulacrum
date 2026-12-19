#include "agent/pipeline/tool_arg_resolver.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <regex>
#include <sstream>
#include <unordered_set>
#include <vector>

namespace simulacrum::agent {
namespace fs = std::filesystem;
namespace {
std::string trim(std::string s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    return s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
}
std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return s;
}
std::vector<std::string> tokens(const std::string& s) {
    static const std::regex token_re(R"rx((?:"([^"]+)"|'([^']+)'|`([^`]+)`|(\S+)))rx");
    std::vector<std::string> out;
    for (std::sregex_iterator i(s.begin(), s.end(), token_re), end; i != end; ++i) {
        std::string t;
        for (int g = 1; g <= 4; ++g) if ((*i)[g].matched) { t = (*i)[g].str(); break; }
        while (!t.empty() && (t.back() == ',' || t.back() == '.' || t.back() == ';' || t.back() == '?' || t.back() == '!')) t.pop_back();
        if (!t.empty()) out.push_back(std::move(t));
    }
    return out;
}
bool canonical_inside(const fs::path& base, const fs::path& candidate, fs::path& relative) {
    std::error_code ec;
    const auto root = fs::weakly_canonical(base, ec); if (ec) return false;
    const auto full = fs::weakly_canonical(candidate.is_absolute() ? candidate : root / candidate, ec); if (ec) return false;
    auto rel = full.lexically_relative(root);
    const auto text = rel.generic_string();
    if (rel.empty()) rel = ".";
    else if (text == ".." || text.rfind("../", 0) == 0) return false;
    relative = rel; return true;
}
bool filename_token(const std::string& t) {
    return t == "CMakeLists.txt" || t == "Makefile" || t == "LICENSE" || t == "README" ||
           t.find('/') != std::string::npos || t.find('.') != std::string::npos;
}
bool has_non_ws(const std::string& s) {
    return std::any_of(s.begin(), s.end(), [](unsigned char c) { return !std::isspace(c); });
}
bool is_positive_digits(const std::string& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
}
std::string strip_quotes(std::string s) {
    s = trim(std::move(s));
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') ||
        (s.front() == '\'' && s.back() == '\'') || (s.front() == '`' && s.back() == '`')))
        return trim(s.substr(1, s.size() - 2));
    return s;
}
std::vector<std::string> split_pipe(const std::string& s) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= s.size()) {
        const size_t sep = s.find('|', start);
        if (sep == std::string::npos) { parts.push_back(trim(s.substr(start))); break; }
        parts.push_back(trim(s.substr(start, sep - start)));
        start = sep + 1;
    }
    return parts;
}
}

Tier1CallStreamFilter::Tier1CallStreamFilter(bool allow_escape) : allow_escape_(allow_escape) {}

bool Tier1CallStreamFilter::is_complete_marker(const std::string& buf) const {
    const auto candidate = lower(buf);
    return candidate == "@@call:" || candidate == "@@call " ||
           (marker_boundary_ && (candidate == "@call:" || candidate == "@call "));
}

bool Tier1CallStreamFilter::is_prefix_of_marker(const std::string& buf) const {
    if (buf.empty()) return false;
    const auto candidate = lower(buf);
    static const std::vector<std::string> markers = {"@@call:", "@@call ", "@call:", "@call "};
    for (size_t i = 0; i < markers.size(); ++i) {
        if (i >= 2 && !marker_boundary_) continue;
        if (candidate.size() <= markers[i].size() && markers[i].compare(0, candidate.size(), candidate) == 0)
            return true;
    }
    return false;
}

std::string Tier1CallStreamFilter::feed(const std::string& piece) {
    std::string out;
    if (should_abort_) return out;
    for (char ch : piece) {
        if (state_ == State::CapturingCall) {
            if (ch == '\n' || ch == '\r') {
                if (allow_escape_ && has_non_ws(call_buf_)) { should_abort_ = true; return out; }
                call_buf_.clear(); state_ = State::Normal;
                if (!allow_escape_ && (visible_buf_.empty() || visible_buf_.back() != '\n')) {
                    out.push_back('\n'); visible_buf_.push_back('\n');
                }
                continue;
            }
            call_buf_.push_back(ch);
            if (allow_escape_ && call_buf_.size() >= 256) { should_abort_ = true; return out; }
            continue;
        }
        if (state_ == State::MaybeMarker) {
            marker_buf_.push_back(ch);
            if (is_complete_marker(marker_buf_)) { marker_buf_.clear(); call_buf_.clear(); state_ = State::CapturingCall; continue; }
            if (is_prefix_of_marker(marker_buf_)) continue;
            if (ch == '@') {
                if (!marker_buf_.empty()) {
                    marker_buf_.pop_back(); out += marker_buf_; visible_buf_ += marker_buf_;
                }
                marker_boundary_ = false;
                marker_buf_ = "@";
            } else {
                out += marker_buf_; visible_buf_ += marker_buf_; marker_buf_.clear(); state_ = State::Normal;
            }
            continue;
        }
        if (ch == '@') {
            marker_boundary_ = visible_buf_.empty() ||
                std::isspace(static_cast<unsigned char>(visible_buf_.back())) != 0 ||
                visible_buf_.back() == '"' || visible_buf_.back() == '`';
            state_ = State::MaybeMarker; marker_buf_ = "@";
        } else { out.push_back(ch); visible_buf_.push_back(ch); }
    }
    return out;
}

std::string Tier1CallStreamFilter::finish() {
    std::string out;
    if (state_ == State::MaybeMarker) {
        out = marker_buf_; visible_buf_ += marker_buf_; marker_buf_.clear(); state_ = State::Normal;
    } else if (state_ == State::CapturingCall && allow_escape_ && has_non_ws(call_buf_)) {
        should_abort_ = true;
    } else if (state_ == State::CapturingCall && !allow_escape_) {
        call_buf_.clear(); state_ = State::Normal;
    }
    return out;
}

bool Tier1CallStreamFilter::has_captured_call() const noexcept {
    return allow_escape_ && state_ == State::CapturingCall && has_non_ws(call_buf_);
}
std::string Tier1CallStreamFilter::captured_call() const { return trim(call_buf_); }
std::string Tier1CallStreamFilter::visible_text() const { return trim(visible_buf_); }

std::string Tier1CallStreamFilter::strip_directives(const std::string& raw) {
    std::istringstream input(raw);
    std::string line, out;
    bool first = true;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto low = lower(line);
        size_t cut = std::string::npos;
        for (const auto* marker : {"@@call:", "@@call "}) {
            const auto pos = low.find(marker);
            if (pos != std::string::npos) cut = std::min(cut, pos);
        }
        for (const auto* marker : {"@call:", "@call "}) {
            const auto pos = low.find(marker);
            if (pos != std::string::npos && (pos == 0 || std::isspace(static_cast<unsigned char>(low[pos - 1]))) )
                cut = std::min(cut, pos);
        }
        // @INTENT was part of the retired Tier 1 protocol. Remove its
        // directive line so it cannot leak into the user-visible response.
        size_t legacy_start = 0;
        while (legacy_start < line.size() && std::isspace(static_cast<unsigned char>(line[legacy_start]))) ++legacy_start;
        if (lower(line.substr(legacy_start, 8)) == "@intent:") cut = 0;
        if (cut != std::string::npos) line.resize(cut);
        size_t start = 0;
        while (start < line.size() && std::isspace(static_cast<unsigned char>(line[start]))) ++start;
        if (lower(line.substr(start, 7)) == "@reply:") {
            line.erase(start, 7);
            if (start < line.size() && line[start] == ' ') line.erase(start, 1);
        }
        if ((cut != std::string::npos && !has_non_ws(line)) ||
            lower(line.substr(start, 8)) == "@intent:") continue;
        if (!first) out.push_back('\n');
        out += line; first = false;
    }
    return trim(out);
}
ToolArgResolver::ToolArgResolver(std::shared_ptr<intent::IntentRecognizer> r, std::string root,
                                 bool memory, float confidence) {
    configure(std::move(r), std::move(root), memory, confidence);
}
void ToolArgResolver::configure(std::shared_ptr<intent::IntentRecognizer> r, std::string root,
                                bool memory, float confidence) {
    recognizer_ = std::move(r); workspace_root_ = std::move(root); memory_enabled_ = memory;
    min_confidence_ = std::clamp(confidence, 0.0f, 1.0f);
}
bool ToolArgResolver::extract_file_read_args(const std::string& text, const std::string& root,
                                             std::string& args, std::string& reason) {
    std::error_code ec; const fs::path base = fs::weakly_canonical(root.empty() ? "." : root, ec);
    if (ec) { reason = "workspace_root tidak valid"; return false; }
    if (text.find('|') != std::string::npos) {
        const auto parts = split_pipe(text);
        if (!parts.empty()) {
            const auto path_text = strip_quotes(parts[0]);
            fs::path rel;
            const fs::path candidate(path_text);
            if (!path_text.empty() && fs::is_regular_file(candidate.is_absolute() ? candidate : base / candidate, ec) &&
                canonical_inside(base, candidate, rel)) {
                int first = 1, count = 80;
                if (parts.size() > 1 && is_positive_digits(parts[1])) first = std::max(1, std::atoi(parts[1].c_str()));
                if (parts.size() > 2 && is_positive_digits(parts[2])) count = std::clamp(std::atoi(parts[2].c_str()), 1, 200);
                args = rel.generic_string() + " | " + std::to_string(first) + " | " + std::to_string(count);
                return true;
            }
        }
    }
    std::vector<std::string> found;
    for (auto token : tokens(text)) {
        if (!filename_token(token)) continue;
        const auto colon = token.find(':'); if (colon != std::string::npos) token.resize(colon);
        fs::path rel;
        if (fs::is_regular_file(fs::path(token).is_absolute() ? fs::path(token) : base / token, ec) &&
            canonical_inside(base, token, rel)) {
            auto value = rel.generic_string();
            if (std::find(found.begin(), found.end(), value) == found.end()) found.push_back(value);
        }
    }
    if (found.empty()) { reason = "Path file reguler tidak ditemukan di workspace"; return false; }
    if (found.size() != 1) { reason = "Lebih dari satu kandidat file ditemukan di teks intent"; return false; }
    int first = 1, count = 80; const auto low = lower(text); std::smatch m;
    static const std::regex range(R"((?:baris|line|lines)\s+([0-9]+)\s*(?:-|sampai|hingga|to)\s*([0-9]+))");
    static const std::regex single(R"((?:baris|line)\s+([0-9]+))");
    if (std::regex_search(low, m, range)) { first = std::max(1, std::atoi(m[1].str().c_str())); const int last = std::max(first, std::atoi(m[2].str().c_str())); count = std::clamp(last-first+1, 1, 200); }
    else if (std::regex_search(low, m, single)) { first = std::max(1, std::atoi(m[1].str().c_str())); count = 40; }
    args = found.front() + " | " + std::to_string(first) + " | " + std::to_string(count); return true;
}
bool ToolArgResolver::extract_dir_list_args(const std::string& text, const std::string& root,
                                            std::string& args, std::string& reason) {
    std::error_code ec; const fs::path base = fs::weakly_canonical(root.empty() ? "." : root, ec);
    if (ec) { reason = "workspace_root tidak valid"; return false; }
    for (const auto& token : tokens(text)) {
        const fs::path candidate(token); const auto absolute = candidate.is_absolute() ? candidate : base / candidate;
        fs::path rel;
        if (fs::is_directory(absolute, ec) && canonical_inside(base, absolute, rel)) {
            args = rel == "." ? "" : rel.generic_string(); return true;
        }
    }
    args.clear(); return true;
}
bool ToolArgResolver::extract_grep_args(const std::string& text, const std::string& root,
                                        std::string& args, std::string& reason) {
    std::error_code ec; const fs::path base = fs::weakly_canonical(root.empty() ? "." : root, ec);
    if (text.find('|') != std::string::npos) {
        const auto parts = split_pipe(text);
        if (!parts.empty()) {
            const auto pattern = strip_quotes(parts[0]);
            if (!pattern.empty()) {
                if (parts.size() > 1 && !parts[1].empty() && !ec) {
                    const fs::path requested = strip_quotes(parts[1]);
                    fs::path relative;
                    const auto absolute = requested.is_absolute() ? requested : base / requested;
                    if (fs::exists(absolute, ec) && canonical_inside(base, absolute, relative)) {
                        args = relative == "." ? pattern : pattern + " | " + relative.generic_string();
                        return true;
                    }
                    reason = "Direktori pencarian tidak ditemukan di workspace";
                    return false;
                }
                args = pattern;
                return true;
            }
        }
    }
    static const std::regex quoted(R"(["'`]([^"'`\r\n]{2,})["'`])");
    std::smatch match; std::string pattern, subdir;
    if (std::regex_search(text, match, quoted)) pattern = trim(match[1].str());
    const std::unordered_set<std::string> stop = {"cari","grep","search","find","temukan","cek","periksa","di","dalam","pada","untuk","tentang","simbol","symbol","teks","kata","fungsi","variabel","repo","repository","kode","code","workspace","file","berkas"};
    for (const auto& token : tokens(text)) {
        fs::path rel; const auto p = fs::path(token).is_absolute() ? fs::path(token) : base / token;
        if (subdir.empty() && !ec && fs::exists(p, ec) && canonical_inside(base, p, rel)) { if (rel != ".") subdir = rel.generic_string(); continue; }
        if (pattern.empty() && token.size() >= 2 && !stop.count(lower(token))) pattern = token;
    }
    if (pattern.empty()) { reason = "Pola pencarian grep belum spesifik"; return false; }
    args = subdir.empty() ? pattern : pattern + " | " + subdir; return true;
}
bool ToolArgResolver::extract_memory_recall_args(const std::string& text, std::string& args, std::string& reason) {
    static const std::regex prefix(R"(^(?:tolong\s+|coba\s+)?(?:cari|cek|ingat\s+kembali|lihat|telusuri|recall)\s+(?:di\s+)?(?:memori|memory)(?:\s+(?:tentang|soal|mengenai))?\s*[:\-]?\s*)", std::regex::icase);
    auto query = trim(std::regex_replace(text, prefix, "")); if (query.size() < 3) query = trim(text);
    if (query.size() < 3) { reason = "Kueri memori terlalu pendek"; return false; }
    args = std::move(query); return true;
}
bool ToolArgResolver::extract_memory_note_args(const std::string& text, std::string& args, std::string& reason) {
    const auto sep = text.find('|'); if (sep == std::string::npos) { reason = "Catatan memori butuh pemisah topik | observasi"; return false; }
    const auto topic = trim(text.substr(0,sep)), note = trim(text.substr(sep+1));
    if (topic.empty() || note.empty()) { reason = "Topik atau isi observasi kosong"; return false; }
    args = topic + " | " + note; return true;
}
cognitive::ResolvedToolIntent ToolArgResolver::resolve(const std::string& text, const std::string& origin) const {
    cognitive::ResolvedToolIntent out; const auto query_text = trim(text); if (query_text.empty()) return out;
    if (auto explicit_intent = resolve_explicit_call(query_text, origin); explicit_intent.matched) return explicit_intent;
    std::string dispatch, tool, mode, return_default = "tier1";
    if (recognizer_ && recognizer_->enabled()) {
        intent::IntentQuery query; query.text = query_text;
        query.state.set("origin_tier", origin); query.state.set("memory_enabled", memory_enabled_);
        query.state.set("has_workspace", !workspace_root_.empty());
        const auto result = recognizer_->process(query);
        if (!result.ok() || result.primary_intent.empty() || result.matches.empty() ||
            !result.matches.front().accepted || result.confidence < min_confidence_) return out;
        out.matched = true; out.intent_key = result.primary_intent; out.confidence = result.confidence;
        dispatch = result.state.get_string("dispatch.tier"); tool = result.state.get_string("tool.name");
        mode = result.state.get_string("tool.arg_mode"); return_default = result.state.get_string("return.default", "tier1");
    } else {
        const auto low = lower(query_text);
        if (low.find("baca file") != std::string::npos || low.find("lihat file") != std::string::npos) { out.matched=true;out.intent_key="tool.fs_read";out.confidence=.8f;dispatch="3";tool="fs_read";mode="path_range"; }
        else if (low.find("daftar file") != std::string::npos || low.find("isi folder") != std::string::npos) { out.matched=true;out.intent_key="tool.fs_list";out.confidence=.8f;dispatch="3";tool="fs_list";mode="dir_path"; }
        else if (low.find("grep") != std::string::npos || low.find("cari di repo") != std::string::npos) { out.matched=true;out.intent_key="tool.fs_grep";out.confidence=.8f;dispatch="3";tool="fs_grep";mode="pattern"; }
        else if (memory_enabled_ && (low.find("memori") != std::string::npos || low.find("recall") != std::string::npos)) { out.matched=true;out.intent_key="tool.memory_recall";out.confidence=.8f;dispatch="3";tool="memory_recall";mode="query"; }
        else if (origin != "tier2" && (low.find("rencana") != std::string::npos || low.find("pecah tugas") != std::string::npos)) { out.matched=true;out.intent_key="route.plan";out.confidence=.8f;dispatch="2"; }
        else if (origin != "tier2" && (low.find("analisis") != std::string::npos || low.find("bandingkan") != std::string::npos)) { out.matched=true;out.intent_key="route.reasoning";out.confidence=.8f;dispatch="2"; }
        else return out;
    }
    out.default_return = (origin == "tier2" || return_default == "tier2") ? cognitive::ReturnTarget::Tier2 : cognitive::ReturnTarget::Tier1;
    if (dispatch == "2") { out.default_return = cognitive::ReturnTarget::Tier1; return out; }
    if (dispatch != "3" || tool.empty()) { out.matched = false; return out; }
    out.tool_name = tool; bool ready = false;
    if (mode == "path_range") ready = extract_file_read_args(query_text, workspace_root_, out.tool_args, out.notes);
    else if (mode == "dir_path") ready = extract_dir_list_args(query_text, workspace_root_, out.tool_args, out.notes);
    else if (mode == "pattern") ready = extract_grep_args(query_text, workspace_root_, out.tool_args, out.notes);
    else if (mode == "query") ready = extract_memory_recall_args(query_text, out.tool_args, out.notes);
    else if (mode == "topic_note") ready = extract_memory_note_args(query_text, out.tool_args, out.notes);
    else out.notes = "Argumen memerlukan penyusunan terstruktur oleh LLM Tier 3";
    out.args_ready = ready; out.needs_llm = !ready; return out;
}

cognitive::ResolvedToolIntent ToolArgResolver::resolve_explicit_call(const std::string& text,
                                                                      const std::string& origin) const {
    cognitive::ResolvedToolIntent out;
    size_t head_end = 0;
    while (head_end < text.size()) {
        const unsigned char ch = static_cast<unsigned char>(text[head_end]);
        if (std::isalnum(ch) || ch == '_' || ch == '.') ++head_end;
        else break;
    }
    if (!head_end) return out;
    if (head_end < text.size()) {
        const char sep = text[head_end];
        if (!std::isspace(static_cast<unsigned char>(sep)) && sep != '|' && sep != ':' && sep != '(') return out;
    }
    const auto head = lower(text.substr(0, head_end));
    auto body = trim(text.substr(head_end));
    if (!body.empty() && (body.front() == '|' || body.front() == ':')) body = trim(body.substr(1));
    else if (body.size() >= 2 && body.front() == '(' && body.back() == ')') body = trim(body.substr(1, body.size() - 2));
    if (body.find('|') == std::string::npos) body = strip_quotes(body);

    const bool workspace_available = !workspace_root_.empty();
    std::string mode;
    if ((head == "fs_read" || head == "tool.fs_read") && workspace_available) {
        out.intent_key = "tool.fs_read"; out.tool_name = "fs_read"; mode = "path_range";
    } else if ((head == "fs_list" || head == "tool.fs_list") && workspace_available) {
        out.intent_key = "tool.fs_list"; out.tool_name = "fs_list"; mode = "dir_path";
    } else if ((head == "fs_grep" || head == "tool.fs_grep") && workspace_available) {
        out.intent_key = "tool.fs_grep"; out.tool_name = "fs_grep"; mode = "pattern";
    } else if ((head == "fs_write" || head == "tool.fs_write") && workspace_available) {
        out.intent_key = "tool.fs_write"; out.tool_name = "fs_write"; out.notes = "Argumen file write harus disusun dan diperiksa worker Tier 3.";
    } else if ((head == "memory_recall" || head == "tool.memory_recall") && memory_enabled_) {
        out.intent_key = "tool.memory_recall"; out.tool_name = "memory_recall"; mode = "query";
    } else if ((head == "memory_note" || head == "tool.memory_note") && memory_enabled_) {
        out.intent_key = "tool.memory_note"; out.tool_name = "memory_note"; mode = "topic_note";
    } else if ((head == "deep_plan" || head == "plan" || head == "route.plan") && origin != "tier2") {
        out.intent_key = "route.plan"; out.matched = true; out.confidence = 1.0f;
        out.default_return = cognitive::ReturnTarget::Tier1; return out;
    } else if ((head == "reasoning" || head == "analyze" || head == "route.reasoning") && origin != "tier2") {
        out.intent_key = "route.reasoning"; out.matched = true; out.confidence = 1.0f;
        out.default_return = cognitive::ReturnTarget::Tier1; return out;
    } else return out;

    out.matched = true; out.confidence = 1.0f;
    out.default_return = origin == "tier2" ? cognitive::ReturnTarget::Tier2 : cognitive::ReturnTarget::Tier1;
    bool args_ready = false;
    if (mode == "path_range") args_ready = extract_file_read_args(body, workspace_root_, out.tool_args, out.notes);
    else if (mode == "dir_path") args_ready = extract_dir_list_args(body, workspace_root_, out.tool_args, out.notes);
    else if (mode == "pattern") args_ready = extract_grep_args(body, workspace_root_, out.tool_args, out.notes);
    else if (mode == "query") args_ready = extract_memory_recall_args(body, out.tool_args, out.notes);
    else if (mode == "topic_note") args_ready = extract_memory_note_args(body, out.tool_args, out.notes);
    out.args_ready = args_ready;
    out.needs_llm = !args_ready;
    return out;
}
} // namespace simulacrum::agent
