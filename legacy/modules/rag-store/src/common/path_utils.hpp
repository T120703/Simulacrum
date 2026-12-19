#pragma once

#include <filesystem>
#include <string>

namespace simulacrum::rag {

inline bool normalize_absolute_db_path(const std::string& raw_path,
                                       std::string& out_normalized,
                                       std::string& err_msg) noexcept {
    if (raw_path.empty()) {
        err_msg = "StoreConfig::db_path must not be empty";
        return false;
    }
    std::filesystem::path p(raw_path);
    if (!p.is_absolute()) {
        err_msg = "StoreConfig::db_path must be an absolute path: " + raw_path;
        return false;
    }
    if (p.filename().empty()) {
        err_msg = "StoreConfig::db_path must point to a file: " + raw_path;
        return false;
    }
    std::error_code ec;
    std::filesystem::path norm_p = std::filesystem::weakly_canonical(p, ec);
    if (ec) {
        norm_p = p.lexically_normal();
    }
    out_normalized = norm_p.string();
    return true;
}

inline bool ensure_parent_directory(const std::filesystem::path& file_path,
                                    std::string& err_msg) noexcept {
    if (file_path.parent_path().empty()) return true;
    std::error_code dir_ec;
    std::filesystem::create_directories(file_path.parent_path(), dir_ec);
    if (dir_ec) {
        err_msg = "Failed to create directory: " + dir_ec.message();
        return false;
    }
    return true;
}

} // namespace simulacrum::rag
