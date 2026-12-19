#pragma once

#include "machina/status.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <utility>

namespace simulacrum::machina {

template <typename T>
class AsyncHandle {
public:
    AsyncHandle() = default;
    AsyncHandle(std::future<Result<T>> future, std::shared_ptr<std::atomic<bool>> abort_signal)
        : future_(std::move(future)), abort_signal_(std::move(abort_signal)) {}
    bool is_done() const {
        return !future_.valid() || future_.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }
    void cancel() {
        if (abort_signal_) abort_signal_->store(true, std::memory_order_relaxed);
    }
    bool is_cancelled() const {
        return abort_signal_ && abort_signal_->load(std::memory_order_relaxed);
    }
    void wait() const { if (future_.valid()) future_.wait(); }
    bool wait_for(std::chrono::milliseconds timeout) const {
        return !future_.valid() || future_.wait_for(timeout) == std::future_status::ready;
    }
    Result<T> get() {
        if (!future_.valid()) return Result<T>::error(OperationStatus::ErrorInternal, "AsyncHandle tidak valid");
        return future_.get();
    }
private:
    mutable std::future<Result<T>> future_;
    std::shared_ptr<std::atomic<bool>> abort_signal_;
};

} // namespace simulacrum::machina
