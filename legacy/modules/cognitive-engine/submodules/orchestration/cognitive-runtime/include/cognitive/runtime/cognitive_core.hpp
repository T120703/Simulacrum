#pragma once

#include "cognitive/action_protocols/worker_action_parser.hpp"
#include "cognitive/agent_registry/agent_registry.hpp"
#include "cognitive/runtime/decision_adapter.hpp"
#include "cognitive/runtime/difficulty_adapter.hpp"
#include "cognitive/runtime/goal_planner.hpp"
#include "cognitive/runtime/experience_processor.hpp"
#include "cognitive/runtime/runtime_types.hpp"
#include "cognitive/memory_activation/memory_activation.hpp"
#include "cognitive/store/cognitive_store.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace simulacrum::cognitive {
namespace memory_activation = ::simulacrum::cognitive;

struct CognitiveCoreConfig {
    std::string db_path;
    std::string default_workspace_root;
    std::string default_session_id     = "default";
    bool        register_builtin_tools = true;
    int         default_max_steps      = 10;
    int64_t     idle_poll_interval_ms  = 2000;
    bool        reasoning_use_gbnf     = true;
    ToolPolicy  tool_policy;
    ::simulacrum::cognitive::MemoryActivationConfig memory_activation;
};

struct IncomingMessageInput {
    std::string session_id          = "default";
    std::string user_text;
    std::string topic_id;
    int64_t     now_ms              = 0;

    float       urgency             = 0.50f;
    float       social_expectation  = 0.65f;
    int64_t     max_defer_ms        = 0; // 0 = pakai traits.default_reply_max_defer_ms

    // Jika stimulus juga melahirkan pekerjaan berkelanjutan (GoalTask)
    std::optional<ParsedGoalPlan> plan;
    bool        spawns_goal         = false;
    std::string goal_title;
    std::string goal_description;
    std::string goal_success_criteria;
    std::string workspace_root;
    float       goal_importance     = 0.70f;
    int         goal_max_steps      = 0; // 0 = pakai cfg.default_max_steps
    bool        foreground_reply    = false;
    std::string work_instruction;
    WorkCommand work_command = WorkCommand::None;
    int64_t     referenced_goal_id  = 0; // concrete step discussed by ReplyUser
    GoalRole       goal_role = GoalRole::Auto;
    ReturnTarget   return_target = ReturnTarget::None;
    WorkVisibility work_visibility = WorkVisibility::UserWork;
    std::string    intent_text;
};

struct IncomingMessageResult {
    std::string work_confirmation;
    ReplyDecision decision;
    int64_t       reply_intention_id = 0;
    int64_t       created_goal_id    = 0;
    int64_t       work_intention_id  = 0;
};

struct StepOutcome {
    bool        executed            = false;
    bool        preempted           = false;
    int64_t     intention_id        = 0;
    int64_t     goal_id             = 0;
    bool        forced_by_timeout   = false;
    int64_t     next_wake_ms        = 0;
    std::string summary;
};

// Callback decoupled untuk LLM, Persona, Maintenance, & Outbox
using DeferredReplyFn = std::function<std::string(
    const AgendaIntention& reply_intention,
    const std::string& progress_context,
    const std::shared_ptr<std::atomic<bool>>& abort_signal,
    bool& cancelled_out)>;

using MaintenanceFn  = std::function<void(const std::shared_ptr<std::atomic<bool>>& abort_signal)>;
using TraitsFn       = std::function<CognitiveTraits()>;
using AffectFn       = std::function<AffectContext(const std::string& session_id)>;
using OutboxNotifyFn = std::function<void(const ProactiveOutboxItem& item)>;

struct ResolvedToolIntent {
    bool matched = false;
    std::string intent_key;
    float confidence = 0.0f;
    std::string tool_name;
    std::string tool_args;
    bool args_ready = false;
    bool needs_llm = false;
    ReturnTarget default_return = ReturnTarget::Tier1;
    std::string notes;
};

using ReasoningDecideFn = WorkerDecideFn;
using IntentResolveFn = std::function<ResolvedToolIntent(const std::string&, const std::string&, const GoalTask&)>;
using MemoryContextFn = std::function<std::string(const GoalTask&, const std::string&)>;
using MemoryPersistFn = std::function<void(const GoalTask&, const std::string&, const std::vector<GoalStep>&)>;

// Mesin Pendorong Aktif (GoalTask + AgendaIntention + DifficultyEstimator + Policy + ToolRegistry)
class CognitiveCore {
public:
    CognitiveCore() = default;
    ~CognitiveCore();

    CognitiveCore(const CognitiveCore&) = delete;
    CognitiveCore& operator=(const CognitiveCore&) = delete;

    // 1. Lifecycle & Wiring
    bool open(const CognitiveCoreConfig& cfg,
              std::string& error_out,
              ExperienceMemoryProvider::Ptr memory_provider = nullptr,
              CognitiveLogSink log_sink = nullptr);
    void close();
    bool is_open() const noexcept { return open_; }

    void set_worker_decide_fn(WorkerDecideFn fn);
    void set_reasoning_decide_fn(ReasoningDecideFn fn);
    void set_intent_resolve_fn(IntentResolveFn fn);
    void set_memory_context_fn(MemoryContextFn fn);
    void set_memory_activation_backend(::simulacrum::cognitive::IMemoryActivationBackend::Ptr backend);
    void notify_memory_event(const std::string& id, const std::string& kind, const std::string& topic_id = "");
    void set_persist_execution_episode_fn(PersistExecutionEpisodeFn fn);
    void set_persist_reflected_lesson_fn(PersistReflectedLessonFn fn);
    int64_t schedule_reflection(int64_t goal_id, const std::string& episode_id,
                                const std::string& session_id = "default");
    ::simulacrum::cognitive::MemoryActivationEngine* activation_engine() noexcept { return memory_activation_.get(); }
    const ::simulacrum::cognitive::MemoryActivationEngine* activation_engine() const noexcept { return memory_activation_.get(); }
    ::simulacrum::cognitive::GroundingValidator& grounding_validator() noexcept { return grounding_validator_; }
    void set_memory_persist_fn(MemoryPersistFn fn);
    void set_deferred_reply_fn(DeferredReplyFn fn);
    void set_maintenance_fn(MaintenanceFn fn);
    void set_traits_provider(TraitsFn fn);
    void set_affect_provider(AffectFn fn);
    void set_outbox_notify_fn(OutboxNotifyFn fn);

    // 2. Background Active Loop (Event + Timed wait_until) & Preemption
    void start();
    void stop();
    bool is_running() const noexcept { return running_.load(std::memory_order_acquire); }

    void preempt_for_foreground();
    void release_foreground();
    void notify_wake();

    // 3. Interaksi Utama (Pesan User, Goal Manual, Maintenance, & Approval Tier 2)
    IncomingMessageResult submit_user_message(const IncomingMessageInput& in);
    bool                  mark_intention_fulfilled(int64_t intention_id);

    int64_t create_user_goal(const std::string& title,
                             const std::string& description = "",
                             float importance = 0.70f,
                             const std::string& topic_id = "",
                             const std::string& workspace_root = "",
                             int64_t deadline_ms = 0,
                             const std::string& session_id = "default");
    // Creates one deduplicated epistemic-gap intention with a prepared method planner.
    int64_t create_curiosity_goal(const std::string& query,
                                  const std::string& topic_id = "",
                                  const std::string& workspace_root = "",
                                  const std::string& session_id = "default",
                                  int64_t max_defer_ms = 120000);

    int64_t schedule_maintenance(const std::string& hint = "consolidation",
                                 float urgency = 0.25f,
                                 const std::string& session_id = "default");

    bool approve_goal(int64_t goal_id, std::string& message_out);
    bool deny_goal(int64_t goal_id, const std::string& reason = "");
    bool cancel_goal(int64_t goal_id);

    // 4. Eksekusi 1 Langkah Deterministik (dipanggil background loop & unit test)
    StepOutcome step_once(int64_t now_ms = 0);

    // 5. Snapshot Real-Time untuk StatsWidget & Diagnostik
    CognitiveSnapshot snapshot(int64_t now_ms = 0) const;
    static std::string format_status_line(const CognitiveSnapshot& snap);

    CognitiveStore&             store()       { return store_; }
    const CognitiveStore&       store() const { return store_; }
    AgentRegistry& agents() { return agents_; }
    const AgentRegistry& agents() const { return agents_; }
    ToolRegistry&               tools()       { return tools_; }
    const ToolRegistry&         tools() const { return tools_; }
    DifficultyEstimator&        estimator()   { return estimator_; }
    PersonalityDecisionPolicy&  policy()      { return policy_; }

    static std::string worker_system_prompt(const ToolRegistry& tools);
    static std::string reasoning_system_prompt(const std::vector<std::string>& capabilities = {"general", "researcher", "coder", "critic"});
    static std::string single_task_system_prompt(const std::string& filtered_tools_prompt,
                                                 const std::string& role_instruction = "");

private:
    struct StepMemoryContext {
        ::simulacrum::cognitive::MemoryActivationFrame frame;
        ::simulacrum::cognitive::GroundingAssessment grounding;
        std::string text;
    };
    struct AtomicExecOutcome {
        bool executed = false;
        bool blocked = false;
        bool needs_approval = false;
        bool succeeded = false;
        AtomicIntent intent;
        ExecutionObservation observation;
    };
    StepMemoryContext prepare_step_memory(const AgendaIntention&, const GoalTask&,
                                          ::simulacrum::cognitive::RecallOperationKind,
                                          const std::string& tier, const std::string& query,
                                          const std::string& action_hint, int64_t now_ms);
    bool is_tool_blocked_by_mandatory(const ::simulacrum::cognitive::GroundingAssessment&) const;
    AtomicExecOutcome execute_atomic_intent_locked(
        const AgendaIntention& it, GoalTask& goal, const AgentProfile& profile,
        const std::string& tool_name, const std::string& tool_args,
        const std::string& expected_outcome, int64_t now_ms, bool approval_granted = false);
    StepOutcome execute_reflection_maintenance(AgendaIntention& it, int64_t now_ms);
    void worker_loop();
    void refresh_snapshot_locked(int64_t now_ms,
                                 const std::string& activity_override = "",
                                 const GoalTask* active_goal = nullptr,
                                 const std::string& last_reason = "",
                                 bool chose_silence = false);
    void emit_outbox(const ProactiveOutboxItem& item);
    void wake_deferred_replies_for_goal(int64_t goal_id, int64_t now_ms);
    std::vector<::simulacrum::cognitive::MemoryCandidate> retrieve_memories(const ::simulacrum::cognitive::RecallInstruction& instruction,
                                                                            const ::simulacrum::cognitive::RetrievalPolicy& policy);

    bool apply_work_command_locked(const IncomingMessageInput& in, int64_t root_id, int64_t now,
                                   std::string& confirmation);
    bool record_tool_result(GoalTask& goal, const GoalStep& step);
    bool reserve_tool_write(GoalTask& goal, const std::string& tool);
    bool on_goal_terminal_locked(const GoalTask& goal, AgendaIntention& intention, int64_t now,
                                 const GoalStep* step = nullptr);
    StepOutcome execute_goal_step(AgendaIntention& it,
                                  GoalTask& goal,
                                  const CognitiveTraits& traits,
                                  int64_t now_ms,
                                  const std::shared_ptr<std::atomic<bool>>& abort_sig);
    StepOutcome execute_reasoning_step(AgendaIntention& it, GoalTask& goal,
                                       const CognitiveTraits& traits, int64_t now_ms,
                                       const std::shared_ptr<std::atomic<bool>>& abort_sig);
    StepOutcome execute_single_task_step(AgendaIntention& it, GoalTask& goal, int64_t now_ms,
                                         const std::shared_ptr<std::atomic<bool>>& abort_sig);
    bool materialize_plan_children_locked(GoalTask& parent, const ParsedGoalPlan& plan,
                                          const AgendaIntention& parent_it, int64_t now_ms,
                                          std::string& summary_out);

    StepOutcome execute_deferred_reply(AgendaIntention& it,
                                       bool forced_by_timeout,
                                       int64_t now_ms,
                                       const std::shared_ptr<std::atomic<bool>>& abort_sig);

    CognitiveTraits get_traits() const;
    AffectContext   get_affect(const std::string& session_id) const;
    void            emit_log(const std::string& summary, const std::string& detail = "") const;

    CognitiveCoreConfig       cfg_;
    bool                      open_ = false;
    CognitiveLogSink          log_sink_;

    CognitiveStore            store_;
    ToolRegistry              tools_;
    AgentRegistry agents_{tools_};
    DifficultyEstimator       estimator_;
    PersonalityDecisionPolicy policy_;

    WorkerDecideFn            worker_decide_fn_;
    ReasoningDecideFn         reasoning_decide_fn_;
    IntentResolveFn           intent_resolve_fn_;
    MemoryContextFn           memory_context_fn_;
    MemoryPersistFn           memory_persist_fn_;
    PersistExecutionEpisodeFn persist_execution_episode_fn_;
    PersistReflectedLessonFn  persist_reflected_lesson_fn_;
    DeferredReplyFn           deferred_reply_fn_;
    MaintenanceFn             maintenance_fn_;
    TraitsFn                  traits_fn_;
    AffectFn                  affect_fn_;
    OutboxNotifyFn            outbox_notify_fn_;
    class RuntimeMemoryBackend final : public ::simulacrum::cognitive::IMemoryActivationBackend {
    public:
        explicit RuntimeMemoryBackend(CognitiveCore& core, std::string goal_id)
            : core_(core), goal_id_(std::move(goal_id)) {}
        std::vector<::simulacrum::cognitive::MemoryCandidate> retrieve(
            const ::simulacrum::cognitive::RecallInstruction& instruction,
            const ::simulacrum::cognitive::RetrievalPolicy& policy) override {
            auto scoped_instruction = instruction;
            if (!goal_id_.empty()) scoped_instruction.intention = goal_id_;
            return core_.retrieve_memories(scoped_instruction, policy);
        }
    private:
        CognitiveCore& core_;
        std::string goal_id_;
    };
    ::simulacrum::cognitive::IMemoryActivationBackend::Ptr memory_activation_backend_;
    std::shared_ptr<RuntimeMemoryBackend> memory_backend_;
    std::unique_ptr<::simulacrum::cognitive::MemoryActivationEngine> memory_activation_;
    ::simulacrum::cognitive::GroundingValidator grounding_validator_;

    mutable std::mutex        exec_mtx_;
    mutable std::mutex        snap_mtx_;
    CognitiveSnapshot         snapshot_;

    mutable std::mutex        abort_mtx_;
    std::shared_ptr<std::atomic<bool>> active_abort_;

    std::atomic<bool>         foreground_active_{false};
    std::atomic<bool>         running_{false};
    std::atomic<bool>         stop_requested_{false};
    std::mutex                wake_mtx_;
    uint64_t                  wake_generation_ = 0;
    std::condition_variable   wake_cv_;
    std::thread               worker_thread_;
};

} // namespace simulacrum::cognitive
