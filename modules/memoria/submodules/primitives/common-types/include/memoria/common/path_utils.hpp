#pragma once

#include <cctype>
#include <filesystem>
#include <string>
#include <system_error>

namespace simulacrum::memoria {

inline bool normalize_absolute_file_path(const std::string& raw, std::string& out, std::string& error) {
    if (raw.empty()) { error = "File path must not be empty"; return false; }
    if (raw.back() == '/' || raw.back() == '\\') {
        error = "File path must point to a file, not a directory: " + raw; return false;
    }
    const std::filesystem::path p(raw);
    if (!p.is_absolute()) { error = "File path must be absolute: " + raw; return false; }
    if (p.filename().empty()) { error = "File path must have a filename: " + raw; return false; }
    std::error_code ec;
    auto normalized = std::filesystem::weakly_canonical(p, ec);
    if (ec) normalized = p.lexically_normal();
    out = normalized.string();
    return true;
}
inline bool ensure_parent_directory(const std::filesystem::path& path, std::string& error) {
    if (path.parent_path().empty()) return true;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (!ec) return true;
    error = "Failed to create parent directory: " + ec.message();
    return false;
}
inline std::string sanitize_sector_name(const std::string& sector) {
    std::string out;
    out.reserve(sector.size());
    for (unsigned char c : sector) out.push_back((std::isalnum(c) || c == '_' || c == '-') ? static_cast<char>(c) : '_');
    return out.empty() ? "general" : out;
}

} // namespace simulacrum::memoria
