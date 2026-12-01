#pragma once

#include "runtime-engine/generation_result.hpp"
#include "runtime-engine/runtime_status.hpp"

#include <future>
#include <memory>
#include <atomic>
#include <chrono>

namespace simulacrum::engine {

class GenerationHandle {
public:
    GenerationHandle(std::future<Result<GenerationResult>> future,
                     std::shared_ptr<std::atomic<bool>> abort_signal)
        : future_(std::move(future)), abort_signal_(std::move(abort_signal)) {}

    // 1. Cek apakah proses sudah selesai tanpa memblokir
    bool is_done() const {
        if (!future_.valid()) return true;
        return future_.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }

    // 2. Batalkan generasi secara instan dari thread luar
    void cancel() {
        if (abort_signal_) {
            abort_signal_->store(true, std::memory_order_relaxed);
        }
    }

    // 3. Cek apakah request telah dibatalkan
    bool is_cancelled() const {
        return abort_signal_ && abort_signal_->load(std::memory_order_relaxed);
    }

    // 4. Tunggu sampai selesai (blocking)
    void wait() const {
        if (future_.valid()) {
            future_.wait();
        }
    }

    // 5. Tunggu dengan batas waktu (misal: cek selama 50ms)
    bool wait_for(std::chrono::milliseconds timeout) const {
        if (!future_.valid()) return true;
        return future_.wait_for(timeout) == std::future_status::ready;
    }

    // 6. Ambil hasil generasi (akan menunggu jika belum selesai)
    Result<GenerationResult> get() {
        if (!future_.valid()) {
            return Result<GenerationResult>::error(
                OperationStatus::ErrorInternal, "Handle sudah diambil atau tidak valid");
        }
        return future_.get();
    }

private:
    mutable std::future<Result<GenerationResult>> future_;
    std::shared_ptr<std::atomic<bool>> abort_signal_;
};

} // namespace simulacrum::engine
