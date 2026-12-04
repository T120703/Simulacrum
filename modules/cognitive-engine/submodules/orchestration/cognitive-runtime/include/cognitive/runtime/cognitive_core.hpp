#pragma once

#include "cognitive/action_protocols/worker_action_parser.hpp"
#include "cognitive/agent_registry/agent_registry.hpp"
#include "cognitive/runtime/decision_adapter.hpp"
#include "cognitive/runtime/difficulty_adapter.hpp"
#include "cognitive/runtime/goal_planner.hpp"
#include "cognitive/runtime/runtime_types.hpp"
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

struct CognitiveCoreConfig {
    std::string db_path;
    std::string default_workspace_root;
    bool        register_builtin_tools = true;
    int         default_max_steps      = 10;
    int64_t     idle_poll_interval_ms  = 2000;
    ToolPolicy  tool_policy;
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

private:
    void worker_loop();
    void refresh_snapshot_locked(int64_t now_ms,
                                 const std::string& activity_override = "",
                                 const GoalTask* active_goal = nullptr,
                                 const std::string& last_reason = "",
                                 bool chose_silence = false);
    void emit_outbox(const ProactiveOutboxItem& item);
    void wake_deferred_replies_for_goal(int64_t goal_id, int64_t now_ms);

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
    DeferredReplyFn           deferred_reply_fn_;
    MaintenanceFn             maintenance_fn_;
    TraitsFn                  traits_fn_;
    AffectFn                  affect_fn_;
    OutboxNotifyFn            outbox_notify_fn_;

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
