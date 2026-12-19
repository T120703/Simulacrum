#pragma once
#include "memoria/common/path_utils.hpp"
#include "memoria/engine/memoria_config.hpp"

namespace simulacrum::memoria::layout {
namespace fs = std::filesystem;

inline bool valid(const MemoriaConfig& cfg) {
    for (const auto& [id, name] : cfg.sector_namespaces) {
        if (id.empty() || id != sanitize_sector_name(id) || name.empty() ||
            name != sanitize_sector_name(name) || name == "lexical" ||
            name == "voluntas" || name == "shards" || name == "search_index") return false;
    }
    return true;
}

inline fs::path directory(const fs::path& root, const MemoriaConfig& cfg, const std::string& id) {
    const auto key = sanitize_sector_name(id);
    const auto mount = cfg.sector_namespaces.find(key);
    return root / (mount == cfg.sector_namespaces.end() ? "sectors" : mount->second) / key;
}

// Keep an existing flat SQLite database and all its journal files in place.
inline fs::path compatible(const fs::path& old_path, const fs::path& new_path) {
    std::error_code ec;
    const bool existing = fs::exists(old_path, ec);
    return existing || ec ? old_path : new_path;
}

inline fs::path records(const fs::path& old_dir, const MemoriaConfig& cfg, const std::string& id) {
    const auto old_path = old_dir / (sanitize_sector_name(id) + ".sqlite");
    if (cfg.storage_dir.empty()) return old_path;
    return compatible(old_path, directory(cfg.storage_dir, cfg, id) / "records.sqlite");
}

inline fs::path vector_file(const fs::path& dir, const fs::path& old_dir, const MemoriaConfig& cfg) {
    if (cfg.index_namespace_by_fingerprint && old_dir.filename() != "search_index")
        return dir / "vectors" / old_dir.filename() / "vectors.sqlite";
    return dir / "vectors.sqlite";
}

inline fs::path vectors(const fs::path& old_dir, const MemoriaConfig& cfg, const std::string& id) {
    const auto old_path = old_dir / (sanitize_sector_name(id) + "_vec.sqlite");
    if (cfg.storage_dir.empty()) return old_path;
    return compatible(old_path, vector_file(directory(cfg.storage_dir, cfg, id), old_dir, cfg));
}
} // namespace simulacrum::memoria::layout
