#include "memoria/engine/memoria_config.hpp"

#include "sector_layout.hpp"
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace simulacrum::memoria {

MemoriaConfig parse_memoria_config(const std::string& json_text) {
    Json root = Json::parse(json_text);
    if (!root.is_object()) throw std::runtime_error("MemoriaConfig root harus JSON object");
    const Json& obj = root.contains("memoria") && root["memoria"].is_object()
        ? root["memoria"]
        : (root.contains("memory") && root["memory"].is_object() ? root["memory"] : root);

    MemoriaConfig cfg;
    if (obj.contains("sector_namespaces")) {
        const auto& mounts = obj.at("sector_namespaces");
        if (!mounts.is_object()) throw std::runtime_error("sector_namespaces must be an object");
        cfg.sector_namespaces = mounts.get<std::map<std::string,std::string>>();
        if (!layout::valid(cfg)) throw std::runtime_error("invalid sector namespace");
    }
    cfg.storage_dir = obj.value("storage_dir", cfg.storage_dir);
    if (obj.contains("schema_paths") || obj.contains("template_paths")) {
        const auto& arr = obj.contains("schema_paths") ? obj["schema_paths"] : obj["template_paths"];
        if (!arr.is_array()) throw std::runtime_error("schema_paths harus array string");
        for (const auto& p : arr) cfg.schema_paths.push_back(p.get<std::string>());
    }
    if (obj.contains("fingerprint_policy") &&
        !parse_fingerprint_policy(obj["fingerprint_policy"].get<std::string>(), cfg.fingerprint_policy)) {
        throw std::runtime_error("fingerprint_policy tidak dikenal");
    }
    if (obj.contains("embedding_prompt") && obj["embedding_prompt"].is_object())
        cfg.embedding_prompt = EmbeddingPromptProfile::from_json(obj["embedding_prompt"]);
    cfg.index_namespace_by_fingerprint = obj.value("index_namespace_by_fingerprint", cfg.index_namespace_by_fingerprint);

    if (obj.contains("search_index") && obj["search_index"].is_object()) {
        const auto& si = obj["search_index"];
        if (si.contains("vector_precision") &&
            !parse_vector_precision(si["vector_precision"].get<std::string>(), cfg.vector_precision))
            throw std::runtime_error("vector_precision tidak dikenal");
        if (si.contains("distance_metric") &&
            !parse_distance_metric(si["distance_metric"].get<std::string>(), cfg.distance_metric))
            throw std::runtime_error("distance_metric tidak dikenal");
        cfg.search_total_ram_bytes = si.value("total_ram_bytes", cfg.search_total_ram_bytes);
        cfg.search_per_sector_ram_bytes = si.value("per_sector_ram_bytes", cfg.search_per_sector_ram_bytes);
        if(si.contains("sector_limits")){
            const auto& limits=si.at("sector_limits");
            if(!limits.is_object())throw std::runtime_error("sector_limits harus objek");
            for(auto it=limits.begin();it!=limits.end();++it){
                if(it.key().empty()||!it.value().is_number_unsigned()||it.value()==0||
                   it.value()>std::numeric_limits<size_t>::max())
                    throw std::runtime_error("batas RAM sektor harus bilangan bulat positif");
                cfg.search_sector_limits.emplace(it.key(),it.value().get<size_t>());
            }
        }
        cfg.search_per_sector_max_entries = si.value("max_entries_per_sector", cfg.search_per_sector_max_entries);
        cfg.search_sqlite_cache_kb = si.value("sqlite_cache_kb", cfg.search_sqlite_cache_kb);
        cfg.flush_threshold_ops = si.value("flush_threshold_ops", cfg.flush_threshold_ops);
        cfg.flush_threshold_bytes = si.value("flush_threshold_bytes", cfg.flush_threshold_bytes);
        cfg.auto_flush_on_close = si.value("auto_flush_on_close", cfg.auto_flush_on_close);
    }
    if (obj.contains("sqlite") && obj["sqlite"].is_object()) {
        const auto& sq = obj["sqlite"];
        cfg.sqlite_cache_kb = sq.value("cache_kb", cfg.sqlite_cache_kb);
        cfg.sqlite_busy_timeout_ms = sq.value("busy_timeout_ms", cfg.sqlite_busy_timeout_ms);
        if (sq.contains("journal_mode") &&
            !parse_journal_mode(sq["journal_mode"].get<std::string>(), cfg.journal_mode))
            throw std::runtime_error("journal_mode harus 'truncate' atau 'wal'");
    }
    if (obj.contains("graph_csr") && obj["graph_csr"].is_object()) {
        const auto& g = obj["graph_csr"];
        cfg.hcsr.partition_nodes = g.value("partition_nodes", cfg.hcsr.partition_nodes);
        cfg.hcsr.max_chunk_edges = g.value("max_chunk_edges", cfg.hcsr.max_chunk_edges);
        cfg.hcsr.merge_threshold_edges = g.value("merge_threshold_edges", cfg.hcsr.merge_threshold_edges);
        cfg.hcsr.chunk_cache_capacity = g.value("chunk_cache_capacity", cfg.hcsr.chunk_cache_capacity);
    }
    cfg.hcsr.sqlite_cache_kb = cfg.sqlite_cache_kb;
    cfg.hcsr.sqlite_busy_timeout_ms = cfg.sqlite_busy_timeout_ms;
    cfg.hcsr.journal_mode = cfg.journal_mode;

    if (obj.contains("pinned_cache") && obj["pinned_cache"].is_object()) {
        const auto& pc = obj["pinned_cache"];
        cfg.pinned_cache.global_ram_budget_bytes = pc.value("global_ram_budget_bytes", cfg.pinned_cache.global_ram_budget_bytes);
        if (pc.contains("overflow_policy")) {
            const std::string op = pc["overflow_policy"].get<std::string>();
            if (op == "reject") cfg.pinned_cache.overflow_policy = PinnedOverflowPolicy::Reject;
            else if (op == "degrade_to_disk") cfg.pinned_cache.overflow_policy = PinnedOverflowPolicy::DegradeToDisk;
            else throw std::runtime_error("pinned_cache.overflow_policy tidak dikenal: '" + op + "'");
        }
    }
    if (obj.contains("ephemeral") && obj["ephemeral"].is_object()) {
        const auto& ep = obj["ephemeral"];
        cfg.ephemeral_ram_budget_bytes = ep.value("ram_budget_bytes", cfg.ephemeral_ram_budget_bytes);
        cfg.ephemeral_lock_memory = ep.value("lock_memory", cfg.ephemeral_lock_memory);
        cfg.ephemeral_strict_mlock = ep.value("strict_mlock", cfg.ephemeral_strict_mlock);
    }
    if (obj.contains("recall") && obj["recall"].is_object()) cfg.recall = RecallConfig::from_json(obj["recall"]);
    if (obj.contains("lifecycle") && obj["lifecycle"].is_object()) {
        const auto& lc = obj["lifecycle"];
        cfg.supersede_archive_depth = lc.value("supersede_archive_depth", cfg.supersede_archive_depth);
        cfg.enforce_epistemic_guard = lc.value("enforce_epistemic_guard", cfg.enforce_epistemic_guard);
        cfg.enforce_write_guard = lc.value("enforce_write_guard", cfg.enforce_write_guard);
        cfg.auto_archive_orphan_episodes = lc.value("auto_archive_orphan_episodes", cfg.auto_archive_orphan_episodes);
    }

    if (cfg.sqlite_cache_kb <= 0 || cfg.search_sqlite_cache_kb <= 0 || cfg.sqlite_busy_timeout_ms < 0)
        throw std::runtime_error("parameter sqlite tidak valid");
    if (cfg.hcsr.partition_nodes == 0 || cfg.hcsr.max_chunk_edges < 4 ||
        cfg.hcsr.merge_threshold_edges >= cfg.hcsr.max_chunk_edges)
        throw std::runtime_error("parameter graph_csr tidak valid");
    if (cfg.supersede_archive_depth < 1) throw std::runtime_error("supersede_archive_depth harus >= 1");
    if (cfg.search_total_ram_bytes == 0 || cfg.search_per_sector_ram_bytes == 0)
        throw std::runtime_error("anggaran RAM search_index harus > 0");
    return cfg;
}

MemoriaConfig load_memoria_config(const std::string& json_path) {
    std::ifstream f(json_path, std::ios::binary);
    if (!f) throw std::runtime_error("Tidak dapat membuka file MemoriaConfig: " + json_path);
    std::ostringstream ss;
    ss << f.rdbuf();
    return parse_memoria_config(ss.str());
}

} // namespace simulacrum::memoria
