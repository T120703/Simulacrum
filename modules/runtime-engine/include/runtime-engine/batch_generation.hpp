// modules/runtime-engine/include/runtime-engine/batch_generation.hpp
#pragma once

#include "runtime-engine/generation_request.hpp"
#include "runtime-engine/generation_result.hpp"
#include "runtime-engine/runtime_config.hpp"
#include "runtime-engine/runtime_status.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace simulacrum::engine {

// Satu item dalam batch. Konfigurasi bisa berasal dari file JSON atau struct.
struct BatchGenerationItem {
    std::string              config_path;
    std::optional<LlmConfig> llm_config;

    GenerationRequest        request;

    bool has_override_config() const {
        return !config_path.empty() || llm_config.has_value();
    }
};

struct BatchGenerationRequest {
    std::vector<BatchGenerationItem> items;

    // Item stateless dengan (Model + Context signature) yang sama otomatis digabung
    // menjadi satu grup Multi-Sequence (Continuous Batching) pada 1 ExecutionContext.
    bool auto_multi_sequence = true;

    // Dipakai bila n_seq_max == 1 dan auto_multi_sequence aktif.
    // 0 = gunakan jumlah item di grup (maksimal 8).
    uint32_t default_max_seq_per_context = 4;

    // Batas paralelisme antar-grup (0 = ikuti EngineConfig::execution_mode / max_concurrency).
    size_t max_parallel_groups = 0;

    // true = kegagalan satu item membatalkan item lain yang belum selesai.
    bool fail_fast = false;

    bool valid() const { return !items.empty(); }
};

struct BatchGenerationResult {
    struct Item {
        size_t           input_index = 0;
        OperationStatus  status = OperationStatus::Success;
        GenerationResult generation;
        std::string      error_message;

        bool ok() const { return status == OperationStatus::Success; }
    };

    std::vector<Item> items;
    size_t            execution_groups_count = 0;
    size_t            multi_seq_groups_count = 0;
    double            total_elapsed_ms = 0.0;

    size_t successful_count() const {
        size_t n = 0;
        for (const auto& item : items) if (item.ok()) ++n;
        return n;
    }
    size_t failed_count() const { return items.size() - successful_count(); }
    bool valid() const { return !items.empty(); }
};

class BatchGenerationHandle {
public:
    BatchGenerationHandle(std::future<Result<BatchGenerationResult>> future,
                          std::shared_ptr<std::atomic<bool>> abort_signal)
        : future_(std::move(future)), abort_signal_(std::move(abort_signal)) {}

    bool is_done() const {
        if (!future_.valid()) return true;
        return future_.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }

    void cancel() {
        if (abort_signal_) abort_signal_->store(true, std::memory_order_relaxed);
    }

    bool is_cancelled() const {
        return abort_signal_ && abort_signal_->load(std::memory_order_relaxed);
    }

    void wait() const {
        if (future_.valid()) future_.wait();
    }

    bool wait_for(std::chrono::milliseconds timeout) const {
        if (!future_.valid()) return true;
        return future_.wait_for(timeout) == std::future_status::ready;
    }

    Result<BatchGenerationResult> get() {
        if (!future_.valid()) {
            return Result<BatchGenerationResult>::error(
                OperationStatus::ErrorInternal, "Batch handle sudah diambil atau tidak valid");
        }
        return future_.get();
    }

private:
    mutable std::future<Result<BatchGenerationResult>> future_;
    std::shared_ptr<std::atomic<bool>> abort_signal_;
};

} // namespace simulacrum::engine
