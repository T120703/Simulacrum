// modules/runtime-engine/src/generation/batch_generation_pipeline.hpp
#pragma once

#include "runtime-engine/batch_generation.hpp"
#include "core/backend_interface.hpp"
#include "generation/session_manager.hpp"

#include <atomic>
#include <cstddef>
#include <memory>
#include <vector>

namespace simulacrum::engine {

class BatchGenerationPipeline {
public:
    // Menjalankan banyak request pada 1 ExecutionContext dengan seq_id terpisah.
    // Hasil ditulis langsung ke out_items[slot.input_index].
    static void execute_multi_sequence(
        GenerationSession& session,
        const std::vector<MultiSeqSlotInput>& inputs,
        bool stream,
        bool collect_metrics,
        bool fail_fast,
        std::vector<BatchGenerationResult::Item>& out_items,
        const std::shared_ptr<std::atomic<bool>>& batch_abort,
        const std::atomic<bool>* runtime_abort = nullptr
    );
};

} // namespace simulacrum::engine
