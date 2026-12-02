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

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <future>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace simulacrum::engine {

struct PendingEmbedItem {
    EmbeddingRequest                         request;
    std::string                              rendered_text;
    std::promise<Result<EmbeddingResult>>    promise;
};

struct EmbeddingSession {
    std::mutex  mutex; // Lock eksklusif eksekusi llama_decode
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

    // Dynamic coalescing pool per sesi embedding
    std::mutex                                  pool_mutex;
    std::condition_variable                     pool_cv;
    bool                                        pool_leader_active = false;
    bool                                        pool_shutdown      = false;
    std::deque<std::shared_ptr<PendingEmbedItem>> pool_queue;

    // LRU vector cache (dilindungi cache_mutex)
    std::mutex                                                                         cache_mutex;
    std::list<std::pair<std::string, std::vector<float>>>                              lru_list;
    std::unordered_map<std::string, std::list<std::pair<std::string, std::vector<float>>>::iterator> lru_map;

    bool valid() const { return model && context; }
    bool config_changed() const {
        const int64_t mtime = utils::file_mtime(config_path);
        if (mtime >= 0 && mtime == config_mtime) return false;
        return utils::file_fingerprint(config_path) != config_fingerprint;
    }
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
    std::shared_ptr<EmbeddingSession> get_or_create_session(const std::string& config_path,
                                                            const EngineConfig& engine_cfg);
    void load_session(const std::string& config_path,
                      EmbeddingSession& session,
                      const EngineConfig& engine_cfg);

    // Jalankan 1 batch item di bawah session.mutex dengan true multi-sequence + fallback aman
    static void execute_batch_locked(EmbeddingSession& session,
                                     std::vector<std::shared_ptr<PendingEmbedItem>>& batch,
                                     size_t max_batch_seqs,
                                     size_t cache_capacity);

    static bool try_cache_get(EmbeddingSession& session,
                              const std::string& key,
                              std::vector<float>& out_vec);
    static void cache_put(EmbeddingSession& session,
                          const std::string& key,
                          const std::vector<float>& vec,
                          size_t capacity);

    std::vector<std::future<Result<EmbeddingResult>>> enqueue_and_drive_pool(
        const std::shared_ptr<EmbeddingSession>& session,
        std::vector<std::shared_ptr<PendingEmbedItem>>& items,
        const EngineConfig& engine_cfg,
        bool allow_coalesce_wait);

    mutable std::mutex registry_mutex_;
    std::unordered_map<std::string, std::shared_ptr<EmbeddingSession>> sessions_;
};

} // namespace simulacrum::engine
