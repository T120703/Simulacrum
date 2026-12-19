#pragma once

#include "runtime-engine/engine_config.hpp"
#include "runtime-engine/runtime_status.hpp"

#include <atomic>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <chrono>
#include <memory>
#include <algorithm>

namespace simulacrum::engine {

class ExecutionController {
public:
    ExecutionController() = default;

    void update_config(const EngineConfig& cfg) {
        std::lock_guard<std::mutex> lock(mutex_);
        mode_ = cfg.execution_mode;
        if (mode_ == ExecutionMode::Sequential) {
            max_slots_ = 1;
        } else if (mode_ == ExecutionMode::Pooled) {
            max_slots_ = cfg.max_concurrency > 0 ?
                cfg.max_concurrency : std::max(1u, std::thread::hardware_concurrency());
        } else {
            max_slots_ = 0; // PerSession: unlimited global slots
        }
        max_queue_size_ = cfg.max_queue_size;
        queue_timeout_ms_ = cfg.queue_timeout_ms;
        cv_.notify_all();
    }

    void shutdown() {
        std::lock_guard<std::mutex> lock(mutex_);
        is_shutdown_ = true;
        cv_.notify_all(); // Bangunkan semua thread yang sedang mengantre
    }

    class Guard {
    public:
        Guard(ExecutionController& ctrl, bool acquired)
            : ctrl_(ctrl), acquired_(acquired) {}

        ~Guard() {
            if (acquired_) {
                ctrl_.release_slot();
            }
        }
        Guard(const Guard&) = delete;
        Guard& operator=(const Guard&) = delete;
        Guard(Guard&& other) noexcept : ctrl_(other.ctrl_), acquired_(other.acquired_) {
            other.acquired_ = false;
        }

        bool is_valid() const { return acquired_; }
    private:
        ExecutionController& ctrl_;
        bool acquired_ = false;
    };

    OperationStatus acquire_slot(std::unique_ptr<Guard>& guard_out,
                                 const std::atomic<bool>* abort_signal = nullptr,
                                 const std::atomic<bool>* secondary_abort = nullptr) {
        std::unique_lock<std::mutex> lock(mutex_);

        auto is_aborted = [abort_signal, secondary_abort]() {
            return (abort_signal && abort_signal->load(std::memory_order_relaxed)) ||
                   (secondary_abort && secondary_abort->load(std::memory_order_relaxed));
        };

        if (is_shutdown_) {
            return OperationStatus::ErrorShutdown;
        }
        if (is_aborted()) {
            return OperationStatus::ErrorInternal;
        }

        // Mode PerSession tidak membatasi slot global
        if (mode_ == ExecutionMode::PerSession) {
            guard_out = std::make_unique<Guard>(*this, false);
            return OperationStatus::Success;
        }

        // Cek apakah antrean penuh
        if (max_queue_size_ > 0 && waiting_requests_ >= max_queue_size_) {
            return OperationStatus::ErrorBusy;
        }

        ++waiting_requests_;

        auto wait_predicate = [this, &is_aborted]() {
            return is_shutdown_ || is_aborted() ||
                   mode_ == ExecutionMode::PerSession ||
                   (active_slots_ < max_slots_);
        };

        const bool has_abort = (abort_signal != nullptr || secondary_abort != nullptr);
        const auto deadline = queue_timeout_ms_ > 0
            ? std::chrono::steady_clock::now() + std::chrono::milliseconds(queue_timeout_ms_)
            : std::chrono::steady_clock::time_point::max();

        bool ok = true;
        while (!wait_predicate()) {
            if (queue_timeout_ms_ > 0 && std::chrono::steady_clock::now() >= deadline) {
                ok = false;
                break;
            }
            if (has_abort) {
                auto step = std::chrono::milliseconds(50);
                if (queue_timeout_ms_ > 0) {
                    auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
                        deadline - std::chrono::steady_clock::now());
                    if (rem <= std::chrono::milliseconds(0)) {
                        ok = false;
                        break;
                    }
                    if (rem < step) step = rem;
                }
                cv_.wait_for(lock, step, wait_predicate);
            } else if (queue_timeout_ms_ > 0) {
                ok = cv_.wait_until(lock, deadline, wait_predicate);
                break;
            } else {
                cv_.wait(lock, wait_predicate);
            }
        }

        --waiting_requests_;

        if (is_shutdown_) {
            return OperationStatus::ErrorShutdown;
        }
        if (is_aborted()) {
            // Jika ada waiter lain dan slot tersedia, teruskan wakeup agar tidak terjadi stolen wakeup
            if (waiting_requests_ > 0 && (mode_ == ExecutionMode::PerSession || active_slots_ < max_slots_)) {
                cv_.notify_one();
            }
            return OperationStatus::ErrorInternal;
        }
        if (!ok) {
            if (waiting_requests_ > 0 && (mode_ == ExecutionMode::PerSession || active_slots_ < max_slots_)) {
                cv_.notify_one();
            }
            return OperationStatus::ErrorTimeout;
        }

        if (mode_ == ExecutionMode::PerSession) {
            guard_out = std::make_unique<Guard>(*this, false);
            if (waiting_requests_ > 0) {
                cv_.notify_one();
            }
            return OperationStatus::Success;
        }

        ++active_slots_;
        guard_out = std::make_unique<Guard>(*this, true);
        return OperationStatus::Success;
    }

private:
    void release_slot() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (active_slots_ > 0) {
            --active_slots_;
        }
        cv_.notify_one();
    }

    std::mutex mutex_;
    std::condition_variable cv_;
    ExecutionMode mode_ = ExecutionMode::PerSession;
    uint32_t max_slots_ = 0;
    uint32_t active_slots_ = 0;
    uint32_t waiting_requests_ = 0;
    uint32_t max_queue_size_ = 0;
    uint32_t queue_timeout_ms_ = 0;
    bool is_shutdown_ = false;
};

} // namespace simulacrum::engine
