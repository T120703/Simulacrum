#pragma once

#include "agent/app/agent_config.hpp"
#include "agent/app/debug_logger.hpp"
#include "agent/pipeline/consolidation_engine.hpp"
#include "agent/pipeline/context_assembler.hpp"
#include "agent/pipeline/focus_manager.hpp"
#include "agent/pipeline/intent_bridge.hpp"
#include "agent/pipeline/recall_orchestrator.hpp"
#include "agent/pipeline/turn_stream_store.hpp"

#include "chat-interface/generation_controller.hpp"
#include "chat-interface/stats_formatter.hpp"
#include "cognitive/cognitive_core.hpp"
#include "intent-injector/runtime_embedding_adapter.hpp"
#include "memory/memory_store.hpp"
#include "memory/runtime_embedding_adapter.hpp"
#include "persona/persona_engine.hpp"
#include "runtime-engine/runtime.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace simulacrum::agent {

class ChatAgent {
public:
    ChatAgent() = default;
    ~ChatAgent();

    ChatAgent(const ChatAgent&) = delete;
    ChatAgent& operator=(const ChatAgent&) = delete;

    bool initialize(const AgentConfig& cfg, std::string& error_out);

    std::string send_turn(const std::string& user_input,
                          ui::InferenceStats& out_stats,
                          const ui::GenerationCallbacks& cb);

    void set_memory_context_callback(std::function<void(const std::string&)> cb);

    // Perintah kontrol & status
    void        reset();
    std::string remember_now(const std::string& text);
    std::string consolidate_now();
    std::string memory_summary() const;
    void prepare_first_prompt();
    std::string generate_startup_greeting();
    std::string persona_summary() const;
    std::string reload_persona();
    std::string reset_emotion();
    std::string recent_trace(size_t n = 15) const;
    bool        toggle_debug();
    void        shutdown();

    // Kontrol & visibilitas Cognitive Core (untuk StatsWidget & slash commands)
    std::string cognitive_status_line() const;
    std::string agents_summary() const;
    std::string goals_summary() const;
    std::string agenda_summary() const;
    std::string add_goal_now(const std::string& title, float importance = 0.70f);
    std::string approve_goal_now(int64_t goal_id);
    std::string deny_goal_now(int64_t goal_id, const std::string& reason = "");
    std::string cancel_goal_now(int64_t goal_id);
    std::vector<cognitive::ProactiveOutboxItem> drain_outbox();

    void set_strip_thinking(bool v);
    bool strip_thinking() const;

    std::string model_display_name() const { return model_name_; }
    std::string session_id() const         { return chat_session_id_; }
    int         context_size() const       { return static_cast<int>(chat_llm_cfg_.context.n_ctx); }
    bool        memory_enabled() const     { return memory_ready_; }
    bool        persona_enabled() const    { return persona_engine_.is_open(); }
    bool        cognitive_enabled() const  { return cognitive_core_.is_open(); }
    bool        debug_enabled() const      { return logger_.enabled(); }
    size_t      turn_count() const;
    std::string info_summary() const;

    persona::PersonaEngine&   persona_engine() { return persona_engine_; }
    cognitive::CognitiveCore& cognitive_core() { return cognitive_core_; }

private:
    bool init_runtime_and_llm(std::string& error_out);
    void init_memory_pipeline(const std::string& abs_mem_dir);
    void init_persona(const std::string& abs_mem_dir);
    void init_cognitive_core(const std::string& abs_mem_dir);
    void apply_persona_profile_locked();

    std::string generate_deferred_reply_text(
        const cognitive::AgendaIntention& reply_it,
        const std::string& progress_context,
        const std::shared_ptr<std::atomic<bool>>& abort_sig,
        bool& cancelled_out);

    void start_idle_monitor();
    void stop_idle_monitor();
    void idle_monitor_loop();
    void prepare_idle_greeting();
    std::optional<persona::PersonaExemplar> pending_greeting_;
    std::shared_ptr<std::atomic<bool>> greeting_abort_ = std::make_shared<std::atomic<bool>>(false);

    AgentConfig       cfg_;
    AgentDebugLogger  logger_;
    engine::Runtime   runtime_;
    engine::LlmConfig chat_llm_cfg_;
    engine::LlmConfig writer_llm_cfg_;

    std::string model_name_;
    std::string chat_session_id_;
    std::string writer_session_id_;

    std::shared_ptr<memory::RuntimeEmbeddingAdapter> memory_embedder_;
    std::shared_ptr<intent::RuntimeEmbeddingAdapter> shared_intent_embedder_;
    memory::MemoryStore                              memory_store_;
    TurnStreamStore                                  turn_stream_;
    FocusManager                                     focus_;
    IntentBridge                                     intent_bridge_;
    std::unique_ptr<RecallOrchestrator>              recaller_;
    std::unique_ptr<ContextAssembler>                assembler_;
    std::unique_ptr<ConsolidationEngine>             consolidator_;

    persona::PersonaEngine                           persona_engine_;
    cognitive::WorkerDecideFn worker_generate_;
    cognitive::CognitiveCore                         cognitive_core_;

    std::function<void(const std::string&)> memory_ui_cb_;

    mutable std::mutex state_mtx_;
    bool               strip_thinking_ = true;
    bool               initialized_    = false;
    bool               memory_ready_   = false;
    bool               intent_ready_   = false;

    std::atomic<bool>       in_chat_turn_{false};
    std::atomic<int64_t>    last_activity_ms_{0};
    std::atomic<bool>       stop_monitor_{false};
    std::mutex              monitor_mtx_;
    std::condition_variable monitor_cv_;
    std::thread             monitor_thread_;
};

} // namespace simulacrum::agent
