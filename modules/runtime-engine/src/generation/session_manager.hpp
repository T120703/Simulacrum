#pragma once

#include "runtime-engine/runtime_status.hpp" 
#include "runtime-engine/runtime_config.hpp"
#include "runtime-engine/engine_config.hpp"
#include "core/backend_interface.hpp"
#include "model/model_manager.hpp"
#include "context/execution_context.hpp"
#include "utils/file_utils.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <unordered_map>
#include <list>
#include <mutex>
#include <unordered_set>

namespace simulacrum::engine {

struct GenerationSession {
    std::mutex  mutex; // Lock per sesi
    std::string config_path;
    std::string session_id = "default";
    int64_t     config_mtime = -1;
    uint64_t    config_fingerprint = 0;
    LlmConfig   config;
    std::shared_ptr<Model> model;
    std::unique_ptr<ExecutionContext> context;
    std::vector<int32_t> kv_tokens;
    OperationStatus load_status = OperationStatus::ErrorModelLoadFailed;
    std::string load_error;

    // Menandai jumlah request yang sedang aktif memakai sesi ini
    std::atomic<int32_t> active_users{0};
    std::chrono::steady_clock::time_point last_used = std::chrono::steady_clock::now();

    bool valid() const { return model && context; }
    bool is_in_use() const { return active_users.load(std::memory_order_acquire) > 0; }
    bool config_changed() const { return utils::file_fingerprint(config_path) != config_fingerprint; }
};

// RAII helper untuk mengunci keberadaan sesi selama eksekusi berlangsung
class SessionLease {
public:
    SessionLease() = default;
    explicit SessionLease(std::shared_ptr<GenerationSession> s) : session_(std::move(s)) {
        if (session_) {
            session_->active_users.fetch_add(1, std::memory_order_acq_rel);
        }
    }
    ~SessionLease() {
        if (session_) {
            session_->last_used = std::chrono::steady_clock::now();
            session_->active_users.fetch_sub(1, std::memory_order_acq_rel);
        }
    }

    SessionLease(const SessionLease&) = delete;
    SessionLease& operator=(const SessionLease&) = delete;

    SessionLease(SessionLease&& other) noexcept : session_(std::move(other.session_)) {}
    SessionLease& operator=(SessionLease&& other) noexcept {
        if (this != &other) {
            if (session_) {
                session_->last_used = std::chrono::steady_clock::now();
                session_->active_users.fetch_sub(1, std::memory_order_acq_rel);
            }
            session_ = std::move(other.session_);
        }
        return *this;
    }

    GenerationSession* get() const { return session_.get(); }
    GenerationSession* operator->() const { return session_.get(); }
    GenerationSession& operator*() const { return *session_; }
    explicit operator bool() const { return session_ != nullptr; }
    std::shared_ptr<GenerationSession> shared() const { return session_; }

private:
    std::shared_ptr<GenerationSession> session_;
};

class GenerationSessionManager {
public:
    GenerationSessionManager() = default;
    ~GenerationSessionManager() { shutdown(); }

    std::shared_ptr<GenerationSession> get_or_create(const std::string& config_path,
                                                     const std::string& session_id,
                                                     const EngineConfig& engine_cfg);

    std::shared_ptr<GenerationSession> get_or_create(const LlmConfig& config,
                                                     const std::string& session_id,
                                                     const EngineConfig& engine_cfg);

    void reset_session(const std::string& config_path, const std::string& session_id);
    void reset_session(const std::string& session_id);
    void reset_all_sessions(const std::string& config_path);

    // Eviksi sesi idle dari model di luar keep_model_keys agar total model idle lain
    // tidak melebihi max_idle_other_models. Model lain dibebaskan sebelum load baru.
    void evict_idle_models_except(const std::unordered_set<std::string>& keep_model_keys,
                                  size_t max_idle_other_models);

    std::vector<ResidentModelInfo> resident_models() const;
    void evict_idle_model(const std::string& model_key);

    void shutdown();

private:
    void load_session(const std::string& config_path,
                      const std::string& session_id,
                      GenerationSession& session,
                      const EngineConfig& engine_cfg);
    void load_session_from_struct(const LlmConfig& config,
                                  const std::string& session_id,
                                  GenerationSession& session,
                                  const EngineConfig& engine_cfg);
    void touch_lru_locked(const std::string& key);
    void evict_lru_if_needed_locked(const EngineConfig& engine_cfg);
    void evict_expired_locked(const EngineConfig& engine_cfg);
    void record_access_locked(const std::string& key, bool is_new, const EngineConfig& engine_cfg);

    mutable std::mutex registry_mutex_;
    std::unordered_map<std::string, std::shared_ptr<GenerationSession>> sessions_;
    std::list<std::string> lru_list_;
    std::unordered_map<std::string, std::list<std::string>::iterator> lru_map_;
};

} // namespace simulacrum::engine
