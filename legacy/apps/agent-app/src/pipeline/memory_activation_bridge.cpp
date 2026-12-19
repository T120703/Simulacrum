#include "agent/pipeline/memory_activation_bridge.hpp"

#include <algorithm>
#include <unordered_set>

namespace simulacrum::agent {

bool MemoryActivationBridge::is_available() const {
    return store_.is_open();
}

memory::RelationType MemoryActivationBridge::parse_relation(const std::string& relation) {
    memory::RelationType result{};
    return memory::parse_relation(relation, result) ? result : memory::RelationType::RelatedTo;
}

cognitive::MemoryActivationCandidate MemoryActivationBridge::to_candidate(
        const memory::MemoryRecord& record, double relevance, int hop_depth) const {
    cognitive::MemoryActivationCandidate candidate;
    candidate.id = record.system.memory_id;
    candidate.relevance = relevance;
    candidate.timestamp = std::chrono::system_clock::time_point{
        std::chrono::milliseconds{record.system.updated_at}};
    candidate.tags.push_back(record.system.storage_group);
    candidate.template_id = record.system.template_id;
    candidate.storage_group = record.system.storage_group;
    candidate.layer = record.system.layer == memory::MemoryLayer::Deep ? "deep" : "surface";
    candidate.epistemic = memory::epistemic_name(record.system.epistemic);
    candidate.lifecycle_status = record.system.lifecycle_status;
    candidate.has_conflict = record.system.has_conflict;
    candidate.graph_hop_depth = hop_depth;
    candidate.updated_at_ms = record.system.updated_at;
    if (record.metadata.is_object()) {
        auto meta_flag = [](const memory::Json& metadata, const char* key) -> bool {
            if (!metadata.is_object() || !metadata.contains(key)) return false;
            const auto& value = metadata[key];
            if (value.is_boolean()) return value.get<bool>();
            if (value.is_string()) return value.get<std::string>() == "true";
            return false;
        };
        candidate.scope = record.metadata.value("scope", "topic");
        candidate.domain = record.metadata.value("domain", "");
        candidate.topic_id = record.metadata.value("topic_id", "");
        candidate.is_mandatory = meta_flag(record.metadata, "mandatory") || candidate.storage_group == "instruction";
        candidate.blocks_action = meta_flag(record.metadata, "blocks_action");
        if (record.metadata.contains("applies_to_actions") && record.metadata["applies_to_actions"].is_array()) {
            for (const auto& action : record.metadata["applies_to_actions"])
                if (action.is_string()) candidate.applies_to_actions.push_back(action.get<std::string>());
        }
    }
    if (record.llm_content.is_string()) candidate.content = record.llm_content.get<std::string>();
    else if (record.llm_content.is_object()) {
        for (const char* key : {"text", "summary", "content"}) {
            const auto it = record.llm_content.find(key);
            if (it != record.llm_content.end() && it->is_string()) {
                candidate.content = it->get<std::string>();
                break;
            }
        }
    }
    candidate.rendered_line = store_.render_record(record);
    if (candidate.content.empty()) candidate.content = candidate.rendered_line;
    return candidate;
}

std::vector<cognitive::MemoryActivationCandidate> MemoryActivationBridge::fetch_mandatory(
        const cognitive::CompiledRetrievalPlan& plan) {
    std::vector<cognitive::MemoryActivationCandidate> out;
    if (!is_available()) return out;
    const auto groups = store_.templates().searchable_storage_groups();
    const bool has_instruction_group = std::find(groups.begin(), groups.end(), "instruction") != groups.end();
    memory::MemorySearchQuery query;
    query.top_k = std::max<std::size_t>(16, plan.request.limit);
    query.min_score = 0.0f;
    if (has_instruction_group) query.storage_groups = {"instruction"};
    else query.filters.push_back({"metadata.mandatory", memory::MetadataCondition::Op::Equals, {"true"}});
    const auto& req = plan.request;
    const std::string probe = !req.action_hint.empty() ? req.action_hint
        : (!plan.compiled_query.empty() ? plan.compiled_query
           : (!req.query.empty() ? req.query : "instruksi"));
    if (auto result = store_.search(probe, query); result) {
        out.reserve(result.value.hits.size());
        for (const auto& hit : result.value.hits) {
            auto candidate = to_candidate(hit.record, hit.score);
            candidate.is_mandatory = true;
            out.push_back(std::move(candidate));
        }
    }
    return out;
}

std::vector<cognitive::MemoryActivationCandidate> MemoryActivationBridge::search_semantic(
        const cognitive::CompiledRetrievalPlan& plan, const std::string& query_override) {
    std::vector<cognitive::MemoryActivationCandidate> out;
    if (!is_available()) return out;
    const auto query_text = query_override.empty() ? plan.compiled_query : query_override;
    if (query_text.empty()) return out;
    const auto registered = store_.templates().searchable_storage_groups();
    std::vector<std::string> valid_groups;
    for (const auto& group : plan.target_storage_groups)
        if (std::find(registered.begin(), registered.end(), group) != registered.end()) valid_groups.push_back(group);
    memory::MemorySearchQuery query;
    query.top_k = std::max<std::size_t>(plan.recall.limit * 2, 12);
    query.min_score = 0.15f;
    query.storage_groups = std::move(valid_groups);
    if (auto result = store_.search(query_text, query); result) {
        out.reserve(result.value.hits.size());
        for (const auto& hit : result.value.hits) out.push_back(to_candidate(hit.record, hit.score));
    }
    return out;
}

std::vector<cognitive::MemoryActivationCandidate> MemoryActivationBridge::traverse_associations(
        const cognitive::CompiledRetrievalPlan& plan, const std::vector<std::string>& anchor_ids) {
    std::vector<cognitive::MemoryActivationCandidate> out;
    if (!is_available() || anchor_ids.empty()) return out;
    std::unordered_set<std::string> seen(anchor_ids.begin(), anchor_ids.end());
    memory::GraphQuery query;
    query.direction = memory::TraverseDirection::Both;
    query.max_depth = plan.max_graph_depth;
    query.max_nodes = plan.max_graph_nodes;
    for (const auto& relation : plan.graph_relations) query.relations.push_back(parse_relation(relation));
    if (auto result = store_.traverse(anchor_ids, query); result) {
        for (const auto& node : result.value.nodes) {
            if (!seen.insert(node.record.system.memory_id).second) continue;
            auto candidate = to_candidate(node.record, 0.70, node.depth);
            if (!node.from_memory_id.empty()) candidate.anchor_sources.push_back(node.from_memory_id);
            out.push_back(std::move(candidate));
        }
    }
    if (plan.include_conflicts) {
        for (const auto& anchor : anchor_ids) {
            if (auto conflicts = store_.get_conflicts(anchor); conflicts) {
                for (const auto& node : conflicts.value.nodes) {
                    if (!seen.insert(node.record.system.memory_id).second) continue;
                    auto candidate = to_candidate(node.record, 0.75, 1);
                    candidate.has_conflict = true;
                    candidate.conflict_ids.push_back(anchor);
                    candidate.anchor_sources.push_back(anchor);
                    out.push_back(std::move(candidate));
                }
            }
        }
    }
    return out;
}

std::vector<cognitive::MemoryActivationCandidate> MemoryActivationBridge::fetch_by_ids(
        const std::vector<std::string>& ids) {
    std::vector<cognitive::MemoryActivationCandidate> out;
    if (!store_.is_open()) return out;
    out.reserve(ids.size());
    for (const auto& id : ids) if (auto result = store_.get(id); result)
        out.push_back(to_candidate(result.value, 1.0));
    return out;
}

std::vector<cognitive::MemoryActivationCandidate> MemoryActivationBridge::retrieve(
        const cognitive::RecallOperation& operation, const cognitive::RetrievalPolicy& policy) {
    cognitive::CompiledRetrievalPlan plan;
    plan.recall = operation;
    plan.recall.limit = std::min(policy.max_results, operation.limit);
    plan.request.query = operation.query;
    plan.request.limit = plan.recall.limit;
    plan.compiled_query = operation.query;
    return search_semantic(plan, operation.query);
}

} // namespace simulacrum::agent
