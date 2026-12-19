#pragma once
#include "consilium/intentio/pipeline/intent_pipeline.hpp"
#include "consilium/voluntas/voluntas_engine.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::consilium {
struct TurnInput {
    std::string session_id = "default", correlation_id;
    int64_t now_ms = 0;
    voluntas::IntentionId parent_id = 0;
    intentio::IntentQuery query;
};
struct DispatchedIntention {
    std::string emitted_id;
    voluntas::IntentionId voluntas_id = 0;
    intentio::EmittedKind emitted_kind = intentio::EmittedKind::Goal;
    size_t sequence_order = 0;
    std::vector<voluntas::IntentionId> depends_on;
};
struct DispatchError {
    std::string emitted_id, reason;
};
struct TurnOutcome {
    intentio::PipelineResult intentio_result;
    std::vector<DispatchedIntention> dispatched_intentions;
    std::vector<voluntas::DirectiveResult> directive_results;
    std::vector<DispatchError> dispatch_errors;
    voluntas::AgendaSnapshot voluntas_snapshot;
};
class ConsiliumCoordinator {
public:
    ConsiliumCoordinator(std::shared_ptr<intentio::IntentPipeline>,
                         std::shared_ptr<voluntas::IVoluntasEngine> = nullptr);
    // Pass the same storage_dir used by Memoria. The caller owns the pipeline.
    static ConsiliumCoordinator persistent(std::shared_ptr<intentio::IntentPipeline>,
                                           const std::string& storage_dir);
    static void project_voluntas_state(const voluntas::AgendaSnapshot&, intentio::SystemState&);
    TurnOutcome process_turn(const TurnInput&);
    intentio::IntentPipeline& pipeline() { return *pipeline_; }
    voluntas::IVoluntasEngine& voluntas() { return *voluntas_; }
    const intentio::IntentPipeline& pipeline() const { return *pipeline_; }
    const voluntas::IVoluntasEngine& voluntas() const { return *voluntas_; }
private:
    std::shared_ptr<intentio::IntentPipeline> pipeline_;
    std::shared_ptr<voluntas::IVoluntasEngine> voluntas_;
};
} // namespace simulacrum::consilium
