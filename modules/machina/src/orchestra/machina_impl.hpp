#pragma once

#include "machina/config.hpp"
#include "machina/event.hpp"
#include "machina/request.hpp"
#include "machina/status.hpp"
#include "orchestra/driver_registry.hpp"
#include "orchestra/execution_controller.hpp"
#include "orchestra/model_residency_gate.hpp"
#include "primitive/driver_spi.hpp"
#include "primitive/model_pool.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace simulacrum::machina {

class MachinaImpl {
public:
    MachinaImpl();
    ~MachinaImpl();
    MachinaImpl(const MachinaImpl&) = delete;
    MachinaImpl& operator=(const MachinaImpl&) = delete;

    void register_driver(std::shared_ptr<IBackendDriver> driver);
    void configure(const ConfigSource<MachinaConfig>& config);
    void preload(const std::vector<ConfigSource<ModelConfig>>& configs);
    void unpin_model(const std::string& model_path_or_key);
    void shutdown();
    void reset_session(const std::string& session_id);
    void reset_session(const std::string& config_or_model_path, const std::string& session_id);
    void reset_all_sessions(const std::string& config_or_model_path);
    SubscriptionId subscribe(EventCallback listener);
    void unsubscribe(SubscriptionId id);
    Result<GenerateResult> generate(const ConfigSource<ModelConfig>& config, const GenerateRequest& request);
    GenerateHandle generate_async(const ConfigSource<ModelConfig>& config, GenerateRequest request);
    Result<BatchGenerateResult> generate_batch(const BatchGenerateRequest& request);
    BatchGenerateHandle generate_batch_async(BatchGenerateRequest request);

private:
    struct JobGuard {
        MachinaImpl* owner = nullptr;
        explicit JobGuard(MachinaImpl* value) noexcept : owner(value) {}
        ~JobGuard() { if (owner) owner->end_job(); }
        JobGuard(const JobGuard&) = delete;
        JobGuard& operator=(const JobGuard&) = delete;
    };
    struct CachedModelConfig { int64_t mtime = -1; uint64_t fingerprint = 0; ModelConfig config; };
    struct PendingPoolItem {
        ModelConfig config;
        GenerateRequest request;
        std::shared_ptr<std::atomic<bool>> internal_abort;
        std::promise<Result<GenerateResult>> promise;
        bool completed = false;
    };
    struct CoalesceBucket {
        bool leader_active = false;
        std::condition_variable cv;
        std::deque<std::shared_ptr<PendingPoolItem>> queue;
    };
    using Job = std::shared_ptr<JobGuard>;

    Job try_begin_job();
    void end_job();
    MachinaConfig get_config() const;
    Result<ModelConfig> resolve_model_config(const ConfigSource<ModelConfig>& source);
    void preload_one(const ConfigSource<ModelConfig>& source, const MachinaConfig& env);
    void register_abort_signal(const std::shared_ptr<std::atomic<bool>>& signal);
    void abort_all_active_jobs();
    std::vector<EventCallback> snapshot_subscribers() const;

    Result<GenerateResult> generate_resolved(const ModelConfig& config,
        const GenerateRequest& request, const std::atomic<bool>* internal_abort,
        bool skip_residency_gate, size_t batch_index, EventCallback batch_cb,
        const std::atomic<bool>* batch_abort);
    Result<GenerateResult> execute_resolved(const ModelConfig& config,
        const GenerateRequest& request, const std::atomic<bool>* internal_abort,
        bool skip_residency_gate, size_t batch_index, EventCallback batch_cb,
        const std::atomic<bool>* batch_abort);
    Result<GenerateResult> generate_impl(const ConfigSource<ModelConfig>& config,
        const GenerateRequest& request, const std::shared_ptr<std::atomic<bool>>& internal_abort,
        bool allow_pool, bool skip_gate, size_t batch_index,
        EventCallback batch_cb, const std::atomic<bool>* batch_abort);
    Result<GenerateResult> generate_via_pool(const ModelConfig& resolved_cfg,
        const GenerateRequest& request, const std::shared_ptr<std::atomic<bool>>& internal_abort,
        const MachinaConfig& env_cfg);
    Result<BatchGenerateResult> generate_batch_impl(const BatchGenerateRequest& request,
        const std::shared_ptr<std::atomic<bool>>& batch_abort,
        const std::vector<const std::atomic<bool>*>* per_item_aborts);

    std::atomic<bool> is_shutdown_{false};
    std::atomic<uint64_t> next_request_id_{1};
    mutable std::shared_mutex config_mutex_;
    MachinaConfig env_config_;
    mutable std::mutex config_cache_mutex_;
    std::unordered_map<std::string, CachedModelConfig> model_config_cache_;
    mutable std::mutex jobs_mutex_;
    bool jobs_aborted_ = false;
    std::vector<std::weak_ptr<std::atomic<bool>>> active_abort_signals_;
    mutable std::mutex subscribers_mutex_;
    SubscriptionId next_sub_id_ = 1;
    std::unordered_map<SubscriptionId, EventCallback> subscribers_;
    std::mutex shutdown_mutex_;
    std::condition_variable in_flight_cv_;
    uint32_t active_jobs_count_ = 0;
    bool shutdown_completed_ = false;
    std::mutex pool_mutex_;
    bool pool_shutdown_ = false;
    std::unordered_map<std::string, std::shared_ptr<CoalesceBucket>> pool_buckets_;
    ExecutionController execution_controller_;
    ModelResidencyGate model_gate_;
    ModelPool model_pool_;
    DriverRegistry driver_registry_;
};

} // namespace simulacrum::machina