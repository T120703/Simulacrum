#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::memory {

using Json = nlohmann::json;

// =============================================================================
// ENUM INTI LAM v2
// =============================================================================

enum class MemoryLayer : uint8_t {
    Surface = 0, // AtomicMemory (dipindai Proaktif Dangkal bila active)
    Deep    = 1  // Episode / Dokumen / Rantai dalam (hanya via ID / asosiasi)
};

inline const char* layer_name(MemoryLayer l) {
    return l == MemoryLayer::Deep ? "deep" : "surface";
}

inline bool parse_layer(const std::string& s, MemoryLayer& out) {
    if (s == "surface") { out = MemoryLayer::Surface; return true; }
    if (s == "deep")    { out = MemoryLayer::Deep;    return true; }
    return false;
}

enum class EpistemicLevel : uint8_t {
    None        = 0, // Untuk layer non-epistemik (mis. Episode)
    Hypothesis  = 1,
    Observation = 2,
    UserFact    = 3
};

inline const char* epistemic_name(EpistemicLevel e) {
    switch (e) {
        case EpistemicLevel::UserFact:    return "user_fact";
        case EpistemicLevel::Observation: return "observation";
        case EpistemicLevel::Hypothesis:  return "hypothesis";
        case EpistemicLevel::None:        return "none";
    }
    return "none";
}

inline bool parse_epistemic(const std::string& s, EpistemicLevel& out) {
    if (s == "user_fact")   { out = EpistemicLevel::UserFact;    return true; }
    if (s == "observation") { out = EpistemicLevel::Observation; return true; }
    if (s == "hypothesis")  { out = EpistemicLevel::Hypothesis;  return true; }
    if (s == "none" || s.empty()) { out = EpistemicLevel::None;  return true; }
    return false;
}

// Aturan Pengaman Epistemik LAM v2 Bab 4:
// hypothesis dilarang meng-supersede user_fact.
inline bool can_supersede_epistemic(EpistemicLevel challenger, EpistemicLevel existing) {
    if (challenger == EpistemicLevel::Hypothesis && existing == EpistemicLevel::UserFact) {
        return false;
    }
    return true;
}

enum class RelationType : uint8_t {
    Supersedes         = 1,
    Contradicts        = 2,
    RelatedTo          = 3,
    DependsOn          = 4,
    Supports           = 5,
    OriginEpisode      = 6,
    SupportedByEpisode = 7,
    PrevEpisode        = 8
};

inline uint16_t relation_bit(RelationType r) noexcept {
    return static_cast<uint16_t>(1u << static_cast<uint8_t>(r));
}

inline const char* relation_name(RelationType r) {
    switch (r) {
        case RelationType::Supersedes:         return "supersedes";
        case RelationType::Contradicts:        return "contradicts";
        case RelationType::RelatedTo:          return "related_to";
        case RelationType::DependsOn:          return "depends_on";
        case RelationType::Supports:           return "supports";
        case RelationType::OriginEpisode:      return "origin_episode";
        case RelationType::SupportedByEpisode: return "supported_by_episode";
        case RelationType::PrevEpisode:        return "prev_episode";
    }
    return "unknown";
}

inline bool parse_relation(const std::string& s, RelationType& out) {
    if (s == "supersedes")           { out = RelationType::Supersedes;         return true; }
    if (s == "contradicts")          { out = RelationType::Contradicts;        return true; }
    if (s == "related_to")           { out = RelationType::RelatedTo;          return true; }
    if (s == "depends_on")           { out = RelationType::DependsOn;          return true; }
    if (s == "supports")             { out = RelationType::Supports;           return true; }
    if (s == "origin_episode")       { out = RelationType::OriginEpisode;      return true; }
    if (s == "supported_by_episode") { out = RelationType::SupportedByEpisode; return true; }
    if (s == "prev_episode")         { out = RelationType::PrevEpisode;        return true; }
    return false;
}

inline uint16_t relations_to_mask(const std::vector<RelationType>& rels) noexcept {
    if (rels.empty()) return 0xFFFFu; // kosong = terima semua relasi
    uint16_t mask = 0;
    for (auto r : rels) mask |= relation_bit(r);
    return mask;
}

enum class TraverseDirection : uint8_t {
    Outgoing = 0,
    Incoming = 1,
    Both     = 2
};

inline const char* direction_name(TraverseDirection d) {
    switch (d) {
        case TraverseDirection::Outgoing: return "outgoing";
        case TraverseDirection::Incoming: return "incoming";
        case TraverseDirection::Both:     return "both";
    }
    return "both";
}

// =============================================================================
// ZONA SYSTEM (100% TERKUNCI & DIKELOLA OLEH ENGINE)
// =============================================================================

struct SystemFields {
    std::string    memory_id;
    uint32_t       node_id            = 0;
    std::string    template_id;
    std::string    storage_group;
    MemoryLayer    layer              = MemoryLayer::Surface;
    std::string    lifecycle_status   = "active";
    int32_t        supersede_depth    = 0;
    bool           has_conflict       = false;
    EpistemicLevel epistemic          = EpistemicLevel::None;
    int64_t        created_at         = 0;
    int64_t        updated_at         = 0;
    int64_t        last_reinforced_at = 0;

    Json to_json() const {
        Json j = {
            {"memory_id",          memory_id},
            {"node_id",            node_id},
            {"template_id",        template_id},
            {"storage_group",      storage_group},
            {"layer",              layer_name(layer)},
            {"lifecycle_status",   lifecycle_status},
            {"supersede_depth",    supersede_depth},
            {"has_conflict",       has_conflict},
            {"created_at",         created_at},
            {"updated_at",         updated_at},
            {"last_reinforced_at", last_reinforced_at}
        };
        if (epistemic == EpistemicLevel::None) j["epistemic"] = nullptr;
        else j["epistemic"] = epistemic_name(epistemic);
        return j;
    }
};

// =============================================================================
// MEMORY RECORD — FORMAT PENUH 3 ZONA (SYSTEM / METADATA / LLM_CONTENT)
// =============================================================================

struct MemoryRecord {
    SystemFields system;
    Json         metadata    = Json::object();
    Json         llm_content = Json::object();

    Json to_json() const {
        return Json{
            {"system",      system.to_json()},
            {"metadata",    metadata.is_object() ? metadata : Json::object()},
            {"llm_content", llm_content.is_object() ? llm_content : Json::object()}
        };
    }

    // Input bersih saat caller ingin memisahkan konten khusus untuk LLM
    Json llm_view() const {
        return llm_content.is_object() ? llm_content : Json::object();
    }
};

// =============================================================================
// INDEKS LOKASI & RELASI GRAF
// =============================================================================

struct MemoryLocation {
    std::string    memory_id;
    uint32_t       node_id          = 0;
    std::string    template_id;
    std::string    storage_group;
    MemoryLayer    layer            = MemoryLayer::Surface;
    bool           searchable       = true;
    std::string    lifecycle_status = "active";
    int32_t        supersede_depth  = 0;
    bool           has_conflict     = false;
    EpistemicLevel epistemic        = EpistemicLevel::None;
    int64_t        updated_at       = 0;

    Json to_json() const {
        Json j = {
            {"memory_id",        memory_id},
            {"node_id",          node_id},
            {"template_id",      template_id},
            {"storage_group",    storage_group},
            {"layer",            layer_name(layer)},
            {"searchable",       searchable},
            {"lifecycle_status", lifecycle_status},
            {"supersede_depth",  supersede_depth},
            {"has_conflict",     has_conflict},
            {"updated_at",       updated_at}
        };
        if (epistemic == EpistemicLevel::None) j["epistemic"] = nullptr;
        else j["epistemic"] = epistemic_name(epistemic);
        return j;
    }
};

struct MemoryLink {
    std::string  source_id;
    std::string  target_id;
    RelationType relation = RelationType::RelatedTo;
    std::string  origin_episode_id;
    int64_t      created_at = 0;

    Json to_json() const {
        return Json{
            {"source_id",         source_id},
            {"target_id",         target_id},
            {"relation",          relation_name(relation)},
            {"origin_episode_id", origin_episode_id},
            {"created_at",        created_at}
        };
    }
};

// =============================================================================
// PENCARIAN & ANCHOR-SCOPED SEARCH
// =============================================================================

struct MetadataCondition {
    enum class Op : uint8_t { Equals, NotEquals, In };
    std::string              key; // mis. "metadata.scope", "metadata.topic_id", atau "epistemic"
    Op                       op = Op::Equals;
    std::vector<std::string> values;
};

struct AnchorScope {
    std::vector<std::string>  anchor_ids;
    std::vector<RelationType> relations; // kosong = semua relasi
    TraverseDirection         direction                = TraverseDirection::Both;
    int                       max_hops                 = 1;
    size_t                    max_candidates           = 64;
    bool                      include_anchors          = false;
    bool                      allow_non_active         = false;
    bool                      fallback_embed_unindexed = false;

    bool active() const noexcept { return !anchor_ids.empty(); }
};

struct AnchorTrace {
    std::string  anchor_id;
    int          hop_depth = 0;
    RelationType via_relation = RelationType::RelatedTo;
    std::string  from_memory_id;

    Json to_json() const {
        return Json{
            {"anchor_id",      anchor_id},
            {"hop_depth",      hop_depth},
            {"via_relation",   relation_name(via_relation)},
            {"from_memory_id", from_memory_id}
        };
    }
};

struct MemorySearchQuery {
    size_t                         top_k           = 8;
    float                          min_score       = -1e9f;
    std::vector<std::string>       storage_groups; // kosong = semua grup searchable
    std::vector<std::string>       template_ids;   // kosong = semua template
    std::vector<MetadataCondition> filters;
    AnchorScope                    anchor_scope;   // kosong = global; terisi = terbatas asosiasi anchor
};

struct SearchHit {
    float                      score = 0.0f;
    std::string                storage_group;
    std::optional<AnchorTrace> anchor_trace;
    MemoryRecord               record;

    Json to_json() const {
        Json j = {
            {"score",         score},
            {"storage_group", storage_group},
            {"record",        record.to_json()}
        };
        if (anchor_trace.has_value()) {
            j["anchor_trace"] = anchor_trace->to_json();
        }
        return j;
    }
};

struct MemorySearchResult {
    size_t                   total_scanned        = 0;
    std::vector<std::string> searched_groups;
    bool                     anchor_scope_applied = false;
    std::vector<std::string> anchor_ids;
    double                   elapsed_ms           = 0.0;
    std::vector<SearchHit>   hits;

    Json to_json() const {
        Json hits_arr = Json::array();
        for (const auto& h : hits) hits_arr.push_back(h.to_json());
        return Json{
            {"total_scanned",        total_scanned},
            {"searched_groups",      searched_groups},
            {"anchor_scope_applied", anchor_scope_applied},
            {"anchor_ids",           anchor_ids},
            {"elapsed_ms",           elapsed_ms},
            {"hits",                 std::move(hits_arr)}
        };
    }
};

// =============================================================================
// GRAF TRAVERSAL & MUTASI PENUH
// =============================================================================

struct GraphQuery {
    std::vector<RelationType> relations; // kosong = semua relasi
    TraverseDirection         direction       = TraverseDirection::Both;
    int                       max_depth       = 2;
    size_t                    max_nodes       = 32;
    bool                      include_start   = false;
    bool                      include_archived = false;
};

struct GraphNodeHit {
    int          depth = 0;
    RelationType via_relation = RelationType::RelatedTo;
    std::string  from_memory_id;
    MemoryRecord record;

    Json to_json() const {
        return Json{
            {"depth",          depth},
            {"via_relation",   relation_name(via_relation)},
            {"from_memory_id", from_memory_id},
            {"record",         record.to_json()}
        };
    }
};

struct GraphTraverseResult {
    std::vector<std::string>  start_ids;
    double                    elapsed_ms = 0.0;
    std::vector<GraphNodeHit> nodes;
    std::vector<MemoryLink>   edges;

    Json to_json() const {
        Json nodes_arr = Json::array();
        for (const auto& n : nodes) nodes_arr.push_back(n.to_json());
        Json edges_arr = Json::array();
        for (const auto& e : edges) edges_arr.push_back(e.to_json());
        return Json{
            {"start_ids",  start_ids},
            {"elapsed_ms", elapsed_ms},
            {"nodes",      std::move(nodes_arr)},
            {"edges",      std::move(edges_arr)}
        };
    }
};

struct SupersedeResult {
    MemoryRecord             new_record;
    MemoryRecord             superseded_record;
    MemoryLink               created_edge;
    std::vector<std::string> auto_archived_ids;
    std::vector<std::string> archived_episode_ids;

    Json to_json() const {
        return Json{
            {"new_record",           new_record.to_json()},
            {"superseded_record",    superseded_record.to_json()},
            {"created_edge",         created_edge.to_json()},
            {"auto_archived_ids",    auto_archived_ids},
            {"archived_episode_ids", archived_episode_ids}
        };
    }
};

struct DeleteResult {
    std::string              memory_id;
    std::string              storage_group;
    std::string              previous_status;
    std::string              new_status; // "archived" / "archived_cold" / "deleted"
    size_t                   removed_edges_count = 0;
    std::vector<std::string> archived_episode_ids;

    Json to_json() const {
        return Json{
            {"memory_id",            memory_id},
            {"storage_group",        storage_group},
            {"previous_status",      previous_status},
            {"new_status",           new_status},
            {"removed_edges_count",  removed_edges_count},
            {"archived_episode_ids", archived_episode_ids}
        };
    }
};

struct MemoryStats {
    size_t total_records         = 0;
    size_t active_surface_count  = 0;
    size_t active_deep_count     = 0;
    size_t superseded_count      = 0;
    size_t archived_count        = 0;
    size_t total_graph_edges     = 0;
    size_t total_csr_chunks      = 0;
    size_t search_index_ram_bytes = 0;
    bool   read_only_mode        = false;
    std::unordered_map<std::string, size_t> count_by_group;

    Json to_json() const {
        return Json{
            {"total_records",          total_records},
            {"active_surface_count",   active_surface_count},
            {"active_deep_count",      active_deep_count},
            {"superseded_count",       superseded_count},
            {"archived_count",         archived_count},
            {"total_graph_edges",      total_graph_edges},
            {"total_csr_chunks",       total_csr_chunks},
            {"search_index_ram_bytes", search_index_ram_bytes},
            {"read_only_mode",         read_only_mode},
            {"count_by_group",         count_by_group}
        };
    }
};

} // namespace simulacrum::memory
