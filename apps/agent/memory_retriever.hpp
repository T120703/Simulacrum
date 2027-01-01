#pragma once
#include "agent_roles.hpp"
#include "history.hpp"
#include "memory_pipeline.hpp"
#include "contextus/contextus.hpp"
#include "memoria/memoria.hpp"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace simulacrum::agent {

struct RetrievalHit {
    std::string ref_id;
    std::string tier;       // "history" | "episode" | "atomic"
    std::string snippet;
    std::string epistemic = "user_fact";
    std::string visibility = "public";
    float score = 0.0f;
    bool truncated = false;
};

struct EvidenceBundle {
    std::vector<contextus::Entry> notes;
    memoria::GroundingStatus status = memoria::GroundingStatus::Empty;
    std::string reason = "no_evidence";
    std::string source_tier = "none"; // "history", "episode", "atomic", "none"
    size_t history_hits = 0, episode_hits = 0, atomic_hits = 0;
    double top_score = 0.0;
    bool has_oov = false;
    std::unordered_map<std::string, std::string> history_user_texts;
};

// Single source of truth for public, anti-leak 3-tier memory retrieval
// (shared by fast-path Speaker recall and read-only Retrieval Worker).
class MemoryRetriever {
public:
    MemoryRetriever(const memoria::MemoriaStore& store,
                    const MemoryLedger* ledger,
                    const MemoryPipelineConfig& memory_cfg,
                    const MemoryRetrievalConfig& retrieval_cfg,
                    const MemoryRetentionConfig& retention_cfg);

    // Extract a UTF-8-safe verbatim window up to max_bytes centered around focus keywords.
    static std::string extract_focused_excerpt(const std::string& text,
                                               const std::string& focus,
                                               size_t max_bytes);

    EvidenceBundle recall_fast_path(const std::string& session_id,
                                    const std::string& input,
                                    const History& active_chat,
                                    const RoleProfileConfig& profile,
                                    int64_t now_ms) const;

    std::vector<RetrievalHit> search(const std::string& session_id,
                                     const std::string& tier,
                                     const std::string& query,
                                     size_t max_hits,
                                     int64_t now_ms,
                                     size_t snippet_cap) const;

    std::optional<std::pair<std::string, std::string>> read_excerpt(
        const std::string& session_id,
        const std::string& ref_id,
        const std::string& focus,
        size_t max_excerpt_chars) const;

    std::vector<RetrievalHit> traverse_links(const std::string& session_id,
                                             const std::string& ref_id,
                                             uint32_t max_hops,
                                             size_t snippet_cap) const;

    bool has_any_memory(const std::string& session_id) const;

private:
    bool domain_allowed(const std::string& domain) const;

    const memoria::MemoriaStore& store_;
    const MemoryLedger* ledger_;
    const MemoryPipelineConfig& memory_cfg_;
    const MemoryRetrievalConfig& retrieval_cfg_;
    const MemoryRetentionConfig& retention_cfg_;
};

} // namespace simulacrum::agent
