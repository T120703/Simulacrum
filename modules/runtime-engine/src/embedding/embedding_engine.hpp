#pragma once

#include "runtime-engine/embedding_request.hpp"
#include "runtime-engine/embedding_result.hpp"
#include "runtime-engine/embedding_identity.hpp"
#include "runtime-engine/runtime_config.hpp"
#include "runtime-engine/engine_config.hpp"
#include "core/backend_interface.hpp"
#include "model/model_manager.hpp"
#include "context/execution_context.hpp"
#include "utils/file_utils.hpp"

#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <atomic>
#include <chrono>

namespace simulacrum::engine {

struct EmbeddingSession {
    std::mutex  mutex; // Lock per sesi embedding
    std::string config_path;
    int64_t     config_mtime = -1;
    uint64_t    config_fingerprint = 0;
    EmbeddingConfig config;
    std::shared_ptr<Model> model;
    std::unique_ptr<ExecutionContext> context;
    int embedding_dimension = 0;
    EmbeddingIdentity identity;
    OperationStatus load_status = OperationStatus::ErrorModelLoadFailed;
    std::string load_error;
    std::atomic<int32_t> active_users{0};
    std::chrono::steady_clock::time_point last_used = std::chrono::steady_clock::now();

    bool valid() const { return model && context; }
    bool config_changed() const { return utils::file_fingerprint(config_path) != config_fingerprint; }
    bool is_in_use() const { return active_users.load(std::memory_order_acquire) > 0; }
};

class EmbeddingEngine {
public:
    EmbeddingEngine() = default;
    ~EmbeddingEngine() { shutdown(); }

    Result<EmbeddingResult> embed(const std::string& config_path,
                                  const EmbeddingRequest& request,
                                  const EngineConfig& engine_cfg);

    Result<BatchEmbeddingResult> embed_batch(const std::string& config_path,
                                              const BatchEmbeddingRequest& request,
                                              const EngineConfig& engine_cfg);

    void preload(const std::string& config_path, const EngineConfig& engine_cfg);
    void evict_idle_models_except(const std::unordered_set<std::string>& keep_model_keys,
                                  size_t max_idle_other_models);

    std::vector<ResidentModelInfo> resident_models() const;
    void evict_idle_model(const std::string& model_key);

    void shutdown();

private:
    std::shared_ptr<EmbeddingSession> get_or_create_session(const std::string& config_path, const EngineConfig& engine_cfg);
    void load_session(const std::string& config_path, EmbeddingSession& session, const EngineConfig& engine_cfg);

    mutable std::mutex registry_mutex_;
    std::unordered_map<std::string, std::shared_ptr<EmbeddingSession>> sessions_;
};

} // namespace simulacrum::engine