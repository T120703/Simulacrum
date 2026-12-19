#pragma once

#include "agent/app/agent_config.hpp"
#include "agent/app/debug_logger.hpp"
#include "agent/pipeline/focus_manager.hpp"
#include "agent/pipeline/intent_bridge.hpp"
#include "memory/memory_store.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace simulacrum::agent {

struct ScoredMemoryItem {
    float                score = 0.0f;
    memory::MemoryRecord record;
    std::string          expansion_reason; // kosong untuk Lapisan 1; mis. "episode", "conflict", dll.
};

struct RecallBundle {
    bool                          suppressed     = false;
    bool                          focus_shifted  = false;
    bool                          cooldown_fired = false;
    std::vector<ScoredMemoryItem> shallow_items;    // Lapisan 1 (Proaktif Dangkal 0-hop)
    std::vector<ScoredMemoryItem> expansion_items;  // Lapisan 2 (Ekspansi Asosiasi 5 arah)
    std::string                   ui_summary;       // Ringkasan singkat untuk blok [memory] di TUI

    std::string l1_node_id;
    std::string l2_node_id;
    bool empty() const noexcept { return shallow_items.empty() && expansion_items.empty(); }
    bool has_grounding(float min_score) const noexcept {
        for (const auto& item : shallow_items) if (item.score >= min_score) return true;
        for (const auto& item : expansion_items) if (item.score >= min_score) return true;
        return false;
    }
};

// Read Path LAM v2 (100% Non-LLM):
// - Lapisan 1: Proaktif Dangkal 0-hop (Topik Hangat + Global + Dorman Focus Shift + prioritas kind)
// - Lapisan 2: Ekspansi Asosiasi 5 arah berbasis AnchorScope & Graf H-CSR (Intent-Gated)
class RecallOrchestrator {
public:
    RecallOrchestrator(const RecallConfig& cfg,
                       memory::MemoryStore* store,
                       FocusManager* focus,
                       AgentDebugLogger* logger = nullptr);

    RecallBundle recall(const std::string& user_input,
                        const AgentTurnSignals& signals,
                        int64_t now_ms, bool allow_focus_shift = true,
                        bool single_unless_associated = false) const;

private:
    static int kind_priority(const std::string& storage_group);
    static float compute_entity_boost(const memory::MemoryRecord& rec,
                                      const std::string& lower_input,
                                      float boost_value);

    RecallConfig         cfg_;
    memory::MemoryStore* store_  = nullptr;
    FocusManager*        focus_  = nullptr;
    AgentDebugLogger*    logger_ = nullptr;
};

} // namespace simulacrum::agent
