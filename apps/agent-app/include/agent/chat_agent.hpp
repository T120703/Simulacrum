#pragma once

#include "agent/agent_config.hpp"
#include "agent/consolidation_engine.hpp"
#include "agent/context_assembler.hpp"
#include "agent/debug_logger.hpp"
#include "agent/external_feedback_analyzer.hpp"
#include "agent/focus_manager.hpp"
#include "agent/greeting_manager.hpp"
#include "agent/intent_bridge.hpp"
#include "agent/persona_store.hpp"
#include "agent/persona_trigger_matcher.hpp"
#include "agent/plutchik_emotion.hpp"
#include "agent/recall_orchestrator.hpp"
#include "agent/turn_stream_store.hpp"

#include "chat-interface/generation_controller.hpp"
#include "chat-interface/stats_formatter.hpp"
#include "intent-injector/runtime_embedding_adapter.hpp"
#include "memory/memory_store.hpp"
#include "memory/runtime_embedding_adapter.hpp"
#include "runtime-engine/runtime.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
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

    // Validasi & muat seluruh subsistem (Runtime, MemoryStore, IntentBridge, TurnStream,
    // ConsolidationEngine, PersonaStore, & AgentDebugLogger) sebelum TUI ncurses dimulai.
    bool initialize(const AgentConfig& cfg, std::string& error_out);

    // Jalankan 1 giliran percakapan (dipanggil dari worker thread ChatCLI)
    std::string send_turn(const std::string& user_input,
                          ui::InferenceStats& out_stats,
                          const ui::GenerationCallbacks& cb);

    // Callback opsional untuk mengirim ringkasan memori [memory] ke TUI ChatCLI
    void set_memory_context_callback(std::function<void(const std::string&)> cb);

    // Perintah kontrol dari luar / slash commands TUI
    void        reset();                                // Reset Working Memory & KV cache (memori jangka panjang tetap aman)
    std::string remember_now(const std::string& text);  // Perintah eksplisit /remember <teks>
    std::string consolidate_now();                      // Jalankan 1 batch konsolidasi manual (/consolidate)
    std::string memory_summary() const;                 // Status memori, H-CSR, fokus, & antrean (/mem)
    std::string generate_startup_greeting();            // Sapaan pembuka LLM saat TUI dibuka
    std::string persona_summary() const;                // Status profil, emosi Plutchik, trigger & exemplar (/persona)
    std::string reload_persona();                       // Reload profil + backfill embedding + matcher (/persona reload)
    std::string reset_emotion();                        // Reset emosi ke baseline (/persona reset-emotion)
    std::string recent_trace(size_t n = 15) const;      // Lihat N log trace terbaru (/trace)
    bool        toggle_debug();                         // Toggle debug trace logger (/debug)
    void        shutdown();

    void set_strip_thinking(bool v);
    bool strip_thinking() const;

    std::string model_display_name() const { return model_name_; }
    std::string session_id() const         { return chat_session_id_; }
    int         context_size() const       { return static_cast<int>(chat_llm_cfg_.context.n_ctx); }
    bool        memory_enabled() const     { return memory_ready_; }
    bool        persona_enabled() const    { return persona_ready_; }
    bool        debug_enabled() const      { return logger_.enabled(); }
    size_t      turn_count() const;
    std::string info_summary() const;

private:
    void apply_persona_profile_locked();
    void apply_delayed_satisfaction_feedback(const ExternalFeedbackReport& report);

    // Render blok [PERSONA] untuk Posisi 3 (ephemeral, tidak pernah masuk Working Memory)
    std::string render_persona_position3_block(
        const ExternalFeedbackReport& report,
        const GreetingContext& gctx,
        const EmotionTransitionResult& tr,
        const std::vector<SelectedExemplar>& exemplars) const;
    std::string render_startup_persona_block(
        const StartupGreetingPlan& plan,
        const EmotionTransitionResult& tr,
        const std::vector<SelectedExemplar>& exemplars) const;

    void start_idle_monitor();
    void stop_idle_monitor();
    void idle_monitor_loop();

    AgentConfig       cfg_;
    AgentDebugLogger  logger_;
    engine::Runtime   runtime_;
    engine::LlmConfig chat_llm_cfg_;
    engine::LlmConfig writer_llm_cfg_;

    std::string model_name_;
    std::string chat_session_id_;
    std::string writer_session_id_;

    // Subsistem LAM v2
    std::shared_ptr<memory::RuntimeEmbeddingAdapter> memory_embedder_;
    std::shared_ptr<intent::RuntimeEmbeddingAdapter> intent_embedder_;
    memory::MemoryStore                              memory_store_;
    TurnStreamStore                                  turn_stream_;
    FocusManager                                     focus_;
    IntentBridge                                     intent_bridge_;
    std::unique_ptr<RecallOrchestrator>              recaller_;
    std::unique_ptr<ContextAssembler>                assembler_;
    std::unique_ptr<ConsolidationEngine>             consolidator_;

    // Subsistem Persona (Plutchik Emotion + Trigger + Feedback + Greeting).
    // PENTING: ExternalFeedbackAnalyzer tidak punya default constructor,
    // maka wajib diberi initializer di sini agar ChatAgent() = default tetap valid.
    // Pointer store/matcher/logger diisi ulang lewat configure() saat initialize().
    PersonaStore             persona_store_;
    PersonaTriggerMatcher    persona_matcher_;
    ExternalFeedbackAnalyzer feedback_analyzer_{
        FeedbackAnalyzerConfig{}, nullptr, nullptr, nullptr};
    EmotionStateMachine      emotion_sm_;
    GreetingManager          greeting_mgr_;
    bool                     persona_ready_ = false;

    // State antar-giliran untuk ExternalFeedbackAnalyzer (analisis S_delayed & repeat detection)
    std::string        prev_user_text_;
    std::vector<float> prev_user_embedding_;
    std::string        prev_assistant_text_;
    std::vector<float> prev_assistant_embedding_;
    int64_t            prev_turn_at_ms_ = 0;
    int64_t            turn_counter_    = 0;
    std::string        pending_startup_greeting_note_;
    std::string        persona_db_path_;

    std::function<void(const std::string&)> memory_ui_cb_;

    mutable std::mutex state_mtx_;
    bool               strip_thinking_ = true;
    bool               initialized_    = false;
    bool               memory_ready_   = false;
    bool               intent_ready_   = false;

    // Background idle consolidation monitor
    std::atomic<bool>       in_chat_turn_{false};
    std::atomic<int64_t>    last_activity_ms_{0};
    std::atomic<bool>       stop_monitor_{false};
    std::mutex              monitor_mtx_;
    std::condition_variable monitor_cv_;
    std::thread             monitor_thread_;
};

} // namespace simulacrum::agent