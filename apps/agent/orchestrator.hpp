#pragma once
#include "agent_roles.hpp"
#include "consilium/voluntas/voluntas_engine.hpp"
#include "machina/request.hpp"
#include "memoria/memoria.hpp"
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace simulacrum::agent {

// Level 0 pointer passed to Orchestrator so it can route without loading raw text.
struct EvidenceRef {
    std::string ref_id;
    std::string tier;                  // "history" | "episode" | "atomic"
    float score = 0.0f;
    std::string epistemic = "user_fact";
    std::string visibility = "public"; // "public" | "private"
};

struct OrchestrationRequest {
    std::string session_id;
    std::string turn_event;
    uint64_t turn_revision = 0;
    std::string correlation_id;
    std::string input;
    std::string goal;
    std::string reason;
    std::vector<std::string> ref_ids;
    std::vector<EvidenceRef> pointers;
    bool background = false;
};

struct WorkerFact {
    std::string text;
    std::string source_tier;
    std::string ref_id;
    std::string epistemic = "user_fact";
    std::string visibility = "public";
};

struct WorkerTask {
    consilium::voluntas::IntentionId voluntas_id = 0;
    consilium::voluntas::IntentionId parent_id = 0;
    std::string worker_type;
    std::string brief;
    std::vector<std::string> ref_ids;
    std::vector<consilium::voluntas::IntentionId> depends_on;
    std::string correlation_id;
};

struct WorkerResult {
    consilium::voluntas::IntentionId voluntas_id = 0;
    std::string worker_type;
    std::string status = "ok"; // "ok" | "empty" | "blocked" | "cancelled" | "error"
    std::string summary;
    std::vector<WorkerFact> facts;
    std::vector<std::string> evidence_ids;
    memoria::Json proposals = memoria::Json::array();
    std::string diagnostics;
};

struct PlanStep {
    std::string id;
    std::string title;
    std::string worker_type;
    std::string status = "pending"; // "pending" | "in_progress" | "done" | "failed" | "skipped"
    std::string output_ref;
    consilium::voluntas::IntentionId child_voluntas_id = 0;
};

struct OrchestratorReport {
    std::string status = "ok"; // "ok" | "empty" | "blocked" | "cancelled" | "error"
    std::string conclusion;
    std::string grounding_status = "grounded"; // "grounded" | "empty" | "uncertain"
    std::vector<WorkerFact> verified_evidence;
    std::vector<std::string> evidence_ids;
    std::vector<std::string> open_gaps;
    std::vector<PlanStep> plan;
    memoria::Json proposals = memoria::Json::array();
    consilium::voluntas::IntentionId parent_voluntas_id = 0;
    std::vector<consilium::voluntas::IntentionId> child_voluntas_ids;

    memoria::Json to_json() const;
};

// Filter WorkerResult facts for public Speaker consumption (rejects hypothesis & private).
std::vector<WorkerFact> filter_verified_public_facts(const std::vector<WorkerFact>& facts);

class Conversation;

class Orchestrator {
public:
    static constexpr const char* kOrchestratorSession = "lam-orchestrator";
    static constexpr const char* kWorkerSession = "lam-worker";

    using Generate = std::function<std::string(const machina::GenerateRequest&)>;
    using ClockMs = std::function<int64_t()>;
    using TurnValidator = std::function<void()>;
    using WorkerExecutor = std::function<WorkerResult(
        const WorkerTask&,
        const WorkerRoleConfig&,
        const std::shared_ptr<std::atomic<bool>>& cancel)>;

    static constexpr int64_t default_timeout_ms = 600000;

    struct Dependencies {
        Conversation& conversation;
        consilium::voluntas::IVoluntasEngine& agenda;
        size_t budget = 4096;
        Generate generate;
        ClockMs now_ms;
        ClockMs active_ms;
        TurnValidator check_turn;
        WorkerExecutor custom_worker; // Optional override (defaults to built-in scoped worker loop)
        int64_t timeout_ms = default_timeout_ms;
        bool parallel_workers_supported = false;
    };

    explicit Orchestrator(Dependencies deps);

    struct StepResult {
        bool done = false;
        bool progressed = false;
        bool paused_or_cancelled = false;
        OrchestratorReport report;
    };

    OrchestratorReport run(const OrchestrationRequest& request,
                           const std::shared_ptr<std::atomic<bool>>& cancel = {});

    // Multi-task resumable background execution (1 time-sliced step per call, persisted in Voluntas).
    consilium::voluntas::IntentionId start_background_task(const OrchestrationRequest& request, int urgency = 1);
    StepResult step_background_task(consilium::voluntas::IntentionId parent_id,
                                    const std::shared_ptr<std::atomic<bool>>& cancel = {});

private:
    WorkerResult run_builtin_worker(const WorkerTask& task,
                                    const WorkerRoleConfig& cfg,
                                    const std::shared_ptr<std::atomic<bool>>& cancel);
    void cancel_cascade(consilium::voluntas::IntentionId parent_id);

    Dependencies deps_;
};

} // namespace simulacrum::agent
