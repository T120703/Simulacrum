#pragma once

#include "memory/memory_config.hpp"
#include "memory/memory_status.hpp"
#include "memory/memory_types.hpp"
#include "rag-store/store_manager.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::memory {

struct VectorSearchCandidate {
    std::string memory_id;
    std::string storage_group;
    float       score = 0.0f;
};

struct VectorSearchBatchResult {
    size_t                             total_scanned = 0;
    std::vector<std::string>           searched_groups;
    std::vector<VectorSearchCandidate> candidates;
};

struct ScopedCandidateRef {
    std::string memory_id;
    std::string storage_group;
};

// Pengelola Indeks & Metadata Pencarian Terpisah (<storage_dir>/search_index/<group>_search.sqlite).
// Membungkus Simulacrum::RagStore (RagStoreManager) dengan prinsip:
// - text = std::nullopt (tidak menduplikasi teks dari shards/)
// - space_id = "" (keamanan fingerprint dikelola terpusat oleh FingerprintGuard)
// - Hanya menyimpan memori aktif yang searchable
class SearchIndexManager {
public:
    SearchIndexManager() = default;
    ~SearchIndexManager();

    SearchIndexManager(const SearchIndexManager&) = delete;
    SearchIndexManager& operator=(const SearchIndexManager&) = delete;

    Result<void> open(const std::string& search_index_dir,
                      const MemoryConfig& cfg,
                      int32_t embedding_dimension);
    void         close();
    bool         is_open() const noexcept { return open_; }

    // Tutup seluruh store, hapus seluruh file *.sqlite lama di search_index/,
    // dan konfigurasi ulang manager (dipakai oleh AutoRebuild / rebuild_search_index).
    Result<void> clear_and_reset_all_files();

    Result<void> upsert_active(const std::string& storage_group,
                               const std::string& memory_id,
                               const std::vector<float>& embedding,
                               const std::unordered_map<std::string, std::string>& search_metadata);

    Result<bool> remove_entry(const std::string& storage_group,
                              const std::string& memory_id);

    Result<void> flush_all();

    // Pencarian vektor normal lintas grup yang dipilih (dengan pre-filter metadata pencarian)
    Result<VectorSearchBatchResult> search_groups(
        const std::vector<float>& query_vector,
        const std::vector<std::string>& target_groups,
        size_t top_k,
        float min_score,
        const std::vector<std::string>& template_ids,
        const std::vector<MetadataCondition>& filters);

    // Scoring vektor cepat O(|C| * d) khusus himpunan kandidat terbatas dari AnchorScope (tanpa full scan!)
    Result<VectorSearchBatchResult> score_scoped_candidates(
        const std::vector<float>& query_vector,
        const std::vector<ScopedCandidateRef>& candidates,
        size_t top_k,
        float min_score,
        const std::vector<std::string>& template_ids,
        const std::vector<MetadataCondition>& filters);

    // Hitung skor kesamaan sesuai DistanceMetricMode (juga berguna untuk fallback unindexed)
    static float compute_similarity(const std::vector<float>& a,
                                    const std::vector<float>& b,
                                    DistanceMetricMode metric);

    size_t estimated_ram_bytes() const;

private:
    static std::string      sanitize_group_name(const std::string& group);
    rag::StoreConfig        make_group_store_config(const std::string& storage_group) const;
    static rag::MetadataFilter build_rag_filter(const std::vector<std::string>& template_ids,
                                                const std::vector<MetadataCondition>& filters);
    static bool             matches_conditions(const rag::MetadataMap& meta,
                                               const std::vector<std::string>& template_ids,
                                               const std::vector<MetadataCondition>& filters);

    bool                 open_ = false;
    std::string          search_dir_;
    MemoryConfig         cfg_;
    int32_t              dimension_ = 0;
    rag::RagStoreManager manager_;
};

} // namespace simulacrum::memory
