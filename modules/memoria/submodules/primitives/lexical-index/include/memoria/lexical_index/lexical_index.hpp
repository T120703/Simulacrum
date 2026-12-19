#pragma once

#include "memoria/common/core_types.hpp"
#include "memoria/common/status.hpp"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

struct sqlite3;

namespace simulacrum::memoria {
struct LexicalIndexConfig {
    int32_t sqlite_cache_kb = 256;
    int32_t sqlite_busy_timeout_ms = 3000;
    JournalMode journal_mode = JournalMode::Truncate;
    double bm25_k1 = 1.2;
    double bm25_b = 0.75;
};
struct TokenizedText { std::vector<std::string> terms; std::vector<std::string> hard_identifiers; };
struct LexicalQueryAnalysis {
    size_t corpus_doc_count = 0;
    std::vector<std::string> terms, hard_identifiers, oov_identifiers;
    std::unordered_map<std::string, float> term_idf;
    bool has_identifiers() const noexcept { return !hard_identifiers.empty(); }
    bool has_oov_identifiers() const noexcept { return !oov_identifiers.empty(); }
};
struct LexicalCandidateScore {
    std::string memory_id, sector_id;
    float bm25_raw = 0, bm25_normalized = 0, identifier_coverage = 1;
    std::vector<std::string> matched_identifiers, matched_terms;
};
struct LexicalSearchResult { LexicalQueryAnalysis analysis; std::vector<LexicalCandidateScore> hits; };

class LexicalIndex {
public:
    LexicalIndex() = default;
    ~LexicalIndex();
    LexicalIndex(const LexicalIndex&) = delete;
    LexicalIndex& operator=(const LexicalIndex&) = delete;
    Result<void> open(const std::string& db_path, const LexicalIndexConfig& cfg = {});
    void close();
    bool is_open() const noexcept;
    Result<void> upsert_document(const std::string& memory_id, const std::string& sector_id,
                                 const std::string& text,
                                 const std::vector<std::string>& explicit_entities = {});
    Result<bool> remove_document(const std::string& memory_id);
    Result<void> clear();
    Result<LexicalQueryAnalysis> analyze_query(const std::string& query) const;
    Result<LexicalSearchResult> search_bm25(const std::string& query,
        const std::vector<std::string>& sectors = {}, size_t top_k = 16) const;
    Result<std::unordered_map<std::string, LexicalCandidateScore>> score_candidates(
        const std::string& query, const std::vector<std::string>& candidate_ids,
        LexicalQueryAnalysis* out_analysis = nullptr) const;
    size_t document_count() const;
    static TokenizedText tokenize_and_extract(const std::string& text,
        const std::vector<std::string>& explicit_entities = {});
private:
    Result<void> exec_locked(const char* sql) const;
    Result<void> init_schema_locked();
    Result<void> load_corpus_stats_locked();
    Result<LexicalQueryAnalysis> analyze_query_locked(const std::string& query) const;
    static double compute_idf(size_t total_docs, size_t df) noexcept;
    mutable std::mutex mutex_;
    sqlite3* db_ = nullptr;
    LexicalIndexConfig cfg_;
    size_t total_docs_ = 0, total_doc_len_ = 0;
};
} // namespace simulacrum::memoria
