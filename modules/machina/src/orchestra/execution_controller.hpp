#pragma once

#include "machina/config.hpp"
#include "machina/status.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

namespace simulacrum::machina {

class ExecutionController {
public:
    ExecutionController() = default;
    ExecutionController(const ExecutionController&) = delete;
    ExecutionController& operator=(const ExecutionController&) = delete;

    void update_config(const MachinaConfig& cfg) {
        std::lock_guard<std::mutex> lock(mutex_);
        mode_ = cfg.execution_mode;
        if (mode_ == ExecutionMode::Sequential) max_slots_ = 1;
        else if (mode_ == ExecutionMode::Pooled)
            max_slots_ = cfg.max_concurrency > 0 ? cfg.max_concurrency : std::max(1u, std::thread::hardware_concurrency());
        else max_slots_ = 0;
        max_queue_size_ = cfg.max_queue_size;
        queue_timeout_ms_ = cfg.queue_timeout_ms;
        cv_.notify_all();
    }
    void shutdown() {
        std::lock_guard<std::mutex> lock(mutex_);
        shutdown_ = true;
        cv_.notify_all();
    }
    void notify_abort() noexcept { cv_.notify_all(); }

    class Guard {
    public:
        Guard(ExecutionController& owner, bool acquired) noexcept : owner_(&owner), acquired_(acquired) {}
        ~Guard() { release(); }
        Guard(const Guard&) = delete;
        Guard& operator=(const Guard&) = delete;
        Guard(Guard&& other) noexcept : owner_(other.owner_), acquired_(other.acquired_) {
            other.owner_ = nullptr; other.acquired_ = false;
        }
        Guard& operator=(Guard&& other) noexcept {
            if (this != &other) { release(); owner_ = other.owner_; acquired_ = other.acquired_; other.owner_ = nullptr; other.acquired_ = false; }
            return *this;
        }
        bool is_valid() const noexcept { return acquired_; }
    private:
        void release() noexcept { if (owner_ && acquired_) owner_->release_slot(); owner_ = nullptr; acquired_ = false; }
        ExecutionController* owner_ = nullptr;
        bool acquired_ = false;
    };

    OperationStatus acquire_slot(std::unique_ptr<Guard>& out,
        const std::atomic<bool>* abort_a = nullptr, const std::atomic<bool>* abort_b = nullptr,
        const std::atomic<bool>* abort_c = nullptr) {
        std::unique_lock<std::mutex> lock(mutex_);
        const auto aborted = [=]() noexcept {
            return (abort_a && abort_a->load(std::memory_order_relaxed)) ||
                   (abort_b && abort_b->load(std::memory_order_relaxed)) ||
                   (abort_c && abort_c->load(std::memory_order_relaxed));
        };
        if (shutdown_) return OperationStatus::ErrorShutdown;
        if (aborted()) return OperationStatus::ErrorInternal;
        if (mode_ == ExecutionMode::PerSession) {
            auto guard = std::make_unique<Guard>(*this, false);
            lock.unlock();
            out = std::move(guard);
            return OperationStatus::Success;
        }
        if (max_queue_size_ > 0 && waiting_ >= max_queue_size_) return OperationStatus::ErrorBusy;
        ++waiting_;
        const auto ready = [this, &aborted] { return shutdown_ || aborted() || mode_ == ExecutionMode::PerSession || active_ < max_slots_; };
        const bool has_abort = abort_a || abort_b || abort_c;
        const auto deadline = queue_timeout_ms_ ? std::chrono::steady_clock::now() + std::chrono::milliseconds(queue_timeout_ms_) : std::chrono::steady_clock::time_point::max();
        bool acquired = true;
        while (!ready()) {
            if (queue_timeout_ms_ && std::chrono::steady_clock::now() >= deadline) { acquired = false; break; }
            if (has_abort) {
                auto interval = std::chrono::milliseconds(50);
                if (queue_timeout_ms_) {
                    const auto remaining = deadline - std::chrono::steady_clock::now();
                    if (remaining <= std::chrono::steady_clock::duration::zero()) { acquired = false; break; }
                    const auto wait_slice = std::min(
                        std::chrono::duration_cast<std::chrono::steady_clock::duration>(interval), remaining);
                    cv_.wait_for(lock, wait_slice, ready);
                    continue;
                }
                cv_.wait_for(lock, interval, ready);
            } else if (queue_timeout_ms_) { acquired = cv_.wait_until(lock, deadline, ready); break; }
            else cv_.wait(lock, ready);
        }
        --waiting_;
        if (shutdown_) return OperationStatus::ErrorShutdown;
        if (aborted()) { cv_.notify_one(); return OperationStatus::ErrorInternal; }
        if (!acquired) { cv_.notify_one(); return OperationStatus::ErrorTimeout; }
        if (mode_ == ExecutionMode::PerSession) {
            auto guard = std::make_unique<Guard>(*this, false);
            cv_.notify_one();
            lock.unlock();
            out = std::move(guard);
            return OperationStatus::Success;
        }
        ++active_;
        auto guard = std::make_unique<Guard>(*this, true);
        lock.unlock();
        out = std::move(guard);
        return OperationStatus::Success;
    }
private:
    void release_slot() noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        if (active_ > 0) --active_;
        cv_.notify_one();
    }
    std::mutex mutex_;
    std::condition_variable cv_;
    ExecutionMode mode_ = ExecutionMode::PerSession;
    uint32_t max_slots_ = 0, active_ = 0, waiting_ = 0, max_queue_size_ = 0, queue_timeout_ms_ = 0;
    bool shutdown_ = false;
};

} // namespace simulacrum::machina