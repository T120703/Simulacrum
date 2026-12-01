#include "storage/search_index_manager.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <unordered_map>

namespace simulacrum::memory {

namespace fs = std::filesystem;

namespace {

rag::VectorPrecision to_rag_precision(VectorPrecisionMode p) {
    switch (p) {
        case VectorPrecisionMode::Float32: return rag::VectorPrecision::Float32;
        case VectorPrecisionMode::Float16: return rag::VectorPrecision::Float16;
        case VectorPrecisionMode::Int8:    return rag::VectorPrecision::Int8;
    }
    return rag::VectorPrecision::Float16;
}

rag::DistanceMetric to_rag_metric(DistanceMetricMode m) {
    switch (m) {
        case DistanceMetricMode::Cosine:     return rag::DistanceMetric::Cosine;
        case DistanceMetricMode::DotProduct: return rag::DistanceMetric::DotProduct;
        case DistanceMetricMode::Euclidean:  return rag::DistanceMetric::Euclidean;
    }
    return rag::DistanceMetric::Cosine;
}

} // namespace

SearchIndexManager::~SearchIndexManager() {
    close();
}

std::string SearchIndexManager::sanitize_group_name(const std::string& group) {
    std::string out;
    out.reserve(group.size());
    for (char c : group) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (std::isalnum(uc) || c == '_' || c == '-') out.push_back(c);
        else out.push_back('_');
    }
    return out.empty() ? "general" : out;
}

rag::StoreConfig SearchIndexManager::make_group_store_config(const std::string& storage_group) const {
    const std::string key = sanitize_group_name(storage_group);
    rag::StoreConfig sc;
    sc.storage_mode          = rag::StorageMode::Disk;
    sc.db_path               = fs::absolute(fs::path(search_dir_) / (key + "_search.sqlite")).string();
    sc.dimension             = dimension_;
    sc.precision             = to_rag_precision(cfg_.vector_precision);
    sc.metric                = to_rag_metric(cfg_.distance_metric);
    sc.space_id              = ""; // Keamanan fingerprint dipusatkan di FingerprintGuard
    sc.max_ram_bytes         = cfg_.search_per_group_ram_bytes;
    sc.full_policy           = rag::FullPolicy::Reject;
    sc.sqlite_cache_kb       = cfg_.sqlite_cache_kb;
    sc.sqlite_busy_timeout_ms = cfg_.sqlite_busy_timeout_ms;
    sc.journal_mode          = (cfg_.journal_mode == "wal") ? rag::JournalMode::Wal : rag::JournalMode::Truncate;
    sc.flush_threshold_ops   = cfg_.flush_threshold_ops;
    sc.flush_threshold_bytes = cfg_.flush_threshold_bytes;
    sc.auto_flush_on_close   = cfg_.auto_flush_on_close;
    return sc;
}

Result<void> SearchIndexManager::open(const std::string& search_index_dir,
                                      const MemoryConfig& cfg,
                                      int32_t embedding_dimension) {
    close();

    std::error_code ec;
    const fs::path abs_dir = fs::absolute(fs::path(search_index_dir), ec);
    if (ec) {
        return Result<void>::error(MemoryStatus::ErrorInvalidConfig,
                                   "Path search_index tidak valid: " + ec.message());
    }
    fs::create_directories(abs_dir, ec);
    if (ec) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo,
                                   "Gagal membuat folder search_index: " + ec.message());
    }

    search_dir_ = abs_dir.string();
    cfg_        = cfg;
    dimension_  = embedding_dimension;

    rag::ManagerConfig mcfg;
    mcfg.max_total_ram_bytes = cfg_.search_total_ram_bytes;
    mcfg.flush_on_evict      = true;
    auto r = manager_.configure(mcfg);
    if (!r) {
        return Result<void>::error(MemoryStatus::ErrorInvalidConfig,
                                   "Gagal konfigurasi RagStoreManager: " + r.error_message);
    }

    open_ = true;
    return Result<void>::success();
}

void SearchIndexManager::close() {
    if (open_) {
        manager_.shutdown();
        open_ = false;
    }
}

Result<void> SearchIndexManager::clear_and_reset_all_files() {
    if (!open_) {
        return Result<void>::error(MemoryStatus::ErrorNotOpen, "SearchIndexManager belum dibuka");
    }
    manager_.shutdown();

    std::error_code ec;
    if (fs::is_directory(search_dir_, ec)) {
        for (const auto& entry : fs::directory_iterator(search_dir_, ec)) {
            if (entry.is_regular_file()) {
                fs::remove(entry.path(), ec);
                if (ec) {
                    return Result<void>::error(MemoryStatus::ErrorStorageIo,
                                               "Gagal menghapus file search_index lama: " + ec.message());
                }
            }
        }
    }

    rag::ManagerConfig mcfg;
    mcfg.max_total_ram_bytes = cfg_.search_total_ram_bytes;
    mcfg.flush_on_evict      = true;
    auto r = manager_.configure(mcfg);
    if (!r) {
        open_ = false;
        return Result<void>::error(MemoryStatus::ErrorStorageIo,
                                   "Gagal re-configure RagStoreManager: " + r.error_message);
    }
    return Result<void>::success();
}

Result<void> SearchIndexManager::upsert_active(
        const std::string& storage_group,
        const std::string& memory_id,
        const std::vector<float>& embedding,
        const std::unordered_map<std::string, std::string>& search_metadata) {
    if (!open_) return Result<void>::error(MemoryStatus::ErrorNotOpen, "SearchIndexManager belum dibuka");

    const std::string key = sanitize_group_name(storage_group);
    auto lease_res = manager_.acquire(key, make_group_store_config(key));
    if (!lease_res) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo,
                                   "Gagal acquire search shard '" + key + "': " + lease_res.error_message);
    }

    rag::UpsertRequest req;
    req.id        = memory_id;
    req.embedding = embedding;
    req.text      = std::nullopt; // Teks tidak diduplikasi ke search_index/
    req.metadata  = search_metadata;

    auto ur = lease_res.value->upsert(req);
    if (!ur) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo,
                                   "Gagal upsert vektor pencarian: " + ur.error_message);
    }
    return Result<void>::success();
}

Result<bool> SearchIndexManager::remove_entry(const std::string& storage_group,
                                              const std::string& memory_id) {
    if (!open_) return Result<bool>::error(MemoryStatus::ErrorNotOpen, "SearchIndexManager belum dibuka");

    const std::string key = sanitize_group_name(storage_group);
    const auto scfg = make_group_store_config(key);
    std::error_code ec;
    if (!manager_.is_active(key) && !fs::is_regular_file(scfg.db_path, ec)) {
        return Result<bool>::success(false);
    }

    auto lease_res = manager_.acquire(key, scfg);
    if (!lease_res) {
        return Result<bool>::error(MemoryStatus::ErrorStorageIo,
                                   "Gagal acquire search shard '" + key + "': " + lease_res.error_message);
    }
    auto rr = lease_res.value->remove(memory_id);
    if (!rr) {
        return Result<bool>::error(MemoryStatus::ErrorStorageIo,
                                   "Gagal remove vektor pencarian: " + rr.error_message);
    }
    return Result<bool>::success(rr.value);
}

Result<void> SearchIndexManager::flush_all() {
    if (!open_) return Result<void>::error(MemoryStatus::ErrorNotOpen, "SearchIndexManager belum dibuka");
    auto r = manager_.flush_all();
    if (!r) {
        return Result<void>::error(MemoryStatus::ErrorStorageIo,
                                   "Gagal flush search_index: " + r.error_message);
    }
    return Result<void>::success();
}

rag::MetadataFilter SearchIndexManager::build_rag_filter(
        const std::vector<std::string>& template_ids,
        const std::vector<MetadataCondition>& filters) {
    rag::MetadataFilter mf;
    if (template_ids.size() == 1) {
        mf.equals("template_id", template_ids[0]);
    } else if (template_ids.size() > 1) {
        mf.in("template_id", template_ids);
    }
    for (const auto& c : filters) {
        if (c.op == MetadataCondition::Op::Equals && !c.values.empty()) {
            mf.equals(c.key, c.values[0]);
        } else if (c.op == MetadataCondition::Op::NotEquals && !c.values.empty()) {
            mf.not_equals(c.key, c.values[0]);
        } else if (c.op == MetadataCondition::Op::In) {
            mf.in(c.key, c.values);
        }
    }
    return mf;
}

bool SearchIndexManager::matches_conditions(
        const rag::MetadataMap& meta,
        const std::vector<std::string>& template_ids,
        const std::vector<MetadataCondition>& filters) {
    if (!template_ids.empty()) {
        auto it = meta.find("template_id");
        if (it == meta.end() ||
            std::find(template_ids.begin(), template_ids.end(), it->second) == template_ids.end()) {
            return false;
        }
    }
    for (const auto& c : filters) {
        auto it = meta.find(c.key);
        if (c.op == MetadataCondition::Op::Equals) {
            if (c.values.empty() || it == meta.end() || it->second != c.values[0]) return false;
        } else if (c.op == MetadataCondition::Op::NotEquals) {
            if (!c.values.empty() && it != meta.end() && it->second == c.values[0]) return false;
        } else if (c.op == MetadataCondition::Op::In) {
            if (it == meta.end()) return false;
            if (std::find(c.values.begin(), c.values.end(), it->second) == c.values.end()) return false;
        }
    }
    return true;
}

float SearchIndexManager::compute_similarity(const std::vector<float>& a,
                                             const std::vector<float>& b,
                                             DistanceMetricMode metric) {
    if (a.empty() || a.size() != b.size()) return 0.0f;
    if (metric == DistanceMetricMode::DotProduct) {
        float dot = 0.0f;
        for (size_t i = 0; i < a.size(); ++i) dot += a[i] * b[i];
        return dot;
    }
    if (metric == DistanceMetricMode::Euclidean) {
        float sq = 0.0f;
        for (size_t i = 0; i < a.size(); ++i) {
            const float d = a[i] - b[i];
            sq += d * d;
        }
        return 1.0f / (1.0f + std::sqrt(sq));
    }
    float dot = 0.0f, na = 0.0f, nb = 0.0f;
    for (size_t i = 0; i < a.size(); ++i) {
        dot += a[i] * b[i];
        na  += a[i] * a[i];
        nb  += b[i] * b[i];
    }
    const float denom = std::sqrt(na) * std::sqrt(nb);
    return denom > 1e-12f ? (dot / denom) : 0.0f;
}

Result<VectorSearchBatchResult> SearchIndexManager::search_groups(
        const std::vector<float>& query_vector,
        const std::vector<std::string>& target_groups,
        size_t top_k,
        float min_score,
        const std::vector<std::string>& template_ids,
        const std::vector<MetadataCondition>& filters) {
    if (!open_) {
        return Result<VectorSearchBatchResult>::error(MemoryStatus::ErrorNotOpen,
                                                      "SearchIndexManager belum dibuka");
    }

    VectorSearchBatchResult out;
    if (query_vector.empty() || top_k == 0 || target_groups.empty()) {
        return Result<VectorSearchBatchResult>::success(std::move(out));
    }

    rag::SearchRequest sreq;
    sreq.query_vector      = query_vector;
    sreq.top_k             = top_k;
    sreq.min_score         = min_score;
    sreq.filter            = build_rag_filter(template_ids, filters);
    sreq.include_text      = false;
    sreq.include_metadata  = false;
    sreq.include_embedding = false;

    for (const auto& grp : target_groups) {
        const std::string key = sanitize_group_name(grp);
        const auto scfg = make_group_store_config(key);
        std::error_code ec;
        if (!manager_.is_active(key) && !fs::is_regular_file(scfg.db_path, ec)) {
            continue; // Shard kosong belum punya entri aktif
        }

        auto lease_res = manager_.acquire(key, scfg);
        if (!lease_res) {
            return Result<VectorSearchBatchResult>::error(
                MemoryStatus::ErrorStorageIo,
                "Gagal acquire search shard '" + key + "': " + lease_res.error_message);
        }

        auto sr = lease_res.value->search(sreq, false);
        if (!sr) {
            return Result<VectorSearchBatchResult>::error(
                MemoryStatus::ErrorStorageIo,
                "Gagal search pada shard '" + key + "': " + sr.error_message);
        }

        out.searched_groups.push_back(key);
        out.total_scanned += sr.value.scanned_count;
        for (const auto& hit : sr.value.hits) {
            out.candidates.push_back({hit.id, key, hit.score});
        }
    }

    std::sort(out.candidates.begin(), out.candidates.end(),
              [](const VectorSearchCandidate& a, const VectorSearchCandidate& b) {
                  if (a.score != b.score) return a.score > b.score;
                  return a.memory_id < b.memory_id;
              });
    if (out.candidates.size() > top_k) out.candidates.resize(top_k);

    return Result<VectorSearchBatchResult>::success(std::move(out));
}

Result<VectorSearchBatchResult> SearchIndexManager::score_scoped_candidates(
        const std::vector<float>& query_vector,
        const std::vector<ScopedCandidateRef>& candidates,
        size_t top_k,
        float min_score,
        const std::vector<std::string>& template_ids,
        const std::vector<MetadataCondition>& filters) {
    if (!open_) {
        return Result<VectorSearchBatchResult>::error(MemoryStatus::ErrorNotOpen,
                                                      "SearchIndexManager belum dibuka");
    }

    VectorSearchBatchResult out;
    if (query_vector.empty() || top_k == 0 || candidates.empty()) {
        return Result<VectorSearchBatchResult>::success(std::move(out));
    }

    // Kelompokkan kandidat per shard agar tiap shard hanya di-acquire sekali
    std::unordered_map<std::string, std::vector<std::string>> by_group;
    for (const auto& c : candidates) {
        by_group[sanitize_group_name(c.storage_group)].push_back(c.memory_id);
    }

    for (const auto& [key, ids] : by_group) {
        const auto scfg = make_group_store_config(key);
        std::error_code ec;
        if (!manager_.is_active(key) && !fs::is_regular_file(scfg.db_path, ec)) {
            continue;
        }
        auto lease_res = manager_.acquire(key, scfg);
        if (!lease_res) {
            return Result<VectorSearchBatchResult>::error(
                MemoryStatus::ErrorStorageIo,
                "Gagal acquire search shard '" + key + "': " + lease_res.error_message);
        }

        out.searched_groups.push_back(key);
        for (const auto& id : ids) {
            auto gr = lease_res.value->get(id, /*include_embedding=*/true);
            if (!gr) continue; // Tidak ada di indeks aktif (mis. sudah superseded/archived)
            if (!matches_conditions(gr.value.metadata, template_ids, filters)) continue;

            ++out.total_scanned;
            const float score = compute_similarity(query_vector, gr.value.embedding, cfg_.distance_metric);
            if (score >= min_score) {
                out.candidates.push_back({id, key, score});
            }
        }
    }

    std::sort(out.candidates.begin(), out.candidates.end(),
              [](const VectorSearchCandidate& a, const VectorSearchCandidate& b) {
                  if (a.score != b.score) return a.score > b.score;
                  return a.memory_id < b.memory_id;
              });
    if (out.candidates.size() > top_k) out.candidates.resize(top_k);

    return Result<VectorSearchBatchResult>::success(std::move(out));
}

size_t SearchIndexManager::estimated_ram_bytes() const {
    return open_ ? manager_.total_estimated_ram_bytes() : 0;
}

} // namespace simulacrum::memory
