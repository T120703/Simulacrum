#pragma once

#include "memoria/common/core_types.hpp"
#include "memoria/embedding/embedding_prompt.hpp"
#include "memoria/embedding/fingerprint_guard.hpp"
#include "memoria/hcsr_graph/hcsr_graph_index.hpp"
#include "memoria/pinned_cache/pinned_sector_cache.hpp"
#include "memoria/recall/recall_types.hpp"
#include "memoria/schema_registry/schema_registry.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <map>

namespace simulacrum::memoria {

struct MemoriaConfig {
    std::string storage_dir;
    std::vector<std::string> schema_paths;
    std::vector<SectorSpec> sector_overrides;
    FingerprintMismatchPolicy fingerprint_policy = FingerprintMismatchPolicy::Reject;
    EmbeddingPromptProfile embedding_prompt;
    bool index_namespace_by_fingerprint = false;
    VectorPrecision vector_precision = VectorPrecision::Float16;
    DistanceMetric distance_metric = DistanceMetric::Cosine;
    size_t search_total_ram_bytes = 32ull * 1024ull * 1024ull;
    size_t search_per_sector_ram_bytes = 8ull * 1024ull * 1024ull;
    size_t search_per_sector_max_entries = 0; // 0 = derive from per-sector RAM budget
    int32_t search_sqlite_cache_kb = 256;
    size_t flush_threshold_ops = 64;
    size_t flush_threshold_bytes = 256ull * 1024ull;
    bool auto_flush_on_close = true;
    int32_t sqlite_cache_kb = 512;
    int32_t sqlite_busy_timeout_ms = 3000;
    JournalMode journal_mode = JournalMode::Truncate;
    HcsrConfig hcsr;
    PinnedCacheConfig pinned_cache;
    size_t ephemeral_ram_budget_bytes = 4ull * 1024ull * 1024ull;
    bool ephemeral_lock_memory = false;
    bool ephemeral_strict_mlock = false;
    RecallConfig recall;
    int32_t supersede_archive_depth = 3;
    bool enforce_epistemic_guard = true;
    bool enforce_write_guard = true;
    bool auto_archive_orphan_episodes = true;
    // Optional tighter limits for dedicated persistent search sectors.
    std::map<std::string,size_t> search_sector_limits{};
    // Sector ID -> single directory component under storage_dir.
    std::map<std::string,std::string> sector_namespaces{};
    size_t sector_search_budget(const std::string& sector) const {
        auto it=search_sector_limits.find(sector);
        return it!=search_sector_limits.end() && it->second && it->second<search_per_sector_ram_bytes
            ? it->second : search_per_sector_ram_bytes;
    }
};

MemoriaConfig parse_memoria_config(const std::string& json_text);
MemoriaConfig load_memoria_config(const std::string& json_path);

} // namespace simulacrum::memoria
