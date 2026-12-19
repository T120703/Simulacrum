#pragma once

#include "memoria/engine/memoria_config.hpp"
#include "memoria/engine/memoria_types.hpp"
#include "memoria/lexical_index/lexical_index.hpp"
#include "memoria/vector_index/vector_store_manager.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::memoria {

struct VectorCandidateHit {
    std::string memory_id;
    std::string sector_id;
    float score = 0.0f;
};

struct VectorBatchSearchResult {
    size_t total_scanned = 0;
    std::vector<std::string> searched_sectors;
    std::vector<VectorCandidateHit> candidates;
    ScoreDistributionStats background_stats;
};

struct ScopedCandidateRef {
    std::string memory_id;
    std::string sector_id;
    bool is_ephemeral = false;
};

class SearchIndexCoordinator {
public:
    SearchIndexCoordinator() = default;
    ~SearchIndexCoordinator();
    SearchIndexCoordinator(const SearchIndexCoordinator&) = delete;
    SearchIndexCoordinator& operator=(const SearchIndexCoordinator&) = delete;

    Result<void> open(const std::string& lexical_dir, const std::string& vector_dir,
                      const MemoriaConfig& cfg, int32_t embedding_dimension);
    Result<void> open_lexical_only(const std::string& lexical_dir, const MemoriaConfig& cfg);
    void close();
    bool is_open() const noexcept;
    bool vectors_ready() const noexcept;
    bool lexical_ready() const noexcept;
    Result<void> clear_and_reset_all_files(bool clear_lexical = true);

    Result<void> upsert_active(const std::string& sector_id, bool is_ephemeral,
                               bool pin_in_manager, const std::string& memory_id,
                               const std::vector<float>* embedding, const std::string& lexical_text,
                               const std::vector<std::string>& entities, const MetadataMap& search_metadata);
    Result<bool> update_metadata(const std::string& sector_id, bool is_ephemeral,
                                 const std::string& memory_id, const MetadataMap& search_metadata);
    Result<bool> remove_entry(const std::string& sector_id, bool is_ephemeral, const std::string& memory_id);
    Result<void> pin_vector_sector(const std::string& sector_id);
    Result<void> unpin_vector_sector(const std::string& sector_id);
    Result<void> flush_all();

    Result<VectorBatchSearchResult> search_vectors(
        const std::vector<float>& query_vector, const std::vector<std::string>& target_sectors,
        const std::unordered_map<std::string, bool>& ephemeral_flags, size_t top_k, float min_score,
        const std::vector<std::string>& template_ids, const std::vector<MetadataCondition>& filters,
        bool collect_score_stats = true);
    Result<VectorBatchSearchResult> score_scoped_candidates(
        const std::vector<float>& query_vector, const std::vector<ScopedCandidateRef>& candidates,
        size_t top_k, float min_score, const std::vector<std::string>& template_ids,
        const std::vector<MetadataCondition>& filters);

    Result<LexicalQueryAnalysis> analyze_query(const std::string& query) const;
    Result<LexicalSearchResult> search_lexical(const std::string& query,
                                               const std::vector<std::string>& sectors, size_t top_k) const;
    Result<std::unordered_map<std::string, LexicalCandidateScore>> score_lexical_candidates(
        const std::string& query, const std::vector<std::string>& candidate_ids,
        LexicalQueryAnalysis* out_analysis = nullptr) const;
    static float compute_similarity(const std::vector<float>& a, const std::vector<float>& b,
                                    DistanceMetric metric) noexcept;
    size_t estimated_ram_bytes() const;

private:
    std::string store_key(const std::string& sector_id, bool is_ephemeral) const;
    VectorStoreConfig make_sector_store_config(const std::string& sector_id,
                                               bool is_ephemeral, bool pin_in_manager) const;
    static MetadataFilter build_filter(const std::vector<std::string>& template_ids,
                                       const std::vector<MetadataCondition>& filters);

    bool open_ = false;
    bool vectors_ready_ = false;
    std::string lexical_dir_;
    std::string vector_dir_;
    MemoriaConfig cfg_;
    int32_t embedding_dimension_ = 0;
    VectorStoreManager vector_manager_;
    LexicalIndex lexical_index_;
};

} // namespace simulacrum::memoria
