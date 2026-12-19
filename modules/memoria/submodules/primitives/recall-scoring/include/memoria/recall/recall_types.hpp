#pragma once

#include "memoria/common/core_types.hpp"

#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::memoria {

enum class RecallProfile : uint8_t { Conversational, TaskPlanning, ActionPreflight, FactVerification, DeepHistory, Consolidation, Custom };
enum class RecallChannel : uint8_t { PinnedAlways, TriggerMatch, HybridSearch, GraphAssociation, ById };
enum class GroundingStatus : uint8_t { Grounded, Empty, Insufficient, HypothesisOnly, ConflictDetected, BlockedByPolicy };
const char* recall_profile_name(RecallProfile) noexcept;
const char* recall_channel_name(RecallChannel) noexcept;
const char* grounding_status_name(GroundingStatus) noexcept;

struct AnchorTrace {
    std::string anchor_id;
    uint32_t hop_depth = 0;
    RelationType via_relation = RelationType::RelatedTo;
    std::string from_memory_id;
    Json to_json() const;
};
struct RecallConfig {
    float semantic_baseline_floor = 0.0f;
    bool use_adaptive_baseline = true;
    float lexical_weight = 0.25f, identifier_bonus = 0.15f, identifier_mismatch_penalty = 0.55f;
    float contextual_weight = 0.04f, difficulty_weight = 0.04f, graph_weight = 0.08f, recency_weight = 0.04f;
    float graph_hop_decay = 0.72f, rerank_blend_weight = 0.75f, min_semantic_gate = 0.35f;
    float relative_dropoff_margin = 0.09f;
    size_t default_max_hits = 8, default_token_budget = 600;
    float min_grounding_score = 0.42f, min_identifier_coverage = 0.5f, min_peak_separation = 0.04f;
    float reranker_grounding_min = 0.55f, ambiguous_low = 0.32f, ambiguous_high = 0.58f;
    size_t max_rerank_candidates = 8, max_cached_frames = 32;
    static RecallConfig from_json(const Json&);
    Json to_json() const;
};
struct RecallRequest {
    RecallProfile profile = RecallProfile::Conversational;
    std::string query_text;
    std::vector<float> query_vector;
    std::optional<EmbeddingTask> search_task;
    std::string custom_instruction, topic_id;
    std::vector<std::string> context_tags, trigger_keys, anchor_ids, pin_ids, sectors, template_ids;
    bool include_pinned_always = false, include_triggers = true, allow_graph_expansion = true;
    bool allow_iterative_fallback = true, include_non_active = false, include_diagnostics = true;
    RenderMode render_mode = RenderMode::Compact;
    uint32_t max_graph_hops = 1;
    size_t max_hits = 0, token_budget = 0;
    float task_difficulty = 0.5f;
};
struct CompiledRecallPlan {
    RecallProfile profile = RecallProfile::Conversational;
    EmbeddingTask embedding_task = EmbeddingTask::SearchResult;
    std::string custom_instruction, normalized_query, request_signature;
    bool run_pinned_always = false, run_triggers = false, run_hybrid_search = false;
    bool run_graph_expand = false, run_by_id = false, mandatory_only = false;
    uint32_t max_graph_hops = 1;
    size_t max_hits = 0, token_budget = 0;
};
struct RecallCandidateInput {
    RecallChannel channel = RecallChannel::HybridSearch;
    MemoryRecord record;
    PolicyEffect effect = PolicyEffect::Inform;
    int32_t priority = 50;
    std::string topic_id;
    std::vector<std::string> trigger_keys, conflict_with_ids;
    std::string superseded_by_id;
    std::optional<AnchorTrace> anchor_trace;
    std::string rendered_line;
    size_t estimated_tokens = 0;
    float semantic_raw = 0, lexical_norm = 0, identifier_coverage = 1;
    float seed_semantic_cal = 0;
    bool has_rerank = false;
    float rerank_score = 0;
    float contextual = 0, difficulty = 0, graph = 0, recency = 0;
};
struct SignalBreakdown {
    float semantic_raw = 0, semantic_cal = 0, lexical = 0, identifier_coverage = 0;
    float contextual = 0, difficulty = 0, graph = 0, recency = 0, rerank = 0;
    bool has_rerank = false;
    float final_score = 0;
    Json to_json() const;
};
struct RecallHit {
    RecallChannel channel = RecallChannel::HybridSearch;
    float score = 0;
    SignalBreakdown signals;
    PolicyEffect effect = PolicyEffect::Inform;
    bool is_mandatory = false, blocks_action = false;
    std::vector<std::string> trigger_keys, conflict_with_ids;
    std::string superseded_by_id;
    std::optional<AnchorTrace> anchor_trace;
    std::string rendered_line;
    size_t estimated_tokens = 0;
    MemoryRecord record;
    Json to_json() const;
};
struct PrunedCandidateInfo {
    std::string memory_id;
    float score = 0, semantic_raw = 0, identifier_coverage = 0;
    std::string reason;
    Json to_json() const;
};
struct GroundingReport {
    GroundingStatus status = GroundingStatus::Empty;
    std::string reason;
    std::vector<std::string> blocking_ids, conflict_ids;
    bool has_verified_evidence = false, has_hypothesis_only = false;
    Json to_json() const;
};
struct RecallTelemetry {
    EmbeddingTask query_task = EmbeddingTask::SearchResult;
    std::string compiled_query;
    std::vector<std::string> extracted_identifiers, oov_identifiers;
    size_t background_count = 0;
    float top_semantic_raw = 0, top_semantic_cal = 0, background_median = 0, background_stddev = 0;
    float peak_separation = 0;
    size_t total_tokens_used = 0;
    bool reranker_invoked = false, iterative_used = false, frame_cache_hit = false, lexical_only_mode = false;
    uint64_t elapsed_ms = 0;
    std::vector<PrunedCandidateInfo> pruned_candidates;
    Json to_json() const;
};
struct RecallResult {
    std::vector<RecallHit> hits;
    GroundingReport grounding;
    RecallTelemetry telemetry;
    std::string render_block(const std::string& separator = "\n") const;
    Json to_json() const;
};
struct RecallFrame {
    std::string scope_key, request_signature;
    uint64_t store_revision = 0;
    std::string topic_id;
    std::unordered_map<std::string, uint64_t> version_stamps;
    std::vector<float> cached_query_vector;
    RecallResult result;
    bool stale = false;
};
struct ScoringContext {
    std::string target_topic_id;
    bool query_has_identifiers = false, lexical_only_mode = false;
    size_t background_count = 0;
    float background_median = 0, background_stddev = 0, task_difficulty = 0.5f;
    int64_t now_ms = 0;
    size_t max_hits = 0, token_budget = 0;
};
struct ScoringOutput {
    std::vector<RecallHit> selected_hits;
    std::vector<PrunedCandidateInfo> pruned_candidates;
    float top_semantic_raw = 0, top_semantic_cal = 0;
    size_t total_tokens_used = 0;
};
struct GroundingInput {
    const std::vector<RecallHit>* hits = nullptr;
    const std::vector<std::string>* extracted_identifiers = nullptr;
    const std::vector<std::string>* oov_identifiers = nullptr;
    size_t background_count = 0;
    float background_median = 0, top_semantic_raw = 0, top_semantic_cal = 0;
    bool lexical_only_mode = false, mandatory_only_query = false;
};

} // namespace simulacrum::memoria
