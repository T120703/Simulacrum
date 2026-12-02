#pragma once

#include "runtime-engine/runtime_status.hpp"
#include "runtime-engine/generation_request.hpp"
#include "runtime-engine/generation_result.hpp"
#include "runtime-engine/embedding_request.hpp"
#include "runtime-engine/embedding_result.hpp"
#include "runtime-engine/engine_config.hpp"
#include "runtime-engine/generation_handle.hpp"
#include "runtime-engine/batch_generation.hpp"
#include "runtime-engine/stt_types.hpp"
#include "runtime-engine/tts_types.hpp"

#include "core/backend_interface.hpp"
#include "core/backend_registry.hpp"
#include "core/execution_controller.hpp"
#include "core/model_residency_gate.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <future>
#include <unordered_map>
#include <shared_mutex>
#include <string>
#include <vector>
#include <mutex>
#include <memory>

namespace simulacrum::engine {

struct PendingLlmPoolItem {
    LlmConfig                              config;
    GenerationRequest                      request;
    bool                                   stream          = false;
    bool                                   collect_metrics = false;
    std::shared_ptr<std::atomic<bool>>     internal_abort;
    std::promise<Result<GenerationResult>> promise;
};

struct LlmPoolBucket {
    bool                                             leader_active = false;
    std::condition_variable                          cv;
    std::deque<std::shared_ptr<PendingLlmPoolItem>>  queue;
};

struct CachedEmbeddingConfig {
    int64_t         mtime = -1;
    EmbeddingConfig config;
};

class RuntimeImpl {
public:
    RuntimeImpl();
    ~RuntimeImpl();

    RuntimeImpl(const RuntimeImpl&) = delete;
    RuntimeImpl& operator=(const RuntimeImpl&) = delete;

    void configure_engine(const std::string& engine_config_path);
    void configure_engine(const EngineConfig& config);

    void preload(const std::vector<std::string>& config_paths);
    void preload(const LlmConfig& llm_config,
                 const std::vector<std::string>& extra_config_paths);

    Result<GenerationResult> generate(const std::string& config_path,
                                      const GenerationRequest& request,
                                      bool stream,
                                      bool collect_metrics);

    Result<GenerationResult> generate(const LlmConfig& config,
                                      const GenerationRequest& request,
                                      bool stream,
                                      bool collect_metrics);

    GenerationHandle generate_async(const std::string& config_path,
                                    GenerationRequest request,
                                    bool stream,
                                    bool collect_metrics);

    GenerationHandle generate_async(const LlmConfig& config,
                                    GenerationRequest request,
                                    bool stream,
                                    bool collect_metrics);

    Result<EmbeddingResult> embed(const std::string& config_path,
                                  const EmbeddingRequest& request);

    Result<BatchEmbeddingResult> embed_batch(const std::string& config_path,
                                             const BatchEmbeddingRequest& request);

    Result<SttResult> transcribe(const std::string& config_path, const SttRequest& request);
    Result<SttResult> transcribe(const SttConfig& config, const SttRequest& request);
    SttHandle transcribe_async(const std::string& config_path, SttRequest request);
    SttHandle transcribe_async(const SttConfig& config, SttRequest request);

    Result<TtsResult> synthesize(const std::string& config_path, const TtsRequest& request, bool stream);
    Result<TtsResult> synthesize(const TtsConfig& config, const TtsRequest& request, bool stream);
    TtsHandle synthesize_async(const std::string& config_path, TtsRequest request, bool stream);
    TtsHandle synthesize_async(const TtsConfig& config, TtsRequest request, bool stream);

    void unpin_model(const std::string& model_path_or_key);

    // Unified hybrid batch entry point.
    Result<BatchGenerationResult> generate_batch(const BatchGenerationRequest& request,
                                                 bool stream,
                                                 bool collect_metrics);
    BatchGenerationHandle generate_batch_async(BatchGenerationRequest request,
                                               bool stream,
                                               bool collect_metrics);
    // Convenience wrappers: satu config untuk banyak request (tetap lewat jalur hybrid).
    Result<BatchGenerationResult> generate_batch(const std::string& config_path,
                                                 const std::vector<GenerationRequest>& requests,
                                                 bool stream,
                                                 bool collect_metrics);
    Result<BatchGenerationResult> generate_batch(const LlmConfig& config,
                                                 const std::vector<GenerationRequest>& requests,
                                                 bool stream,
                                                 bool collect_metrics);

    void reset_session(const std::string& config_path, const std::string& session_id);
    void reset_session(const std::string& session_id);
    void reset_all_sessions(const std::string& config_path);
    void shutdown();

private:
    struct JobGuard {
        RuntimeImpl* owner = nullptr;
        explicit JobGuard(RuntimeImpl* o) : owner(o) {}
        ~JobGuard() {
            if (owner) owner->end_job();
        }
        JobGuard(const JobGuard&) = delete;
        JobGuard& operator=(const JobGuard&) = delete;
    };

    std::shared_ptr<JobGuard> try_begin_job();
    void end_job();

    Result<GenerationResult> generate_impl(const std::string& config_path,
                                           const GenerationRequest& request,
                                           bool stream,
                                           bool collect_metrics,
                                           const std::shared_ptr<std::atomic<bool>>& internal_abort);

    Result<GenerationResult> generate_impl(const LlmConfig& config,
                                           const GenerationRequest& request,
                                           bool stream,
                                           bool collect_metrics,
                                           const std::shared_ptr<std::atomic<bool>>& internal_abort,
                                           bool allow_pool = true);

    Result<GenerationResult> generate_via_llm_pool(
        const LlmConfig& config,
        const GenerationRequest& request,
        bool stream,
        bool collect_metrics,
        const std::shared_ptr<std::atomic<bool>>& internal_abort,
        const EngineConfig& engine_cfg);

    Result<EmbeddingConfig> load_cached_embedding_config(const std::string& config_path);

    // Satu implementasi hybrid: grouping otomatis + eksekusi paralel antar-grup.
    Result<BatchGenerationResult> generate_batch_impl(
        const BatchGenerationRequest& request,
        bool stream,
        bool collect_metrics,
        const std::shared_ptr<std::atomic<bool>>& batch_abort);

    Result<SttResult> transcribe_impl(const SttConfig& config,
                                      const std::string& config_path,
                                      const SttRequest& request,
                                      const std::shared_ptr<std::atomic<bool>>& internal_abort);

    Result<TtsResult> synthesize_impl(const TtsConfig& config,
                                      const std::string& config_path,
                                      const TtsRequest& request,
                                      bool stream,
                                      const std::shared_ptr<std::atomic<bool>>& internal_abort);

    EngineConfig get_engine_config() const;

    void register_abort_signal(const std::shared_ptr<std::atomic<bool>>& signal);
    void abort_all_active_jobs();

    std::atomic<bool> is_shutdown_{false};
    mutable std::shared_mutex config_mutex_;
    EngineConfig engine_config_;

    mutable std::mutex jobs_mutex_;
    bool jobs_aborted_ = false;
    std::vector<std::weak_ptr<std::atomic<bool>>> active_abort_signals_;

    // Pelacakan in-flight job (selalu dimodifikasi di bawah shutdown_mutex_)
    std::mutex shutdown_mutex_;
    std::condition_variable in_flight_cv_;
    uint32_t active_jobs_count_ = 0;
    bool shutdown_completed_ = false;

    ExecutionController execution_controller_;
    BackendRegistry backend_registry_;
    std::mutex model_evict_mutex_;
    ModelResidencyGate model_gate_;

    std::mutex llm_pool_mutex_;
    std::unordered_map<std::string, std::shared_ptr<LlmPoolBucket>> llm_pool_buckets_;

    std::mutex embed_cfg_cache_mutex_;
    std::unordered_map<std::string, CachedEmbeddingConfig> embed_cfg_cache_;
};

} // namespace simulacrum::engine
