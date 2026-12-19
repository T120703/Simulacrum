#include "memoria/common/path_utils.hpp"
#include "search_index_coordinator.hpp"
#include "sector_layout.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <numeric>
#include <unordered_set>

namespace simulacrum::memoria {
namespace {
Result<void> fail(MemoriaStatus status, const std::string& message) {
    return Result<void>::error(status, message);
}
void merge_stats(ScoreDistributionStats& total, const ScoreDistributionStats& part) {
    if (!part.count) return;
    if (!total.count) { total = part; return; }
    // Aggregation uses count-weighted moments; percentile fields are retained from
    // the largest sample because exact merged percentiles require raw observations.
    const double n = static_cast<double>(total.count), m = static_cast<double>(part.count);
    const double delta = part.mean - total.mean;
    const double combined = n + m;
    const double variance = (n * (total.stddev * total.stddev + (total.mean - (total.mean + delta * m / combined)) * (total.mean - (total.mean + delta * m / combined))) +
        m * (part.stddev * part.stddev + (part.mean - (total.mean + delta * m / combined)) * (part.mean - (total.mean + delta * m / combined)))) / combined;
    total.mean = static_cast<float>((n * total.mean + m * part.mean) / combined);
    total.stddev = static_cast<float>(std::sqrt(std::max(0.0, variance)));
    total.min = std::min(total.min, part.min);
    total.max = std::max(total.max, part.max);
    if (part.count > total.count) { total.median = part.median; total.p75 = part.p75; total.p90 = part.p90; }
    total.count += part.count;
}
}

SearchIndexCoordinator::~SearchIndexCoordinator() { close(); }

Result<void> SearchIndexCoordinator::open(const std::string& lexical_dir, const std::string& vector_dir,
                                           const MemoriaConfig& cfg, int32_t embedding_dimension) {
    close();
    if (lexical_dir.empty() || vector_dir.empty() || embedding_dimension <= 0)
        return fail(MemoriaStatus::ErrorInvalidConfig, "Index directories and positive embedding dimension are required");
    std::error_code ec;
    std::filesystem::create_directories(lexical_dir, ec);
    if (ec) return fail(MemoriaStatus::ErrorStorageIo, ec.message());
    if (!layout::valid(cfg)) return fail(MemoriaStatus::ErrorInvalidConfig, "invalid sector namespace");
    if (cfg.storage_dir.empty()) std::filesystem::create_directories(vector_dir, ec);
    if (ec) return fail(MemoriaStatus::ErrorStorageIo, ec.message());

    cfg_ = cfg; lexical_dir_ = lexical_dir; vector_dir_ = vector_dir; embedding_dimension_ = embedding_dimension;
    VectorManagerConfig manager_cfg;
    manager_cfg.max_total_ram_bytes = cfg.search_total_ram_bytes;
    manager_cfg.flush_on_evict = true;
    manager_cfg.allow_ephemeral_evict = false;
    manager_cfg.default_store_config.dimension = embedding_dimension;
    manager_cfg.default_store_config.precision = cfg.vector_precision;
    manager_cfg.default_store_config.metric = cfg.distance_metric;
    manager_cfg.default_store_config.max_ram_bytes = cfg.search_per_sector_ram_bytes;
    manager_cfg.default_store_config.sqlite_cache_kb = cfg.search_sqlite_cache_kb;
    manager_cfg.default_store_config.flush_threshold_ops = cfg.flush_threshold_ops;
    manager_cfg.default_store_config.flush_threshold_bytes = cfg.flush_threshold_bytes;
    manager_cfg.default_store_config.auto_flush_on_close = cfg.auto_flush_on_close;
    auto configured = vector_manager_.configure(manager_cfg);
    if (!configured) { close(); return configured; }
    LexicalIndexConfig lex_cfg;
    lex_cfg.sqlite_cache_kb = cfg.search_sqlite_cache_kb;
    lex_cfg.sqlite_busy_timeout_ms = cfg.sqlite_busy_timeout_ms;
    lex_cfg.journal_mode = cfg.journal_mode;
    auto lex = lexical_index_.open((std::filesystem::path(lexical_dir) / "lexical.sqlite").string(), lex_cfg);
    if (!lex) { close(); return lex; }
    open_ = vectors_ready_ = true;
    return Result<void>::success();
}

Result<void> SearchIndexCoordinator::open_lexical_only(const std::string& lexical_dir, const MemoriaConfig& cfg) {
    close();
    if (lexical_dir.empty()) return fail(MemoriaStatus::ErrorInvalidConfig, "Lexical directory is required");
    std::error_code ec;
    std::filesystem::create_directories(lexical_dir, ec);
    if (ec) return fail(MemoriaStatus::ErrorStorageIo, ec.message());
    cfg_ = cfg; lexical_dir_ = lexical_dir; vector_dir_.clear(); embedding_dimension_ = 0;
    LexicalIndexConfig lex_cfg;
    lex_cfg.sqlite_cache_kb = cfg.search_sqlite_cache_kb;
    lex_cfg.sqlite_busy_timeout_ms = cfg.sqlite_busy_timeout_ms;
    lex_cfg.journal_mode = cfg.journal_mode;
    auto lex = lexical_index_.open((std::filesystem::path(lexical_dir) / "lexical.sqlite").string(), lex_cfg);
    if (!lex) { close(); return lex; }
    open_ = true;
    return Result<void>::success();
}

void SearchIndexCoordinator::close() {
    lexical_index_.close();
    vector_manager_.shutdown();
    open_ = vectors_ready_ = false;
}
bool SearchIndexCoordinator::is_open() const noexcept { return open_; }
bool SearchIndexCoordinator::vectors_ready() const noexcept { return open_ && vectors_ready_; }
bool SearchIndexCoordinator::lexical_ready() const noexcept { return open_ && lexical_index_.is_open(); }

Result<void> SearchIndexCoordinator::clear_and_reset_all_files(bool clear_lexical) {
    if (!open_) return fail(MemoriaStatus::ErrorNotOpen, "Coordinator is not open");
    if (vectors_ready_) {
        vector_manager_.shutdown();
        std::error_code ec;
        // Only clear the active vector space. Never recursively remove a sector.
        namespace fs = std::filesystem;
        auto remove_index = [&](const fs::path& path) {
            for (const auto* suffix : {"-journal", "-wal", "-shm", ""}) {
                const fs::path file(path.string() + suffix);
                if (fs::is_regular_file(file, ec)) fs::remove(file, ec);
                if (ec == std::errc::no_such_file_or_directory) ec.clear();
                if (ec) break;
            }
        };
        if (fs::exists(vector_dir_, ec)) {
            for (fs::directory_iterator it(vector_dir_, ec), end; !ec && it != end; it.increment(ec)) {
                const auto name = it->path().filename().string();
                if (name.size() > 11 && name.compare(name.size()-11, 11, "_vec.sqlite") == 0)
                    remove_index(it->path());
                if (ec) break;
            }
        }
        if (!cfg_.storage_dir.empty()) {
            auto clear_sector = [&](const std::string& id) {
                const auto dir = layout::directory(cfg_.storage_dir, cfg_, id);
                if (!fs::exists(dir, ec) || fs::is_symlink(dir, ec)) return;
                remove_index(layout::vector_file(dir, vector_dir_, cfg_));
            };
            const auto root = fs::path(cfg_.storage_dir) / "sectors";
            if (!ec && fs::exists(root, ec) && !fs::is_symlink(root, ec)) {
                for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
                    const auto name = it->path().filename().string();
                    if (name == sanitize_sector_name(name) && !cfg_.sector_namespaces.count(name))
                        clear_sector(name);
                    if (ec) break;
                }
            }
            for (const auto& mount : cfg_.sector_namespaces) {
                if (ec) break;
                clear_sector(mount.first);
            }
        }
        if (ec) return fail(MemoriaStatus::ErrorStorageIo, "Could not clear vector index: " + ec.message());
        VectorManagerConfig manager_cfg;
        manager_cfg.max_total_ram_bytes = cfg_.search_total_ram_bytes;
        manager_cfg.flush_on_evict = true;
        manager_cfg.allow_ephemeral_evict = false;
        manager_cfg.default_store_config.dimension = embedding_dimension_;
        manager_cfg.default_store_config.precision = cfg_.vector_precision;
        manager_cfg.default_store_config.metric = cfg_.distance_metric;
        manager_cfg.default_store_config.max_ram_bytes = cfg_.search_per_sector_ram_bytes;
        manager_cfg.default_store_config.sqlite_cache_kb = cfg_.search_sqlite_cache_kb;
        manager_cfg.default_store_config.flush_threshold_ops = cfg_.flush_threshold_ops;
        manager_cfg.default_store_config.flush_threshold_bytes = cfg_.flush_threshold_bytes;
        manager_cfg.default_store_config.auto_flush_on_close = cfg_.auto_flush_on_close;
        auto configured = vector_manager_.configure(manager_cfg);
        if (!configured) return configured;
    }
    if (clear_lexical && lexical_index_.is_open()) return lexical_index_.clear();
    return Result<void>::success();
}

std::string SearchIndexCoordinator::store_key(const std::string& sector, bool ephemeral) const {
    const std::string clean = sanitize_sector_name(sector);
    return ephemeral ? (std::string("ephemeral:") + clean) : clean;
}
VectorStoreConfig SearchIndexCoordinator::make_sector_store_config(const std::string& sector, bool ephemeral,
                                                                    bool pin_in_manager) const {
    VectorStoreConfig out = vector_manager_.default_store_config();
    out.dimension = embedding_dimension_;
    out.precision = cfg_.vector_precision; out.metric = cfg_.distance_metric;
    out.max_ram_bytes = ephemeral ? cfg_.ephemeral_ram_budget_bytes : cfg_.sector_search_budget(sector);
    out.max_entries = cfg_.search_per_sector_max_entries;
    out.sqlite_cache_kb = cfg_.search_sqlite_cache_kb;
    out.flush_threshold_ops = cfg_.flush_threshold_ops; out.flush_threshold_bytes = cfg_.flush_threshold_bytes;
    out.auto_flush_on_close = cfg_.auto_flush_on_close; out.pinned_in_manager = pin_in_manager;
    out.storage_mode = ephemeral ? VectorStorageMode::EphemeralRam : VectorStorageMode::Disk;
    out.db_path = ephemeral ? std::string() : layout::vectors(vector_dir_, cfg_, sector).string();
    if (ephemeral) { out.lock_memory = cfg_.ephemeral_lock_memory; out.strict_mlock = cfg_.ephemeral_strict_mlock; }
    return out;
}
MetadataFilter SearchIndexCoordinator::build_filter(const std::vector<std::string>& template_ids,
    const std::vector<MetadataCondition>& filters) {
    MetadataFilter out;
    if (!template_ids.empty()) out.in("template_id", template_ids);
    for (const auto& f : filters) {
        MetadataFilter::Condition c;
        c.key = f.key; c.values = f.values;
        c.op = f.op == MetadataCondition::Op::NotEquals ? MetadataFilter::Condition::Op::NotEquals :
               f.op == MetadataCondition::Op::In ? MetadataFilter::Condition::Op::In : MetadataFilter::Condition::Op::Equals;
        out.conditions.push_back(std::move(c));
    }
    return out;
}

Result<void> SearchIndexCoordinator::upsert_active(const std::string& sector, bool ephemeral, bool pin_in_manager,
    const std::string& memory_id, const std::vector<float>* embedding, const std::string& lexical_text,
    const std::vector<std::string>& entities, const MetadataMap& search_metadata) {
    if (!open_) return fail(MemoriaStatus::ErrorNotOpen, "Coordinator is not open");
    if (memory_id.empty() || sector.empty()) return fail(MemoriaStatus::ErrorInvalidConfig, "Sector and memory id are required");
    if (!ephemeral && lexical_index_.is_open()) {
        auto r = lexical_index_.upsert_document(memory_id, sector, lexical_text, entities);
        if (!r) return r;
    }
    if (!vectors_ready_ || !embedding) return Result<void>::success();
    auto lease = vector_manager_.acquire(store_key(sector, ephemeral), make_sector_store_config(sector, ephemeral, pin_in_manager));
    if (!lease) return fail(lease.status, lease.error_message);
    UpsertRequest req;
    req.id = memory_id;
    req.embedding = *embedding;
    req.text = std::nullopt; // Content stays only in the sector shard, never duplicated in vector storage.
    req.metadata = search_metadata;
    auto result = lease.value->upsert(req);
    if (!result) return fail(result.status, result.error_message);
    return Result<void>::success();
}

Result<bool> SearchIndexCoordinator::update_metadata(const std::string& sector, bool ephemeral,
    const std::string& id, const MetadataMap& metadata) {
    if (!vectors_ready_) return Result<bool>::error(MemoriaStatus::ErrorNotOpen, "Vector index is not open");
    const std::string key = store_key(sector, ephemeral);
    const auto store_cfg = make_sector_store_config(sector, ephemeral, false);
    std::error_code ec;
    if (!vector_manager_.is_active(key) &&
        (ephemeral || !std::filesystem::is_regular_file(store_cfg.db_path, ec))) return Result<bool>::success(false);
    auto lease = vector_manager_.acquire(key, store_cfg);
    if (!lease) return Result<bool>::error(lease.status, lease.error_message);
    return lease.value->update_metadata(id, metadata);
}
Result<bool> SearchIndexCoordinator::remove_entry(const std::string& sector, bool ephemeral, const std::string& id) {
    if (!open_) return Result<bool>::error(MemoriaStatus::ErrorNotOpen, "Coordinator is not open");
    bool removed = false;
    if (vectors_ready_) {
        const std::string key = store_key(sector, ephemeral);
        const auto store_cfg = make_sector_store_config(sector, ephemeral, false);
        std::error_code ec;
        if (vector_manager_.is_active(key) || (!ephemeral && std::filesystem::is_regular_file(store_cfg.db_path, ec))) {
            auto lease = vector_manager_.acquire(key, store_cfg);
            if (!lease) return Result<bool>::error(lease.status, lease.error_message);
            auto r = lease.value->remove(id);
            if (!r) return r;
            removed = r.value;
        }
    }
    if (!ephemeral && lexical_index_.is_open()) { auto r = lexical_index_.remove_document(id); if (!r) return Result<bool>::error(r.status, r.error_message); removed = removed || r.value; }
    return Result<bool>::success(removed);
}
Result<void> SearchIndexCoordinator::pin_vector_sector(const std::string& sector) {
    if (!vectors_ready_) return Result<void>::success();
    const std::string key = store_key(sector, false);
    return vector_manager_.is_active(key) ? vector_manager_.pin_store(key) : Result<void>::success();
}
Result<void> SearchIndexCoordinator::unpin_vector_sector(const std::string& sector) {
    if (!vectors_ready_) return Result<void>::success();
    const std::string key = store_key(sector, false);
    return vector_manager_.is_active(key) ? vector_manager_.unpin_store(key) : Result<void>::success();
}
Result<void> SearchIndexCoordinator::flush_all() {
    if (!open_) return fail(MemoriaStatus::ErrorNotOpen, "Coordinator is not open");
    return vectors_ready_ ? vector_manager_.flush_all() : Result<void>::success();
}

Result<VectorBatchSearchResult> SearchIndexCoordinator::search_vectors(const std::vector<float>& query_vector,
    const std::vector<std::string>& target_sectors, const std::unordered_map<std::string, bool>& ephemeral_flags,
    size_t top_k, float min_score, const std::vector<std::string>& template_ids,
    const std::vector<MetadataCondition>& filters, bool collect_score_stats) {
    if (!vectors_ready_) return Result<VectorBatchSearchResult>::error(MemoriaStatus::ErrorNotOpen, "Vector index is not open");
    VectorBatchSearchResult out;
    if (query_vector.empty() || top_k == 0 || target_sectors.empty())
        return Result<VectorBatchSearchResult>::success(std::move(out));
    const auto filter = build_filter(template_ids, filters);
    struct SearchGroup { std::string key, sector; VectorStoreConfig config; };
    std::vector<SearchGroup> groups;
    std::unordered_set<std::string> seen;
    for (const auto& sector : target_sectors) {
        auto flag = ephemeral_flags.find(sector);
        const bool ephemeral = flag != ephemeral_flags.end() && flag->second;
        const std::string key = store_key(sector, ephemeral);
        if (!seen.insert(key).second) continue;
        const auto store_cfg = make_sector_store_config(sector, ephemeral, false);
        std::error_code ec;
        if (!vector_manager_.is_active(key) &&
            (ephemeral || !std::filesystem::is_regular_file(store_cfg.db_path, ec))) continue;
        groups.push_back({key, sector, store_cfg});
    }
    const size_t batch_ram_budget = std::max<size_t>(1, cfg_.search_total_ram_bytes / 5);
    for (size_t begin = 0; begin < groups.size();) {
        size_t end = begin, batch_ram = 0;
        while (end < groups.size()) {
            const size_t next_ram = std::max<size_t>(1, groups[end].config.max_ram_bytes);
            if (end > begin && (next_ram > batch_ram_budget || batch_ram > batch_ram_budget - next_ram)) break;
            batch_ram = next_ram > std::numeric_limits<size_t>::max() - batch_ram
                ? std::numeric_limits<size_t>::max() : batch_ram + next_ram;
            ++end;
            if (batch_ram >= batch_ram_budget) break;
        }
        std::vector<StoreAcquireRequest> requests;
        requests.reserve(end - begin);
        for (size_t i = begin; i < end; ++i) requests.push_back({groups[i].key, groups[i].config});
        auto leases = vector_manager_.acquire_batch(requests);
        if (!leases) return Result<VectorBatchSearchResult>::error(leases.status, leases.error_message);
        for (size_t i = begin; i < end; ++i) {
            auto& lease = leases.value[i - begin];
            VectorSearchRequest req; req.query_vector = query_vector; req.top_k = top_k; req.min_score = min_score;
            req.filter = filter; req.collect_score_stats = collect_score_stats;
            auto result = lease->search(req, collect_score_stats);
            if (!result) return Result<VectorBatchSearchResult>::error(result.status, result.error_message);
            out.searched_sectors.push_back(groups[i].sector); out.total_scanned += result.value.scanned_count;
            merge_stats(out.background_stats, result.value.score_stats);
            for (const auto& hit : result.value.hits)
                out.candidates.push_back({hit.id, groups[i].sector, hit.score});
        }
        begin = end;
    }
    std::sort(out.candidates.begin(), out.candidates.end(), [](const auto& a, const auto& b) {
        if (a.score != b.score) return a.score > b.score;
        if (a.memory_id != b.memory_id) return a.memory_id < b.memory_id;
        return a.sector_id < b.sector_id;
    });
    if (out.candidates.size() > top_k) out.candidates.resize(top_k);
    return Result<VectorBatchSearchResult>::success(std::move(out));
}

Result<VectorBatchSearchResult> SearchIndexCoordinator::score_scoped_candidates(const std::vector<float>& query_vector,
    const std::vector<ScopedCandidateRef>& candidates, size_t top_k, float min_score,
    const std::vector<std::string>& template_ids, const std::vector<MetadataCondition>& filters) {
    if (!vectors_ready_) return Result<VectorBatchSearchResult>::error(MemoriaStatus::ErrorNotOpen, "Vector index is not open");
    if (query_vector.empty() || top_k == 0 || candidates.empty()) return Result<VectorBatchSearchResult>::success({});
    VectorBatchSearchResult out; const auto filter = build_filter(template_ids, filters);
    struct CandidateGroup {
        std::string sector;
        bool ephemeral = false;
        std::vector<std::string> ids;
    };
    std::unordered_map<std::string, CandidateGroup> ids_by_store;
    for (const auto& c : candidates) {
        const std::string key = store_key(c.sector_id, c.is_ephemeral);
        auto& group = ids_by_store[key];
        group.sector = sanitize_sector_name(c.sector_id);
        group.ephemeral = c.is_ephemeral;
        group.ids.push_back(c.memory_id);
    }
    struct SearchGroup { std::string key, sector; VectorStoreConfig config; std::vector<std::string> ids; };
    std::vector<SearchGroup> groups;
    groups.reserve(ids_by_store.size());
    for (const auto& group : ids_by_store) {
        const auto& sector = group.second.sector;
        const bool ephemeral = group.second.ephemeral;
        const auto store_cfg = make_sector_store_config(sector, ephemeral, false);
        std::error_code ec;
        if (!vector_manager_.is_active(group.first) &&
            (ephemeral || !std::filesystem::is_regular_file(store_cfg.db_path, ec))) continue;
        groups.push_back({group.first, sector, store_cfg, group.second.ids});
    }
    std::sort(groups.begin(), groups.end(), [](const auto& a, const auto& b) { return a.key < b.key; });
    const size_t batch_ram_budget = std::max<size_t>(1, cfg_.search_total_ram_bytes / 5);
    for (size_t begin = 0; begin < groups.size();) {
        size_t end = begin, batch_ram = 0;
        while (end < groups.size()) {
            const size_t next_ram = std::max<size_t>(1, groups[end].config.max_ram_bytes);
            if (end > begin && (next_ram > batch_ram_budget || batch_ram > batch_ram_budget - next_ram)) break;
            batch_ram = next_ram > std::numeric_limits<size_t>::max() - batch_ram
                ? std::numeric_limits<size_t>::max() : batch_ram + next_ram;
            ++end;
            if (batch_ram >= batch_ram_budget) break;
        }
        std::vector<StoreAcquireRequest> requests;
        requests.reserve(end - begin);
        for (size_t i = begin; i < end; ++i) requests.push_back({groups[i].key, groups[i].config});
        auto leases = vector_manager_.acquire_batch(requests);
        if (!leases) return Result<VectorBatchSearchResult>::error(leases.status, leases.error_message);
        for (size_t i = begin; i < end; ++i) {
            auto& lease = leases.value[i - begin];
            VectorSearchRequest req; req.query_vector = query_vector;
            req.top_k = std::min(top_k, groups[i].ids.size()); req.min_score = min_score;
            req.filter = filter; req.candidate_ids = groups[i].ids; req.collect_score_stats = true;
            auto result = lease->search(req, true);
            if (!result) return Result<VectorBatchSearchResult>::error(result.status, result.error_message);
            out.searched_sectors.push_back(groups[i].sector); out.total_scanned += result.value.scanned_count;
            merge_stats(out.background_stats, result.value.score_stats);
            for (const auto& hit : result.value.hits)
                out.candidates.push_back({hit.id, groups[i].sector, hit.score});
        }
        begin = end;
    }
    std::sort(out.candidates.begin(), out.candidates.end(), [](const auto& a, const auto& b) {
        if (a.score != b.score) return a.score > b.score;
        if (a.memory_id != b.memory_id) return a.memory_id < b.memory_id;
        return a.sector_id < b.sector_id;
    });
    if (out.candidates.size() > top_k) out.candidates.resize(top_k);
    return Result<VectorBatchSearchResult>::success(std::move(out));
}

Result<LexicalQueryAnalysis> SearchIndexCoordinator::analyze_query(const std::string& query) const {
    if (!lexical_index_.is_open()) return Result<LexicalQueryAnalysis>::error(MemoriaStatus::ErrorNotOpen, "Lexical index is not open");
    return lexical_index_.analyze_query(query);
}
Result<LexicalSearchResult> SearchIndexCoordinator::search_lexical(const std::string& query,
    const std::vector<std::string>& sectors, size_t top_k) const {
    if (!lexical_index_.is_open()) return Result<LexicalSearchResult>::error(MemoriaStatus::ErrorNotOpen, "Lexical index is not open");
    return lexical_index_.search_bm25(query, sectors, top_k);
}
Result<std::unordered_map<std::string, LexicalCandidateScore>> SearchIndexCoordinator::score_lexical_candidates(
    const std::string& query, const std::vector<std::string>& candidate_ids, LexicalQueryAnalysis* out) const {
    if (!lexical_index_.is_open()) return Result<std::unordered_map<std::string, LexicalCandidateScore>>::error(MemoriaStatus::ErrorNotOpen, "Lexical index is not open");
    return lexical_index_.score_candidates(query, candidate_ids, out);
}
float SearchIndexCoordinator::compute_similarity(const std::vector<float>& a, const std::vector<float>& b,
                                                   DistanceMetric metric) noexcept {
    if (a.empty() || a.size() != b.size()) return 0.0f;
    double dot = 0.0, aa = 0.0, bb = 0.0, sq = 0.0;
    for (size_t i = 0; i < a.size(); ++i) {
        dot += static_cast<double>(a[i]) * b[i]; aa += static_cast<double>(a[i]) * a[i]; bb += static_cast<double>(b[i]) * b[i];
        const double d = static_cast<double>(a[i]) - b[i]; sq += d * d;
    }
    if (metric == DistanceMetric::DotProduct) return static_cast<float>(dot);
    if (metric == DistanceMetric::Euclidean) return static_cast<float>(1.0 / (1.0 + std::sqrt(sq)));
    const double denom = std::sqrt(aa * bb);
    return denom > 0.0 ? static_cast<float>(dot / denom) : 0.0f;
}
size_t SearchIndexCoordinator::estimated_ram_bytes() const { return vector_manager_.total_estimated_ram_bytes(); }
} // namespace simulacrum::memoria
