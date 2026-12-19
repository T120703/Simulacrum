#include "cognitive/tool_registry/tool_registry.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace simulacrum::cognitive {

namespace fs = std::filesystem;

namespace {

std::string trim_ws(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::vector<std::string> split_pipe(const std::string& s, size_t max_parts = 4) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= s.size()) {
        if (parts.size() + 1 >= max_parts) {
            parts.push_back(trim_ws(s.substr(start)));
            break;
        }
        const size_t pos = s.find('|', start);
        if (pos == std::string::npos) {
            parts.push_back(trim_ws(s.substr(start)));
            break;
        }
        parts.push_back(trim_ws(s.substr(start, pos - start)));
        start = pos + 1;
    }
    return parts;
}

void clamp_output_utf8(std::string& text, size_t max_chars, bool& truncated_out) {
    truncated_out = false;
    if (max_chars == 0 || text.size() <= max_chars) return;
    size_t cut = max_chars;
    // Hindari membelah byte kelanjutan UTF-8 (10xxxxxx)
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) {
        --cut;
    }
    text.resize(cut);
    text += "\n...[terpotong]";
    truncated_out = true;
}

} // namespace

bool ToolRegistry::resolve_sandboxed_path(const std::string& workspace_root,
                                          const std::string& rel_or_abs,
                                          std::string& canonical_out,
                                          std::string& error_out) {
    if (workspace_root.empty()) {
        error_out = "workspace_root kosong";
        return false;
    }
    std::error_code ec;
    const fs::path root = fs::weakly_canonical(fs::absolute(fs::path(workspace_root)), ec);
    if (ec) {
        error_out = "workspace_root tidak valid: " + ec.message();
        return false;
    }

    const std::string clean_arg = trim_ws(rel_or_abs);
    fs::path candidate = clean_arg.empty() ? root : fs::path(clean_arg);
    if (candidate.is_relative()) candidate = root / candidate;
    candidate = fs::weakly_canonical(candidate, ec);
    if (ec) {
        error_out = "path target tidak valid: " + ec.message();
        return false;
    }

    // Pastikan candidate berada di dalam root (komponen prefix identik)
    auto r_it = root.begin();
    auto c_it = candidate.begin();
    for (; r_it != root.end(); ++r_it, ++c_it) {
        if (c_it == candidate.end() || *r_it != *c_it) {
            error_out = "Akses ditolak: path di luar workspace_root";
            return false;
        }
    }

    canonical_out = candidate.string();
    return true;
}

bool ToolRegistry::register_tool(ToolSpec spec) {
    if (spec.name.empty() || !spec.handler) return false;
    auto boxed = std::make_shared<const ToolSpec>(std::move(spec));
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = tools_.find(boxed->name);
    if (it != tools_.end()) {
        retired_specs_.push_back(std::move(it->second));
        it->second = std::move(boxed);
    } else {
        tools_.emplace(boxed->name, std::move(boxed));
    }
    return true;
}

bool ToolRegistry::register_tool_if_absent(ToolSpec spec) {
    if (spec.name.empty() || !spec.handler) return false;
    auto boxed = std::make_shared<const ToolSpec>(std::move(spec));
    std::lock_guard<std::mutex> lock(mutex_);
    if (tools_.find(boxed->name) != tools_.end()) return false;
    tools_.emplace(boxed->name, std::move(boxed));
    return true;
}

bool ToolRegistry::unregister_tool(const std::string& name) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = tools_.find(name);
    if (it == tools_.end()) return false;
    retired_specs_.push_back(std::move(it->second));
    tools_.erase(it);
    return true;
}

const ToolSpec* ToolRegistry::find(const std::string& name) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = tools_.find(name);
    return (it != tools_.end()) ? it->second.get() : nullptr;
}

std::optional<ToolSpec> ToolRegistry::get_spec(const std::string& name) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = tools_.find(name);
    if (it == tools_.end() || !it->second) return std::nullopt;
    return *it->second;
}

std::vector<ToolSpec> ToolRegistry::list_specs() const {
    std::vector<ToolSpec> out;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        out.reserve(tools_.size());
        for (const auto& [_, spec] : tools_) {
            if (spec) out.push_back(*spec);
        }
    }
    std::sort(out.begin(), out.end(), [](const ToolSpec& a, const ToolSpec& b) {
        return a.name < b.name;
    });
    return out;
}

bool ToolRegistry::requires_approval(const std::string& name, const ToolPolicy& policy) const {
    const auto spec = get_spec(name);
    if (!spec) return true;
    switch (spec->risk_tier) {
        case ToolRiskTier::ReadOnly:       return false;
        case ToolRiskTier::WorkspaceWrite: return !policy.allow_workspace_write_auto;
        case ToolRiskTier::SideEffectExec: return !policy.allow_side_effect_auto;
        case ToolRiskTier::Privileged:     return true;
    }
    return true;
}

ToolResult ToolRegistry::execute(const std::string& name,
                                 const std::string& args_raw,
                                 const std::string& workspace_root,
                                 const ToolPolicy& policy) const {
    const auto spec = get_spec(name);
    if (!spec || !spec->handler) {
        return {false, "", "Tool tidak dikenal: " + name, false};
    }

    ToolResult res;
    try {
        res = spec->handler(args_raw, workspace_root);
    } catch (const std::exception& e) {
        res.ok    = false;
        res.error = e.what();
    }

    const size_t limit = spec->max_output_chars > 0 ? spec->max_output_chars : policy.default_max_output_chars;
    clamp_output_utf8(res.output, limit, res.truncated);
    return res;
}

std::string ToolRegistry::render_tools_prompt() const {
    const auto specs = list_specs();
    if (specs.empty()) return "(tidak ada tool terdaftar)";
    std::ostringstream oss;
    for (const auto& s : specs) {
        oss << "- " << s.name << " [" << tool_risk_tier_name(s.risk_tier) << "]: " << s.description;
        if (!s.args_hint.empty()) oss << " | ARGS: " << s.args_hint;
        oss << "\n";
    }
    return oss.str();
}

void ToolRegistry::register_builtin_workspace_tools() {
    // 1. fs_list (Tier 0): daftar isi direktori di dalam workspace_root
    register_tool({
        "fs_list",
        "Daftar file dan subfolder pada direktori di workspace",
        "<relative_dir (kosong = root)>",
        ToolRiskTier::ReadOnly,
        1500,
        [](const std::string& args, const std::string& root) -> ToolResult {
            std::string target, err;
            if (!resolve_sandboxed_path(root, args, target, err)) return {false, "", err, false};
            std::error_code ec;
            if (!fs::is_directory(target, ec)) return {false, "", "Bukan direktori: " + args, false};

            std::vector<std::string> entries;
            for (const auto& ent : fs::directory_iterator(target, ec)) {
                std::string name = ent.path().filename().string();
                if (ent.is_directory(ec)) name += "/";
                entries.push_back(std::move(name));
                if (entries.size() >= 80) break;
            }
            std::sort(entries.begin(), entries.end());
            std::ostringstream oss;
            for (const auto& e : entries) oss << e << "\n";
            return {true, oss.str(), "", false};
        }
    });

    // 2. fs_read (Tier 0): baca rentang baris file (<path> | <start_line> | <max_lines>)
    register_tool({
        "fs_read",
        "Baca isi file teks pada rentang baris tertentu",
        "<relative_path> | <start_line=1> | <max_lines=60>",
        ToolRiskTier::ReadOnly,
        2000,
        [](const std::string& args, const std::string& root) -> ToolResult {
            const auto parts = split_pipe(args, 3);
            if (parts.empty() || parts[0].empty()) return {false, "", "Path file kosong", false};

            std::string target, err;
            if (!resolve_sandboxed_path(root, parts[0], target, err)) return {false, "", err, false};

            int start_line = 1;
            int max_lines  = 60;
            if (parts.size() >= 2 && !parts[1].empty()) {
                try { start_line = std::max(1, std::stoi(parts[1])); } catch (...) {}
            }
            if (parts.size() >= 3 && !parts[2].empty()) {
                try { max_lines = std::clamp(std::stoi(parts[2]), 1, 200); } catch (...) {}
            }

            std::ifstream f(target, std::ios::binary);
            if (!f) return {false, "", "Gagal membuka file: " + parts[0], false};

            std::ostringstream oss;
            std::string line;
            int line_no = 0;
            int emitted = 0;
            while (std::getline(f, line)) {
                ++line_no;
                if (line_no < start_line) continue;
                oss << line_no << ": " << line << "\n";
                if (++emitted >= max_lines) break;
            }
            return {true, oss.str(), "", false};
        }
    });

    // 3. fs_grep (Tier 0): cari teks di file dalam workspace (<pattern> | <subdir=.>)
    register_tool({
        "fs_grep",
        "Cari kemunculan teks pada file di dalam workspace",
        "<kata_kunci> | <relative_subdir (opsional)>",
        ToolRiskTier::ReadOnly,
        1800,
        [](const std::string& args, const std::string& root) -> ToolResult {
            const auto parts = split_pipe(args, 2);
            if (parts.empty() || parts[0].empty()) return {false, "", "Pattern pencarian kosong", false};
            const std::string needle = parts[0];
            const std::string subdir = parts.size() >= 2 ? parts[1] : "";

            std::string base_dir, err;
            if (!resolve_sandboxed_path(root, subdir, base_dir, err)) return {false, "", err, false};

            std::error_code ec;
            const fs::path root_p = fs::weakly_canonical(fs::absolute(fs::path(root)), ec);
            std::ostringstream oss;
            int hits = 0;

            for (const auto& ent : fs::recursive_directory_iterator(
                     base_dir, fs::directory_options::skip_permission_denied, ec)) {
                if (!ent.is_regular_file(ec)) continue;
                if (ent.file_size(ec) > 512 * 1024) continue; // lewati file besar/biner

                std::ifstream f(ent.path(), std::ios::binary);
                if (!f) continue;
                std::string line;
                int line_no = 0;
                while (std::getline(f, line)) {
                    ++line_no;
                    if (line.find(needle) != std::string::npos) {
                        const std::string rel = fs::relative(ent.path(), root_p, ec).string();
                        oss << rel << ":" << line_no << ": " << trim_ws(line) << "\n";
                        if (++hits >= 30) break;
                    }
                }
                if (hits >= 30) break;
            }
            if (hits == 0) return {true, "(tidak ditemukan kecocokan)", "", false};
            return {true, oss.str(), "", false};
        }
    });

    // 4. fs_write (Tier 1): tulis file di dalam workspace_root (<path> | <content>)
    register_tool({
        "fs_write",
        "Tulis teks ke file di dalam workspace",
        "<relative_path> | <isi_file>",
        ToolRiskTier::WorkspaceWrite,
        512,
        [](const std::string& args, const std::string& root) -> ToolResult {
            const auto parts = split_pipe(args, 2);
            if (parts.size() < 2 || parts[0].empty()) {
                return {false, "", "Format fs_write: <relative_path> | <isi>", false};
            }
            std::string target, err;
            if (!resolve_sandboxed_path(root, parts[0], target, err)) return {false, "", err, false};

            std::error_code ec;
            const fs::path p(target);
            if (!p.parent_path().empty()) fs::create_directories(p.parent_path(), ec);
            std::ofstream f(p, std::ios::binary | std::ios::trunc);
            if (!f) return {false, "", "Gagal menulis file: " + parts[0], false};
            f << parts[1];
            return {true, "Berhasil menulis " + std::to_string(parts[1].size()) + " byte ke " + parts[0], "", false};
        }
    });
}

} // namespace simulacrum::cognitive
