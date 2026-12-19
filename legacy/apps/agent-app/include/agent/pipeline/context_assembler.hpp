#pragma once

#include "agent/app/agent_config.hpp"
#include "agent/app/debug_logger.hpp"
#include "agent/pipeline/recall_orchestrator.hpp"
#include "memory/memory_store.hpp"
#include "runtime-engine/generation_request.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace simulacrum::agent {

struct WorkingTurn {
    int64_t     turn_id          = 0;
    std::string role;    // "user" | "assistant"
    std::string content; // BERSIH dari Posisi 3 ephemeral
    int32_t     estimated_tokens = 0;
    bool        priority_marked  = false;
};

struct AssembledContext {
    std::vector<engine::GenerationRequest::ChatMessage> messages; // Posisi 2 + [Posisi 3 + Posisi 4]
    std::string ephemeral_position3;
    int32_t     pos1_tokens  = 0;
    int32_t     pos2_tokens  = 0;
    int32_t     pos3_tokens  = 0;
    int32_t     pos4_tokens  = 0;
    int32_t     total_tokens = 0;
    bool        in_overflow_buffer = false;
    std::string log_node_id;
};

// Pengelola Satu Konteks 4 Posisi LAM v2 (n_ctx 8192 / soft budget 4096):
// - Posisi 1: Prefix Statis (identitas + aturan baca epistemik, !KONFLIK, trust boundary)
// - Posisi 2: Working Memory bersih + Block Sliding Window
// - Posisi 3: Konteks Dinamis Ephemeral ([MEMORI AKTIF] + [EKSPANSI ASOSIASI])
// - Posisi 4: Input user aktif
class ContextAssembler {
public:
    ContextAssembler(const ContextBudgetConfig& budget,
                     const std::string& identity_prompt,
                     AgentDebugLogger* logger = nullptr);

    // Posisi 1: Prefix Statis siap dimasukkan ke LlmConfig::system_prompt
    const std::string& static_system_prompt() const noexcept { return static_prompt_; }

    // Perbarui Posisi 1 dari PersonaProfile (dipanggil saat startup & /persona reload)
    void update_static_prompt(const std::string& identity_prompt,
                              const std::vector<std::string>& hard_constraints = {},
                              const std::vector<std::string>& forbidden_phrases = {},
                              const std::string& protocol_guidance = {});

    static std::string build_static_prefix(const std::string& identity,
                                           const std::vector<std::string>& hard_constraints,
                                           const std::vector<std::string>& forbidden_phrases,
                                           const std::string& protocol_guidance = {});

    // Susun pesan untuk 1 panggilan LLM (Posisi 3 hanya ditempel pada turn aktif ini!)
    AssembledContext assemble(const std::string& user_input,
                              const RecallBundle& recall,
                              const memory::MemoryStore* store,
                              const std::string& warm_topic_label = "",
                              const std::string& extra_position3 = "",
                              bool fast_reply = false,
                              bool skip_matching_trailing_user = false) const;

    // Tambahkan giliran BERSIH ke Posisi 2 (Working Memory)
    void append_clean_turn(const WorkingTurn& turn);
    void restore_working_memory(const std::vector<WorkingTurn>& turns);
    void clear_working_memory();

    // Block Sliding Window: cek tekanan & keluarkan blok paling tua setelah terkonsolidasi
    bool                     needs_consolidation_pressure() const noexcept;
    std::vector<WorkingTurn> peek_oldest_block(size_t max_turns) const;
    void                     drop_turns_up_to(int64_t turn_id);

    size_t  working_turn_count() const noexcept { return working_.size(); }
    int32_t working_tokens() const noexcept;

    static int32_t estimate_tokens(const std::string& text);

private:
    std::string render_position3(const RecallBundle& recall,
                                 const memory::MemoryStore* store,
                                 const std::string& warm_topic_label,
                                 const std::string& extra_position3) const;

    ContextBudgetConfig      budget_;
    std::string              static_prompt_;
    int32_t                  static_prompt_tokens_ = 0;
    std::deque<WorkingTurn>  working_;
    AgentDebugLogger*        logger_ = nullptr;
};

} // namespace simulacrum::agent
