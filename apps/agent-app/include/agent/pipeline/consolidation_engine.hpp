#pragma once

#include "agent/app/agent_config.hpp"
#include "agent/app/debug_logger.hpp"
#include "agent/pipeline/format_a_parser.hpp"
#include "agent/pipeline/post_write_gatekeeper.hpp"
#include "agent/pipeline/turn_stream_store.hpp"
#include "memory/memory_store.hpp"
#include "runtime-engine/runtime.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace simulacrum::agent {

struct ConsolidationSummary {
    bool                     completed               = false;
    bool                     preempted_by_chat       = false;
    int64_t                  consolidated_up_to_turn = 0;
    size_t                   episodes_created        = 0;
    size_t                   atomics_added           = 0;
    size_t                   atomics_reinforced      = 0;
    size_t                   atomics_superseded      = 0;
    size_t                   atomics_contradicted    = 0;
    size_t                   priority_fallbacks      = 0;
    std::vector<std::string> created_ids;
    std::string              error_message;
};

// Callback inferensi Single-Turn untuk worker tulis (default: Runtime::generate_async "lam-writer",
// dapat diganti mock untuk unit test deterministik).
using WriterLlmFn = std::function<std::string(
    const std::string& system_prompt,
    const std::string& user_prompt,
    const std::shared_ptr<std::atomic<bool>>& abort_signal,
    bool& cancelled_out,
    std::string& error_out)>;

// Write Path LAM v2 (Konsolidasi Bergulir 2 Langkah, Single-Turn, Prioritas Sekunder):
// - Langkah 1: Pilah topik & tulis Episode (Pilihan A) -> MemoryStore::add("episode", ...)
// - Langkah 2: Per Episode, compare-then-decide kandidat #1..#K -> PostWriteGatekeeper -> MemoryStore
// - Mendukung eksekusi sinkron (run_once) maupun background asinkron dengan preemption untuk chat!
class ConsolidationEngine {
public:
    ConsolidationEngine(const ConsolidationConfig& cfg,
                        memory::MemoryStore* store,
                        TurnStreamStore* turn_stream,
                        AgentDebugLogger* logger = nullptr);
    ~ConsolidationEngine();

    ConsolidationEngine(const ConsolidationEngine&) = delete;
    ConsolidationEngine& operator=(const ConsolidationEngine&) = delete;

    // Hubungkan ke engine::Runtime nyata (sesi terpisah "lam-writer", Single-Turn, anchor_turn=1)
    void attach_runtime(engine::Runtime* runtime,
                        const engine::LlmConfig& writer_llm_cfg,
                        const std::string& writer_session_id = "lam-writer");

    // Atau pasang callback custom (untuk unit test tanpa model GGUF)
    void set_writer_fn(WriterLlmFn fn);

    // Jalankan 1 batch konsolidasi secara sinkron (dipakai /consolidate & test)
    ConsolidationSummary run_once(const std::string& trigger_reason = "manual",
                                  std::shared_ptr<std::atomic<bool>> abort_sig = {});

    // Jadwalkan 1 batch konsolidasi di thread latar belakang (non-blocking)
    bool trigger_async(const std::string& trigger_reason);

    // Dipanggil oleh ChatAgent tepat saat user mengirim pesan:
    // membatalkan worker yang sedang berjalan agar CPU 100% milik chat (data turn_stream tetap utuh!)
    void preempt_for_chat();

    void shutdown();
    bool is_running() const noexcept { return running_.load(std::memory_order_acquire); }

    static std::string step1_system_prompt();
    static std::string step2_system_prompt();

private:
    ConsolidationSummary execute_batch_locked(const std::string& trigger_reason,
                                              const std::shared_ptr<std::atomic<bool>>& abort_sig);

    std::string build_step1_user_prompt(const std::vector<WorkingTurn>& turns) const;
    std::string build_step2_user_prompt(const ParsedEpisodeDraft& ep,
                                        const std::vector<WorkingTurn>& ep_turns,
                                        const std::vector<memory::MemoryRecord>& candidates,
                                        const std::string& retry_hint) const;

    static std::string kind_to_template_id(const std::string& kind);
    static std::string today_iso_date();

    ConsolidationConfig                      cfg_;
    memory::MemoryStore*                     store_       = nullptr;
    TurnStreamStore*                         turn_stream_ = nullptr;
    AgentDebugLogger*                        logger_      = nullptr;
    PostWriteGatekeeper                      gatekeeper_;
    WriterLlmFn                              writer_fn_;

    std::mutex                               exec_mtx_;
    std::mutex                               thread_mtx_;
    std::thread                              worker_thread_;
    std::atomic<bool>                        running_{false};
    std::shared_ptr<std::atomic<bool>>       active_abort_;
    std::unordered_map<std::string, std::string> last_episode_by_topic_;
};

} // namespace simulacrum::agent
