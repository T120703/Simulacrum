#pragma once

#include "memoria/common/core_types.hpp"
#include "memoria/recall/recall_types.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace simulacrum::memoria {

using EventCallback = std::function<void(const ChangeEvent&)>;

struct MetadataCondition {
    enum class Op : uint8_t { Equals, NotEquals, In };
    std::string key;
    Op op = Op::Equals;
    std::vector<std::string> values;
};

struct AnchorScope {
    std::vector<std::string> anchor_ids;
    std::vector<RelationType> relations;
    TraverseDirection direction = TraverseDirection::Both;
    int max_hops = 1;
    size_t max_candidates = 64;
    bool include_anchors = false;
    bool allow_non_active = false;
    bool fallback_embed_unindexed = false;
    bool active() const noexcept { return !anchor_ids.empty(); }
};

struct SearchQuery {
    size_t top_k = 8;
    float min_score = -1e9f;
    EmbeddingTask task = EmbeddingTask::SearchResult;
    std::string custom_instruction;
    std::vector<std::string> sectors;
    std::vector<std::string> template_ids;
    std::vector<MetadataCondition> filters;
    AnchorScope anchor_scope;
    bool use_reranker = true;
    bool allow_lexical_fallback = true; // Preserve the existing default for direct callers.
    bool lexical_only = false;
    bool merge_lexical = false;
};

struct SearchHit {
    float score = 0.0f;
    std::string sector_id;
    std::optional<AnchorTrace> anchor_trace;
    MemoryRecord record;
    Json to_json() const {
        Json j = {{"score", score}, {"sector_id", sector_id}, {"record", record.to_json()}};
        if (anchor_trace) j["anchor_trace"] = anchor_trace->to_json();
        return j;
    }
};

struct SearchResult {
    size_t total_scanned = 0;
    std::vector<std::string> searched_sectors;
    bool anchor_scope_applied = false;
    std::vector<std::string> anchor_ids;
    bool lexical_only_mode = false;
    double elapsed_ms = 0.0;
    std::vector<SearchHit> hits;
    Json to_json() const {
        Json arr = Json::array();
        for (const auto& h : hits) arr.push_back(h.to_json());
        return Json{{"total_scanned", total_scanned}, {"searched_sectors", searched_sectors},
                    {"anchor_scope_applied", anchor_scope_applied}, {"anchor_ids", anchor_ids},
                    {"lexical_only_mode", lexical_only_mode}, {"elapsed_ms", elapsed_ms}, {"hits", std::move(arr)}};
    }
};

struct GraphQuery {
    std::vector<RelationType> relations;
    TraverseDirection direction = TraverseDirection::Both;
    int max_depth = 2;
    size_t max_nodes = 32;
    bool include_start = false;
    bool include_archived = false;
};

struct GraphNodeHit {
    int depth = 0;
    RelationType via_relation = RelationType::RelatedTo;
    std::string from_memory_id;
    MemoryRecord record;
    Json to_json() const {
        return Json{{"depth", depth}, {"via_relation", relation_name(via_relation)},
                    {"from_memory_id", from_memory_id}, {"record", record.to_json()}};
    }
};

struct GraphTraverseResult {
    std::vector<std::string> start_ids;
    double elapsed_ms = 0.0;
    std::vector<GraphNodeHit> nodes;
    std::vector<MemoryLink> edges;
    Json to_json() const {
        Json nodes_arr = Json::array();
        for (const auto& n : nodes) nodes_arr.push_back(n.to_json());
        Json edges_arr = Json::array();
        for (const auto& e : edges) edges_arr.push_back(e.to_json());
        return Json{{"start_ids", start_ids}, {"elapsed_ms", elapsed_ms},
                    {"nodes", std::move(nodes_arr)}, {"edges", std::move(edges_arr)}};
    }
};

struct SupersedeResult {
    MemoryRecord new_record;
    MemoryRecord superseded_record;
    MemoryLink created_edge;
    std::vector<std::string> auto_archived_ids;
    std::vector<std::string> archived_episode_ids;
    Json to_json() const {
        return Json{{"new_record", new_record.to_json()}, {"superseded_record", superseded_record.to_json()},
                    {"created_edge", created_edge.to_json()}, {"auto_archived_ids", auto_archived_ids},
                    {"archived_episode_ids", archived_episode_ids}};
    }
};

struct DeleteResult {
    std::string memory_id;
    std::string sector_id;
    std::string previous_status;
    std::string new_status;
    size_t removed_edges_count = 0;
    std::vector<std::string> archived_episode_ids;
    Json to_json() const {
        return Json{{"memory_id", memory_id}, {"sector_id", sector_id}, {"previous_status", previous_status},
                    {"new_status", new_status}, {"removed_edges_count", removed_edges_count},
                    {"archived_episode_ids", archived_episode_ids}};
    }
};

struct EpisodeQueueEntry {
    std::string episode_id;
    std::string session_id;
    uint64_t from_turn = 0;
    uint64_t to_turn = 0;
    int64_t created_at_ms = 0;
    std::string state = "unassociated"; // "unassociated", "associated", "archived"
};

} // namespace simulacrum::memoria
