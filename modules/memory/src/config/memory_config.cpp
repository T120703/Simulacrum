#include "memory/memory_config.hpp"

#include <nlohmann/json.hpp>

#include <fstream>
#include <sstream>
#include <stdexcept>

namespace simulacrum::memory {

namespace {

FingerprintMismatchPolicy parse_fp_policy(const std::string& s) {
    if (s == "reject")              return FingerprintMismatchPolicy::Reject;
    if (s == "auto_rebuild")        return FingerprintMismatchPolicy::AutoRebuild;
    if (s == "read_only_no_search") return FingerprintMismatchPolicy::ReadOnlyNoSearch;
    throw std::runtime_error("fingerprint_policy tidak dikenal: '" + s + "'");
}

VectorPrecisionMode parse_precision(const std::string& s) {
    if (s == "float32") return VectorPrecisionMode::Float32;
    if (s == "float16") return VectorPrecisionMode::Float16;
    if (s == "int8")    return VectorPrecisionMode::Int8;
    throw std::runtime_error("vector_precision tidak dikenal: '" + s + "'");
}

DistanceMetricMode parse_metric(const std::string& s) {
    if (s == "cosine")    return DistanceMetricMode::Cosine;
    if (s == "dot")       return DistanceMetricMode::DotProduct;
    if (s == "euclidean") return DistanceMetricMode::Euclidean;
    throw std::runtime_error("distance_metric tidak dikenal: '" + s + "'");
}

} // namespace

MemoryConfig parse_memory_config(const std::string& json_text) {
    auto root = nlohmann::json::parse(json_text);
    if (!root.is_object()) {
        throw std::runtime_error("MemoryConfig root harus JSON object");
    }

    const auto& obj = root.contains("memory") && root["memory"].is_object()
                          ? root["memory"]
                          : root;

    MemoryConfig cfg;
    if (obj.contains("storage_dir")) {
        cfg.storage_dir = obj["storage_dir"].get<std::string>();
    }
    if (obj.contains("template_paths")) {
        if (!obj["template_paths"].is_array()) {
            throw std::runtime_error("template_paths harus array string");
        }
        for (const auto& p : obj["template_paths"]) {
            cfg.template_paths.push_back(p.get<std::string>());
        }
    }
    if (obj.contains("fingerprint_policy")) {
        cfg.fingerprint_policy = parse_fp_policy(obj["fingerprint_policy"].get<std::string>());
    }

    if (obj.contains("search_index") && obj["search_index"].is_object()) {
        const auto& si = obj["search_index"];
        if (si.contains("vector_precision")) {
            cfg.vector_precision = parse_precision(si["vector_precision"].get<std::string>());
        }
        if (si.contains("distance_metric")) {
            cfg.distance_metric = parse_metric(si["distance_metric"].get<std::string>());
        }
        cfg.search_total_ram_bytes     = si.value("total_ram_bytes", cfg.search_total_ram_bytes);
        cfg.search_per_group_ram_bytes = si.value("per_group_ram_bytes", cfg.search_per_group_ram_bytes);
        cfg.flush_threshold_ops        = si.value("flush_threshold_ops", cfg.flush_threshold_ops);
        cfg.flush_threshold_bytes      = si.value("flush_threshold_bytes", cfg.flush_threshold_bytes);
        cfg.auto_flush_on_close        = si.value("auto_flush_on_close", cfg.auto_flush_on_close);
    }

    if (obj.contains("sqlite") && obj["sqlite"].is_object()) {
        const auto& sq = obj["sqlite"];
        cfg.sqlite_cache_kb        = sq.value("cache_kb", cfg.sqlite_cache_kb);
        cfg.sqlite_busy_timeout_ms = sq.value("busy_timeout_ms", cfg.sqlite_busy_timeout_ms);
        cfg.journal_mode           = sq.value("journal_mode", cfg.journal_mode);
    }

    if (obj.contains("graph_csr") && obj["graph_csr"].is_object()) {
        const auto& g = obj["graph_csr"];
        cfg.csr_partition_nodes       = g.value("partition_nodes", cfg.csr_partition_nodes);
        cfg.csr_max_chunk_edges       = g.value("max_chunk_edges", cfg.csr_max_chunk_edges);
        cfg.csr_merge_threshold_edges = g.value("merge_threshold_edges", cfg.csr_merge_threshold_edges);
        cfg.csr_chunk_cache_capacity  = g.value("chunk_cache_capacity", cfg.csr_chunk_cache_capacity);
    }

    if (obj.contains("lifecycle") && obj["lifecycle"].is_object()) {
        const auto& lc = obj["lifecycle"];
        cfg.supersede_archive_depth      = lc.value("supersede_archive_depth", cfg.supersede_archive_depth);
        cfg.enforce_epistemic_guard      = lc.value("enforce_epistemic_guard", cfg.enforce_epistemic_guard);
        cfg.auto_archive_orphan_episodes = lc.value("auto_archive_orphan_episodes", cfg.auto_archive_orphan_episodes);
    }

    // Validasi parameter kritis
    if (cfg.sqlite_cache_kb <= 0 || cfg.sqlite_busy_timeout_ms < 0) {
        throw std::runtime_error("parameter sqlite tidak valid");
    }
    if (cfg.journal_mode != "truncate" && cfg.journal_mode != "wal") {
        throw std::runtime_error("journal_mode harus 'truncate' atau 'wal'");
    }
    if (cfg.csr_partition_nodes == 0 || cfg.csr_max_chunk_edges < 4) {
        throw std::runtime_error("graph_csr partition_nodes harus > 0 dan max_chunk_edges >= 4");
    }
    if (cfg.csr_merge_threshold_edges >= cfg.csr_max_chunk_edges) {
        throw std::runtime_error("graph_csr merge_threshold_edges harus < max_chunk_edges");
    }
    if (cfg.supersede_archive_depth < 1) {
        throw std::runtime_error("supersede_archive_depth harus >= 1");
    }
    if (cfg.search_total_ram_bytes == 0 || cfg.search_per_group_ram_bytes == 0) {
        throw std::runtime_error("anggaran RAM search_index harus > 0");
    }

    return cfg;
}

MemoryConfig load_memory_config(const std::string& json_path) {
    std::ifstream f(json_path, std::ios::binary);
    if (!f) {
        throw std::runtime_error("tidak bisa membuka file MemoryConfig: " + json_path);
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    return parse_memory_config(ss.str());
}

} // namespace simulacrum::memory
