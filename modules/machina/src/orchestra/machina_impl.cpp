#include "machina/machina.hpp"
#include "orchestra/machina_impl.hpp"
#include "primitive/event_pipeline.hpp"
#include "primitive/file_utils.hpp"

#include <algorithm>
#include <chrono>
#include <deque>
#include <future>
#include <stdexcept>
#include <thread>
#include <utility>

namespace simulacrum::machina {
namespace {
bool is_aborted(const GenerateRequest& request, const std::atomic<bool>* internal,
                const std::atomic<bool>* batch) noexcept {
    return (request.abort_signal && request.abort_signal->load(std::memory_order_relaxed)) ||
           (internal && internal->load(std::memory_order_relaxed)) ||
           (batch && batch->load(std::memory_order_relaxed));
}
Result<GenerateResult> cancelled_result(Modality modality) {
    GenerateResult result;
    result.modality = modality;
    result.finish_reason = FinishReason::Cancelled;
    result.success = true;
    return Result<GenerateResult>::success(std::move(result));
}
std::string slot_error(OperationStatus status) {
    if (status == OperationStatus::ErrorBusy) return "Antrean penuh, sistem sibuk";
    if (status == OperationStatus::ErrorTimeout) return "Waktu tunggu antrean habis (timeout)";
    if (status == OperationStatus::ErrorShutdown) return "Machina telah di-shutdown";
    return "Gagal memperoleh slot eksekusi";
}
}

MachinaImpl::MachinaImpl() { driver_registry_.register_builtin_drivers(); }
MachinaImpl::~MachinaImpl() { shutdown(); }
void MachinaImpl::register_driver(std::shared_ptr<IBackendDriver> driver) { driver_registry_.register_driver(std::move(driver)); }

MachinaImpl::Job MachinaImpl::try_begin_job() {
    std::lock_guard<std::mutex> lock(shutdown_mutex_);
    if (is_shutdown_.load(std::memory_order_acquire)) return {};
    ++active_jobs_count_;
    try { return std::make_shared<JobGuard>(this); }
    catch (...) { --active_jobs_count_; if (!active_jobs_count_) in_flight_cv_.notify_all(); throw; }
}
void MachinaImpl::end_job() {
    std::lock_guard<std::mutex> lock(shutdown_mutex_);
    if (active_jobs_count_) --active_jobs_count_;
    if (!active_jobs_count_) in_flight_cv_.notify_all();
}
MachinaConfig MachinaImpl::get_config() const { std::shared_lock<std::shared_mutex> lock(config_mutex_); return env_config_; }

Result<ModelConfig> MachinaImpl::resolve_model_config(const ConfigSource<ModelConfig>& source) {
    if (source.is_inline()) {
        const auto& config = source.config();
        if (config.modality == Modality::Auto) return Result<ModelConfig>::error(OperationStatus::ErrorInvalidConfig, "ModelConfig.modality wajib diisi");
        if (config.path.empty()) return Result<ModelConfig>::error(OperationStatus::ErrorInvalidConfig, "ModelConfig.path tidak boleh kosong");
        return Result<ModelConfig>::success(config);
    }
    const std::string path = source.path();
    if (path.empty()) return Result<ModelConfig>::error(OperationStatus::ErrorInvalidConfig, "Path konfigurasi model kosong");
    const int64_t mtime = utils::file_mtime(path);
    const uint64_t fingerprint = utils::file_fingerprint(path);
    {
        std::lock_guard<std::mutex> lock(config_cache_mutex_);
        const auto it = model_config_cache_.find(path);
        if (fingerprint && it != model_config_cache_.end() && it->second.mtime == mtime && it->second.fingerprint == fingerprint)
            return Result<ModelConfig>::success(it->second.config);
    }
    try {
        ModelConfig loaded = load_model_config(path);
        std::lock_guard<std::mutex> lock(config_cache_mutex_);
        model_config_cache_[path] = CachedModelConfig{mtime, fingerprint, loaded};
        return Result<ModelConfig>::success(std::move(loaded));
    } catch (const std::exception& error) { return Result<ModelConfig>::error(OperationStatus::ErrorInvalidConfig, error.what()); }
}

void MachinaImpl::register_abort_signal(const std::shared_ptr<std::atomic<bool>>& signal) {
    if (!signal) return;
    std::lock_guard<std::mutex> lock(jobs_mutex_);
    if (jobs_aborted_ || is_shutdown_.load(std::memory_order_acquire)) { signal->store(true, std::memory_order_relaxed); return; }
    active_abort_signals_.erase(std::remove_if(active_abort_signals_.begin(), active_abort_signals_.end(),
        [](const auto& item) { return item.expired(); }), active_abort_signals_.end());
    active_abort_signals_.push_back(signal);
}
void MachinaImpl::abort_all_active_jobs() {
    {
        std::lock_guard<std::mutex> lock(jobs_mutex_);
        jobs_aborted_ = true;
        for (auto& weak : active_abort_signals_) if (auto signal = weak.lock()) signal->store(true, std::memory_order_relaxed);
        active_abort_signals_.clear();
    }
    execution_controller_.notify_abort();
    model_gate_.notify_abort();
}
SubscriptionId MachinaImpl::subscribe(EventCallback listener) {
    if (!listener) return 0;
    std::lock_guard<std::mutex> lock(subscribers_mutex_);
    const SubscriptionId id = next_sub_id_++;
    subscribers_.emplace(id, std::move(listener));
    return id;
}
void MachinaImpl::unsubscribe(SubscriptionId id) { if (id) { std::lock_guard<std::mutex> lock(subscribers_mutex_); subscribers_.erase(id); } }
std::vector<EventCallback> MachinaImpl::snapshot_subscribers() const {
    std::lock_guard<std::mutex> lock(subscribers_mutex_);
    std::vector<EventCallback> callbacks;
    callbacks.reserve(subscribers_.size());
    for (const auto& item : subscribers_) if (item.second) callbacks.push_back(item.second);
    return callbacks;
}

void MachinaImpl::configure(const ConfigSource<MachinaConfig>& source) {
    auto job = try_begin_job();
    if (!job) return;
    MachinaConfig config = source.is_path() ? load_machina_config(source.path()) : source.config();
    { std::unique_lock<std::shared_mutex> lock(config_mutex_); env_config_ = config; }
    execution_controller_.update_config(config);
    model_gate_.update_config(config);
    driver_registry_.update_config(config);
    model_pool_.enforce_quota(model_gate_.protected_model_keys(), config.max_loaded_models);
}
void MachinaImpl::preload_one(const ConfigSource<ModelConfig>& source, const MachinaConfig& env) {
    if (is_shutdown_.load(std::memory_order_acquire)) return;
    auto config = resolve_model_config(source);
    if (!config) return;
    auto driver = driver_registry_.resolve(config.value.modality, config.value.backend, env);
    if (!driver) return;
    const std::string canonical = utils::canonical_model_key(config.value.path);
    std::unique_ptr<ModelResidencyGate::Guard> guard;
    if (model_gate_.acquire(canonical, false, guard) != OperationStatus::Success) return;
    model_pool_.enforce_quota(model_gate_.protected_model_keys(), env.max_loaded_models);
    { auto lease = model_pool_.acquire(*driver.value, config.value, env); if (!lease) return; }
    if (config.value.pin_in_memory) model_gate_.pin(canonical);
}
void MachinaImpl::preload(const std::vector<ConfigSource<ModelConfig>>& sources) {
    auto job = try_begin_job();
    if (!job || sources.empty()) return;
    const MachinaConfig env = get_config();
    if (env.load_strategy == LoadStrategy::Lazy) return;
    if (env.load_strategy == LoadStrategy::Concurrent && sources.size() > 1) {
        std::vector<std::future<void>> tasks;
        tasks.reserve(sources.size());
        for (const auto& source : sources) {
            if (is_shutdown_.load(std::memory_order_acquire)) break;
            tasks.push_back(std::async(std::launch::async, [this, source, env] { preload_one(source, env); }));
        }
        for (auto& task : tasks) task.get();
        return;
    }
    for (const auto& source : sources) {
        if (is_shutdown_.load(std::memory_order_acquire)) break;
        preload_one(source, env);
    }
}
void MachinaImpl::unpin_model(const std::string& path) {
    auto job = try_begin_job(); if (!job) return;
    std::string target = path;
    { std::lock_guard<std::mutex> lock(config_cache_mutex_); const auto it = model_config_cache_.find(path); if (it != model_config_cache_.end()) target = it->second.config.path; }
    model_gate_.unpin(utils::canonical_model_key(target));
    const auto env = get_config(); model_pool_.enforce_quota(model_gate_.protected_model_keys(), env.max_loaded_models);
}
void MachinaImpl::reset_session(const std::string& id) { auto job = try_begin_job(); if (job) model_pool_.reset_session(id); }
void MachinaImpl::reset_session(const std::string& path, const std::string& id) {
    auto job = try_begin_job(); if (!job) return;
    std::string target = path;
    { std::lock_guard<std::mutex> lock(config_cache_mutex_); const auto it = model_config_cache_.find(path); if (it != model_config_cache_.end()) target = it->second.config.path; }
    model_pool_.reset_session(target, id);
}
void MachinaImpl::reset_all_sessions(const std::string& path) {
    auto job = try_begin_job(); if (!job) return;
    std::string target = path;
    { std::lock_guard<std::mutex> lock(config_cache_mutex_); const auto it = model_config_cache_.find(path); if (it != model_config_cache_.end()) target = it->second.config.path; }
    model_pool_.reset_all_sessions(target);
}

Result<GenerateResult> MachinaImpl::generate(const ConfigSource<ModelConfig>& config, const GenerateRequest& request) {
    auto job = try_begin_job();
    if (!job) return Result<GenerateResult>::error(OperationStatus::ErrorShutdown, "Machina telah di-shutdown");
    auto abort = std::make_shared<std::atomic<bool>>(false);
    register_abort_signal(abort);
    return generate_impl(config, request, abort, true, false, 0, {}, nullptr);
}
GenerateHandle MachinaImpl::generate_async(const ConfigSource<ModelConfig>& config, GenerateRequest request) {
    auto job = try_begin_job();
    if (!job) { std::promise<Result<GenerateResult>> p; p.set_value(Result<GenerateResult>::error(OperationStatus::ErrorShutdown, "Machina telah di-shutdown")); return GenerateHandle(p.get_future(), nullptr); }
    auto abort = std::make_shared<std::atomic<bool>>(false);
    register_abort_signal(abort);
    auto future = std::async(std::launch::async, [this, job = std::move(job), abort, config, request = std::move(request)]() mutable {
        struct ReleaseLast { Job guard; ~ReleaseLast() { guard.reset(); } } release{std::move(job)};
        auto local_config = std::move(config);
        auto local_request = std::move(request);
        return generate_impl(local_config, local_request, abort, true, false, 0, {}, nullptr);
    });
    return GenerateHandle(std::move(future), abort);
}

Result<GenerateResult> MachinaImpl::generate_impl(const ConfigSource<ModelConfig>& source,
    const GenerateRequest& request, const std::shared_ptr<std::atomic<bool>>& internal_abort,
    bool allow_pool, bool skip_gate, size_t batch_index, EventCallback batch_callback,
    const std::atomic<bool>* batch_abort) {
    if (is_shutdown_.load(std::memory_order_acquire)) return Result<GenerateResult>::error(OperationStatus::ErrorShutdown, "Machina telah di-shutdown");
    auto loaded = resolve_model_config(source);
    if (!loaded) return Result<GenerateResult>::error(loaded.status, std::move(loaded.error_message));
    const ModelConfig config = std::move(loaded.value);
    if (!request.valid()) return Result<GenerateResult>::error(OperationStatus::ErrorInvalidInput, "GenerateRequest input tidak valid atau kosong");
    if (is_aborted(request, internal_abort.get(), batch_abort)) return cancelled_result(config.modality);
    const auto env = get_config();
    if (allow_pool && env.batch_pool.enabled) {
        const bool llm = config.modality == Modality::Llm && env.batch_pool.llm_max_batch_size > 1 && request.options.reset_session && request.options.anchor_turn == 0 && !config.persistent_cache;
        const bool embedding = config.modality == Modality::Embedding && env.batch_pool.embedding_batch_size > 1;
        if (llm || embedding) return generate_via_pool(config, request, internal_abort, env);
    }
    return generate_resolved(config, request, internal_abort.get(), skip_gate, batch_index, std::move(batch_callback), batch_abort);
}

Result<GenerateResult> MachinaImpl::generate_resolved(const ModelConfig& config, const GenerateRequest& request,
    const std::atomic<bool>* internal_abort, bool skip_gate, size_t batch_index,
    EventCallback batch_callback, const std::atomic<bool>* batch_abort) {
    return execute_resolved(config, request, internal_abort, skip_gate, batch_index,
                            std::move(batch_callback), batch_abort);
}

Result<GenerateResult> MachinaImpl::execute_resolved(const ModelConfig& config, const GenerateRequest& request,
    const std::atomic<bool>* internal_abort, bool skip_gate, size_t batch_index,
    EventCallback batch_callback, const std::atomic<bool>* batch_abort) {
    if (is_shutdown_.load(std::memory_order_acquire)) return Result<GenerateResult>::error(OperationStatus::ErrorShutdown, "Machina telah di-shutdown");
    if (is_aborted(request, internal_abort, batch_abort)) return cancelled_result(config.modality);
    const auto env = get_config();
    auto driver_result = driver_registry_.resolve(config.modality, config.backend, env);
    if (!driver_result) return Result<GenerateResult>::error(driver_result.status, std::move(driver_result.error_message));
    auto driver = std::move(driver_result.value);
    const auto* request_abort = request.abort_signal ? request.abort_signal.get() : nullptr;
    std::unique_ptr<ModelResidencyGate::Guard> model_guard;
    if (!skip_gate) {
        std::string error;
        const std::string canonical = utils::canonical_model_key(config.path);
        const auto status = model_gate_.acquire(canonical, false,
            model_guard, &error, request_abort, internal_abort, batch_abort);
        if (status != OperationStatus::Success) {
            if (status == OperationStatus::ErrorShutdown || is_shutdown_.load(std::memory_order_acquire)) return Result<GenerateResult>::error(OperationStatus::ErrorShutdown, "Machina telah di-shutdown");
            if (is_aborted(request, internal_abort, batch_abort)) return cancelled_result(config.modality);
            return Result<GenerateResult>::error(status, std::move(error));
        }
        model_pool_.enforce_quota(model_gate_.protected_model_keys(), env.max_loaded_models);
    }
    std::unique_ptr<ExecutionController::Guard> slot;
    const auto slot_status = execution_controller_.acquire_slot(slot, request_abort, internal_abort, batch_abort);
    if (slot_status != OperationStatus::Success) {
        if (slot_status == OperationStatus::ErrorShutdown || is_shutdown_.load(std::memory_order_acquire)) return Result<GenerateResult>::error(OperationStatus::ErrorShutdown, "Machina telah di-shutdown");
        if (is_aborted(request, internal_abort, batch_abort)) return cancelled_result(config.modality);
        return Result<GenerateResult>::error(slot_status, slot_error(slot_status));
    }
    const std::string canonical = utils::canonical_model_key(config.path);
    auto lease_result = model_pool_.acquire(*driver, config, env);
    if (!lease_result) {
        return Result<GenerateResult>::error(lease_result.status, std::move(lease_result.error_message));
    }
    ModelLease lease = std::move(lease_result.value);
    if (!skip_gate && config.pin_in_memory) model_gate_.pin(canonical);
    const uint64_t id = next_request_id_.fetch_add(1, std::memory_order_relaxed);
    EventDispatcher dispatcher(request.on_event, std::move(batch_callback), snapshot_subscribers());
    return EventPipeline::execute_single(id, batch_index, *lease, config, env, request, std::move(dispatcher), internal_abort, batch_abort);
}

Result<GenerateResult> MachinaImpl::generate_via_pool(const ModelConfig& config, const GenerateRequest& request,
    const std::shared_ptr<std::atomic<bool>>& internal_abort, const MachinaConfig& env) {
    const std::string backend = DriverRegistry::resolve_backend_name(config.modality, config.backend, env);
    const std::string key = ModelPool::make_instance_key(backend, config);
    const size_t max_batch = config.modality == Modality::Embedding ? std::max<size_t>(2, env.batch_pool.embedding_batch_size) : std::max<size_t>(2, env.batch_pool.llm_max_batch_size);
    const uint32_t coalesce_ms = config.modality == Modality::Embedding ? env.batch_pool.embedding_coalesce_ms : env.batch_pool.llm_coalesce_ms;
    auto item = std::make_shared<PendingPoolItem>(); item->config = config; item->request = request; item->internal_abort = internal_abort;
    auto future = item->promise.get_future();
    std::shared_ptr<CoalesceBucket> bucket;
    bool leader = false;
    {
        std::lock_guard<std::mutex> lock(pool_mutex_);
        if (pool_shutdown_ || is_shutdown_.load(std::memory_order_acquire)) return Result<GenerateResult>::error(OperationStatus::ErrorShutdown, "Machina telah di-shutdown");
        auto& ref = pool_buckets_[key]; if (!ref) ref = std::make_shared<CoalesceBucket>();
        bucket = ref; bucket->queue.push_back(item);
        if (!bucket->leader_active) { bucket->leader_active = true; leader = true; }
        bucket->cv.notify_all();
    }
    auto complete = [&](const std::shared_ptr<PendingPoolItem>& target, Result<GenerateResult> value) {
        std::lock_guard<std::mutex> lock(pool_mutex_);
        if (!target->completed) { target->completed = true; target->promise.set_value(std::move(value)); }
        bucket->cv.notify_all();
    };
    for (;;) {
        if (!leader) {
            std::unique_lock<std::mutex> lock(pool_mutex_);
            bucket->cv.wait(lock, [&] { return item->completed || (!bucket->leader_active && !bucket->queue.empty()); });
            if (item->completed) break;
            bucket->leader_active = true;
            leader = true;
        }
        std::vector<std::shared_ptr<PendingPoolItem>> drained;
        struct LeaderGuard {
            MachinaImpl* owner;
            std::shared_ptr<CoalesceBucket> bucket;
            std::vector<std::shared_ptr<PendingPoolItem>>* drained;
            ~LeaderGuard() {
                std::lock_guard<std::mutex> lock(owner->pool_mutex_);
                for (const auto& item : *drained) if (item && !item->completed) {
                    item->completed = true;
                    try { item->promise.set_value(Result<GenerateResult>::error(OperationStatus::ErrorInternal, "Pool leader exited before completing request")); } catch (...) {}
                }
                if (owner->pool_shutdown_ || owner->is_shutdown_.load(std::memory_order_acquire)) {
                    while (!bucket->queue.empty()) {
                        auto item = std::move(bucket->queue.front()); bucket->queue.pop_front();
                        if (item && !item->completed) { item->completed = true; try { item->promise.set_value(Result<GenerateResult>::error(OperationStatus::ErrorShutdown, "Machina telah di-shutdown")); } catch (...) {} }
                    }
                }
                bucket->leader_active = false;
                bucket->cv.notify_all();
            }
        } leader_guard{this, bucket, &drained};
        {
            std::unique_lock<std::mutex> lock(pool_mutex_);
            if (coalesce_ms && bucket->queue.size() < max_batch && !pool_shutdown_)
                bucket->cv.wait_for(lock, std::chrono::milliseconds(coalesce_ms), [&] { return pool_shutdown_ || bucket->queue.size() >= max_batch; });
            if (pool_shutdown_ || is_shutdown_.load(std::memory_order_acquire)) {
                leader = false;
                continue;
            }
            const size_t take = std::min(bucket->queue.size(), max_batch);
            for (size_t i = 0; i < take; ++i) { drained.push_back(std::move(bucket->queue.front())); bucket->queue.pop_front(); }
        }
        std::vector<std::shared_ptr<PendingPoolItem>> active;
        for (auto& queued : drained) {
            if (is_aborted(queued->request, queued->internal_abort.get(), nullptr)) complete(queued, cancelled_result(queued->config.modality));
            else active.push_back(std::move(queued));
        }
        if (active.empty()) {
            leader = false;
        } else if (active.size() == 1) {
            auto& only = active.front();
            complete(only, generate_resolved(only->config, only->request, only->internal_abort.get(), false, 0, {}, nullptr));
        } else {
        BatchGenerateRequest batch;
        batch.auto_multi_sequence = true;
        batch.default_max_seq_per_context = std::max<uint32_t>(2, env.batch_pool.llm_max_seq_per_context);
        std::vector<const std::atomic<bool>*> item_signals;
        item_signals.reserve(active.size());
        for (const auto& queued : active) { batch.items.push_back({ConfigSource<ModelConfig>(queued->config), queued->request}); item_signals.push_back(queued->internal_abort.get()); }
        auto shared_abort = std::make_shared<std::atomic<bool>>(false); register_abort_signal(shared_abort);
        auto batch_result = generate_batch_impl(batch, shared_abort, &item_signals);
        for (size_t i = 0; i < active.size(); ++i) {
            if (!batch_result) complete(active[i], Result<GenerateResult>::error(batch_result.status, batch_result.error_message));
            else if (i >= batch_result.value.items.size()) complete(active[i], Result<GenerateResult>::error(OperationStatus::ErrorInternal, "Hasil batch pool tidak lengkap"));
            else if (batch_result.value.items[i].ok()) complete(active[i], Result<GenerateResult>::success(std::move(batch_result.value.items[i].result)));
            else complete(active[i], Result<GenerateResult>::error(batch_result.value.items[i].status, batch_result.value.items[i].error_message));
        }
        }
        leader = false;
        bool done;
        { std::lock_guard<std::mutex> lock(pool_mutex_); done = item->completed; }
        if (done) break;
    }
    return future.get();
}

Result<BatchGenerateResult> MachinaImpl::generate_batch(const BatchGenerateRequest& request) {
    auto job = try_begin_job(); if (!job) return Result<BatchGenerateResult>::error(OperationStatus::ErrorShutdown, "Machina telah di-shutdown");
    auto abort = std::make_shared<std::atomic<bool>>(false); register_abort_signal(abort);
    return generate_batch_impl(request, abort, nullptr);
}
BatchGenerateHandle MachinaImpl::generate_batch_async(BatchGenerateRequest request) {
    auto job = try_begin_job();
    if (!job) { std::promise<Result<BatchGenerateResult>> promise; promise.set_value(Result<BatchGenerateResult>::error(OperationStatus::ErrorShutdown, "Machina telah di-shutdown")); return BatchGenerateHandle(promise.get_future(), nullptr); }
    auto abort = std::make_shared<std::atomic<bool>>(false); register_abort_signal(abort);
    auto future = std::async(std::launch::async, [this, job = std::move(job), abort, request = std::move(request)]() mutable {
        struct ReleaseLast { Job guard; ~ReleaseLast() { guard.reset(); } } release{std::move(job)};
        auto local_request = std::move(request);
        return generate_batch_impl(local_request, abort, nullptr);
    });
    return BatchGenerateHandle(std::move(future), abort);
}
Result<BatchGenerateResult> MachinaImpl::generate_batch_impl(const BatchGenerateRequest& request,
    const std::shared_ptr<std::atomic<bool>>& batch_abort, const std::vector<const std::atomic<bool>*>* item_aborts) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    if (is_shutdown_.load(std::memory_order_acquire)) return Result<BatchGenerateResult>::error(OperationStatus::ErrorShutdown, "Machina telah di-shutdown");
    if (!request.valid()) return Result<BatchGenerateResult>::error(OperationStatus::ErrorInvalidInput, "BatchGenerateRequest tidak boleh kosong");
    const auto env = get_config();
    BatchGenerateResult result;
    result.items.resize(request.items.size());
    for (size_t i = 0; i < request.items.size(); ++i) result.items[i].input_index = i;

    struct GroupEntry { size_t index; ModelConfig config; const GenerateRequest* request; const std::atomic<bool>* abort; };
    struct ExecGroup { ModelConfig representative; bool pin = false; std::vector<GroupEntry> entries; };
    std::vector<ExecGroup> groups;
    std::unordered_map<std::string, size_t> group_indices;
    std::unordered_set<size_t> cancelled_items;
    for (size_t i = 0; i < request.items.size(); ++i) {
        auto& output = result.items[i];
        const auto& item = request.items[i];
        const auto* item_abort = item_aborts && i < item_aborts->size() ? (*item_aborts)[i] : nullptr;
        if ((item.request.abort_signal && item.request.abort_signal->load(std::memory_order_relaxed)) ||
            (item_abort && item_abort->load(std::memory_order_relaxed))) {
            output.result = cancelled_result(item.config.is_inline() ? item.config.config().modality : Modality::Auto).value;
            cancelled_items.insert(i);
            continue;
        }
        if (request.fail_fast && batch_abort && batch_abort->load(std::memory_order_relaxed)) {
            output.result = cancelled_result(item.config.is_inline() ? item.config.config().modality : Modality::Auto).value;
            cancelled_items.insert(i);
            continue;
        }
        auto config = resolve_model_config(item.config);
        if (!config) {
            output.status = config.status;
            output.error_message = std::move(config.error_message);
            if (request.fail_fast && batch_abort) batch_abort->store(true, std::memory_order_relaxed);
            continue;
        }
        if (!item.request.valid()) {
            output.status = OperationStatus::ErrorInvalidInput;
            output.error_message = "GenerateRequest input tidak valid atau kosong";
            if (request.fail_fast && batch_abort) batch_abort->store(true, std::memory_order_relaxed);
            continue;
        }
        const auto backend = DriverRegistry::resolve_backend_name(config.value.modality, config.value.backend, env);
        const bool eligible = request.auto_multi_sequence &&
            (config.value.modality == Modality::Embedding ||
             (config.value.modality == Modality::Llm && item.request.options.reset_session &&
              item.request.options.anchor_turn == 0 && !config.value.persistent_cache));
        if (eligible) {
            const auto signature = ModelPool::make_instance_key(backend, config.value);
            auto found = group_indices.find(signature);
            if (found == group_indices.end()) {
                ExecGroup group;
                group.representative = config.value;
                group.pin = config.value.pin_in_memory;
                group.entries.push_back({i, std::move(config.value), &item.request, item_abort});
                group_indices.emplace(signature, groups.size());
                groups.push_back(std::move(group));
            } else {
                auto& group = groups[found->second];
                group.pin = group.pin || config.value.pin_in_memory;
                group.entries.push_back({i, std::move(config.value), &item.request, item_abort});
            }
        } else {
            ExecGroup group;
            group.representative = config.value;
            group.pin = config.value.pin_in_memory;
            group.entries.push_back({i, std::move(config.value), &item.request, item_abort});
            groups.push_back(std::move(group));
        }
    }
    if (request.fail_fast && batch_abort && batch_abort->load(std::memory_order_relaxed)) {
        for (auto& output : result.items) if (output.status == OperationStatus::Success && output.result.finish_reason == FinishReason::Unknown)
            output.result = cancelled_result(output.result.modality).value;
        result.total_elapsed_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        return Result<BatchGenerateResult>::success(std::move(result));
    }
    result.execution_groups_count = groups.size();

    for (auto& group : groups) {
        auto fail_group = [&](OperationStatus status, const std::string& message) {
            for (const auto& entry : group.entries) {
                auto& output = result.items[entry.index];
                output.status = status;
                output.error_message = message;
                if (status == OperationStatus::Success) output.result = cancelled_result(entry.config.modality).value;
            }
            if (request.fail_fast && status != OperationStatus::Success && batch_abort)
                batch_abort->store(true, std::memory_order_relaxed);
        };
        if (group.entries.size() == 1) {
            const auto& entry = group.entries.front();
            auto generated = generate_resolved(entry.config, *entry.request, {}, false, entry.index,
                request.on_event, batch_abort ? batch_abort.get() : nullptr);
            auto& output = result.items[entry.index];
            output.status = generated.status;
            output.result = std::move(generated.value);
            output.error_message = std::move(generated.error_message);
            if (request.fail_fast && !output.ok() && batch_abort) batch_abort->store(true, std::memory_order_relaxed);
            continue;
        }
        if (is_shutdown_.load(std::memory_order_acquire)) {
            fail_group(OperationStatus::ErrorShutdown, "Machina telah di-shutdown");
            continue;
        }
        auto driver_result = driver_registry_.resolve(group.representative.modality, group.representative.backend, env);
        if (!driver_result) { fail_group(driver_result.status, driver_result.error_message); continue; }
        auto driver = std::move(driver_result.value);
        const auto canonical = utils::canonical_model_key(group.representative.path);
        std::unique_ptr<ModelResidencyGate::Guard> model_guard;
        std::string gate_error;
        auto gate_status = model_gate_.acquire(canonical, false, model_guard, &gate_error,
            nullptr, nullptr, batch_abort ? batch_abort.get() : nullptr);
        if (gate_status != OperationStatus::Success) { fail_group(gate_status, gate_error); continue; }
        model_pool_.enforce_quota(model_gate_.protected_model_keys(), env.max_loaded_models);
        std::unique_ptr<ExecutionController::Guard> slot;
        auto slot_status = execution_controller_.acquire_slot(slot, nullptr, nullptr,
            batch_abort ? batch_abort.get() : nullptr);
        if (slot_status != OperationStatus::Success) { fail_group(slot_status, slot_error(slot_status)); continue; }
        auto lease_result = model_pool_.acquire(*driver, group.representative, env);
        if (!lease_result) { fail_group(lease_result.status, lease_result.error_message); continue; }
        ModelLease lease = std::move(lease_result.value);
        if (group.pin) model_gate_.pin(canonical);
        const auto capabilities = lease->instance->capabilities();
        if (!capabilities.multi_sequence && !capabilities.native_batch) {
            for (const auto& entry : group.entries) {
                auto& output = result.items[entry.index];
                if ((entry.abort && entry.abort->load(std::memory_order_relaxed)) ||
                    (batch_abort && batch_abort->load(std::memory_order_relaxed))) {
                    output.result = cancelled_result(entry.config.modality).value;
                    output.status = OperationStatus::Success;
                    continue;
                }
                auto generated = EventPipeline::execute_single(next_request_id_.fetch_add(1), entry.index,
                    *lease, entry.config, env, *entry.request,
                    EventDispatcher(entry.request->on_event, request.on_event, snapshot_subscribers()),
                    nullptr, batch_abort ? batch_abort.get() : nullptr);
                output.status = generated.status; output.result = std::move(generated.value);
                output.error_message = std::move(generated.error_message);
                if (request.fail_fast && !output.ok() && batch_abort)
                    batch_abort->store(true, std::memory_order_relaxed);
            }
            continue;
        }

        std::deque<PreparedRequest> prepared;
        std::vector<std::unique_ptr<IEventSink>> sinks;
        std::vector<PreparedSlot> slots;
        std::vector<size_t> indices;
        const size_t chunk_limit = group.representative.modality == Modality::Llm && request.default_max_seq_per_context > 0
            ? static_cast<size_t>(request.default_max_seq_per_context)
            : group.representative.modality == Modality::Embedding && group.representative.embedding_params().batch_size > 0
                ? static_cast<size_t>(group.representative.embedding_params().batch_size) : group.entries.size();
        const auto subscribers = snapshot_subscribers();
        for (const auto& entry : group.entries) {
            auto& output = result.items[entry.index];
            if ((entry.abort && entry.abort->load(std::memory_order_relaxed)) ||
                (batch_abort && batch_abort->load(std::memory_order_relaxed))) {
                output.result = cancelled_result(entry.config.modality).value;
                output.status = OperationStatus::Success;
                continue;
            }
            auto prep = EventPipeline::prepare(next_request_id_.fetch_add(1), entry.index,
                entry.config, env, *entry.request, capabilities, nullptr,
                batch_abort ? batch_abort.get() : nullptr);
            if (!prep) {
                output.status = prep.status;
                output.error_message = std::move(prep.error_message);
                if (request.fail_fast && batch_abort)
                    batch_abort->store(true, std::memory_order_relaxed);
                continue;
            }
            if (cancelled_items.count(entry.index) != 0) continue;
            EventDispatcher dispatcher(entry.request->on_event, request.on_event, subscribers);
            OperationStatus cached_status = OperationStatus::Success;
            std::string cached_error;
            if (EventPipeline::try_serve_cached_embedding(prep.value, *lease, dispatcher, output.result, cached_status, cached_error)) {
                output.status = cached_status;
                output.error_message = std::move(cached_error);
                continue;
            }
            prepared.push_back(std::move(prep.value));
            auto sink = EventPipeline::make_sink(prepared.back(), *lease, std::move(dispatcher), output.result);
            slots.push_back({prepared.back(), sink.get()});
            sinks.push_back(std::move(sink));
            indices.push_back(entry.index);
        }
        if (slots.empty()) continue;
        bool used_native = false;
        for (size_t offset = 0; offset < slots.size(); offset += std::max<size_t>(1, chunk_limit)) {
            const size_t count = std::min(std::max<size_t>(1, chunk_limit), slots.size() - offset);
            std::vector<PreparedSlot> chunk(slots.begin() + static_cast<std::ptrdiff_t>(offset), slots.begin() + static_cast<std::ptrdiff_t>(offset + count));
            if (batch_abort && batch_abort->load(std::memory_order_relaxed)) {
                for (size_t k = 0; k < count; ++k) {
                    auto& output = result.items[indices[offset + k]];
                    output.result.finish_reason = FinishReason::Cancelled;
                    output.status = EventPipeline::finalize_sink(*sinks[offset + k], OperationStatus::Success, {});
                }
                continue;
            }
            std::vector<OperationStatus> statuses(count, OperationStatus::Success);
            std::vector<std::string> errors(count);
            OperationStatus batch_status;
            {
                std::lock_guard<std::mutex> lock(lease->exec_mutex);
                batch_status = lease->instance->execute_batch(chunk, request.fail_fast, statuses, errors);
                if (batch_status == OperationStatus::ErrorUnsupportedFeature) {
                    batch_status = OperationStatus::Success;
                    for (size_t k = 0; k < count; ++k) {
                        if (chunk[k].request.is_aborted()) continue;
                        statuses[k] = lease->instance->execute(chunk[k].request, *chunk[k].sink, errors[k]);
                        if (request.fail_fast && statuses[k] != OperationStatus::Success && batch_abort) batch_abort->store(true, std::memory_order_relaxed);
                    }
                } else used_native = true;
            }
            for (size_t k = 0; k < count; ++k) {
                const size_t slot_index = offset + k;
                auto status = statuses[k];
                if (batch_status != OperationStatus::Success && status == OperationStatus::Success) status = batch_status;
                auto& output = result.items[indices[slot_index]];
                output.status = EventPipeline::finalize_sink(*sinks[slot_index], status, errors[k]);
                if (output.status != OperationStatus::Success) output.error_message = output.result.error_message.empty() ? errors[k] : output.result.error_message;
                if (request.fail_fast && !output.ok() && batch_abort) batch_abort->store(true, std::memory_order_relaxed);
            }
        }
        if (used_native) ++result.multi_seq_groups_count;
    }
    result.total_elapsed_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    return Result<BatchGenerateResult>::success(std::move(result));
}

void MachinaImpl::shutdown() {
    {
        std::unique_lock<std::mutex> lock(shutdown_mutex_);
        if (is_shutdown_.exchange(true, std::memory_order_acq_rel)) { in_flight_cv_.wait(lock, [this] { return shutdown_completed_; }); return; }
    }
    {
        std::lock_guard<std::mutex> lock(pool_mutex_);
        pool_shutdown_ = true;
        for (auto& item : pool_buckets_) if (item.second) item.second->cv.notify_all();
    }
    execution_controller_.shutdown(); model_gate_.shutdown(); abort_all_active_jobs();
    { std::unique_lock<std::mutex> lock(shutdown_mutex_); in_flight_cv_.wait(lock, [this] { return active_jobs_count_ == 0; }); }
    model_pool_.shutdown();
    driver_registry_.shutdown_all();
    { std::lock_guard<std::mutex> lock(pool_mutex_); pool_buckets_.clear(); }
    { std::lock_guard<std::mutex> lock(shutdown_mutex_); shutdown_completed_ = true; }
    in_flight_cv_.notify_all();
}
} // namespace simulacrum::machina