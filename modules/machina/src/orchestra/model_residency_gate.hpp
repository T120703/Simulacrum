#pragma once

#include "machina/config.hpp"
#include "machina/status.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace simulacrum::machina {

class ModelResidencyGate {
public:
    ModelResidencyGate() = default;
    ModelResidencyGate(const ModelResidencyGate&) = delete;
    ModelResidencyGate& operator=(const ModelResidencyGate&) = delete;

    void update_config(const MachinaConfig& cfg) {
        std::lock_guard<std::mutex> lock(mutex_);
        max_loaded_models_ = cfg.max_loaded_models;
        max_queue_size_ = cfg.max_queue_size;
        queue_timeout_ms_ = cfg.queue_timeout_ms;
        cv_.notify_all();
    }
    void shutdown() {
        std::lock_guard<std::mutex> lock(mutex_);
        shutdown_ = true;
        cv_.notify_all();
    }
    void unpin(const std::string& key) {
        std::lock_guard<std::mutex> lock(mutex_);
        pinned_models_.erase(key);
        cv_.notify_all();
    }
    void pin(const std::string& key) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!key.empty()) pinned_models_.insert(key);
        cv_.notify_all();
    }

    void notify_abort() noexcept { cv_.notify_all(); }

    std::unordered_set<std::string> protected_model_keys() const {
        std::lock_guard<std::mutex> lock(mutex_);
        auto keys = pinned_models_;
        for (const auto& item : active_models_) keys.insert(item.first);
        return keys;
    }
    size_t occupied_slot_count() const { std::lock_guard<std::mutex> lock(mutex_); return occupied_locked(); }
    size_t active_model_count() const { std::lock_guard<std::mutex> lock(mutex_); return active_models_.size(); }
    size_t pinned_count() const { std::lock_guard<std::mutex> lock(mutex_); return pinned_models_.size(); }

    class Guard {
    public:
        Guard(ModelResidencyGate& gate, std::string key) : gate_(&gate), key_(std::move(key)) {}
        ~Guard() { release(); }
        Guard(const Guard&) = delete;
        Guard& operator=(const Guard&) = delete;
        Guard(Guard&& other) noexcept : gate_(other.gate_), key_(std::move(other.key_)) { other.gate_ = nullptr; }
        Guard& operator=(Guard&& other) noexcept {
            if (this != &other) { release(); gate_ = other.gate_; key_ = std::move(other.key_); other.gate_ = nullptr; }
            return *this;
        }
        void release() noexcept { if (gate_) { gate_->release_model(key_); gate_ = nullptr; key_.clear(); } }
        const std::string& model_key() const noexcept { return key_; }
        explicit operator bool() const noexcept { return gate_ != nullptr; }
    private:
        ModelResidencyGate* gate_;
        std::string key_;
    };

    OperationStatus acquire(const std::string& key, bool pin, std::unique_ptr<Guard>& out,
        std::string* error = nullptr, const std::atomic<bool>* abort_a = nullptr,
        const std::atomic<bool>* abort_b = nullptr, const std::atomic<bool>* abort_c = nullptr) {
        if (key.empty()) { if (error) *error = "model_key kosong"; return OperationStatus::ErrorInvalidConfig; }
        std::unique_lock<std::mutex> lock(mutex_);

        const auto aborted = [=]() noexcept {
            return (abort_a && abort_a->load(std::memory_order_relaxed)) ||
                   (abort_b && abort_b->load(std::memory_order_relaxed)) ||
                   (abort_c && abort_c->load(std::memory_order_relaxed));
        };
        if (shutdown_) { if (error) *error = "Machina telah di-shutdown"; return OperationStatus::ErrorShutdown; }
        if (aborted()) return OperationStatus::ErrorInternal;
        const auto can_enter = [this, &key] {
            const auto active = active_models_.find(key);
            return !max_loaded_models_ || active != active_models_.end() ||
                   pinned_models_.count(key) > 0 || occupied_locked() < max_loaded_models_;
        };

        if (!can_enter()) {
            if (max_queue_size_ && waiting_ >= max_queue_size_) { if (error) *error = "Antrean kuota model penuh"; return OperationStatus::ErrorBusy; }
            ++waiting_;
            const auto ready = [this, &aborted, &can_enter] { return shutdown_ || aborted() || can_enter(); };
            const bool has_abort = abort_a || abort_b || abort_c;
            const auto deadline = queue_timeout_ms_ ? std::chrono::steady_clock::now() + std::chrono::milliseconds(queue_timeout_ms_) : std::chrono::steady_clock::time_point::max();
            bool timed_out = false;
            while (!ready()) {
                if (queue_timeout_ms_ && std::chrono::steady_clock::now() >= deadline) { timed_out = true; break; }
                if (has_abort) {
                    auto interval = std::chrono::milliseconds(50);
                    if (queue_timeout_ms_) {
                        const auto remain = deadline - std::chrono::steady_clock::now();
                        if (remain <= std::chrono::steady_clock::duration::zero()) { timed_out = true; break; }
                        const auto wait_slice = std::min(
                            std::chrono::duration_cast<std::chrono::steady_clock::duration>(interval), remain);
                        cv_.wait_for(lock, wait_slice, ready);
                        continue;
                    }
                    cv_.wait_for(lock, interval, ready);
                } else if (queue_timeout_ms_) { if (!cv_.wait_until(lock, deadline, ready)) timed_out = true; break; }
                else cv_.wait(lock, ready);
            }
            --waiting_;
            if (shutdown_) { if (error) *error = "Machina telah di-shutdown"; return OperationStatus::ErrorShutdown; }
            if (aborted()) { cv_.notify_all(); return OperationStatus::ErrorInternal; }

            if (timed_out) { if (error) *error = "Timeout menunggu giliran kuota model"; cv_.notify_all(); return OperationStatus::ErrorTimeout; }
        }
        ++active_models_[key];
        if (pin) pinned_models_.insert(key);
        auto guard = std::make_unique<Guard>(*this, key);
        lock.unlock();
        out = std::move(guard);
        return OperationStatus::Success;
    }
private:
    size_t occupied_locked() const {
        std::unordered_set<std::string> unique;
        unique.reserve(active_models_.size() + pinned_models_.size());
        for (const auto& item : active_models_) unique.insert(item.first);
        for (const auto& key : pinned_models_) unique.insert(key);
        return unique.size();
    }
    void release_model(const std::string& key) noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = active_models_.find(key);
        if (it != active_models_.end() && --it->second == 0) active_models_.erase(it);
        cv_.notify_all();
    }
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    uint32_t max_loaded_models_ = 0, max_queue_size_ = 0, queue_timeout_ms_ = 0, waiting_ = 0;
    bool shutdown_ = false;
    std::unordered_map<std::string, uint32_t> active_models_;
    std::unordered_set<std::string> pinned_models_;
};

} // namespace simulacrum::machina