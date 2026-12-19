#pragma once

#include <nlohmann/json.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::memoria {
using Json = nlohmann::json;
using MetadataMap = std::unordered_map<std::string, std::string>;

enum class MemoryLayer : uint8_t { Surface = 0, Deep = 1 };
inline const char* layer_name(MemoryLayer v) noexcept { return v == MemoryLayer::Deep ? "deep" : "surface"; }
inline bool parse_layer(const std::string& s, MemoryLayer& v) noexcept {
    if (s == "surface") { v = MemoryLayer::Surface; return true; }
    if (s == "deep") { v = MemoryLayer::Deep; return true; }
    return false;
}

enum class ResidencyTier : uint8_t { EphemeralRam = 0, PinnedRam = 1, OnDemand = 2, Cold = 3 };
inline const char* residency_name(ResidencyTier v) noexcept {
    switch (v) { case ResidencyTier::EphemeralRam: return "ephemeral_ram"; case ResidencyTier::PinnedRam: return "pinned_ram";
        case ResidencyTier::OnDemand: return "on_demand"; case ResidencyTier::Cold: return "cold"; }
    return "on_demand";
}
inline bool parse_residency(const std::string& s, ResidencyTier& v) noexcept {
    if (s == "ephemeral_ram") v = ResidencyTier::EphemeralRam;
    else if (s == "pinned_ram") v = ResidencyTier::PinnedRam;
    else if (s == "on_demand") v = ResidencyTier::OnDemand;
    else if (s == "cold") v = ResidencyTier::Cold;
    else return false;
    return true;
}

enum class ActivationMode : uint8_t { Always = 0, Match = 1, Recall = 2, Manual = 3 };
inline const char* activation_mode_name(ActivationMode v) noexcept {
    switch (v) { case ActivationMode::Always: return "always"; case ActivationMode::Match: return "match";
        case ActivationMode::Recall: return "recall"; case ActivationMode::Manual: return "manual"; }
    return "recall";
}
inline bool parse_activation_mode(const std::string& s, ActivationMode& v) noexcept {
    if (s == "always") v = ActivationMode::Always; else if (s == "match") v = ActivationMode::Match;
    else if (s == "recall") v = ActivationMode::Recall; else if (s == "manual") v = ActivationMode::Manual; else return false;
    return true;
}

enum class PolicyEffect : uint8_t { Inform = 0, Require = 1, Block = 2 };
inline const char* policy_effect_name(PolicyEffect v) noexcept {
    switch (v) { case PolicyEffect::Inform: return "inform"; case PolicyEffect::Require: return "require"; case PolicyEffect::Block: return "block"; }
    return "inform";
}
inline bool parse_policy_effect(const std::string& s, PolicyEffect& v) noexcept {
    if (s == "inform") v = PolicyEffect::Inform; else if (s == "require") v = PolicyEffect::Require;
    else if (s == "block") v = PolicyEffect::Block; else return false;
    return true;
}

enum class WriteGuard : uint8_t { Open = 0, Protected = 1, Locked = 2 };
enum class MutationOrigin : uint8_t { User = 0, System = 1, Agent = 2 };
inline const char* write_guard_name(WriteGuard v) noexcept {
    switch (v) { case WriteGuard::Open: return "open"; case WriteGuard::Protected: return "protected"; case WriteGuard::Locked: return "locked"; }
    return "open";
}
inline bool parse_write_guard(const std::string& s, WriteGuard& v) noexcept {
    if (s == "open") v = WriteGuard::Open; else if (s == "protected") v = WriteGuard::Protected;
    else if (s == "locked") v = WriteGuard::Locked; else return false;
    return true;
}
inline const char* mutation_origin_name(MutationOrigin v) noexcept {
    switch (v) { case MutationOrigin::User: return "user"; case MutationOrigin::System: return "system"; case MutationOrigin::Agent: return "agent"; }
    return "user";
}
inline bool can_mutate_with_guard(WriteGuard g, MutationOrigin o) noexcept {
    switch (g) { case WriteGuard::Open: return true; case WriteGuard::Protected: return o != MutationOrigin::Agent;
        case WriteGuard::Locked: return o == MutationOrigin::System; }
    return false;
}

enum class RenderMode : uint8_t { Compact = 0, Full = 1 };
inline const char* render_mode_name(RenderMode v) noexcept { return v == RenderMode::Full ? "full" : "compact"; }

enum class EmbeddingTask : uint8_t { SearchResult = 0, QuestionAnswering, FactChecking, CodeRetrieval, SentenceSimilarity, Clustering, Classification, Custom };
inline const char* embedding_task_name(EmbeddingTask v) noexcept {
    switch (v) { case EmbeddingTask::SearchResult: return "search_result"; case EmbeddingTask::QuestionAnswering: return "question_answering";
        case EmbeddingTask::FactChecking: return "fact_checking"; case EmbeddingTask::CodeRetrieval: return "code_retrieval";
        case EmbeddingTask::SentenceSimilarity: return "sentence_similarity"; case EmbeddingTask::Clustering: return "clustering";
        case EmbeddingTask::Classification: return "classification"; case EmbeddingTask::Custom: return "custom"; }
    return "search_result";
}
inline bool parse_embedding_task(const std::string& s, EmbeddingTask& v) noexcept {
    for (auto t : {EmbeddingTask::SearchResult, EmbeddingTask::QuestionAnswering, EmbeddingTask::FactChecking,
                   EmbeddingTask::CodeRetrieval, EmbeddingTask::SentenceSimilarity, EmbeddingTask::Clustering,
                   EmbeddingTask::Classification, EmbeddingTask::Custom}) {
        if (s == embedding_task_name(t)) { v = t; return true; }
    }
    return false;
}

enum class VectorPrecision : uint8_t { Float32 = 0, Float16 = 1, Int8 = 2 };
enum class DistanceMetric : uint8_t { Cosine = 0, DotProduct = 1, Euclidean = 2 };
enum class FullPolicy : uint8_t { Reject = 0, EvictOldest = 1 };
enum class JournalMode : uint8_t { Truncate = 0, Wal = 1 };
inline const char* vector_precision_name(VectorPrecision v) noexcept {
    switch (v) { case VectorPrecision::Float32: return "float32"; case VectorPrecision::Float16: return "float16"; case VectorPrecision::Int8: return "int8"; }
    return "float16";
}
inline bool parse_vector_precision(const std::string& s, VectorPrecision& v) noexcept {
    if (s == "float32") v = VectorPrecision::Float32; else if (s == "float16") v = VectorPrecision::Float16;
    else if (s == "int8") v = VectorPrecision::Int8; else return false;
    return true;
}
inline const char* distance_metric_name(DistanceMetric v) noexcept {
    switch (v) { case DistanceMetric::Cosine: return "cosine"; case DistanceMetric::DotProduct: return "dot"; case DistanceMetric::Euclidean: return "euclidean"; }
    return "cosine";
}
inline bool parse_distance_metric(const std::string& s, DistanceMetric& v) noexcept {
    if (s == "cosine") v = DistanceMetric::Cosine; else if (s == "dot") v = DistanceMetric::DotProduct;
    else if (s == "euclidean") v = DistanceMetric::Euclidean; else return false;
    return true;
}
inline const char* full_policy_name(FullPolicy v) noexcept { return v == FullPolicy::EvictOldest ? "evict_oldest" : "reject"; }
inline bool parse_full_policy(const std::string& s, FullPolicy& v) noexcept {
    if (s == "reject") v = FullPolicy::Reject; else if (s == "evict_oldest") v = FullPolicy::EvictOldest; else return false;
    return true;
}
inline const char* journal_mode_name(JournalMode v) noexcept { return v == JournalMode::Wal ? "wal" : "truncate"; }
inline bool parse_journal_mode(const std::string& s, JournalMode& v) noexcept {
    if (s == "truncate") v = JournalMode::Truncate; else if (s == "wal") v = JournalMode::Wal; else return false;
    return true;
}

enum class EpistemicLevel : uint8_t { None = 0, Hypothesis = 1, Observation = 2, UserFact = 3 };
inline const char* epistemic_name(EpistemicLevel v) noexcept {
    switch (v) { case EpistemicLevel::None: return "none"; case EpistemicLevel::Hypothesis: return "hypothesis";
        case EpistemicLevel::Observation: return "observation"; case EpistemicLevel::UserFact: return "user_fact"; }
    return "none";
}
inline bool parse_epistemic(const std::string& s, EpistemicLevel& v) noexcept {
    if (s.empty() || s == "none") v = EpistemicLevel::None; else if (s == "hypothesis") v = EpistemicLevel::Hypothesis;
    else if (s == "observation") v = EpistemicLevel::Observation; else if (s == "user_fact") v = EpistemicLevel::UserFact; else return false;
    return true;
}
inline bool can_supersede_epistemic(EpistemicLevel challenger, EpistemicLevel existing) noexcept {
    return !(challenger == EpistemicLevel::Hypothesis && existing == EpistemicLevel::UserFact);
}

enum class RelationType : uint8_t { Supersedes = 1, Contradicts, RelatedTo, DependsOn, Supports, OriginEpisode, SupportedByEpisode, PrevEpisode };
inline uint16_t relation_bit(RelationType r) noexcept { return static_cast<uint16_t>(1u << static_cast<uint8_t>(r)); }
inline const char* relation_name(RelationType v) noexcept {
    switch (v) { case RelationType::Supersedes: return "supersedes"; case RelationType::Contradicts: return "contradicts";
        case RelationType::RelatedTo: return "related_to"; case RelationType::DependsOn: return "depends_on";
        case RelationType::Supports: return "supports"; case RelationType::OriginEpisode: return "origin_episode";
        case RelationType::SupportedByEpisode: return "supported_by_episode"; case RelationType::PrevEpisode: return "prev_episode"; }
    return "unknown";
}
inline bool parse_relation(const std::string& s, RelationType& v) noexcept {
    for (auto r : {RelationType::Supersedes, RelationType::Contradicts, RelationType::RelatedTo, RelationType::DependsOn,
                   RelationType::Supports, RelationType::OriginEpisode, RelationType::SupportedByEpisode, RelationType::PrevEpisode}) {
        if (s == relation_name(r)) { v = r; return true; }
    }
    return false;
}
inline uint16_t relations_to_mask(const std::vector<RelationType>& rels) noexcept {
    if (rels.empty()) return 0xFFFFu;
    uint16_t mask = 0;
    for (auto r : rels) mask = static_cast<uint16_t>(mask | relation_bit(r));
    return mask;
}
enum class TraverseDirection : uint8_t { Outgoing = 0, Incoming = 1, Both = 2 };
inline const char* direction_name(TraverseDirection v) noexcept {
    switch (v) { case TraverseDirection::Outgoing: return "outgoing"; case TraverseDirection::Incoming: return "incoming"; case TraverseDirection::Both: return "both"; }
    return "both";
}
inline bool parse_direction(const std::string& s, TraverseDirection& v) noexcept {
    if (s == "outgoing") v = TraverseDirection::Outgoing; else if (s == "incoming") v = TraverseDirection::Incoming;
    else if (s == "both") v = TraverseDirection::Both; else return false;
    return true;
}

struct SystemFields {
    std::string memory_id; uint32_t node_id = 0; std::string template_id; std::string sector_id;
    MemoryLayer layer = MemoryLayer::Surface; ResidencyTier residency = ResidencyTier::OnDemand;
    bool is_resident_ram = false; std::string lifecycle_status = "active"; int32_t supersede_depth = 0;
    uint64_t record_version = 1; bool has_conflict = false; EpistemicLevel epistemic = EpistemicLevel::None;
    int64_t created_at = 0, updated_at = 0, last_reinforced_at = 0;
    Json to_json() const {
        Json j = {{"memory_id", memory_id}, {"node_id", node_id}, {"template_id", template_id}, {"sector_id", sector_id},
            {"layer", layer_name(layer)}, {"residency", residency_name(residency)}, {"is_resident_ram", is_resident_ram},
            {"lifecycle_status", lifecycle_status}, {"supersede_depth", supersede_depth}, {"record_version", record_version},
            {"has_conflict", has_conflict}, {"created_at", created_at}, {"updated_at", updated_at}, {"last_reinforced_at", last_reinforced_at}};
        j["epistemic"] = epistemic == EpistemicLevel::None ? Json(nullptr) : Json(epistemic_name(epistemic));
        return j;
    }
};
struct MemoryRecord {
    SystemFields system; Json metadata = Json::object(); Json llm_content = Json::object();
    Json to_json() const { return {{"system", system.to_json()}, {"metadata", metadata.is_object() ? metadata : Json::object()},
        {"llm_content", llm_content.is_object() ? llm_content : Json::object()}}; }
    Json llm_view() const { return llm_content.is_object() ? llm_content : Json::object(); }
};
struct MemoryLocation {
    std::string memory_id; uint32_t node_id = 0; std::string template_id, sector_id, topic_id;
    MemoryLayer layer = MemoryLayer::Surface; ResidencyTier residency = ResidencyTier::OnDemand;
    bool searchable = true, is_pinned = false; std::string lifecycle_status = "active"; int32_t supersede_depth = 0;
    uint64_t record_version = 1; bool has_conflict = false; EpistemicLevel epistemic = EpistemicLevel::None; int64_t updated_at = 0;
    Json to_json() const {
        Json j = {{"memory_id", memory_id}, {"node_id", node_id}, {"template_id", template_id}, {"sector_id", sector_id},
            {"topic_id", topic_id}, {"layer", layer_name(layer)}, {"residency", residency_name(residency)}, {"searchable", searchable},
            {"is_pinned", is_pinned}, {"lifecycle_status", lifecycle_status}, {"supersede_depth", supersede_depth},
            {"record_version", record_version}, {"has_conflict", has_conflict}, {"updated_at", updated_at}};
        j["epistemic"] = epistemic == EpistemicLevel::None ? Json(nullptr) : Json(epistemic_name(epistemic)); return j;
    }
};
struct MemoryLink {
    std::string source_id, target_id; RelationType relation = RelationType::RelatedTo;
    std::string origin_episode_id; int64_t created_at = 0;
    Json to_json() const { return {{"source_id", source_id}, {"target_id", target_id}, {"relation", relation_name(relation)},
        {"origin_episode_id", origin_episode_id}, {"created_at", created_at}}; }
};
enum class EventKind : uint8_t { Added = 0, Overwritten, Superseded, Archived, Removed, Linked, Unlinked, IndexRebuilt, SectorPinChanged };
inline const char* event_kind_name(EventKind v) noexcept {
    switch (v) { case EventKind::Added: return "added"; case EventKind::Overwritten: return "overwritten"; case EventKind::Superseded: return "superseded";
        case EventKind::Archived: return "archived"; case EventKind::Removed: return "removed"; case EventKind::Linked: return "linked";
        case EventKind::Unlinked: return "unlinked"; case EventKind::IndexRebuilt: return "index_rebuilt"; case EventKind::SectorPinChanged: return "sector_pin_changed"; }
    return "unknown";
}
struct ChangeEvent {
    EventKind kind = EventKind::Added; std::string memory_id, related_id, sector_id, template_id, topic_id, lifecycle_status;
    uint64_t store_revision = 0; int64_t timestamp_ms = 0;
    Json to_json() const { return {{"kind", event_kind_name(kind)}, {"memory_id", memory_id}, {"related_id", related_id},
        {"sector_id", sector_id}, {"template_id", template_id}, {"topic_id", topic_id}, {"lifecycle_status", lifecycle_status},
        {"store_revision", store_revision}, {"timestamp_ms", timestamp_ms}}; }
};
struct MemoriaStats {
    size_t total_records=0, active_surface_count=0, active_deep_count=0, superseded_count=0, archived_count=0;
    size_t total_graph_edges=0, total_csr_chunks=0, pinned_records_count=0, pinned_ram_bytes=0, pinned_ram_budget_bytes=0;
    size_t ephemeral_records_count=0, ephemeral_ram_bytes=0, search_index_ram_bytes=0, locked_ram_bytes=0;
    uint64_t store_revision=0; bool read_only_mode=false, lexical_only_mode=false;
    std::vector<std::string> pinned_sectors; std::unordered_map<std::string, size_t> count_by_sector;
    Json to_json() const { return {{"total_records", total_records}, {"active_surface_count", active_surface_count}, {"active_deep_count", active_deep_count},
        {"superseded_count", superseded_count}, {"archived_count", archived_count}, {"total_graph_edges", total_graph_edges},
        {"total_csr_chunks", total_csr_chunks}, {"pinned_records_count", pinned_records_count}, {"pinned_ram_bytes", pinned_ram_bytes},
        {"pinned_ram_budget_bytes", pinned_ram_budget_bytes}, {"ephemeral_records_count", ephemeral_records_count},
        {"ephemeral_ram_bytes", ephemeral_ram_bytes}, {"search_index_ram_bytes", search_index_ram_bytes}, {"locked_ram_bytes", locked_ram_bytes},
        {"store_revision", store_revision}, {"read_only_mode", read_only_mode}, {"lexical_only_mode", lexical_only_mode},
        {"pinned_sectors", pinned_sectors}, {"count_by_sector", count_by_sector}}; }
};
} // namespace simulacrum::memoria
