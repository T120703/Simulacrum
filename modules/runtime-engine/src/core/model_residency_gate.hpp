// modules/runtime-engine/src/core/model_residency_gate.hpp
#pragma once

#include "runtime-engine/engine_config.hpp"
#include "runtime-engine/runtime_status.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace simulacrum::engine {

// Kuota keras model unik di RAM + antrean giliran + pin_in_memory.
// Invarian: |active_models U pinned_models| <= max_loaded_models.
class ModelResidencyGate {
public:
    ModelResidencyGate() = default;

    void update_config(const EngineConfig& cfg) {
        std::lock_guard<std::mutex> lock(mutex_);
        max_loaded_models_ = cfg.max_loaded_models;
        max_queue_size_    = cfg.max_queue_size;
        queue_timeout_ms_  = cfg.queue_timeout_ms;
        cv_.notify_all();
    }

    void shutdown() {
        std::lock_guard<std::mutex> lock(mutex_);
        is_shutdown_ = true;
        pinned_models_.clear();
        cv_.notify_all();
    }

    void unpin(const std::string& model_key) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pinned_models_.erase(model_key) > 0) cv_.notify_all();
    }

    std::unordered_set<std::string> protected_model_keys() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::unordered_set<std::string> out = pinned_models_;
        for (const auto& kv : active_models_) out.insert(kv.first);
        return out;
    }

    std::unordered_set<std::string> pinned_model_keys() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return pinned_models_;
    }

    size_t occupied_slot_count() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return occupied_count_locked();
    }

    size_t pinned_count() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return pinned_models_.size();
    }

    // Kompatibilitas dengan pemanggil lama.
    std::unordered_set<std::string> active_model_keys() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::unordered_set<std::string> out;
        for (const auto& kv : active_models_) out.insert(kv.first);
        return out;
    }

    size_t active_model_count() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return active_models_.size();
    }

    uint32_t max_loaded_models() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return max_loaded_models_;
    }

    class Guard {
    public:
        Guard(ModelResidencyGate& gate, std::string model_key)
            : gate_(&gate), model_key_(std::move(model_key)) {}
        ~Guard() { release(); }

        Guard(const Guard&) = delete;
        Guard& operator=(const Guard&) = delete;

        Guard(Guard&& other) noexcept
            : gate_(other.gate_), model_key_(std::move(other.model_key_)) {
            other.gate_ = nullptr;
            other.model_key_.clear();
        }

        Guard& operator=(Guard&& other) noexcept {
            if (this != &other) {
                release();
                gate_ = other.gate_;
                model_key_ = std::move(other.model_key_);
                other.gate_ = nullptr;
                other.model_key_.clear();
            }
            return *this;
        }

        void release() {
            if (gate_ && !model_key_.empty()) {
                gate_->release_model(model_key_);
                gate_ = nullptr;
                model_key_.clear();
            }
        }

        const std::string& model_key() const { return model_key_; }
        explicit operator bool() const { return gate_ != nullptr && !model_key_.empty(); }

    private:
        ModelResidencyGate* gate_ = nullptr;
        std::string model_key_;
    };

    // Signature lama: tidak di-pin.
    OperationStatus acquire(const std::string& model_key,
                            std::unique_ptr<Guard>& guard_out,
                            const std::atomic<bool>* abort_signal = nullptr,
                            const std::atomic<bool>* secondary_abort = nullptr) {
        return acquire(model_key, false, guard_out, nullptr, abort_signal, secondary_abort);
    }

    OperationStatus acquire(const std::string& model_key,
                            bool pin_in_memory,
                            std::unique_ptr<Guard>& guard_out,
                            std::string* err_out = nullptr,
                            const std::atomic<bool>* abort_signal = nullptr,
                            const std::atomic<bool>* secondary_abort = nullptr) {
        if (model_key.empty()) {
            if (err_out) *err_out = "model_key kosong";
            return OperationStatus::ErrorInvalidConfig;
        }

        std::unique_lock<std::mutex> lock(mutex_);

        auto is_aborted = [abort_signal, secondary_abort]() {
            return (abort_signal && abort_signal->load(std::memory_order_relaxed)) ||
                   (secondary_abort && secondary_abort->load(std::memory_order_relaxed));
        };

        if (is_shutdown_) {
            if (err_out) *err_out = "Runtime telah di-shutdown";
            return OperationStatus::ErrorShutdown;
        }
        if (is_aborted()) return OperationStatus::ErrorInternal;

        auto already_held = [this, &model_key]() {
            return active_models_.count(model_key) > 0 || pinned_models_.count(model_key) > 0;
        };

        // Anti-deadlock: jika semua slot dikunci pinned model lain, gagal cepat.
        auto pin_saturated_for_new = [this, &already_held]() {
            return max_loaded_models_ > 0 && !already_held() &&
                   pinned_models_.size() >= max_loaded_models_;
        };

        if (pin_saturated_for_new()) {
            if (err_out) {
                *err_out = pin_in_memory
                    ? "Kuota pin_in_memory penuh (max_loaded_models=" +
                          std::to_string(max_loaded_models_) + ")"
                    : "Seluruh slot max_loaded_models (" + std::to_string(max_loaded_models_) +
                          ") terkunci oleh model pin_in_memory; panggil unpin_model() atau naikkan max_loaded_models";
            }
            return pin_in_memory ? OperationStatus::ErrorInvalidConfig : OperationStatus::ErrorBusy;
        }

        auto can_enter = [this, &already_held]() {
            if (max_loaded_models_ == 0) return true;
            if (already_held()) return true;
            return occupied_count_locked() < max_loaded_models_;
        };

        if (!can_enter()) {
            if (max_queue_size_ > 0 && waiting_requests_ >= max_queue_size_) {
                if (err_out) *err_out = "Antrean kuota model penuh";
                return OperationStatus::ErrorBusy;
            }
            ++waiting_requests_;

            auto wait_pred = [this, &is_aborted, &can_enter, &pin_saturated_for_new]() {
                return is_shutdown_ || is_aborted() || pin_saturated_for_new() || can_enter();
            };

            const bool has_abort = (abort_signal != nullptr || secondary_abort != nullptr);
            const auto deadline = queue_timeout_ms_ > 0
                ? std::chrono::steady_clock::now() + std::chrono::milliseconds(queue_timeout_ms_)
                : std::chrono::steady_clock::time_point::max();

            bool ok = true;
            while (!wait_pred()) {
                if (queue_timeout_ms_ > 0 && std::chrono::steady_clock::now() >= deadline) {
                    ok = false;
                    break;
                }
                if (has_abort) {
                    auto step = std::chrono::milliseconds(50);
                    if (queue_timeout_ms_ > 0) {
                        auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(
                            deadline - std::chrono::steady_clock::now());
                        if (rem <= std::chrono::milliseconds(0)) { ok = false; break; }
                        if (rem < step) step = rem;
                    }
                    cv_.wait_for(lock, step, wait_pred);
                } else if (queue_timeout_ms_ > 0) {
                    ok = cv_.wait_until(lock, deadline, wait_pred);
                    break;
                } else {
                    cv_.wait(lock, wait_pred);
                }
            }

            --waiting_requests_;

            if (is_shutdown_) {
                if (err_out) *err_out = "Runtime telah di-shutdown";
                return OperationStatus::ErrorShutdown;
            }
            if (is_aborted()) {
                if (waiting_requests_ > 0) cv_.notify_all();
                return OperationStatus::ErrorInternal;
            }
            if (pin_saturated_for_new()) {
                if (err_out) *err_out = "Seluruh slot max_loaded_models terkunci oleh model pin_in_memory";
                return pin_in_memory ? OperationStatus::ErrorInvalidConfig : OperationStatus::ErrorBusy;
            }
            if (!ok) {
                if (waiting_requests_ > 0) cv_.notify_all();
                if (err_out) *err_out = "Timeout menunggu giliran kuota model";
                return OperationStatus::ErrorTimeout;
            }
        }

        ++active_models_[model_key];
        if (pin_in_memory) pinned_models_.insert(model_key);
        guard_out = std::make_unique<Guard>(*this, model_key);
        return OperationStatus::Success;
    }

private:
    size_t occupied_count_locked() const {
        size_t count = pinned_models_.size();
        for (const auto& kv : active_models_) {
            if (pinned_models_.count(kv.first) == 0) ++count;
        }
        return count;
    }

    void release_model(const std::string& model_key) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = active_models_.find(model_key);
        if (it == active_models_.end()) return;
        if (--(it->second) == 0) {
            active_models_.erase(it);
            if (pinned_models_.count(model_key) == 0) cv_.notify_all();
        }
    }

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    uint32_t max_loaded_models_ = 0;
    uint32_t max_queue_size_ = 0;
    uint32_t queue_timeout_ms_ = 0;
    uint32_t waiting_requests_ = 0;
    bool is_shutdown_ = false;
    std::unordered_map<std::string, uint32_t> active_models_;
    std::unordered_set<std::string> pinned_models_;
};

} // namespace simulacrum::engine
