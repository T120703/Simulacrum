#pragma once

#include "cognitive/memory_activation/memory_activation.hpp"
#include "memory/memory_store.hpp"

namespace simulacrum::agent {

class MemoryActivationBridge final : public cognitive::IMemoryActivationBackend {
public:
    explicit MemoryActivationBridge(memory::MemoryStore& store) : store_(store) {}

    bool is_available() const override;
    std::vector<cognitive::MemoryActivationCandidate> fetch_mandatory(
        const cognitive::CompiledRetrievalPlan& plan) override;
    std::vector<cognitive::MemoryActivationCandidate> search_semantic(
        const cognitive::CompiledRetrievalPlan& plan,
        const std::string& query_override = "") override;
    std::vector<cognitive::MemoryActivationCandidate> traverse_associations(
        const cognitive::CompiledRetrievalPlan& plan,
        const std::vector<std::string>& anchor_ids) override;
    std::vector<cognitive::MemoryActivationCandidate> fetch_by_ids(
        const std::vector<std::string>& ids) override;
    std::vector<cognitive::MemoryActivationCandidate> retrieve(
        const cognitive::RecallOperation& operation,
        const cognitive::RetrievalPolicy& policy) override;

private:
    cognitive::MemoryActivationCandidate to_candidate(
        const memory::MemoryRecord& record, double relevance, int hop_depth = 0) const;
    static memory::RelationType parse_relation(const std::string& relation);

    memory::MemoryStore& store_;
};

} // namespace simulacrum::agent
